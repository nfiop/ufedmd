/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <mtd/mtd-user.h>

/* Imported from libufedm-dev */
#include "linux-proxy-mtd/proxy_ctl_aux.h"
#include "linux-proxy-mtd/proxy_ioctl.h"

#include "aux_channel/aux_channel.h"
#include "ufedmd-common/logging.h"
#include "ufedmd-common/macros.h"

#define PROXY_CTL_DEVICE_PATH "/dev/ufedm_proxyctl"

struct aux_channel_proxy {
	struct aux_channel_proxy *next;

	u32 proxy_index;
	u32 eraseblock_size;
	u32 eraseblocks_count;

	/* An entry for each eraseblock, true if it is bad */
	bool *bad_blocks;
};

static struct aux_channel_proxy *find_proxy_locked(
    struct aux_channel *channel, u32 proxy_index)
{
	struct aux_channel_proxy *proxy;

	for (proxy = channel->proxies; proxy != NULL; proxy = proxy->next) {
		if (proxy->proxy_index == proxy_index)
			return proxy;
	}
	return NULL;
}

static int load_bad_blocks_from_backing_mtd(
    struct aux_channel_proxy *proxy, u32 backing_mtd_index)
{
	int fd;
	int ret;
	u32 block;
	loff_t offset;
	char path[32];

	snprintf(path, sizeof(path), "/dev/mtd%u", backing_mtd_index);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -errno;

	for (block = 0; block < proxy->eraseblocks_count; block++) {
		offset = (loff_t)block * proxy->eraseblock_size;
		ret = ioctl(fd, MEMGETBADBLOCK, &offset);
		if (ret < 0) {
			ret = -errno;
			goto exit;
		}

		proxy->bad_blocks[block] = ret > 0;
		if (ret > 0)
			VLOG(1, stderr, "aux: proxy %u: block %u is bad\n",
			    proxy->proxy_index, block);
	}

	ret = 0;
exit:
	close(fd);
	return ret;
}

int aux_channel_add_proxy(struct aux_channel *channel, int proxy_fd)
{
	int ret;
	struct stat st;
	struct proxy_mtd_info info;
	struct aux_channel_proxy *proxy;

	/* The minor number of a proxy device is its index */
	if (fstat(proxy_fd, &st) < 0)
		return -errno;
	if (ioctl(proxy_fd, PROXY_IOC_GET_MTD_INFO, &info) < 0)
		return -errno;
	if (info.flash_erase_sector_size == 0 || info.flash_sectors_cnt == 0)
		return -EINVAL;

	proxy = zalloc_obj(proxy);
	if (!proxy)
		return -ENOMEM;

	proxy->proxy_index = minor(st.st_rdev);
	proxy->eraseblock_size = info.flash_erase_sector_size;
	proxy->eraseblocks_count = info.flash_sectors_cnt;
	proxy->bad_blocks =
	    calloc(proxy->eraseblocks_count, sizeof(*proxy->bad_blocks));
	if (!proxy->bad_blocks) {
		ret = -ENOMEM;
		goto free_proxy;
	}

	if (info.backing_mtd_index != ((u32)-1)) {
		ret = load_bad_blocks_from_backing_mtd(
		    proxy, info.backing_mtd_index);
		if (ret < 0)
			goto free_bad_blocks;
	} else {
		VLOG(1, stderr,
		    "aux: proxy %u: is virtual device, bad block table is "
		    "user-determined\n",
		    proxy->proxy_index);
	}

	pthread_mutex_lock(&channel->lock);
	if (find_proxy_locked(channel, proxy->proxy_index)) {
		pthread_mutex_unlock(&channel->lock);
		ret = -EEXIST;
		goto free_bad_blocks;
	}
	proxy->next = channel->proxies;
	channel->proxies = proxy;
	pthread_mutex_unlock(&channel->lock);

	return 0;

free_bad_blocks:
	free(proxy->bad_blocks);
free_proxy:
	free(proxy);
	return ret;
}

static void answer_event(struct aux_channel *channel,
    const struct proxy_ctl_event *event, struct proxy_ctl_user_reply *reply)
{
	u64 block;
	struct aux_channel_proxy *proxy;

	memset(reply, 0, sizeof(*reply));
	reply->seq_num = event->seq_num;
	reply->proxy_index = event->proxy_index;

	pthread_mutex_lock(&channel->lock);

	proxy = find_proxy_locked(channel, event->proxy_index);
	if (!proxy) {
		reply->positive_errno = ENODEV;
		goto exit;
	}

	block = event->arg;
	if (block >= proxy->eraseblocks_count) {
		reply->positive_errno = EINVAL;
		goto exit;
	}

	switch (event->type) {
	case PROXY_CTL_EVENT_TYPE_IS_BLOCK_BAD:
		reply->result = proxy->bad_blocks[block];
		break;
	case PROXY_CTL_EVENT_TYPE_MARK_BLOCK_BAD:
		proxy->bad_blocks[block] = true;
		VLOG(1, stderr, "aux: proxy %u: block %llu marked as bad\n",
		    proxy->proxy_index, (unsigned long long)block);
		break;
	default:
		reply->positive_errno = EOPNOTSUPP;
		break;
	}

exit:
	pthread_mutex_unlock(&channel->lock);
	VLOG(2, stderr,
	    "aux: proxy %u: event type %u, arg 0x%llx: errno %u, "
	    "result %llu\n",
	    event->proxy_index, event->type, (unsigned long long)event->arg,
	    reply->positive_errno, (unsigned long long)reply->result);
}

static void *aux_channel_thread(void *arg)
{
	ssize_t ret;
	struct proxy_ctl_event event;
	struct proxy_ctl_user_reply reply;
	struct aux_channel *channel = arg;
	struct pollfd fds[] = {
	    {.fd = channel->ctl_fd, .events = POLLIN},
	    {.fd = channel->stop_efd, .events = POLLIN},
	};

	while (true) {
		if (poll(fds, 2, -1) < 0) {
			if (errno == EINTR)
				continue;
			perror("aux: poll");
			break;
		}

		if (fds[1].revents != 0)
			break;
		if (fds[0].revents == 0)
			continue;

		ret = read(channel->ctl_fd, &event, sizeof(event));
		if (ret < 0) {
			/* The event might have timed out after the poll */
			if (errno == EAGAIN || errno == EINTR)
				continue;
			perror("aux: read");
			break;
		}
		if (ret != sizeof(event)) {
			fprintf(stderr, "aux: unexpected size of an event\n");
			break;
		}

		answer_event(channel, &event, &reply);

		/* ENOENT means that the event timed out meanwhile */
		if (write(channel->ctl_fd, &reply, sizeof(reply)) < 0 &&
		    errno != ENOENT)
			perror("aux: write");
	}

	return NULL;
}

int aux_channel_open(struct aux_channel *channel)
{
	int ret;

	memset(channel, 0, sizeof(*channel));

	channel->ctl_fd =
	    open(PROXY_CTL_DEVICE_PATH, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (channel->ctl_fd < 0)
		return -errno;

	channel->stop_efd = eventfd(0, EFD_CLOEXEC);
	if (channel->stop_efd < 0) {
		ret = -errno;
		close(channel->ctl_fd);
		return ret;
	}

	pthread_mutex_init(&channel->lock, NULL);
	return 0;
}

int aux_channel_start(struct aux_channel *channel)
{
	int ret;

	ret = pthread_create(
	    &channel->thread, NULL, aux_channel_thread, channel);
	if (ret != 0)
		return -ret;

	channel->thread_started = true;
	return 0;
}

void aux_channel_close(struct aux_channel *channel)
{
	struct aux_channel_proxy *proxy;

	if (channel->thread_started) {
		VERIFY(eventfd_write(channel->stop_efd, 1) == 0);
		pthread_join(channel->thread, NULL);
		channel->thread_started = false;
	}

	while (channel->proxies) {
		proxy = channel->proxies;
		channel->proxies = proxy->next;
		free(proxy->bad_blocks);
		free(proxy);
	}

	close(channel->stop_efd);
	close(channel->ctl_fd);
	pthread_mutex_destroy(&channel->lock);
}

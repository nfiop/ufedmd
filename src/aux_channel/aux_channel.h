/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef __AUX_CHANNEL__H_
#define __AUX_CHANNEL__H_

#include <pthread.h>
#include <stdbool.h>

/* Imported from libufedm-dev */
#include "linux-proxy-mtd/defs.h"

/* The auxiliary channel of the ufedm kernel module is used for requests which
 * are not page I/O, like checking or marking of bad blocks.
 *
 * There is only one such channel in the system, for all proxy devices, and only
 * one program can use it at a time.
 *
 * Linux only.
 */

struct aux_channel_proxy;
struct aux_channel {
	int ctl_fd;
	int stop_efd;

	pthread_t thread;
	bool thread_started;

	/* List of known proxy devices, each has its own bad block table.
	 * Protected by the lock.
	 */
	struct aux_channel_proxy *proxies;
	pthread_mutex_t lock;
};

/**
 * @brief Open the auxiliary channel
 *
 * Requests are not answered until `aux_channel_start` is called.
 *
 * @param channel an empty `struct aux_channel`
 * @return 0 if successful, otherwise a negative errno number. -EBUSY means that
 *         another program uses the channel, -ENOENT means that the kernel
 *         module doesn't have such channel.
 */
int aux_channel_open(struct aux_channel *channel);

/**
 * @brief Answer requests of a proxy device
 *
 * Creates a bad block table for the proxy device, based on the blocks that are
 * marked as bad on its backing MTD. The table is kept in memory only.
 *
 * @param channel an open channel
 * @param proxy_fd a file descriptor of the proxy device. It is not used after
 *        this function returns.
 * @return 0 if successful, otherwise a negative errno number
 */
int aux_channel_add_proxy(struct aux_channel *channel, int proxy_fd);

/**
 * @brief Start a thread that answers requests
 *
 * Requests of proxy devices that weren't added are answered with ENODEV.
 *
 * @param channel an open channel
 * @return 0 if successful, otherwise a negative errno number
 */
int aux_channel_start(struct aux_channel *channel);

/**
 * @brief Stop the thread if it was started, and free all resources
 *
 * @param channel an open channel
 */
void aux_channel_close(struct aux_channel *channel);

#endif

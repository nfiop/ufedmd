/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

/* Imported from libufedm-dev */
#include "ufedm_proxy_dev.h"

#include "aux_channel/aux_channel.h"
#include "config/common.h"
#include "config/file_parser.h"
#include "pipeline/scheme.h"
#include "ufedmd_return_codes.h"

/* Application headers */
#include "params.h"
#include "program_params.h"
#include "queues.h"

/* Externally recognized, so let's make it truly global. */
int verbose_level;
struct program_params prog_params;
struct cfg_scheme g_cfg_scheme;
struct proxy_device_state g_device_state;

static atomic_bool stop = false;

static cfg_return_code_t parse_given_config_file(FILE *fp)
{
	cfg_return_code_t ret;

	ret = proxy_cfg_parse_config_file(fp, &g_cfg_scheme);

	if (CFG_RC_CHECK_FAILURE(ret)) {
		fprintf(
		    stderr, "Error: %s\n", return_code_value_to_string(ret.rc));
		fprintf(stderr, "Failed at %s: %s, line %u\n", ret.filename,
		    ret._func, ret.line);
		goto exit;
	}

	CFG_RC_SET_SUCCESS(ret);
exit:
	return ret;
}

static void sigint_handler(int sig)
{
	(void)sig;
	atomic_store(&stop, true);
}

/* Page I/O works without the auxiliary channel, so a failure here is not fatal.
 * For example, older versions of the kernel module don't have it, or another
 * instance might already use it.
 */
static bool start_aux_channel(struct aux_channel *channel)
{
	int ret;

	ret = aux_channel_open(channel);
	if (ret < 0)
		goto exit;

	ret = aux_channel_add_proxy(channel, g_device_state.fd);
	if (ret < 0)
		goto close_channel;

	ret = aux_channel_start(channel);
	if (ret < 0)
		goto close_channel;

	return true;

close_channel:
	aux_channel_close(channel);
exit:
	fprintf(stderr,
	    "Warning: can't answer bad block requests, failed to start the "
	    "auxiliary channel: %s\n",
	    strerror(-ret));
	return false;
}

static int create_cfg_scheme(char *config_path)
{
	ufedmd_rc_t ret;
	cfg_return_code_t cfg_ret;
	FILE *fp = fopen(config_path, "rb");
	if (!fp) {
		UFEDMD_RC_SET(ret, UFEDMD_OPEN_CONFIGURATION_FILE_FAILED);
		goto exit;
	}

	cfg_ret = parse_given_config_file(fp);
	if (CFG_RC_CHECK_FAILURE(cfg_ret)) {
		UFEDMD_RC_SET(ret, UFEDMD_RC_JSON_PARSER_FAILED);
		goto close_file;
	}

	if (prog_params.verbose) {
		printf(
		    "JSON configuration file - %s, containing:\n", config_path);
		print_codecs_section(&g_cfg_scheme.codecs);
		printf("\n");
		print_pipelines_section(&g_cfg_scheme.pipelines);
		printf("\n");
		print_partitions_section(&g_cfg_scheme.partitions);
	}

	UFEDMD_RC_SET_SUCCESS(ret);

close_file:
	fclose(fp);

exit:
	if (UFEDMD_RC_CHECK_FAILURE(ret)) {
		fprintf(stderr, "Error: file - %s, line - %d\n", ret.filename,
		    ret.line);
		return -EINVAL;
	}
	return 0;
}

int main(int argc, char **argv)
{
	int ret;
	bool has_aux_channel;
	struct timespec ts;
	struct aux_channel aux_channel;

	struct sigaction sa = {
	    .sa_handler = sigint_handler,
	};

	memset(&prog_params, 0, sizeof(prog_params));

	if (handle_params(argc, argv) != 0)
		return EXIT_FAILURE;

	print_params();

	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;
	ret = sigaction(SIGINT, &sa, NULL);

	if (ret < 0) {
		perror("sigaction");
		goto exit;
	}

	ret = proxy_device_open(prog_params.device_path, &g_device_state);
	if (ret < 0) {
		fprintf(stderr, "Failed to open %s: %s\n",
		    prog_params.device_path, strerror(-ret));
		goto exit;
	}

	ret = create_cfg_scheme(prog_params.config_path);
	if (ret < 0)
		goto destroy_proxy_device_state;

	ret = create_queues();
	if (ret < 0)
		goto destroy_configuration_scheme;

	has_aux_channel = start_aux_channel(&aux_channel);

	ts.tv_sec = 0;
	ts.tv_nsec = 100 * 1000 * 1000; // 100 ms
	while (!atomic_load(&stop)) {
		nanosleep(&ts, NULL);
	}

	if (has_aux_channel)
		aux_channel_close(&aux_channel);

	destroy_queues();

destroy_configuration_scheme:
	destroy_cfg_scheme(&g_cfg_scheme);
destroy_proxy_device_state:
	proxy_device_close(&g_device_state);
exit:
	return ret == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

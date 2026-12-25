/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef __COMMON__BYTE_ARRAY_H_
#define __COMMON__BYTE_ARRAY_H_

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ufedmd-common/ints.h"

struct byte_buffer {
	uint8_t *buf;
	size_t length;
};

typedef struct byte_buffer byte_buffer_t;

#define BYTE_BUFFER_POINTER_AS_CHAR_ARRAY(__bufp) ((char *)__bufp->buf)
#define BYTE_BUFFER_LENGTH(__bufp) (__bufp->length)

#define CHAR_BUFFER_AS_BYTE_BUFFER_POINTER(__charp) ((uint8_t *)__charp)

static inline void safe_copy_byte_buffer(
    const byte_buffer_t *src, byte_buffer_t *dest)
{
	size_t len = min_size_t(src->length, dest->length);
	memcpy(dest->buf, src->buf, len);
}

static inline int create_byte_buffer_from_existing_buffer(
    const byte_buffer_t *src, struct byte_buffer *newbuf)
{
	if (!src->buf || src->length == 0)
		return -EFAULT;

	newbuf->buf = malloc(src->length);
	if (!newbuf->buf)
		return -ENOMEM;

	newbuf->length = src->length;
	safe_copy_byte_buffer(src, newbuf);
	return 0;
}

static inline int create_byte_array_from_hex_string(
    const char *s, struct byte_buffer *to_be_array)
{
	int ret;
	size_t array_size;

	array_size = strlen(s);

	/* Must be a length of multiplies of 2, otherwise we can't have full
	 * bytes */
	if ((array_size % 2) != 0) {
		ret = -EINVAL;
		goto exit;
	}

	to_be_array->buf = malloc(array_size / 2);
	if (!to_be_array->buf) {
		ret = -ENOMEM;
		goto exit;
	}

	ret = convert_hex_string_to_byte_array(
	    s, to_be_array->buf, array_size / 2);
	if (ret < 0) {
		goto free_array;
	}

	to_be_array->length = array_size / 2;

	ret = 0;
	goto exit;
free_array:
	free(to_be_array->buf);
exit:
	return ret;
}

#endif

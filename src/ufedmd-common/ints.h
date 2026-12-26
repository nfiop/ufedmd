/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef __COMMON_INTS__H_
#define __COMMON_INTS__H_

#include <ctype.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static inline int min_int(int a, int b)
{
	if (a > b)
		return b;
	return a;
}

static inline int min_size_t(size_t a, size_t b)
{
	if (a > b)
		return b;
	return a;
}

static inline size_t div_round_up(size_t n, size_t d)
{
	return ((n) + (d)-1) / d;
}

static inline bool multiplication_u64_would_overflow(uint64_t a, uint64_t b)
{
	return b != 0 && a > (UINT64_MAX / b);
}

static inline bool convert_hex_char_nibble_to_number(char ch, uint8_t *val)
{
	if ((uint8_t)ch >= (uint8_t)'A' && (uint8_t)ch <= (uint8_t)'F') {
		*val = (uint8_t)ch - (uint8_t)'A' + 10;
		return true;
	}

	if ((uint8_t)ch >= (uint8_t)'a' && (uint8_t)ch <= (uint8_t)'f') {
		*val = (uint8_t)ch - (uint8_t)'a' + 10;
		return true;
	}

	if ((uint8_t)ch >= (uint8_t)'0' && (uint8_t)ch <= (uint8_t)'9') {
		*val = (uint8_t)ch - (uint8_t)'0';
		return true;
	}

	return false;
}

static inline int convert_hex_string_to_byte_array(
    const char *s, uint8_t *buf, size_t buf_size)
{
	size_t string_len;
	size_t ch_idx;
	size_t buf_idx;
	uint8_t nibble;
	uint8_t tmp = 0;

	string_len = strlen(s);
	if ((string_len % 2) != 0)
		return -EINVAL;

	if (buf_size != (string_len / 2))
		return -E2BIG;

	buf_idx = 0;
	for (ch_idx = 0; ch_idx < string_len; ch_idx++) {
		if (!convert_hex_char_nibble_to_number(s[ch_idx], &nibble))
			return -ERANGE;

		/* The first character of each pair is the high nibble */
		if ((ch_idx % 2) == 0) {
			tmp = (nibble & 0xf) << 4;
		} else {
			tmp |= (nibble & 0xf);
			buf[buf_idx] = tmp;
			buf_idx++;
		}
	}

	return 0;
}

static inline bool multiplication_u32_would_overflow(uint32_t a, uint32_t b)
{
	return b != 0 && a > (UINT32_MAX / b);
}

static inline bool addition_u64_would_overflow(uint64_t a, uint64_t b)
{
	return b > UINT64_MAX - a;
}

static inline bool addition_u32_would_overflow(uint64_t a, uint64_t b)
{
	return b > UINT32_MAX - a;
}

/* TODO: Convert this into static_assert once we don't need to worry
 * about old compilers. For example, ARM buildroot GCC 14.3.0 complains
 * about it.
 */
_Static_assert(
    sizeof(size_t) == sizeof(uint32_t) || sizeof(size_t) == sizeof(uint64_t),
    "size_t can be either uint64_t or uint32_t");

static inline bool multiplication_size_t_would_overflow(size_t a, size_t b)
{
	if (sizeof(size_t) == 4)
		return multiplication_u32_would_overflow(a, b);
	return multiplication_u64_would_overflow(a, b);
}

static inline bool addition_size_t_would_overflow(size_t a, size_t b)
{
	if (sizeof(size_t) == 4)
		return addition_u32_would_overflow(a, b);
	return addition_u64_would_overflow(a, b);
}

#endif

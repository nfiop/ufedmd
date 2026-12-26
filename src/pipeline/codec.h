/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef __PIPELINE_CODEC__H_
#define __PIPELINE_CODEC__H_

#include "config/cfg_types.h"
#include "config/types.h"
#include "context.h"
#include "pipeline/codecs/return_codes.h"
#include "pipeline/context.h"
#include "pipeline/types.h"
#include "ufedmd_return_codes.h"

#include "ufedmd-common/macros.h"
#include "ufedmd-common/range.h"

typedef struct codec_rc {
	codec_rc_enum_t rc;
	int positive_errno;
} codec_transform_rc_t;

#define CODEC_ANSWER_NACK_WITH_RC(__rc, __val)                                 \
	do {                                                                   \
		__rc.rc = __val;                                               \
		__rc.positive_errno = EINVAL;                                  \
	} while (0)

#define CODEC_ANSWER_NACK_WITH_GENERIC_POSITIVE_RC(__rc, __val)                \
	do {                                                                   \
		__rc.rc = CODEC_SPECIAL_ERRNO_SPECIFIED;                       \
		__rc.positive_errno = __val;                                   \
	} while (0)

#define CODEC_ANSWER_ACK(__rc)                                                 \
	do {                                                                   \
		__rc.rc = CODEC_OK;                                            \
		__rc.positive_errno = 0;                                       \
	} while (0)

#define CODEC_RC_CHECK_SUCCESS(__var_name) (__var_name.rc == CODEC_OK)
#define CODEC_RC_CHECK_FAILURE(__var_name) (__var_name.rc != CODEC_OK)

#define ALLOCATE_PRIVATE_DATA_OR_FAIL(_priv, _struct)                          \
	do {                                                                   \
		ufedmd_rc_t __ret;                                             \
		_priv = zalloc(sizeof(_struct));                               \
		if (!_priv) {                                                  \
			UFEDMD_RC_SET(                                         \
			    __ret, UFEDMD_RC_MEMORY_ALLOCATION_FAILED);        \
			return __ret;                                          \
		}                                                              \
	} while (0)

struct pipeline_codec;

struct read_ops {
	codec_transform_rc_t (*on_read)(
	    struct pipeline_codec *codec, read_codec_context_t *context);

	/* Some codecs need scratch buffers to operate correctly.
	 * To ensure concurrency, we allocate them privately per context.
	 * Most implementations could probably set the deallocate to the
	 * free() function, as there's probably nothing special about
	 * that part...
	 */
	bool (*allocate_scratch_buffer)(
	    struct pipeline_codec *codec, void **ptr);
	void (*deallocate_scratch_buffer)(void *ptr);

	/* Except for the XOR codec, we should probably require that OOB size
	 * isn't 0, because otherwise it's really weird and not reasonable on
	 * how the codec decodes data at all.
	 *
	 * In simple words, both data and OOB are **required** for decoding,
	 * as otherwise there would be no need for decoding.
	 */
	bool (*validate_spans_size_sufficient)(struct pipeline_codec *codec,
	    size_t data_span_size, size_t oob_span_size);

	/* Static methods */
	bool (*needs_oob_span)(void);
};

struct write_ops {
	codec_transform_rc_t (*on_write)(
	    struct pipeline_codec *codec, write_codec_context_t *context);

	/* Some codecs need scratch buffers to operate correctly.
	 * To ensure concurrency, we allocate them privately per context.
	 * Most implementations could probably set the deallocate to the
	 * free() function, as there's probably nothing special about
	 * that part...
	 */
	bool (*allocate_scratch_buffer)(
	    struct pipeline_codec *codec, void **ptr);
	void (*deallocate_scratch_buffer)(void *ptr);

	/* Some codecs don't need a source span. In such case,
	 * We simply pass a src_span_size of 0, and ensure that
	 * the codec can still function correctly.
	 */
	bool (*validate_spans_size_sufficient)(struct pipeline_codec *codec,
	    size_t src_span_size, size_t dest_span_size);

	/* Static methods */
	bool (*needs_source_span)(void);
};

typedef struct pipeline_codec {
	/* name and type are allocated by strdup */
	char *name;
	char *type;

	struct write_ops *write_ops;
	struct read_ops *read_ops;
	void (*deinit)(struct pipeline_codec *);

	/* Private data */
	void *priv;
} pipeline_codec_t;

void default_revert_entry(pipeline_codec_t *codec);

struct codec_entry_parser {
	const char *key;
	bool required;
	enum cfg_value_param_type type;
	ufedmd_rc_t (*handle)(pipeline_codec_t *codec, void *value);
	void (*revert)(pipeline_codec_t *codec);
};

ufedmd_rc_t create_standard_codec(pipeline_codec_t *codec,
    void (*deinit_callback)(struct pipeline_codec *), struct cfg_dict *config,
    struct codec_entry_parser *parsers, size_t nparsers,
    struct write_ops *write_ops, struct read_ops *read_ops);

ufedmd_rc_t parse_codec_entries(pipeline_codec_t *codec, struct cfg_dict *dict,
    struct codec_entry_parser *parsers, size_t nparsers);

#endif

/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "config/objs/codec.h"
#include "pipeline/codec.h"
#include "pipeline/types.h"

#include "ufedmd-common/array.h"
#include "ufedmd-common/byte_buffer.h"
#include "ufedmd-common/ints.h"
#include "ufedmd_return_codes.h"

#include "ufedmd-common/logging.h"
#include "ufedmd-common/macros.h"

struct xor_codec_priv {
	uint8_t *byte_mask_buf;
	size_t byte_mask_buf_size;
	bool allow_partial_chunk;
};

static codec_transform_rc_t xor_write(
    struct pipeline_codec *codec, write_codec_context_t *context)
{
	codec_transform_rc_t ret;

	struct xor_codec_priv *priv = codec->priv;
	uint8_t *byte_mask_buf;
	uint8_t *bytebuf;
	size_t byte_idx;
	size_t byte_mask_idx;

	byte_mask_buf = priv->byte_mask_buf;
	bytebuf = context->destbuf;

	byte_mask_idx = 0;
	for (byte_idx = 0; byte_idx < context->destlen; byte_idx++) {
		bytebuf[byte_idx] ^= byte_mask_buf[byte_mask_idx];
		++byte_mask_idx;
		/* Roll back to the first byte in the mask if needed */
		if (byte_mask_idx == priv->byte_mask_buf_size)
			byte_mask_idx = 0;
	}

	CODEC_ANSWER_ACK(ret);
	return ret;
}

static codec_transform_rc_t xor_read(
    struct pipeline_codec *codec, read_codec_context_t *context)
{
	codec_transform_rc_t ret;

	struct xor_codec_priv *priv = codec->priv;
	uint8_t *byte_mask_buf;
	uint8_t *bytebuf;
	size_t byte_idx;
	size_t byte_mask_idx;

	byte_mask_buf = priv->byte_mask_buf;
	bytebuf = context->databuf;

	byte_mask_idx = 0;
	for (byte_idx = 0; byte_idx < context->datalen; byte_idx++) {
		bytebuf[byte_idx] ^= byte_mask_buf[byte_mask_idx];
		++byte_mask_idx;
		/* Roll back to the first byte in the mask if needed */
		if (byte_mask_idx == priv->byte_mask_buf_size)
			byte_mask_idx = 0;
	}

	CODEC_ANSWER_ACK(ret);
	return ret;
}

static void xor_deinit(struct pipeline_codec *codec)
{
	struct xor_codec_priv *priv = codec->priv;
	free(priv->byte_mask_buf);

	free(codec->priv);
}

static bool xor_needs_source_span(void)
{
	return false;
}

static bool xor_needs_oob_span(void)
{
	return false;
}

static bool xor_validate_write_spans_size_sufficient(
    struct pipeline_codec *codec, size_t src_span_size, size_t dest_span_size)
{
	struct xor_codec_priv *priv = codec->priv;

	UNUSED(src_span_size);

	if ((dest_span_size % priv->byte_mask_buf_size) != 0 &&
	    !priv->allow_partial_chunk) {
		return false;
	}
	return true;
}

static bool xor_validate_read_spans_size_sufficient(
    struct pipeline_codec *codec, size_t data_span_size, size_t oob_span_size)
{
	struct xor_codec_priv *priv = codec->priv;

	UNUSED(oob_span_size);

	if ((data_span_size % priv->byte_mask_buf_size) != 0 &&
	    !priv->allow_partial_chunk) {
		return false;
	}
	return true;
}

static struct write_ops xor_write_ops = {
    .on_write = xor_write,
    .validate_spans_size_sufficient = xor_validate_write_spans_size_sufficient,

    .allocate_scratch_buffer = NULL,
    .deallocate_scratch_buffer = NULL,

    /* Static methods */
    .needs_source_span = xor_needs_source_span,
};

static struct read_ops xor_read_ops = {
    .on_read = xor_read,
    .validate_spans_size_sufficient = xor_validate_read_spans_size_sufficient,

    .allocate_scratch_buffer = NULL,
    .deallocate_scratch_buffer = NULL,

    /* Static methods */
    .needs_oob_span = xor_needs_oob_span,
};

static ufedmd_rc_t handle_mask_entry(pipeline_codec_t *codec, void *value)
{
	int _ret;
	ufedmd_rc_t ret;
	struct byte_buffer mask_array;
	struct xor_codec_priv *priv;

	/* There must be at least one byte to work with */
	if (strlen((const char *)value) == 0) {
		UFEDMD_RC_SET(ret, UFEDMD_RC_INVALID_CODEC_PROPERTY_VALUE);
		goto exit;
	}

	_ret =
	    create_byte_array_from_hex_string((const char *)value, &mask_array);
	if (_ret < 0) {
		UFEDMD_RC_SET(ret, UFEDMD_RC_INVALID_CODEC_PROPERTY_VALUE);
		goto exit;
	}

	priv = codec->priv;
	priv->byte_mask_buf = mask_array.buf;
	priv->byte_mask_buf_size = mask_array.length;

	UFEDMD_RC_SET_SUCCESS(ret);
exit:
	return ret;
}

static void revert_mask_entry(pipeline_codec_t *codec)
{
	struct xor_codec_priv *priv = codec->priv;

	free(priv->byte_mask_buf);
	priv->byte_mask_buf_size = 0;
}

static ufedmd_rc_t handle_allow_partial_chunk_entry(
    pipeline_codec_t *codec, void *value)
{
	ufedmd_rc_t ret;
	bool allow_partial_chunk = *(bool *)value;
	struct xor_codec_priv *priv;

	priv = codec->priv;
	priv->allow_partial_chunk = allow_partial_chunk;

	UFEDMD_RC_SET_SUCCESS(ret);
	return ret;
}

static struct codec_entry_parser parsers[] = {
    {.key = "byte_pattern",
	.required = true,
	.type = CFG_VALUE_PARAM_TYPE_STRING,
	.handle = handle_mask_entry,
	.revert = revert_mask_entry},
    {.key = "allow_partial_chunk",
	.required = false,
	.type = CFG_VALUE_PARAM_TYPE_BOOLEAN,
	.handle = handle_allow_partial_chunk_entry,
	.revert = default_revert_entry},
};

ufedmd_rc_t init_xor_codec(pipeline_codec_t *base,
    struct proxy_mtd_info *mtd_info, struct cfg_dict *config)
{
	ufedmd_rc_t ret;
	struct xor_codec_priv *priv;

	UNUSED(mtd_info);

	ALLOCATE_PRIVATE_DATA_OR_FAIL(base->priv, struct xor_codec_priv);

	priv = base->priv;
	priv->allow_partial_chunk = false;

	ret = create_standard_codec(base, xor_deinit, config, parsers,
	    ARRAY_SIZE(parsers), &xor_write_ops, &xor_read_ops);
	if (UFEDMD_RC_CHECK_FAILURE(ret)) {
		goto exit;
	}

	UFEDMD_RC_SET_SUCCESS(ret);
exit:
	return ret;
}

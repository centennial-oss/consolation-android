/*********************************************************************
 * add and modified some function to avoid crash
 * Copyright (C) 2014-2015 saki@serenegiant All rights reserved.
 *********************************************************************/
/*********************************************************************
 * Software License Agreement (BSD License)
 *
 *  Copyright (C) 2014 Robert Xiao
 *  All rights reserved.
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions
 *  are met:
 *
 *   * Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *   * Redistributions in binary form must reproduce the above
 *     copyright notice, this list of conditions and the following
 *     disclaimer in the documentation and/or other materials provided
 *     with the distribution.
 *   * Neither the name of the author nor other contributors may be
 *     used to endorse or promote products derived from this software
 *     without specific prior written permission.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 *  "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 *  LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
 *  FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE
 *  COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
 *  INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 *  BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 *  LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
 *  CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 *  LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
 *  ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *  POSSIBILITY OF SUCH DAMAGE.
 *********************************************************************/

/**
 * @defgroup frame Frame processing
 */
#include "libuvc/libuvc.h"
#include "libuvc/libuvc_internal.h"
#include <jpeglib.h>
#include <turbojpeg.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#ifdef __ANDROID__
#include <android/log.h>
#endif

extern uvc_error_t uvc_ensure_frame_size(uvc_frame_t *frame, size_t need_bytes);

#ifndef UVC_RUNTIME_DIAG_ENABLED
#define UVC_RUNTIME_DIAG_ENABLED 0
#endif

#if UVC_RUNTIME_DIAG_ENABLED
#if defined(__ANDROID__)
#define UVC_DIAG_LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#else
#define UVC_DIAG_LOGI(...) LOGI(__VA_ARGS__)
#endif
#else
#define UVC_DIAG_LOGI(...)
#endif

static pthread_once_t uvc_mjpeg_rgbx_diag_once = PTHREAD_ONCE_INIT;

static void uvc_mjpeg_rgbx_diag_enabled_once(void) {
	UVC_DIAG_LOGI("mjpeg-diag:decoder-active rgbx diag=%d", UVC_RUNTIME_DIAG_ENABLED);
}

struct error_mgr {
	struct jpeg_error_mgr super;
	void (*original_emit_message)(j_common_ptr cinfo, int msg_level);
	jmp_buf jmp;
	int warning_count;
};

static void _emit_message(j_common_ptr dinfo, int msg_level) {
	struct error_mgr *myerr = (struct error_mgr *) dinfo->err;
	if (msg_level < 0)
		myerr->warning_count++;
#ifndef NDEBUG
	if (myerr->original_emit_message)
		(*myerr->original_emit_message)(dinfo, msg_level);
#else
	(void)dinfo;
#endif
}

static void _error_exit(j_common_ptr dinfo) {
	struct error_mgr *myerr = (struct error_mgr *) dinfo->err;
#ifndef NDEBUG
#if (defined(ANDROID) || defined(__ANDROID__))
	char err_msg[1024];
	(*dinfo->err->format_message)(dinfo, err_msg);
	err_msg[1023] = 0;
	LOGW("err=%s", err_msg);
#else
	(*dinfo->err->output_message)(dinfo);
#endif
#endif
	longjmp(myerr->jmp, 1);
}

struct mjpeg_decoder_ctx {
	struct jpeg_decompress_struct dinfo;
	tjhandle tj;
	int initialized;
	/* Planar-decode warning policy (see _mjpeg_planar_warning_tolerated).
	 * Lives with the decoder instance so one stream's verdict is never
	 * inherited by another, and is reset when a new stream is detected. */
	uint32_t warn_drops;
	uint32_t warn_pad_streak;	/* consecutive frames with verified EOI padding */
	uint8_t warn_pad_fill;		/* fill byte of that padding */
	uint8_t warn_pad_logged;
	uint32_t warn_last_seq;
	uint32_t warn_width, warn_height;
};

static pthread_key_t mjpeg_decoder_key;
static pthread_once_t mjpeg_decoder_key_once = PTHREAD_ONCE_INIT;
static int mjpeg_decoder_key_result;

static void _mjpeg_decoder_destroy(void *ptr) {
	struct mjpeg_decoder_ctx *ctx = (struct mjpeg_decoder_ctx *) ptr;
	if (!ctx)
		return;
	if (ctx->initialized)
		jpeg_destroy_decompress(&ctx->dinfo);
	if (ctx->tj)
		tj3Destroy(ctx->tj);
	free(ctx);
}

static void _mjpeg_decoder_make_key(void) {
	mjpeg_decoder_key_result = pthread_key_create(&mjpeg_decoder_key,
		_mjpeg_decoder_destroy);
}

static struct mjpeg_decoder_ctx *_mjpeg_decoder_get(void) {
	struct mjpeg_decoder_ctx *ctx;

	pthread_once(&mjpeg_decoder_key_once, _mjpeg_decoder_make_key);
	if (UNLIKELY(mjpeg_decoder_key_result))
		return NULL;

	ctx = (struct mjpeg_decoder_ctx *) pthread_getspecific(mjpeg_decoder_key);
	if (ctx)
		return ctx;

	ctx = (struct mjpeg_decoder_ctx *) calloc(1, sizeof(*ctx));
	if (UNLIKELY(!ctx))
		return NULL;

	if (UNLIKELY(pthread_setspecific(mjpeg_decoder_key, ctx))) {
		free(ctx);
		return NULL;
	}

	return ctx;
}

static void _mjpeg_decoder_reset(struct mjpeg_decoder_ctx *ctx) {
	if (ctx && ctx->initialized) {
		jpeg_destroy_decompress(&ctx->dinfo);
		memset(&ctx->dinfo, 0, sizeof(ctx->dinfo));
		ctx->initialized = 0;
	}
}

static tjhandle _mjpeg_tj_decoder_get(struct mjpeg_decoder_ctx *ctx) {
	if (!ctx)
		return NULL;
	if (!ctx->tj) {
		ctx->tj = tj3Init(TJINIT_DECOMPRESS);
		if (ctx->tj) {
			tj3Set(ctx->tj, TJPARAM_FASTDCT, 1);
			tj3Set(ctx->tj, TJPARAM_FASTUPSAMPLE, 1);
		}
	}
	return ctx->tj;
}

static inline int mjpeg_subsampling_supported_for_gpu(int subsamp) {
	switch (subsamp) {
	case TJSAMP_444:
	case TJSAMP_422:
	case TJSAMP_420:
	case TJSAMP_GRAY:
	case TJSAMP_440:
	case TJSAMP_411:
	case TJSAMP_441:
		return 1;
	default:
		return 0;
	}
}

/* ISO/IEC 10918-1:1993(E) K.3.3. Default Huffman tables used by MJPEG UVC devices
 which don't specify a Huffman table in the JPEG stream. */
static const unsigned char dc_lumi_len[] = {
	0, 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
static const unsigned char dc_lumi_val[] = {
	0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };

static const unsigned char dc_chromi_len[] = {
	0, 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
static const unsigned char dc_chromi_val[] = {
	0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };

static const unsigned char ac_lumi_len[] = {
	0, 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d };
static const unsigned char ac_lumi_val[] = {
	0x01, 0x02, 0x03, 0x00, 0x04, 0x11,	0x05, 0x12,
	0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
	0x22, 0x71,	0x14, 0x32, 0x81, 0x91, 0xa1, 0x08,
	0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0,
	0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16,
	0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
	0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39,
	0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
	0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
	0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
	0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79,
	0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
	0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98,
	0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
	0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6,
	0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
	0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4,
	0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
	0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea,
	0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
	0xf9, 0xfa
};
static const unsigned char ac_chromi_len[] = {
	0, 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 };
static const unsigned char ac_chromi_val[] = {
	0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21,
	0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
	0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91,
	0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0,
	0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34,
	0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
	0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38,
	0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
	0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
	0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
	0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78,
	0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
	0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96,
	0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
	0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4,
	0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
	0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2,
	0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
	0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9,
	0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
	0xf9, 0xfa
};

#define COPY_HUFF_TABLE(dinfo,tbl,name) do { \
	if (dinfo->tbl == NULL) dinfo->tbl = jpeg_alloc_huff_table((j_common_ptr)dinfo); \
		memcpy(dinfo->tbl->bits, name##_len, sizeof(name##_len)); \
		memset(dinfo->tbl->huffval, 0, sizeof(dinfo->tbl->huffval)); \
		memcpy(dinfo->tbl->huffval, name##_val, sizeof(name##_val)); \
	} while(0)

static inline void insert_huff_tables(j_decompress_ptr dinfo) {
	COPY_HUFF_TABLE(dinfo, dc_huff_tbl_ptrs[0], dc_lumi);
	COPY_HUFF_TABLE(dinfo, dc_huff_tbl_ptrs[1], dc_chromi);
	COPY_HUFF_TABLE(dinfo, ac_huff_tbl_ptrs[0], ac_lumi);
	COPY_HUFF_TABLE(dinfo, ac_huff_tbl_ptrs[1], ac_chromi);
}

// XXX added to improve the performance of decoding
// maximun reading lines for each call of jpeg_read_scanlines
// when defined this macro, it's value should be common factor
// of all available frame height.
// (1, 2, 4, 5, 6, 8, 10, 12, 20, 40...for 720p&1080p)
#define MAX_READLINE 8

#ifndef MAX_READLINE
#define MAX_READLINE 1
#endif
#if MAX_READLINE < 1
#undef MAX_READLINE
#define MAX_READLINE 1
#endif

#ifndef MJPEG_RGBX_READLINE
#define MJPEG_RGBX_READLINE 64
#endif

/* Diagnostic/compat path: avoid carrying libjpeg decompressor state across
 * MJPEG frames.  If this fixes one card's flicker, make it device-scoped. */
#ifndef UVC_MJPEG_RGBX_REUSE_DECODER
#define UVC_MJPEG_RGBX_REUSE_DECODER 1
#endif

/** True if full output height was decoded (avoids size_t vs int compare on return paths). */
static inline int uvc_mjpeg_lines_match_height(size_t lines_decoded, int height_px) {
	if UNLIKELY(height_px < 0)
		return 0;
	return lines_decoded == (size_t) height_px;
}

#if UVC_RUNTIME_DIAG_ENABLED
static uint32_t uvc_mjpeg_diag_hash_range(uint32_t hash, const uint8_t *data,
	size_t len) {
	size_t i;
	for (i = 0; i < len; i++) {
		hash ^= data[i];
		hash *= 16777619u;
	}
	return hash;
}

static uint32_t uvc_mjpeg_diag_source_hash(const uint8_t *data, size_t len) {
	uint32_t hash = 2166136261u;
	const uint64_t len64 = (uint64_t)len;

	if (!data || !len)
		return 0;

	hash ^= (uint32_t)len64;
	hash *= 16777619u;
	hash ^= (uint32_t)(len64 >> 32);
	hash *= 16777619u;
	return uvc_mjpeg_diag_hash_range(hash, data, len);
}

static uint32_t uvc_mjpeg_diag_full_hash(const uint8_t *data, size_t len) {
	if (!data || !len)
		return 0;
	return uvc_mjpeg_diag_hash_range(2166136261u, data, len);
}
#endif

/** @brief Convert an MJPEG frame to RGB
 * @ingroup frame
 *
 * @param in MJPEG frame
 * @param out RGB frame
 */
/** True if the JPEG's own dimensions equal the frame the output buffer was
 * sized for.  Call after jpeg_start_decompress().
 *
 * The output buffer and row step come from the negotiated width/height, but
 * libjpeg writes rows as wide, and as many, as the JPEG header says.  A JPEG
 * that is wider overruns each row (and the last one the buffer); one that is
 * narrower or shorter leaves stale pixels.  Height alone does not catch the
 * first case. */
static inline int uvc_mjpeg_geometry_matches(const struct jpeg_decompress_struct *dinfo,
		const uvc_frame_t *out) {
	return dinfo->output_width == (JDIMENSION) out->width
		&& dinfo->output_height == (JDIMENSION) out->height;
}

uvc_error_t uvc_mjpeg2rgb(uvc_frame_t *in, uvc_frame_t *out) {
	struct jpeg_decompress_struct dinfo;
	struct error_mgr jerr;
	size_t lines_read;

	int num_scanlines, i;
	lines_read = 0;
	unsigned char *buffer[MAX_READLINE];

	out->actual_bytes = 0;	// XXX
	if (UNLIKELY(in->frame_format != UVC_FRAME_FORMAT_MJPEG))
		return UVC_ERROR_INVALID_PARAM;

	if (uvc_ensure_frame_size(out, in->width * in->height * 3) < 0)
		return UVC_ERROR_NO_MEM;

	out->width = in->width;
	out->height = in->height;
	out->frame_format = UVC_FRAME_FORMAT_RGB;
	out->step = in->width * 3;
	// local copy — MUST be after ensure_frame_size (may realloc data) and after step is set
	uint8_t *data = out->data;
	const int out_step = out->step;
	out->sequence = in->sequence;
	out->capture_time = in->capture_time;
	out->source = in->source;

	dinfo.err = jpeg_std_error(&jerr.super);
	jerr.super.error_exit = _error_exit;

	if (setjmp(jerr.jmp)) {
		goto fail;
	}

	jpeg_create_decompress(&dinfo);
	jpeg_mem_src(&dinfo, in->data, in->actual_bytes/*in->data_bytes*/);
	jpeg_read_header(&dinfo, TRUE);

	if (dinfo.dc_huff_tbl_ptrs[0] == NULL) {
		/* This frame is missing the Huffman tables: fill in the standard ones */
		insert_huff_tables(&dinfo);
	}

	dinfo.out_color_space = JCS_RGB;
	dinfo.dct_method = JDCT_IFAST;

	jpeg_start_decompress(&dinfo);

	if (LIKELY(out->height >= 0 &&
			uvc_mjpeg_geometry_matches(&dinfo, out))) {
		for (; dinfo.output_scanline < dinfo.output_height ;) {
			buffer[0] = data + (lines_read) * out_step;
			for (i = 1; i < MAX_READLINE; i++)
				buffer[i] = buffer[i-1] + out_step;
			num_scanlines = jpeg_read_scanlines(&dinfo, buffer, MAX_READLINE);
			lines_read += num_scanlines;
		}
		out->actual_bytes = in->width * in->height * 3;	// XXX
	}
	jpeg_finish_decompress(&dinfo);
	jpeg_destroy_decompress(&dinfo);
	return uvc_mjpeg_lines_match_height(lines_read, out->height)
		? UVC_SUCCESS : UVC_ERROR_OTHER;

fail:
	jpeg_destroy_decompress(&dinfo);
	return UVC_ERROR_OTHER+1;
}

/** @brief Convert an MJPEG frame to BGR
 * @ingroup frame
 *
 * @param in MJPEG frame
 * @param out BGR frame
 */
uvc_error_t uvc_mjpeg2bgr(uvc_frame_t *in, uvc_frame_t *out) {
	struct jpeg_decompress_struct dinfo;
	struct error_mgr jerr;
	size_t lines_read;

	int num_scanlines, i;
	lines_read = 0;
	unsigned char *buffer[MAX_READLINE];

	out->actual_bytes = 0;	// XXX
	if (UNLIKELY(in->frame_format != UVC_FRAME_FORMAT_MJPEG))
		return UVC_ERROR_INVALID_PARAM;

	if (uvc_ensure_frame_size(out, in->width * in->height * 3) < 0)
		return UVC_ERROR_NO_MEM;

	out->width = in->width;
	out->height = in->height;
	out->frame_format = UVC_FRAME_FORMAT_BGR;
	out->step = in->width * 3;
	out->sequence = in->sequence;
	out->capture_time = in->capture_time;
	out->source = in->source;

	dinfo.err = jpeg_std_error(&jerr.super);
	jerr.super.error_exit = _error_exit;

	if (setjmp(jerr.jmp)) {
		goto fail;
	}

	jpeg_create_decompress(&dinfo);
	jpeg_mem_src(&dinfo, in->data, in->actual_bytes/*in->data_bytes*/);
	jpeg_read_header(&dinfo, TRUE);

	if (dinfo.dc_huff_tbl_ptrs[0] == NULL) {
		/* This frame is missing the Huffman tables: fill in the standard ones */
		insert_huff_tables(&dinfo);
	}

	dinfo.out_color_space = JCS_EXT_BGR;
	dinfo.dct_method = JDCT_IFAST;

	jpeg_start_decompress(&dinfo);

	// local copy
	uint8_t *data = out->data;
	const int out_step = out->step;

	if (LIKELY(out->height >= 0 &&
			uvc_mjpeg_geometry_matches(&dinfo, out))) {
		for (; dinfo.output_scanline < dinfo.output_height ;) {
			buffer[0] = data + (lines_read) * out_step;
			for (i = 1; i < MAX_READLINE; i++)
				buffer[i] = buffer[i-1] + out_step;
			num_scanlines = jpeg_read_scanlines(&dinfo, buffer, MAX_READLINE);
			lines_read += num_scanlines;
		}
		out->actual_bytes = in->width * in->height * 3;	// XXX
	}
	jpeg_finish_decompress(&dinfo);
	jpeg_destroy_decompress(&dinfo);
	return uvc_mjpeg_lines_match_height(lines_read, out->height)
		? UVC_SUCCESS : UVC_ERROR_OTHER;

fail:
	jpeg_destroy_decompress(&dinfo);
	return UVC_ERROR_OTHER+1;
}

/** @brief Convert an MJPEG frame to RGB565
 * @ingroup frame
 *
 * @param in MJPEG frame
 * @param out RGB frame
 */
uvc_error_t uvc_mjpeg2rgb565(uvc_frame_t *in, uvc_frame_t *out) {
	struct jpeg_decompress_struct dinfo;
	struct error_mgr jerr;
	size_t lines_read;

	int num_scanlines, i;
	lines_read = 0;
	unsigned char *buffer[MAX_READLINE];

	out->actual_bytes = 0;	// XXX
	if (UNLIKELY(in->frame_format != UVC_FRAME_FORMAT_MJPEG))
		return UVC_ERROR_INVALID_PARAM;

	if (uvc_ensure_frame_size(out, in->width * in->height * 2) < 0)
		return UVC_ERROR_NO_MEM;

	out->width = in->width;
	out->height = in->height;
	out->frame_format = UVC_FRAME_FORMAT_RGB565;
	out->step = in->width * 2;
	out->sequence = in->sequence;
	out->capture_time = in->capture_time;
	out->source = in->source;

	dinfo.err = jpeg_std_error(&jerr.super);
	jerr.super.error_exit = _error_exit;

	if (setjmp(jerr.jmp)) {
		goto fail;
	}

	jpeg_create_decompress(&dinfo);
	jpeg_mem_src(&dinfo, in->data, in->actual_bytes/*in->data_bytes*/);
	jpeg_read_header(&dinfo, TRUE);

	if (dinfo.dc_huff_tbl_ptrs[0] == NULL) {
		/* This frame is missing the Huffman tables: fill in the standard ones */
		insert_huff_tables(&dinfo);
	}

	dinfo.out_color_space = JCS_RGB565;
	dinfo.dct_method = JDCT_IFAST;

	jpeg_start_decompress(&dinfo);

	// local copy
	uint8_t *data = out->data;
	const int out_step = out->step;

	if (LIKELY(out->height >= 0 &&
			uvc_mjpeg_geometry_matches(&dinfo, out))) {
		for (; dinfo.output_scanline < dinfo.output_height ;) {
			buffer[0] = data + (lines_read) * out_step;
			for (i = 1; i < MAX_READLINE; i++)
				buffer[i] = buffer[i-1] + out_step;
			num_scanlines = jpeg_read_scanlines(&dinfo, buffer, MAX_READLINE);
			lines_read += num_scanlines;
		}
		out->actual_bytes = in->width * in->height * 2;	// XXX
	}
	jpeg_finish_decompress(&dinfo);
	jpeg_destroy_decompress(&dinfo);
	return uvc_mjpeg_lines_match_height(lines_read, out->height)
		? UVC_SUCCESS : UVC_ERROR_OTHER;

fail:
	jpeg_destroy_decompress(&dinfo);
	return UVC_ERROR_OTHER+1;
}

/** @brief Convert an MJPEG frame to RGBX
 * @ingroup frame
 *
 * @param in MJPEG frame
 * @param out RGBX frame
 */
uvc_error_t uvc_mjpeg2rgbx(uvc_frame_t *in, uvc_frame_t *out) {
#if UVC_MJPEG_RGBX_REUSE_DECODER
	struct mjpeg_decoder_ctx *decoder;
	struct jpeg_decompress_struct *dinfo;
#else
	struct jpeg_decompress_struct dinfo_stack;
	struct jpeg_decompress_struct *dinfo = &dinfo_stack;
#endif
	struct error_mgr jerr;
	size_t lines_read;
#if UVC_RUNTIME_DIAG_ENABLED
	const uint8_t *diag_src = (const uint8_t *)in->data;
	const size_t diag_src_len = in->actual_bytes;
	const uint32_t diag_hash_before = uvc_mjpeg_diag_source_hash(diag_src, diag_src_len);
	const uint32_t diag_full_hash_before = uvc_mjpeg_diag_full_hash(diag_src, diag_src_len);
#endif

	int num_scanlines, i;
	lines_read = 0;
	unsigned char *buffer[MJPEG_RGBX_READLINE];

	out->actual_bytes = 0;	// XXX
	if (UNLIKELY(in->frame_format != UVC_FRAME_FORMAT_MJPEG))
		return UVC_ERROR_INVALID_PARAM;
#if UVC_RUNTIME_DIAG_ENABLED
	pthread_once(&uvc_mjpeg_rgbx_diag_once, uvc_mjpeg_rgbx_diag_enabled_once);
#endif

	if (uvc_ensure_frame_size(out, in->width * in->height * 4) < 0)
		return UVC_ERROR_NO_MEM;

	out->width = in->width;
	out->height = in->height;
	out->frame_format = UVC_FRAME_FORMAT_RGBX;	// XXX
	if (out->library_owns_data || out->step < (size_t) in->width * 4)
		out->step = in->width * 4;
	// local copy — MUST be after ensure_frame_size (may realloc data) and after step is set
	uint8_t *data = out->data;
	const int out_step = out->step;
	out->sequence = in->sequence;
	out->capture_time = in->capture_time;
	out->source = in->source;

#if UVC_MJPEG_RGBX_REUSE_DECODER
	decoder = _mjpeg_decoder_get();
	if (UNLIKELY(!decoder))
		return UVC_ERROR_NO_MEM;

	dinfo = &decoder->dinfo;
#else
	memset(dinfo, 0, sizeof(*dinfo));
#endif
	dinfo->err = jpeg_std_error(&jerr.super);
	jerr.original_emit_message = jerr.super.emit_message;
	jerr.super.error_exit = _error_exit;
	jerr.super.emit_message = _emit_message;
	jerr.warning_count = 0;

	if (setjmp(jerr.jmp)) {
		goto fail;
	}

#if UVC_MJPEG_RGBX_REUSE_DECODER
	if (!decoder->initialized) {
		jpeg_create_decompress(dinfo);
		decoder->initialized = 1;
	}
#else
	jpeg_create_decompress(dinfo);
#endif

	jpeg_mem_src(dinfo, in->data, in->actual_bytes/*in->data_bytes*/);	// XXX
	jpeg_read_header(dinfo, TRUE);

	if (dinfo->dc_huff_tbl_ptrs[0] == NULL) {
		/* This frame is missing the Huffman tables: fill in the standard ones */
		insert_huff_tables(dinfo);
	}

	dinfo->out_color_space = JCS_EXT_RGBX;
	dinfo->dct_method = JDCT_IFAST;
	dinfo->do_fancy_upsampling = FALSE;

	jpeg_start_decompress(dinfo);

	if (LIKELY(out->height >= 0 &&
			dinfo->output_height == (JDIMENSION) out->height &&
			dinfo->output_width == (JDIMENSION) out->width)) {
		for (; dinfo->output_scanline < dinfo->output_height ;) {
			const JDIMENSION rows_remaining = dinfo->output_height - dinfo->output_scanline;
			const JDIMENSION rows_to_read = rows_remaining < MJPEG_RGBX_READLINE
				? rows_remaining : MJPEG_RGBX_READLINE;
			buffer[0] = data + (lines_read) * out_step;
			for (i = 1; i < (int) rows_to_read; i++)
				buffer[i] = buffer[i-1] + out_step;
			num_scanlines = jpeg_read_scanlines(dinfo, buffer, rows_to_read);
			lines_read += num_scanlines;
		}
		out->actual_bytes = in->width * in->height * 4;	// XXX
	}
	jpeg_finish_decompress(dinfo);
#if !UVC_MJPEG_RGBX_REUSE_DECODER
	jpeg_destroy_decompress(dinfo);
#endif
#if UVC_RUNTIME_DIAG_ENABLED
	{
		const uint32_t diag_hash_after = uvc_mjpeg_diag_source_hash(diag_src, diag_src_len);
		if (UNLIKELY(diag_hash_before && diag_hash_after
				&& diag_hash_before != diag_hash_after)) {
			UVC_DIAG_LOGI("mjpeg-diag:source-mutated rgbx seq=%u bytes=%zu "
				"before=%08x after=%08x lines=%zu/%d",
				in->sequence,
				in->actual_bytes,
				diag_hash_before,
				diag_hash_after,
				lines_read,
				out->height);
		}
	}
#endif
	if (UNLIKELY(jerr.warning_count)) {
		UVC_DIAG_LOGI("mjpeg-diag:decode-warning rgbx seq=%u bytes=%zu src=%08x full=%08x warnings=%d lines=%zu/%d",
			in->sequence,
			in->actual_bytes,
			diag_hash_before,
			diag_full_hash_before,
			jerr.warning_count,
			lines_read,
			out->height);
	}
	return !jerr.warning_count && uvc_mjpeg_lines_match_height(lines_read, out->height)
		? UVC_SUCCESS : UVC_ERROR_OTHER;

fail:
#if UVC_RUNTIME_DIAG_ENABLED
	{
		const uint32_t diag_hash_after = uvc_mjpeg_diag_source_hash(diag_src, diag_src_len);
		if (UNLIKELY(diag_hash_before && diag_hash_after
				&& diag_hash_before != diag_hash_after)) {
			UVC_DIAG_LOGI("mjpeg-diag:source-mutated rgbx-fail seq=%u bytes=%zu "
				"before=%08x after=%08x lines=%zu/%d",
				in->sequence,
				in->actual_bytes,
				diag_hash_before,
				diag_hash_after,
				lines_read,
				out->height);
		}
	}
#endif
#if UVC_MJPEG_RGBX_REUSE_DECODER
	_mjpeg_decoder_reset(decoder);
#else
	jpeg_destroy_decompress(dinfo);
#endif
	return UVC_ERROR_OTHER+1;
}

uvc_error_t uvc_mjpeg_planar_layout(uvc_frame_t *in, uint32_t widths[3],
		uint32_t heights[3], int *subsamp_out) {
	struct mjpeg_decoder_ctx *decoder;
	tjhandle tj;
	int subsamp;

	if (UNLIKELY(in->frame_format != UVC_FRAME_FORMAT_MJPEG))
		return UVC_ERROR_INVALID_PARAM;
	if (UNLIKELY(!in->data || !in->actual_bytes || !in->width || !in->height))
		return UVC_ERROR_INVALID_PARAM;

	decoder = _mjpeg_decoder_get();
	if (UNLIKELY(!decoder))
		return UVC_ERROR_NO_MEM;
	tj = _mjpeg_tj_decoder_get(decoder);
	if (UNLIKELY(!tj))
		return UVC_ERROR_NO_MEM;

	if (UNLIKELY(tj3DecompressHeader(tj, (const unsigned char *)in->data,
			in->actual_bytes) != 0))
		return UVC_ERROR_OTHER;

	subsamp = tj3Get(tj, TJPARAM_SUBSAMP);
	if (UNLIKELY(!mjpeg_subsampling_supported_for_gpu(subsamp)))
		return UVC_ERROR_NOT_SUPPORTED;
	if (UNLIKELY(tj3Get(tj, TJPARAM_JPEGWIDTH) != (int)in->width
			|| tj3Get(tj, TJPARAM_JPEGHEIGHT) != (int)in->height))
		return UVC_ERROR_INVALID_PARAM;

	for (int i = 0; i < 3; i++) {
		if (i > 0 && subsamp == TJSAMP_GRAY) {
			widths[i] = 0;
			heights[i] = 0;
			continue;
		}
		const int pw = tj3YUVPlaneWidth(i, (int)in->width, subsamp);
		const int ph = tj3YUVPlaneHeight(i, (int)in->height, subsamp);
		if (UNLIKELY(pw <= 0 || ph <= 0))
			return UVC_ERROR_INVALID_PARAM;
		widths[i] = (uint32_t)pw;
		heights[i] = (uint32_t)ph;
	}
	if (subsamp_out)
		*subsamp_out = subsamp;
	return UVC_SUCCESS;
}

/*
 * libjpeg warnings after a "successful" decode mean the bitstream was damaged:
 * a few bytes inserted or dropped desyncs the Huffman decoder with no restart
 * markers, so the top decodes and everything below is shredded, ending in
 * "premature end" (bytes missing) or "N extraneous bytes before marker" (bytes
 * inserted).  Both were observed on a MUSB USB 2.0 host; such frames are
 * dropped so the last good one stays on glass.
 *
 * The one benign case is a camera that pads every frame between the end of the
 * entropy-coded data and EOI.  That is only accepted when it is positively
 * identified, never merely because the warning is persistent (persistent
 * transport corruption warns on every frame too):
 *   - the first (reported) warning is exactly "N extraneous bytes before
 *     marker 0xd9", so nothing was wrong before the scan data ended,
 *   - the N bytes immediately before the trailing FFD9 are one repeated fill
 *     byte (leftover entropy-coded data from a desync is not uniform), and
 *   - UVC_MJPEG_PAD_TRUST consecutive frames had that shape with the same
 *     fill byte.
 * Any other warning rejects the frame and restarts that count.
 */
#define UVC_MJPEG_PAD_TRUST 60

static void _mjpeg_planar_warning_track_stream(struct mjpeg_decoder_ctx *ctx,
		const uvc_frame_t *in) {
	/* New stream (sequence restarted) or new mode: forget the old verdict. */
	if (in->sequence < ctx->warn_last_seq
			|| in->width != ctx->warn_width || in->height != ctx->warn_height) {
		ctx->warn_drops = 0;
		ctx->warn_pad_streak = 0;
		ctx->warn_pad_logged = 0;
		ctx->warn_width = in->width;
		ctx->warn_height = in->height;
	}
	ctx->warn_last_seq = in->sequence;
}

static void _mjpeg_planar_warning_clean(struct mjpeg_decoder_ctx *ctx,
		const uvc_frame_t *in) {
	_mjpeg_planar_warning_track_stream(ctx, in);
	ctx->warn_pad_streak = 0;
	ctx->warn_pad_logged = 0;
}

/* 1 and *fill set when msg/in describe uniform fill padding before EOI. */
static int _mjpeg_warning_is_eoi_padding(const uvc_frame_t *in, const char *msg,
		uint8_t *fill) {
	const uint8_t *data = (const uint8_t *)in->data;
	const size_t len = in->actual_bytes;
	const char *p = msg ? strstr(msg, "Corrupt JPEG data: ") : NULL;
	unsigned int discarded = 0, marker = 0;
	size_t i;

	if (!p || sscanf(p, "Corrupt JPEG data: %u extraneous bytes before marker 0x%x",
			&discarded, &marker) != 2)
		return 0;
	if (marker != 0xd9 || !discarded || (size_t)discarded + 4 > len)
		return 0;
	if (data[len - 2] != 0xff || data[len - 1] != 0xd9)
		return 0;
	*fill = data[len - 3];
	for (i = 0; i < discarded; i++) {
		if (data[len - 3 - i] != *fill)
			return 0;
	}
	return 1;
}

static int _mjpeg_planar_warning_tolerated(struct mjpeg_decoder_ctx *ctx,
		const uvc_frame_t *in, const char *msg) {
	uint8_t fill = 0;

	_mjpeg_planar_warning_track_stream(ctx, in);
	if (_mjpeg_warning_is_eoi_padding(in, msg, &fill)) {
		if (ctx->warn_pad_streak && fill != ctx->warn_pad_fill)
			ctx->warn_pad_streak = 0;
		ctx->warn_pad_fill = fill;
		if (ctx->warn_pad_streak >= UVC_MJPEG_PAD_TRUST) {
			if (!ctx->warn_pad_logged) {
				ctx->warn_pad_logged = 1;
				LOGW("mjpeg planar decode: every frame is 0x%02x-padded before EOI (%s); accepting",
					(unsigned)fill, msg);
			}
			return 1;
		}
		ctx->warn_pad_streak++;
	} else {
		ctx->warn_pad_streak = 0;
		ctx->warn_pad_logged = 0;
	}

	ctx->warn_drops++;
	if (ctx->warn_drops <= 5 || !(ctx->warn_drops % 300))
		LOGW("mjpeg planar decode dropped corrupt frame count=%u seq=%u bytes=%zu warn=%s",
			ctx->warn_drops, in->sequence, in->actual_bytes, msg ? msg : "?");
	return 0;
}

uvc_error_t uvc_mjpeg2yuv_planes(uvc_frame_t *in, unsigned char *planes[3],
		const int strides[3]) {
	struct mjpeg_decoder_ctx *decoder;
	tjhandle tj;

	decoder = _mjpeg_decoder_get();
	if (UNLIKELY(!decoder))
		return UVC_ERROR_NO_MEM;
	tj = _mjpeg_tj_decoder_get(decoder);
	if (UNLIKELY(!tj))
		return UVC_ERROR_NO_MEM;

	if (UNLIKELY(tj3DecompressToYUVPlanes8(tj,
			(const unsigned char *)in->data, in->actual_bytes,
			planes, (int *)strides) != 0)) {
		UVC_DIAG_LOGI("mjpeg-diag:planar-decode-fail seq=%u bytes=%zu err=%s",
			in->sequence,
			in->actual_bytes,
			tj3GetErrorStr(tj));
		return UVC_ERROR_OTHER;
	}
	if (UNLIKELY(tj3GetErrorCode(tj) == TJERR_WARNING)) {
		if (!_mjpeg_planar_warning_tolerated(decoder, in, tj3GetErrorStr(tj)))
			return UVC_ERROR_OTHER;
	} else {
		_mjpeg_planar_warning_clean(decoder, in);
	}
	return UVC_SUCCESS;
}

uvc_error_t uvc_mjpeg2yuv_planar(uvc_frame_t *in, uvc_frame_t *out) {
	uint32_t widths[3], heights[3];
	int subsamp = 0;
	int strides[3] = { 0, 0, 0 };
	unsigned char *planes[3] = { NULL, NULL, NULL };
	size_t offsets[3] = { 0, 0, 0 };
	size_t total_bytes = 0;
	uvc_error_t err;

	out->actual_bytes = 0;
	err = uvc_mjpeg_planar_layout(in, widths, heights, &subsamp);
	if (UNLIKELY(err != UVC_SUCCESS))
		return err;

	for (int i = 0; i < 3; i++) {
		size_t plane_size;
		if (!widths[i]) {
			out->yuv_plane_widths[i] = 0;
			out->yuv_plane_heights[i] = 0;
			out->yuv_plane_offsets[i] = 0;
			out->yuv_plane_strides[i] = 0;
			continue;
		}
		strides[i] = (int)widths[i];
		plane_size = tj3YUVPlaneSize(i, (int)in->width, strides[i],
			(int)in->height, subsamp);
		if (UNLIKELY(!plane_size || total_bytes > (size_t)-1 - plane_size))
			return UVC_ERROR_INVALID_PARAM;
		offsets[i] = total_bytes;
		total_bytes += plane_size;
		out->yuv_plane_widths[i] = widths[i];
		out->yuv_plane_heights[i] = heights[i];
		out->yuv_plane_offsets[i] = offsets[i];
		out->yuv_plane_strides[i] = (size_t)strides[i];
	}

	if (UNLIKELY(uvc_ensure_frame_size(out, total_bytes) < 0))
		return UVC_ERROR_NO_MEM;

	for (int i = 0; i < 3; i++)
		planes[i] = widths[i] ? (unsigned char *)out->data + offsets[i] : NULL;

	err = uvc_mjpeg2yuv_planes(in, planes, strides);
	if (UNLIKELY(err != UVC_SUCCESS))
		return err;

	out->width = in->width;
	out->height = in->height;
	out->frame_format = UVC_FRAME_FORMAT_MJPEG_YUV_PLANAR;
	out->step = out->yuv_plane_strides[0];
	out->sequence = in->sequence;
	out->capture_time = in->capture_time;
	out->arrival_monotonic_ns = in->arrival_monotonic_ns;
	out->first_data_monotonic_ns = in->first_data_monotonic_ns;
	out->last_data_monotonic_ns = in->last_data_monotonic_ns;
	out->publish_monotonic_ns = in->publish_monotonic_ns;
	out->source = in->source;
	out->actual_bytes = total_bytes;
	out->yuv_subsampling = subsamp;
	return UVC_SUCCESS;
}

static inline unsigned char sat(int i) {
	return (unsigned char) (i >= 255 ? 255 : (i < 0 ? 0 : i));
}

#define YCbCr_YUYV_2(YCbCr, yuyv) \
	{ \
		*(yuyv++) = *(YCbCr+0); \
		*(yuyv++) = (*(YCbCr+1) + *(YCbCr+4)) >> 1; \
		*(yuyv++) = *(YCbCr+3); \
		*(yuyv++) = (*(YCbCr+2) + *(YCbCr+5)) >> 1; \
	}

uvc_error_t uvc_mjpeg2yuyv(uvc_frame_t *in, uvc_frame_t *out) {
	struct mjpeg_decoder_ctx *decoder;
	struct jpeg_decompress_struct *dinfo;
	struct error_mgr jerr;

	out->actual_bytes = 0;	// XXX
	if (UNLIKELY(in->frame_format != UVC_FRAME_FORMAT_MJPEG))
		return UVC_ERROR_INVALID_PARAM;

	if (uvc_ensure_frame_size(out, in->width * in->height * 2) < 0)
		return UVC_ERROR_NO_MEM;

	size_t lines_read = 0;
	int i, j;
	int num_scanlines;
	register uint8_t *yuyv, *ycbcr;

	out->width = in->width;
	out->height = in->height;
	out->frame_format = UVC_FRAME_FORMAT_YUYV;
	out->step = in->width * 2;
	out->sequence = in->sequence;
	out->capture_time = in->capture_time;
	out->source = in->source;

	decoder = _mjpeg_decoder_get();
	if (UNLIKELY(!decoder))
		return UVC_ERROR_NO_MEM;

	dinfo = &decoder->dinfo;
	dinfo->err = jpeg_std_error(&jerr.super);
	jerr.super.error_exit = _error_exit;

	if (setjmp(jerr.jmp)) {
		goto fail;
	}

	if (!decoder->initialized) {
		jpeg_create_decompress(dinfo);
		decoder->initialized = 1;
	}

	jpeg_mem_src(dinfo, in->data, in->actual_bytes/*in->data_bytes*/);	// XXX
	jpeg_read_header(dinfo, TRUE);

	if (dinfo->dc_huff_tbl_ptrs[0] == NULL) {
		/* This frame is missing the Huffman tables: fill in the standard ones */
		insert_huff_tables(dinfo);
	}

	dinfo->out_color_space = JCS_YCbCr;
	dinfo->dct_method = JDCT_IFAST;

	// start decompressor
	jpeg_start_decompress(dinfo);

	// these dinfo.xxx valiables are only valid after jpeg_start_decompress
	const int row_stride = dinfo->output_width * dinfo->output_components;

	// allocate buffer
	register JSAMPARRAY buffer = (*dinfo->mem->alloc_sarray)
		((j_common_ptr) dinfo, JPOOL_IMAGE, row_stride, MAX_READLINE);

	// local copy
	uint8_t *data = out->data;
	const int out_step = out->step;

	if (LIKELY(out->height >= 0 &&
			uvc_mjpeg_geometry_matches(dinfo, out))) {
		for (; dinfo->output_scanline < dinfo->output_height ;) {
			// convert lines of mjpeg data to YCbCr
			num_scanlines = jpeg_read_scanlines(dinfo, buffer, MAX_READLINE);
			// convert YCbCr to yuyv(YUV422)
			for (j = 0; j < num_scanlines; j++) {
				yuyv = data + (lines_read + j) * out_step;
				ycbcr = buffer[j];
				/*
				 * 24-byte blocks = four 6-pixel YCbCr macropairs → 16 B YUYV.
				 * `i < row_stride; i+=24` over-reads trailing bytes when row_stride % 24 != 0
				 * and left tail rows partially unwritten. Handle vectorised block then pairs.
				 */
				for (i = 0; i + 24 <= row_stride; i += 24) {
					YCbCr_YUYV_2(ycbcr + i, yuyv);
					YCbCr_YUYV_2(ycbcr + i + 6, yuyv);
					YCbCr_YUYV_2(ycbcr + i + 12, yuyv);
					YCbCr_YUYV_2(ycbcr + i + 18, yuyv);
				}
				while (i + 6 <= row_stride) {
					YCbCr_YUYV_2(ycbcr + i, yuyv);
					i += 6;
				}
			}
			lines_read += num_scanlines;
		}
		out->actual_bytes = in->width * in->height * 2;	// XXX
	}

	jpeg_finish_decompress(dinfo);
	return uvc_mjpeg_lines_match_height(lines_read, out->height)
		? UVC_SUCCESS : UVC_ERROR_OTHER;

fail:
	_mjpeg_decoder_reset(decoder);
	return uvc_mjpeg_lines_match_height(lines_read, out->height)
		? UVC_SUCCESS : UVC_ERROR_OTHER+1;
}

/*********************************************************************
 * Incremental MJPEG -> planar YUV decoder (see libuvc.h).
 *
 * libjpeg can decode from a source that runs dry: the source manager's
 * fill_input_buffer() returns FALSE, the library unwinds to the last point it
 * can resume from and returns "suspended" to the caller.  Here the source is
 * the frame buffer the USB thread is still appending to, so "dry" just means
 * "not received yet" and the caller retries once more bytes are in place.  The
 * buffer is contiguous and only ever grows, so resuming is a matter of raising
 * bytes_in_buffer; nothing is copied or moved.
 *
 * Output is libjpeg's raw (per-component, pre-upsampling) data written
 * straight into the caller's planes, the same result TurboJPEG's
 * tj3DecompressToYUVPlanes8() produces for the non-incremental path.
 *********************************************************************/

enum mjpeg_stream_state {
	MJPEG_STREAM_IDLE = 0,
	MJPEG_STREAM_HEADER,
	MJPEG_STREAM_WAIT_OUTPUT,
	MJPEG_STREAM_START,
	MJPEG_STREAM_ROWS,
	MJPEG_STREAM_FINISH,
	MJPEG_STREAM_DONE,
	MJPEG_STREAM_FAILED,
	MJPEG_STREAM_UNSUPPORTED
};

struct mjpeg_stream_error_mgr {
	struct jpeg_error_mgr super;
	jmp_buf jmp;
	unsigned int warning_count;
	char first_warning[JMSG_LENGTH_MAX];
};

struct uvc_mjpeg_stream_decoder {
	struct jpeg_decompress_struct dinfo;
	struct mjpeg_stream_error_mgr jerr;
	struct jpeg_source_mgr src;
	int created;
	enum mjpeg_stream_state state;

	const uint8_t *data;		/* start of the image; grows in place */
	size_t pending_skip;		/* marker payload bytes still to step over */
	int no_more_data;
	int truncated;			/* ran dry after no_more_data: fake EOI fed */

	uint32_t expected_width, expected_height;
	int subsamp;
	int num_planes;
	uint32_t plane_width[3], plane_height[3];
	uint32_t min_stride[3];

	unsigned char *plane[3];
	int stride[3];
	/* Sink for the rows of the bottom iMCU row that lie below a plane. */
	JSAMPLE *scratch_row[3];
	size_t scratch_row_bytes[3];
	JSAMPROW rows[3][4 * DCTSIZE];	/* max_v_samp_factor is at most 4 */
};

static void _mjpeg_stream_error_exit(j_common_ptr cinfo) {
	struct mjpeg_stream_error_mgr *err = (struct mjpeg_stream_error_mgr *)cinfo->err;
	longjmp(err->jmp, 1);
}

/* Keep the text of the first warning only: a damaged bitstream usually warns
 * many times and the first one says where things went wrong (the warning
 * policy shared with the non-incremental path keys off that text). */
static void _mjpeg_stream_emit_message(j_common_ptr cinfo, int msg_level) {
	struct mjpeg_stream_error_mgr *err = (struct mjpeg_stream_error_mgr *)cinfo->err;
	if (msg_level >= 0)
		return;
	if (!err->warning_count)
		(*cinfo->err->format_message)(cinfo, err->first_warning);
	err->warning_count++;
}

static void _mjpeg_stream_init_source(j_decompress_ptr cinfo) {
	(void)cinfo;
}

static boolean _mjpeg_stream_fill_input_buffer(j_decompress_ptr cinfo) {
	static const JOCTET fake_eoi[2] = { 0xff, JPEG_EOI };
	uvc_mjpeg_stream_decoder_t *dec = (uvc_mjpeg_stream_decoder_t *)cinfo->client_data;

	if (!dec->no_more_data)
		return FALSE;	/* suspend: the rest has not been received yet */

	/* The image is as long as it will ever be and the decoder still wants
	 * more: it is truncated.  Feed end-of-image so the decode terminates;
	 * the result is rejected in uvc_mjpeg_stream_advance(). */
	dec->truncated = 1;
	dec->src.next_input_byte = fake_eoi;
	dec->src.bytes_in_buffer = sizeof(fake_eoi);
	return TRUE;
}

static void _mjpeg_stream_skip_input_data(j_decompress_ptr cinfo, long num_bytes) {
	uvc_mjpeg_stream_decoder_t *dec = (uvc_mjpeg_stream_decoder_t *)cinfo->client_data;
	size_t want;

	if (num_bytes <= 0)
		return;
	want = (size_t)num_bytes;
	if (want > dec->src.bytes_in_buffer) {
		/* The skip runs past what has arrived; libjpeg does not retry a skip,
		 * so the remainder is applied when more bytes are made visible. */
		dec->pending_skip += want - dec->src.bytes_in_buffer;
		want = dec->src.bytes_in_buffer;
	}
	dec->src.next_input_byte += want;
	dec->src.bytes_in_buffer -= want;
}

static void _mjpeg_stream_term_source(j_decompress_ptr cinfo) {
	(void)cinfo;
}

uvc_mjpeg_stream_decoder_t *uvc_mjpeg_stream_decoder_create(void) {
	uvc_mjpeg_stream_decoder_t *dec = calloc(1, sizeof(*dec));
	if (UNLIKELY(!dec))
		return NULL;

	dec->dinfo.err = jpeg_std_error(&dec->jerr.super);
	dec->jerr.super.error_exit = _mjpeg_stream_error_exit;
	dec->jerr.super.emit_message = _mjpeg_stream_emit_message;
	if (setjmp(dec->jerr.jmp)) {
		free(dec);
		return NULL;
	}
	jpeg_create_decompress(&dec->dinfo);
	dec->created = 1;
	dec->dinfo.client_data = dec;

	dec->src.init_source = _mjpeg_stream_init_source;
	dec->src.fill_input_buffer = _mjpeg_stream_fill_input_buffer;
	dec->src.skip_input_data = _mjpeg_stream_skip_input_data;
	dec->src.resync_to_restart = jpeg_resync_to_restart;
	dec->src.term_source = _mjpeg_stream_term_source;
	dec->dinfo.src = &dec->src;
	return dec;
}

void uvc_mjpeg_stream_decoder_destroy(uvc_mjpeg_stream_decoder_t *dec) {
	int i;

	if (!dec)
		return;
	if (dec->created) {
		if (!setjmp(dec->jerr.jmp))
			jpeg_destroy_decompress(&dec->dinfo);
	}
	for (i = 0; i < 3; i++)
		free(dec->scratch_row[i]);
	free(dec);
}

void uvc_mjpeg_stream_abort(uvc_mjpeg_stream_decoder_t *dec) {
	if (!dec || dec->state == MJPEG_STREAM_IDLE)
		return;
	if (!setjmp(dec->jerr.jmp))
		jpeg_abort_decompress(&dec->dinfo);
	dec->state = MJPEG_STREAM_IDLE;
	dec->data = NULL;
}

void uvc_mjpeg_stream_begin(uvc_mjpeg_stream_decoder_t *dec, const uint8_t *data,
		uint32_t expected_width, uint32_t expected_height) {
	if (UNLIKELY(!dec))
		return;
	uvc_mjpeg_stream_abort(dec);

	dec->data = data;
	dec->pending_skip = 0;
	dec->no_more_data = 0;
	dec->truncated = 0;
	dec->expected_width = expected_width;
	dec->expected_height = expected_height;
	dec->jerr.warning_count = 0;
	dec->jerr.first_warning[0] = 0;
	dec->plane[0] = dec->plane[1] = dec->plane[2] = NULL;
	dec->src.next_input_byte = data;
	dec->src.bytes_in_buffer = 0;
	dec->dinfo.src = &dec->src;
	dec->state = data ? MJPEG_STREAM_HEADER : MJPEG_STREAM_FAILED;
}

/* Sampling layout -> TJSAMP_*, or -1 for anything the planar renderer path
 * does not take (the same set uvc_mjpeg_planar_layout accepts). */
static int _mjpeg_stream_subsamp(const struct jpeg_decompress_struct *dinfo) {
	const jpeg_component_info *c = dinfo->comp_info;

	if (dinfo->num_components == 1 && dinfo->jpeg_color_space == JCS_GRAYSCALE)
		return TJSAMP_GRAY;
	if (dinfo->num_components != 3 || dinfo->jpeg_color_space != JCS_YCbCr)
		return -1;
	if (c[1].h_samp_factor != 1 || c[1].v_samp_factor != 1
			|| c[2].h_samp_factor != 1 || c[2].v_samp_factor != 1)
		return -1;
	switch ((c[0].h_samp_factor << 4) | c[0].v_samp_factor) {
	case 0x11: return TJSAMP_444;
	case 0x21: return TJSAMP_422;
	case 0x22: return TJSAMP_420;
	case 0x12: return TJSAMP_440;
	case 0x41: return TJSAMP_411;
	case 0x14: return TJSAMP_441;
	default: return -1;
	}
}

/* Header is parsed: work out the plane layout, or decline the image. */
static enum mjpeg_stream_state _mjpeg_stream_after_header(uvc_mjpeg_stream_decoder_t *dec) {
	struct jpeg_decompress_struct *dinfo = &dec->dinfo;
	int i;

	if (dinfo->image_width != dec->expected_width
			|| dinfo->image_height != dec->expected_height)
		return MJPEG_STREAM_FAILED;	/* not the negotiated frame */
	if (dinfo->data_precision != 8)
		return MJPEG_STREAM_UNSUPPORTED;

	dec->subsamp = _mjpeg_stream_subsamp(dinfo);
	if (dec->subsamp < 0 || !mjpeg_subsampling_supported_for_gpu(dec->subsamp))
		return MJPEG_STREAM_UNSUPPORTED;
	if (dinfo->max_v_samp_factor > 4)
		return MJPEG_STREAM_UNSUPPORTED;

	if (dinfo->dc_huff_tbl_ptrs[0] == NULL) {
		/* MJPEG without its own Huffman tables: the standard ones apply. */
		insert_huff_tables(dinfo);
	}

	/* Raw output: no colour conversion, no upsampling.  Same DCT choice as
	 * the TurboJPEG path so both decode paths produce the same pixels. */
	dinfo->raw_data_out = TRUE;
	dinfo->do_fancy_upsampling = FALSE;
	dinfo->dct_method = JDCT_FASTEST;
	dinfo->out_color_space = dinfo->jpeg_color_space;
	jpeg_calc_output_dimensions(dinfo);

	dec->num_planes = dinfo->num_components;
	for (i = 0; i < 3; i++) {
		if (i >= dec->num_planes) {
			dec->plane_width[i] = dec->plane_height[i] = dec->min_stride[i] = 0;
			continue;
		}
		const int pw = tj3YUVPlaneWidth(i, (int)dec->expected_width, dec->subsamp);
		const int ph = tj3YUVPlaneHeight(i, (int)dec->expected_height, dec->subsamp);
		if (pw <= 0 || ph <= 0)
			return MJPEG_STREAM_UNSUPPORTED;
		dec->plane_width[i] = (uint32_t)pw;
		dec->plane_height[i] = (uint32_t)ph;
		/* libjpeg writes whole DCT blocks, so a row can extend past the
		 * plane's width up to the next block boundary. */
		dec->min_stride[i] = (uint32_t)dinfo->comp_info[i].width_in_blocks * DCTSIZE;
		if (dec->min_stride[i] < dec->plane_width[i])
			dec->min_stride[i] = dec->plane_width[i];
	}
	return MJPEG_STREAM_WAIT_OUTPUT;
}

uvc_error_t uvc_mjpeg_stream_layout(const uvc_mjpeg_stream_decoder_t *dec,
		uint32_t widths[3], uint32_t heights[3], int *subsamp_out) {
	int i;

	if (UNLIKELY(!dec || dec->state < MJPEG_STREAM_WAIT_OUTPUT
			|| dec->state >= MJPEG_STREAM_FAILED))
		return UVC_ERROR_INVALID_PARAM;
	for (i = 0; i < 3; i++) {
		widths[i] = dec->plane_width[i];
		heights[i] = dec->plane_height[i];
	}
	if (subsamp_out)
		*subsamp_out = dec->subsamp;
	return UVC_SUCCESS;
}

uvc_error_t uvc_mjpeg_stream_min_strides(const uvc_mjpeg_stream_decoder_t *dec,
		uint32_t min_strides[3]) {
	int i;

	if (UNLIKELY(!dec || dec->state < MJPEG_STREAM_WAIT_OUTPUT
			|| dec->state >= MJPEG_STREAM_FAILED))
		return UVC_ERROR_INVALID_PARAM;
	for (i = 0; i < 3; i++)
		min_strides[i] = dec->min_stride[i];
	return UVC_SUCCESS;
}

uvc_error_t uvc_mjpeg_stream_set_output(uvc_mjpeg_stream_decoder_t *dec,
		unsigned char *planes[3], const int strides[3]) {
	int i;

	if (UNLIKELY(!dec || dec->state != MJPEG_STREAM_WAIT_OUTPUT))
		return UVC_ERROR_INVALID_PARAM;

	for (i = 0; i < dec->num_planes; i++) {
		if (UNLIKELY(!planes[i] || strides[i] < 0
				|| (uint32_t)strides[i] < dec->min_stride[i]))
			return UVC_ERROR_INVALID_PARAM;
		if (dec->scratch_row_bytes[i] < dec->min_stride[i]) {
			JSAMPLE *row = realloc(dec->scratch_row[i], dec->min_stride[i]);
			if (UNLIKELY(!row))
				return UVC_ERROR_NO_MEM;
			dec->scratch_row[i] = row;
			dec->scratch_row_bytes[i] = dec->min_stride[i];
		}
		dec->plane[i] = planes[i];
		dec->stride[i] = strides[i];
	}
	dec->state = MJPEG_STREAM_START;
	return UVC_SUCCESS;
}

/* Point libjpeg at the plane rows of the iMCU row that starts at image line
 * output_scanline.  Rows below a plane's last row go to the scratch row. */
static void _mjpeg_stream_aim_rows(uvc_mjpeg_stream_decoder_t *dec, JSAMPARRAY out[3]) {
	const struct jpeg_decompress_struct *dinfo = &dec->dinfo;
	int ci, r;

	for (ci = 0; ci < dec->num_planes; ci++) {
		const int v = dinfo->comp_info[ci].v_samp_factor;
		const int rows = v * DCTSIZE;
		const uint32_t first = (uint32_t)(dinfo->output_scanline
			* (JDIMENSION)v / (JDIMENSION)dinfo->max_v_samp_factor);

		for (r = 0; r < rows; r++) {
			const uint32_t row = first + (uint32_t)r;
			dec->rows[ci][r] = row < dec->plane_height[ci]
				? dec->plane[ci] + (size_t)row * (size_t)dec->stride[ci]
				: dec->scratch_row[ci];
		}
		out[ci] = dec->rows[ci];
	}
}

static int _mjpeg_stream_status(const uvc_mjpeg_stream_decoder_t *dec) {
	switch (dec->state) {
	case MJPEG_STREAM_WAIT_OUTPUT: return UVC_MJPEG_STREAM_NEED_OUTPUT;
	case MJPEG_STREAM_DONE: return UVC_MJPEG_STREAM_DONE;
	case MJPEG_STREAM_UNSUPPORTED: return UVC_MJPEG_STREAM_UNSUPPORTED;
	case MJPEG_STREAM_IDLE:
	case MJPEG_STREAM_FAILED: return UVC_MJPEG_STREAM_FAILED;
	default: return UVC_MJPEG_STREAM_NEED_DATA;
	}
}

int uvc_mjpeg_stream_advance(uvc_mjpeg_stream_decoder_t *dec, size_t bytes_available,
		int no_more_data) {
	struct jpeg_decompress_struct *dinfo;
	size_t pos;

	if (UNLIKELY(!dec))
		return UVC_MJPEG_STREAM_FAILED;
	if (dec->state < MJPEG_STREAM_HEADER || dec->state >= MJPEG_STREAM_DONE
			|| dec->state == MJPEG_STREAM_WAIT_OUTPUT)
		return _mjpeg_stream_status(dec);

	dinfo = &dec->dinfo;
	if (setjmp(dec->jerr.jmp)) {
		/* libjpeg gave up on the bitstream. */
		if (!setjmp(dec->jerr.jmp))
			jpeg_abort_decompress(dinfo);
		dec->state = MJPEG_STREAM_FAILED;
		return UVC_MJPEG_STREAM_FAILED;
	}

	/* Make the newly arrived bytes visible.  The read pointer stays where
	 * libjpeg left it (it rewinds to a resumable point when it suspends). */
	if (LIKELY(!dec->truncated)) {
		pos = (size_t)(dec->src.next_input_byte - dec->data);
		if (UNLIKELY(pos > bytes_available))
			pos = bytes_available;
		if (dec->pending_skip) {
			const size_t take = MIN(dec->pending_skip, bytes_available - pos);
			pos += take;
			dec->pending_skip -= take;
		}
		dec->src.next_input_byte = dec->data + pos;
		dec->src.bytes_in_buffer = bytes_available - pos;
	}
	dec->no_more_data = no_more_data;
	if (dec->pending_skip && !no_more_data)
		return UVC_MJPEG_STREAM_NEED_DATA;

	if (dec->state == MJPEG_STREAM_HEADER) {
		if (jpeg_read_header(dinfo, TRUE) == JPEG_SUSPENDED)
			return UVC_MJPEG_STREAM_NEED_DATA;
		dec->state = _mjpeg_stream_after_header(dec);
		if (dec->state != MJPEG_STREAM_WAIT_OUTPUT) {
			const enum mjpeg_stream_state verdict = dec->state;
			jpeg_abort_decompress(dinfo);
			dec->state = verdict;
		}
		return _mjpeg_stream_status(dec);
	}

	if (dec->state == MJPEG_STREAM_START) {
		if (!jpeg_start_decompress(dinfo))
			return UVC_MJPEG_STREAM_NEED_DATA;
		dec->state = MJPEG_STREAM_ROWS;
	}

	if (dec->state == MJPEG_STREAM_ROWS) {
		const JDIMENSION imcu_lines = (JDIMENSION)dinfo->max_v_samp_factor * DCTSIZE;
		JSAMPARRAY out[3] = { NULL, NULL, NULL };

		while (dinfo->output_scanline < dinfo->output_height) {
			_mjpeg_stream_aim_rows(dec, out);
			if (!jpeg_read_raw_data(dinfo, out, imcu_lines))
				return UVC_MJPEG_STREAM_NEED_DATA;
		}
		dec->state = MJPEG_STREAM_FINISH;
	}

	if (dec->state == MJPEG_STREAM_FINISH) {
		if (!jpeg_finish_decompress(dinfo))
			return UVC_MJPEG_STREAM_NEED_DATA;
		dec->state = dec->truncated ? MJPEG_STREAM_FAILED : MJPEG_STREAM_DONE;
	}
	return _mjpeg_stream_status(dec);
}

uvc_error_t uvc_mjpeg_stream_finish(uvc_mjpeg_stream_decoder_t *dec, const uvc_frame_t *frame) {
	struct mjpeg_decoder_ctx *policy;
	uvc_error_t ret = UVC_SUCCESS;

	if (UNLIKELY(!dec || !frame || dec->state != MJPEG_STREAM_DONE))
		return UVC_ERROR_INVALID_PARAM;

	/* Same verdict state as uvc_mjpeg2yuv_planes on this thread, so the two
	 * decode paths agree about a device that pads before EOI. */
	policy = _mjpeg_decoder_get();
	if (UNLIKELY(!policy)) {
		ret = UVC_ERROR_NO_MEM;
	} else if (dec->jerr.warning_count) {
		if (!_mjpeg_planar_warning_tolerated(policy, frame, dec->jerr.first_warning))
			ret = UVC_ERROR_OTHER;
	} else {
		_mjpeg_planar_warning_clean(policy, frame);
	}

	dec->state = MJPEG_STREAM_IDLE;
	dec->data = NULL;
	return ret;
}

/*********************************************************************
 *********************************************************************/
/*********************************************************************
 * modified some function to avoid crash, support Android
 * Copyright (C) 2014-2016 saki@serenegiant All rights reserved.
 *********************************************************************/
/*********************************************************************
 * Software License Agreement (BSD License)
 *
 *  Copyright (C) 2010-2012 Ken Tossell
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
 * @defgroup streaming Streaming control functions
 * @brief Tools for creating, managing and consuming video streams
 */

#include <assert.h>		// XXX add assert for debugging
#include <time.h>
#ifdef __ANDROID__
#include <android/log.h>
#include <android/hardware_buffer.h>
#include <sys/system_properties.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

#include "libuvc/libuvc.h"
#include "libuvc/libuvc_internal.h"
#include "libuvc/stream_internal.h"

uvc_frame_desc_t *uvc_find_frame_desc_stream(uvc_stream_handle_t *strmh,
		uint16_t format_id, uint16_t frame_id);
uvc_frame_desc_t *uvc_find_frame_desc(uvc_device_handle_t *devh,
		uint16_t format_id, uint16_t frame_id);
static void *_uvc_user_caller(void *arg);
void _uvc_populate_frame(uvc_stream_handle_t *strmh);
static void _uvc_populate_frame_into(uvc_stream_handle_t *strmh, uvc_frame_t *frame);
static void *_uvc_stall_recovery_caller(void *arg);

/* Shared by the USB, recovery, callback and control threads. Keep the byte
 * layout of the handle shared with C++ consumers. */
static inline int _uvc_is_running(const uvc_stream_handle_t *strmh) {
	return __atomic_load_n(&strmh->running, __ATOMIC_ACQUIRE);
}

static inline void _uvc_set_running(uvc_stream_handle_t *strmh, uint8_t running) {
	__atomic_store_n(&strmh->running, running, __ATOMIC_RELEASE);
}

static inline int _uvc_frame_slot_valid(uint32_t slot) {
	return slot < LIBUVC_FRAME_POOL_SLOTS;
}

static void _uvc_frame_retain_locked(uvc_stream_handle_t *strmh, uint32_t slot) {
	if (strmh && _uvc_frame_slot_valid(slot))
		strmh->frame_pool_refs[slot]++;
}

static void _uvc_frame_release_locked(uvc_stream_handle_t *strmh, uint32_t slot) {
	if (strmh && _uvc_frame_slot_valid(slot) && strmh->frame_pool_refs[slot] > 0)
		strmh->frame_pool_refs[slot]--;
}

static int _uvc_frame_pick_out_slot_locked(uvc_stream_handle_t *strmh, uint32_t *slot_out) {
	uint32_t i;
	uint32_t start;
	if (!strmh || !slot_out)
		return 0;
	start = (uint32_t)((strmh->out_slot + 1u) % LIBUVC_FRAME_POOL_SLOTS);
	for (i = 0; i < LIBUVC_FRAME_POOL_SLOTS; i++) {
		uint32_t slot = (start + i) % LIBUVC_FRAME_POOL_SLOTS;
		if ((slot != strmh->hold_slot) && (strmh->frame_pool_refs[slot] == 0)
				/* handed to the GPU and not mapped back: nowhere to write */
				&& (!strmh->frame_pool_hardware_buffers[slot]
					|| strmh->frame_pool_hardware_buffer_locked[slot])) {
			/* Every caller starts a new frame in it. */
			strmh->frame_pool_asm_gen[slot] = 0;
			*slot_out = slot;
			return 1;
		}
	}
	return 0;
}

void _uvc_stream_try_acquire_outbuf(uvc_stream_handle_t *strmh) {
	uint32_t slot;
	if (!strmh || strmh->outbuf)
		return;
	pthread_mutex_lock(&strmh->cb_mutex);
	if (!strmh->outbuf && _uvc_frame_pick_out_slot_locked(strmh, &slot)) {
		strmh->out_slot = (uint8_t)slot;
		strmh->outbuf = strmh->frame_pool[strmh->out_slot];
	}
	pthread_mutex_unlock(&strmh->cb_mutex);
}

void _uvc_stream_slot_generation(uvc_stream_handle_t *strmh, uint32_t slot,
		uint32_t generation) {
	uint32_t next;

	if (!strmh || !_uvc_frame_slot_valid(slot))
		return;
	pthread_mutex_lock(&strmh->cb_mutex);
	strmh->frame_pool_asm_gen[slot] = generation;
	if (!generation && strmh->outbuf && strmh->out_slot == slot
			&& strmh->frame_pool_refs[slot]) {
		/* The frame being assembled here is dropped, but a reader is still
		 * on its bytes: the next one goes to another slot, or nowhere until
		 * one is free (see _uvc_stream_try_acquire_outbuf). */
		if (_uvc_frame_pick_out_slot_locked(strmh, &next)) {
			strmh->out_slot = (uint8_t)next;
			strmh->outbuf = strmh->frame_pool[strmh->out_slot];
		} else {
			strmh->outbuf = NULL;
		}
	}
	pthread_mutex_unlock(&strmh->cb_mutex);
}

int uvc_assembly_retain(void *owner, uint32_t slot, uint32_t generation) {
	uvc_stream_handle_t *strmh = (uvc_stream_handle_t *)owner;
	int taken = 0;

	if (!strmh || !generation || !_uvc_frame_slot_valid(slot))
		return 0;
	pthread_mutex_lock(&strmh->cb_mutex);
	if (strmh->frame_pool_asm_gen[slot] == generation) {
		_uvc_frame_retain_locked(strmh, slot);
		taken = 1;
	}
	pthread_mutex_unlock(&strmh->cb_mutex);
	return taken;
}

void uvc_assembly_release(void *owner, uint32_t slot) {
	uvc_stream_handle_t *strmh = (uvc_stream_handle_t *)owner;

	if (!strmh || !_uvc_frame_slot_valid(slot))
		return;
	pthread_mutex_lock(&strmh->cb_mutex);
	_uvc_frame_release_locked(strmh, slot);
	pthread_mutex_unlock(&strmh->cb_mutex);
}

int uvc_frame_retain(uvc_frame_t *frame) {
	uvc_stream_handle_t *strmh;
	if (!frame || !frame->library_frame_owner || !_uvc_frame_slot_valid(frame->library_frame_slot))
		return 0;
	strmh = (uvc_stream_handle_t *)frame->library_frame_owner;
	pthread_mutex_lock(&strmh->cb_mutex);
	_uvc_frame_retain_locked(strmh, frame->library_frame_slot);
	pthread_mutex_unlock(&strmh->cb_mutex);
	return 1;
}

void uvc_frame_release(uvc_frame_t *frame) {
	uvc_stream_handle_t *strmh;
	if (!frame || !frame->library_frame_owner || !_uvc_frame_slot_valid(frame->library_frame_slot))
		return;
	strmh = (uvc_stream_handle_t *)frame->library_frame_owner;
	pthread_mutex_lock(&strmh->cb_mutex);
	_uvc_frame_release_locked(strmh, frame->library_frame_slot);
	pthread_mutex_unlock(&strmh->cb_mutex);
}

/*
 * Handing a pool buffer to the GPU and taking it back.
 *
 * AHardwareBuffer_unlock and AHardwareBuffer_lock can take a while (the lock
 * waits for the GPU to finish with the buffer), and cb_mutex is what the USB
 * thread publishes frames under: neither call is made with it held.  The
 * mutex only guards the slot's "mapped" flag and the pointers into it.
 *
 * That is safe because the caller holds the frame, so its slot is retained
 * and nothing is assembled into it meanwhile; and a slot that is not mapped
 * is never picked for assembly (_uvc_frame_pick_out_slot_locked).  One
 * thread at a time may do this for a given frame.
 */
uvc_error_t uvc_frame_hardware_buffer_unlock(uvc_frame_t *frame) {
#if defined(__ANDROID__) && LIBUVC_USE_AHARDWAREBUFFER_FRAME_POOL
	uvc_stream_handle_t *strmh;
	AHardwareBuffer *buffer;
	int was_locked;
	if (!frame || !frame->library_hardware_buffer)
		return UVC_SUCCESS;
	if (!frame->library_frame_owner || !_uvc_frame_slot_valid(frame->library_frame_slot))
		return UVC_ERROR_INVALID_PARAM;
	strmh = (uvc_stream_handle_t *)frame->library_frame_owner;
	buffer = (AHardwareBuffer *)frame->library_hardware_buffer;
	pthread_mutex_lock(&strmh->cb_mutex);
	was_locked = strmh->frame_pool_hardware_buffer_locked[frame->library_frame_slot];
	strmh->frame_pool_hardware_buffer_locked[frame->library_frame_slot] = 0;
	pthread_mutex_unlock(&strmh->cb_mutex);
	if (was_locked && AHardwareBuffer_unlock(buffer, NULL) != 0) {
		/* Still mapped, then. */
		pthread_mutex_lock(&strmh->cb_mutex);
		strmh->frame_pool_hardware_buffer_locked[frame->library_frame_slot] = 1;
		pthread_mutex_unlock(&strmh->cb_mutex);
		return UVC_ERROR_IO;
	}
	return UVC_SUCCESS;
#else
	(void)frame;
	return UVC_SUCCESS;
#endif
}

uvc_error_t uvc_frame_hardware_buffer_lock_after(uvc_frame_t *frame, int fence_fd) {
#if defined(__ANDROID__) && LIBUVC_USE_AHARDWAREBUFFER_FRAME_POOL
	uvc_stream_handle_t *strmh;
	AHardwareBuffer *buffer;
	void *mapped = NULL;
	int locked;
	if (!frame || !frame->library_hardware_buffer) {
		if (fence_fd >= 0)
			close(fence_fd);
		return UVC_SUCCESS;
	}
	if (!frame->library_frame_owner || !_uvc_frame_slot_valid(frame->library_frame_slot)) {
		if (fence_fd >= 0)
			close(fence_fd);
		return UVC_ERROR_INVALID_PARAM;
	}
	strmh = (uvc_stream_handle_t *)frame->library_frame_owner;
	buffer = (AHardwareBuffer *)frame->library_hardware_buffer;
	pthread_mutex_lock(&strmh->cb_mutex);
	locked = strmh->frame_pool_hardware_buffer_locked[frame->library_frame_slot];
	pthread_mutex_unlock(&strmh->cb_mutex);
	if (locked) {
		if (fence_fd >= 0)
			close(fence_fd);
		return UVC_SUCCESS;
	}
	/* A successful lock consumes the fence. */
	if (AHardwareBuffer_lock(buffer,
			AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN
				| AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN,
			fence_fd, NULL, &mapped) != 0 || !mapped) {
		if (fence_fd >= 0)
			close(fence_fd);
		return UVC_ERROR_IO;
	}
	pthread_mutex_lock(&strmh->cb_mutex);
	strmh->frame_pool[frame->library_frame_slot] = (uint8_t *)mapped;
	if (strmh->hold_slot == frame->library_frame_slot)
		strmh->holdbuf = (uint8_t *)mapped;
	if (strmh->out_slot == frame->library_frame_slot && strmh->outbuf)
		strmh->outbuf = (uint8_t *)mapped;
	frame->data = mapped;
	strmh->frame_pool_hardware_buffer_locked[frame->library_frame_slot] = 1;
	pthread_mutex_unlock(&strmh->cb_mutex);
	return UVC_SUCCESS;
#else
	(void)frame;
	if (fence_fd >= 0)
		close(fence_fd);
	return UVC_SUCCESS;
#endif
}

uvc_error_t uvc_frame_hardware_buffer_lock(uvc_frame_t *frame) {
	return uvc_frame_hardware_buffer_lock_after(frame, -1);
}

static void _uvc_discard_assembled_frame(uvc_stream_handle_t *strmh, const char *reason) {
	if (strmh->frame_format == UVC_FRAME_FORMAT_MJPEG)
		_uvc_diag_mjpeg_drop(strmh, reason);
	_uvc_asm_discard(strmh, strmh->out_slot);
	strmh->got_bytes = 0;
	strmh->frame_start_monotonic_ns = 0;
	strmh->frame_untimed = 0;
	strmh->frame_complete_monotonic_ns = 0;
	strmh->last_scr = 0;
	strmh->pts = 0;
	strmh->bfh_err = 0;
	_uvc_diag_iso_frame_reset(strmh);
	_uvc_mjpeg_scan_reset(strmh);
	strmh->iso_trace_count = 0;
}

struct format_table_entry {
	enum uvc_frame_format format;
	uint8_t abstract_fmt;
	uint8_t guid[16];
	int children_count;
	enum uvc_frame_format *children;
};

struct format_table_entry *_get_format_entry(enum uvc_frame_format format) {
#define ABS_FMT(_fmt, ...) \
    case _fmt: { \
    static enum uvc_frame_format _fmt##_children[] = __VA_ARGS__; \
    static struct format_table_entry _fmt##_entry = { \
      _fmt, 0, {}, ARRAYSIZE(_fmt##_children), _fmt##_children }; \
    return &_fmt##_entry; }

#define FMT(_fmt, ...) \
    case _fmt: { \
    static struct format_table_entry _fmt##_entry = { \
      _fmt, 0, __VA_ARGS__, 0, NULL }; \
    return &_fmt##_entry; }

	switch (format) {
	/* Define new formats here */
	ABS_FMT(UVC_FRAME_FORMAT_ANY,
		{UVC_FRAME_FORMAT_UNCOMPRESSED, UVC_FRAME_FORMAT_COMPRESSED})

	ABS_FMT(UVC_FRAME_FORMAT_UNCOMPRESSED,
		{UVC_FRAME_FORMAT_YUYV, UVC_FRAME_FORMAT_UYVY, UVC_FRAME_FORMAT_GRAY8,
		 UVC_FRAME_FORMAT_BGR, UVC_FRAME_FORMAT_YU12})
	FMT(UVC_FRAME_FORMAT_YUYV,
		{'Y', 'U', 'Y', '2', 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71})
	FMT(UVC_FRAME_FORMAT_UYVY,
		{'U', 'Y', 'V', 'Y', 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71})
	FMT(UVC_FRAME_FORMAT_GRAY8,
		{'Y', '8', '0', '0', 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71})
    FMT(UVC_FRAME_FORMAT_BY8,
    	{'B', 'Y', '8', ' ', 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71})
	FMT(UVC_FRAME_FORMAT_NV12,
		{'N', 'V', '1', '2', 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71})
	FMT(UVC_FRAME_FORMAT_YU12,
		{'Y', 'U', '1', '2', 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71})
	FMT(UVC_FRAME_FORMAT_BGR,
		{'B', 'G', 'R', '3', 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71})
	FMT(UVC_FRAME_FORMAT_P010,
		{'P', '0', '1', '0', 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71})

	ABS_FMT(UVC_FRAME_FORMAT_COMPRESSED,
		{UVC_FRAME_FORMAT_MJPEG, UVC_FRAME_FORMAT_H264})
	FMT(UVC_FRAME_FORMAT_MJPEG,
		{'M', 'J', 'P', 'G'})
	FMT(UVC_FRAME_FORMAT_H264,
		{'H', '2', '6', '4', 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71})

	default:
		return NULL;
	}

#undef ABS_FMT
#undef FMT
}

/* DirectShow MEDIASUBTYPE_RGB24 {e436eb7d-524f-11ce-9f53-0020af0ba770}: what
 * capture devices normally put in guidFormat for packed 24-bit RGB.  It is not
 * a FourCC-derived GUID, so the 'BGR3'/'RGB3' entries never match it.  Bytes
 * on the wire are B, G, R, i.e. our UVC_FRAME_FORMAT_BGR. */
static const uint8_t uvc_guid_mediasubtype_rgb24[16] = {
	0x7d, 0xeb, 0x36, 0xe4, 0x4f, 0x52, 0xce, 0x11,
	0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70
};

static inline int _uvc_guid_is_bgr_alias(const uint8_t guid[16]) {
	return !memcmp(guid, "RGB3", 4)
		|| !memcmp(guid, uvc_guid_mediasubtype_rgb24, 16);
}

static uint8_t _uvc_frame_format_matches_guid(enum uvc_frame_format fmt,
		uint8_t guid[16]) {
	struct format_table_entry *format;
	int child_idx;

	format = _get_format_entry(fmt);
	if (UNLIKELY(!format))
		return 0;

	if (!format->abstract_fmt && !memcmp(guid, format->guid, 16))
		return 1;
	if (!format->abstract_fmt && fmt == UVC_FRAME_FORMAT_H264
			&& !memcmp(guid, format->guid, 4))
		return 1;
	if (!format->abstract_fmt && fmt == UVC_FRAME_FORMAT_YU12
			&& (!memcmp(guid, "I420", 4) || !memcmp(guid, "IYUV", 4)))
		return 1;
	if (!format->abstract_fmt && fmt == UVC_FRAME_FORMAT_BGR
			&& _uvc_guid_is_bgr_alias(guid))
		return 1;

	for (child_idx = 0; child_idx < format->children_count; child_idx++) {
		if (_uvc_frame_format_matches_guid(format->children[child_idx], guid))
			return 1;
	}

	return 0;
}

static enum uvc_frame_format uvc_frame_format_for_guid(uint8_t guid[16]) {
	struct format_table_entry *format;
	enum uvc_frame_format fmt;

	for (fmt = 0; fmt < UVC_FRAME_FORMAT_COUNT; ++fmt) {
		format = _get_format_entry(fmt);
		if (!format || format->abstract_fmt)
			continue;
		if (!memcmp(format->guid, guid, 16))
			return format->format;
		if (format->format == UVC_FRAME_FORMAT_H264 && !memcmp(format->guid, guid, 4))
			return format->format;
	}

	/* Common aliases not always listed with full 16-byte GUIDs in descriptors */
	if (!memcmp(guid, "I420", 4) || !memcmp(guid, "IYUV", 4))
		return UVC_FRAME_FORMAT_YU12;
	if (_uvc_guid_is_bgr_alias(guid))
		return UVC_FRAME_FORMAT_BGR;

	return UVC_FRAME_FORMAT_UNKNOWN;
}

/** @internal
 * Run a streaming control query
 * @param[in] devh UVC device
 * @param[in,out] ctrl Control block
 * @param[in] probe Whether this is a probe query or a commit query
 * @param[in] req Query type
 */
uvc_error_t uvc_query_stream_ctrl(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, uint8_t probe, enum uvc_req_code req) {
	uint8_t buf[48];	// XXX support UVC 1.1 & 1.5
	size_t len;
	uvc_error_t err;

	memset(buf, 0, sizeof(buf));	// bzero(buf, sizeof(buf));	// bzero is deprecated

	const uint16_t bcdUVC = devh->info->ctrl_if.bcdUVC;
	if (bcdUVC >= 0x0150)
		len = 48;
	else if (bcdUVC >= 0x0110)
		len = 34;
	else
		len = 26;
//	LOGI("bcdUVC:%x,req:0x%02x,probe:%d", bcdUVC, req, probe);
	/* prepare for a SET transfer */
	if (req == UVC_SET_CUR) {
		SHORT_TO_SW(ctrl->bmHint, buf);
		buf[2] = ctrl->bFormatIndex;
		buf[3] = ctrl->bFrameIndex;
		INT_TO_DW(ctrl->dwFrameInterval, buf + 4);
		SHORT_TO_SW(ctrl->wKeyFrameRate, buf + 8);
		SHORT_TO_SW(ctrl->wPFrameRate, buf + 10);
		SHORT_TO_SW(ctrl->wCompQuality, buf + 12);
		SHORT_TO_SW(ctrl->wCompWindowSize, buf + 14);
		SHORT_TO_SW(ctrl->wDelay, buf + 16);
		INT_TO_DW(ctrl->dwMaxVideoFrameSize, buf + 18);
		INT_TO_DW(ctrl->dwMaxPayloadTransferSize, buf + 22);

		if (len > 26) {	// len == 34
			// XXX add to support UVC 1.1
			INT_TO_DW(ctrl->dwClockFrequency, buf + 26);
			buf[30] = ctrl->bmFramingInfo;
			buf[31] = ctrl->bPreferedVersion;
			buf[32] = ctrl->bMinVersion;
			buf[33] = ctrl->bMaxVersion;
			if (len == 48) {
				// XXX add to support UVC1.5
				buf[34] = ctrl->bUsage;
				buf[35] = ctrl->bBitDepthLuma;
				buf[36] = ctrl->bmSettings;
				buf[37] = ctrl->bMaxNumberOfRefFramesPlus1;
				SHORT_TO_SW(ctrl->bmRateControlModes, buf + 38);
				LONG_TO_QW(ctrl->bmLayoutPerStream, buf + 40);
			}
		}
	}

	/* do the transfer */
	err = libusb_control_transfer(devh->usb_devh,
			req == UVC_SET_CUR ? 0x21 : 0xA1, req,
			probe ? (UVC_VS_PROBE_CONTROL << 8) : (UVC_VS_COMMIT_CONTROL << 8),
			ctrl->bInterfaceNumber, buf, len, 0);

	if (UNLIKELY(err <= 0)) {
		// when libusb_control_transfer returned error or transfer bytes was zero.
		if (!err) {
			UVC_DEBUG("libusb_control_transfer transfered zero length data");
			err = UVC_ERROR_OTHER;
		}
		return err;
	}
	if (err < len) {
#if !defined(__LP64__)
		LOGE("transfered bytes is smaller than data bytes:%d expected %d", err, len);
#else
		LOGE("transfered bytes is smaller than data bytes:%d expected %ld", err, len);
#endif
		return UVC_ERROR_OTHER;
	}
	/* now decode following a GET transfer */
	if (req != UVC_SET_CUR) {
		ctrl->bmHint = SW_TO_SHORT(buf);
		ctrl->bFormatIndex = buf[2];
		ctrl->bFrameIndex = buf[3];
		ctrl->dwFrameInterval = DW_TO_INT(buf + 4);
		ctrl->wKeyFrameRate = SW_TO_SHORT(buf + 8);
		ctrl->wPFrameRate = SW_TO_SHORT(buf + 10);
		ctrl->wCompQuality = SW_TO_SHORT(buf + 12);
		ctrl->wCompWindowSize = SW_TO_SHORT(buf + 14);
		ctrl->wDelay = SW_TO_SHORT(buf + 16);
		ctrl->dwMaxVideoFrameSize = DW_TO_INT(buf + 18);
		ctrl->dwMaxPayloadTransferSize = DW_TO_INT(buf + 22);

		if (len > 26) {	// len == 34
			// XXX add to support UVC 1.1
			ctrl->dwClockFrequency = DW_TO_INT(buf + 26);
			ctrl->bmFramingInfo = buf[30];
			ctrl->bPreferedVersion = buf[31];
			ctrl->bMinVersion = buf[32];
			ctrl->bMaxVersion = buf[33];
			if (len >= 48) {
				// XXX add to support UVC1.5
				ctrl->bUsage = buf[34];
				ctrl->bBitDepthLuma = buf[35];
				ctrl->bmSettings = buf[36];
				ctrl->bMaxNumberOfRefFramesPlus1 = buf[37];
				ctrl->bmRateControlModes = SW_TO_SHORT(buf + 38);
				ctrl->bmLayoutPerStream = QW_TO_LONG(buf + 40);
			}
		}

		/* fix up block for cameras that fail to set dwMax */
		if (!ctrl->dwMaxVideoFrameSize) {
			LOGW("fix up block for cameras that fail to set dwMax");
			uvc_frame_desc_t *frame_desc = uvc_find_frame_desc(devh,
					ctrl->bFormatIndex, ctrl->bFrameIndex);

			if (frame_desc) {
				ctrl->dwMaxVideoFrameSize = frame_desc->dwMaxVideoFrameBufferSize;
			}
		}
	}

	return UVC_SUCCESS;
}

/** @brief Reconfigure stream with a new stream format.
 * @ingroup streaming
 *
 * This may be executed whether or not the stream is running.
 *
 * @param[in] strmh Stream handle
 * @param[in] ctrl Control block, processed using {uvc_probe_stream_ctrl} or
 *             {uvc_get_stream_ctrl_format_size}
 */
uvc_error_t uvc_stream_ctrl(uvc_stream_handle_t *strmh, uvc_stream_ctrl_t *ctrl) {
	uvc_error_t ret;

	if (UNLIKELY(strmh->stream_if->bInterfaceNumber != ctrl->bInterfaceNumber))
		return UVC_ERROR_INVALID_PARAM;

	/* @todo Allow the stream to be modified without restarting the stream */
	if (UNLIKELY(_uvc_is_running(strmh)))
		return UVC_ERROR_BUSY;

	ret = uvc_query_stream_ctrl(strmh->devh, ctrl, 0, UVC_SET_CUR);	// commit query
	if (UNLIKELY(ret != UVC_SUCCESS))
		return ret;

	strmh->cur_ctrl = *ctrl;
	return UVC_SUCCESS;
}

/** @internal
 * @brief Find the descriptor for a specific frame configuration
 * @param stream_if Stream interface
 * @param format_id Index of format class descriptor
 * @param frame_id Index of frame descriptor
 */
static uvc_frame_desc_t *_uvc_find_frame_desc_stream_if(
		uvc_streaming_interface_t *stream_if, uint16_t format_id,
		uint16_t frame_id) {

	uvc_format_desc_t *format = NULL;
	uvc_frame_desc_t *frame = NULL;

	DL_FOREACH(stream_if->format_descs, format)
	{
		if (format->bFormatIndex == format_id) {
			DL_FOREACH(format->frame_descs, frame)
			{
				if (frame->bFrameIndex == frame_id)
					return frame;
			}
		}
	}

	return NULL ;
}

uvc_error_t uvc_get_frame_desc(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, uvc_frame_desc_t **desc) {

	*desc = uvc_find_frame_desc(devh, ctrl->bFormatIndex, ctrl->bFrameIndex);
	return *desc ? UVC_SUCCESS : UVC_ERROR_INVALID_PARAM;
}

uvc_frame_desc_t *uvc_find_frame_desc_stream(uvc_stream_handle_t *strmh,
		uint16_t format_id, uint16_t frame_id) {
	return _uvc_find_frame_desc_stream_if(strmh->stream_if, format_id, frame_id);
}

/** @internal
 * @brief Find the descriptor for a specific frame configuration
 * @param devh UVC device
 * @param format_id Index of format class descriptor
 * @param frame_id Index of frame descriptor
 */
uvc_frame_desc_t *uvc_find_frame_desc(uvc_device_handle_t *devh,
		uint16_t format_id, uint16_t frame_id) {

	uvc_streaming_interface_t *stream_if;
	uvc_frame_desc_t *frame;

	DL_FOREACH(devh->info->stream_ifs, stream_if)
	{
		frame = _uvc_find_frame_desc_stream_if(stream_if, format_id, frame_id);
		if (frame)
			return frame;
	}

	return NULL;
}

static void _uvc_print_streaming_interface_one(uvc_streaming_interface_t *stream_if) {
//	struct uvc_device_info *parent;
//	struct uvc_streaming_interface *prev, *next;
	MARK("bInterfaceNumber:%d", stream_if->bInterfaceNumber);
	uvc_print_format_desc_one(stream_if->format_descs, NULL);
	MARK("bEndpointAddress:%d", stream_if->bEndpointAddress);
	MARK("bTerminalLink:%d", stream_if->bTerminalLink);
}

static uvc_error_t _prepare_stream_ctrl(uvc_device_handle_t *devh, uvc_stream_ctrl_t *ctrl) {
	// XXX some camera may need to call uvc_query_stream_ctrl with UVC_GET_CUR/UVC_GET_MAX/UVC_GET_MIN
	// before negotiation otherwise stream stall. added by saki
	uvc_error_t result = uvc_query_stream_ctrl(devh, ctrl, 1, UVC_GET_CUR);	// probe query
	if (LIKELY(!result)) {
		result = uvc_query_stream_ctrl(devh, ctrl, 1, UVC_GET_MIN);			// probe query
		if (LIKELY(!result)) {
			result = uvc_query_stream_ctrl(devh, ctrl, 1, UVC_GET_MAX);		// probe query
			if (UNLIKELY(result))
				LOGE("uvc_query_stream_ctrl:UVC_GET_MAX:err=%d", result);	// XXX 最大値の方を後で取得しないとだめ
		} else {
			LOGE("uvc_query_stream_ctrl:UVC_GET_MIN:err=%d", result);
		}
	} else {
		LOGE("uvc_query_stream_ctrl:UVC_GET_CUR:err=%d", result);
	}
	return result;
}

static uvc_error_t _uvc_get_stream_ctrl_format(uvc_device_handle_t *devh,
	uvc_streaming_interface_t *stream_if, uvc_stream_ctrl_t *ctrl, uvc_format_desc_t *format,
	const int width, const int height,
	const int min_fps, const int max_fps) {

	ENTER();

	int i;
	uvc_frame_desc_t *frame;

	ctrl->bInterfaceNumber = stream_if->bInterfaceNumber;
	uvc_error_t result = uvc_claim_if(devh, ctrl->bInterfaceNumber);
	if (UNLIKELY(result)) {
		LOGE("uvc_claim_if:err=%d", result);
		goto fail;
	}
	for (i = 0; i < 2; i++) {
		result = _prepare_stream_ctrl(devh, ctrl);
	}
	if (UNLIKELY(result)) {
		LOGE("_prepare_stream_ctrl:err=%d", result);
		goto fail;
	}
	DL_FOREACH(format->frame_descs, frame)
	{
		if (frame->wWidth != width || frame->wHeight != height)
			continue;

		uint32_t *interval;

		if (frame->intervals) {
			for (interval = frame->intervals; *interval; ++interval) {
				if (UNLIKELY(!(*interval))) continue;
				uint32_t it = 10000000 / *interval;
				LOGV("it:%d", it);
				if ((it >= (uint32_t) min_fps) && (it <= (uint32_t) max_fps)) {
					ctrl->bmHint = (1 << 0); /* don't negotiate interval */
					ctrl->bFormatIndex = format->bFormatIndex;
					ctrl->bFrameIndex = frame->bFrameIndex;
					ctrl->dwFrameInterval = *interval;

					goto found;
				}
			}
		} else {
			int32_t fps;
			for (fps = max_fps; fps >= min_fps; fps--) {
				if (UNLIKELY(!fps)) continue;
				uint32_t interval_100ns = 10000000 / fps;
				LOGV("fps:%d", fps);
				if (interval_100ns < frame->dwMinFrameInterval
						|| interval_100ns > frame->dwMaxFrameInterval)
					continue;
				/* In range.  It should also sit on the device's step grid.  A
				 * step of 0 describes no grid (and cannot be divided by): take
				 * the interval as asked and let the probe that follows report
				 * what the device actually settles on. */
				const uint32_t interval_offset = interval_100ns - frame->dwMinFrameInterval;
				const int on_grid = !frame->dwFrameIntervalStep
					|| !(interval_offset % frame->dwFrameIntervalStep);
				if (on_grid) {
					ctrl->bmHint = (1 << 0); /* don't negotiate interval */
					ctrl->bFormatIndex = format->bFormatIndex;
					ctrl->bFrameIndex = frame->bFrameIndex;
					ctrl->dwFrameInterval = interval_100ns;

					goto found;
				}
			}
		}
	}
	result = UVC_ERROR_INVALID_MODE;
fail:
	uvc_release_if(devh, ctrl->bInterfaceNumber);
	RETURN(result, uvc_error_t);

found:
	RETURN(UVC_SUCCESS, uvc_error_t);
}

/** Get a negotiated streaming control block for some common parameters.
 * @ingroup streaming
 *
 * @param[in] devh Device handle
 * @param[in,out] ctrl Control block
 * @param[in] cf Type of streaming format
 * @param[in] width Desired frame width
 * @param[in] height Desired frame height
 * @param[in] fps Frame rate, frames per second
 */
uvc_error_t uvc_get_stream_ctrl_format_size(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, enum uvc_frame_format cf, int width, int height, int fps) {

	return uvc_get_stream_ctrl_format_size_fps(devh, ctrl, cf, width, height, fps, fps);
}

/** Get a negotiated streaming control block for some common parameters.
 * @ingroup streaming
 *
 * @param[in] devh Device handle
 * @param[in,out] ctrl Control block
 * @param[in] cf Type of streaming format
 * @param[in] width Desired frame width
 * @param[in] height Desired frame height
 * @param[in] min_fps Frame rate, minimum frames per second, this value is included
 * @param[in] max_fps Frame rate, maximum frames per second, this value is included
 */
uvc_error_t uvc_get_stream_ctrl_format_size_fps(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, enum uvc_frame_format cf, int width,
		int height, int min_fps, int max_fps) {

	ENTER();

	uvc_streaming_interface_t *stream_if;
	uvc_error_t result;

	memset(ctrl, 0, sizeof(*ctrl));	// XXX add
	/* find a matching frame descriptor and interval */
	uvc_format_desc_t *format;
	DL_FOREACH(devh->info->stream_ifs, stream_if)
	{
		DL_FOREACH(stream_if->format_descs, format)
		{
			if (!_uvc_frame_format_matches_guid(cf, format->guidFormat))
				continue;

			result = _uvc_get_stream_ctrl_format(devh, stream_if, ctrl, format, width, height, min_fps, max_fps);
			if (!result) {	// UVC_SUCCESS
				goto found;
			}
		}
	}

	RETURN(UVC_ERROR_INVALID_MODE, uvc_error_t);

found:
	RETURN(uvc_probe_stream_ctrl(devh, ctrl), uvc_error_t);
}

/** @internal
 * Negotiate streaming parameters with the device
 *
 * @param[in] devh UVC device
 * @param[in,out] ctrl Control block
 */
uvc_error_t uvc_probe_stream_ctrl(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl) {
	uvc_error_t err;

	err = uvc_claim_if(devh, ctrl->bInterfaceNumber);
	if (UNLIKELY(err)) {
		LOGE("uvc_claim_if:err=%d", err);
		return err;
	}

	err = uvc_query_stream_ctrl(devh, ctrl, 1, UVC_SET_CUR);	// probe query
	if (UNLIKELY(err)) {
		LOGE("uvc_query_stream_ctrl(UVC_SET_CUR):err=%d", err);
		return err;
	}

	err = uvc_query_stream_ctrl(devh, ctrl, 1, UVC_GET_CUR);	// probe query ここでエラーが返ってくる
	if (UNLIKELY(err)) {
		LOGE("uvc_query_stream_ctrl(UVC_GET_CUR):err=%d", err);
		return err;
	}

	return UVC_SUCCESS;
}

/** @internal
 * @brief Swap the working buffer with the presented buffer and notify consumers
 */
void _uvc_swap_buffers(uvc_stream_handle_t *strmh, const char *reason) {
	uint32_t next_out_slot;
	int offer = 0, taken = 0;

	if (UNLIKELY(!_uvc_mjpeg_payload_has_markers(strmh))) {
		_uvc_discard_assembled_frame(strmh, reason);
		return;
	}

	_uvc_diag_first_swap(strmh);
	_uvc_diag_mjpeg_publish(strmh, reason);

	pthread_mutex_lock(&strmh->cb_mutex);
	{
		strmh->hold_bfh_err = strmh->bfh_err;	// XXX
		strmh->hold_bytes = strmh->got_bytes;
		/* Timestamp when the full frame payload was received.  MJPEG devices
		 * may omit EOF and only publish on the next FID flip, so prefer the
		 * EOI append time when available instead of the later publish time. */
		strmh->hold_start_monotonic_ns = strmh->frame_complete_monotonic_ns
			? strmh->frame_complete_monotonic_ns : uvc_diag_now_ns();
		if (strmh->frame_start_monotonic_ns && !strmh->frame_untimed) {
			strmh->hold_first_data_monotonic_ns = strmh->frame_start_monotonic_ns;
			strmh->hold_last_data_monotonic_ns = strmh->frame_last_data_monotonic_ns;
			strmh->hold_publish_monotonic_ns = uvc_diag_now_ns();
		} else {
			strmh->hold_first_data_monotonic_ns = 0;
			strmh->hold_last_data_monotonic_ns = 0;
			strmh->hold_publish_monotonic_ns = 0;
		}
		strmh->hold_xfer_wait_max_ns = strmh->frame_xfer_wait_max_ns;
		strmh->hold_slot = strmh->out_slot;
		strmh->holdbuf = strmh->frame_pool[strmh->hold_slot];
		/* Publish-time fingerprint; consumers compare before reading. */
#if UVC_FRAME_INTEGRITY_CHECK
		strmh->hold_sample_hash = uvc_frame_sample_hash(strmh->holdbuf, strmh->got_bytes);
#else
		strmh->hold_sample_hash = 0;	/* not recorded */
#endif
		strmh->hold_iso_trace_count = strmh->iso_trace_count;
		memcpy(strmh->hold_iso_trace_len, strmh->iso_trace_len,
			(size_t)strmh->iso_trace_count * sizeof(strmh->iso_trace_len[0]));
		memcpy(strmh->hold_iso_trace_flags, strmh->iso_trace_flags,
			(size_t)strmh->iso_trace_count * sizeof(strmh->iso_trace_flags[0]));
		strmh->hold_last_scr = strmh->last_scr;
		strmh->hold_pts = strmh->pts;
		strmh->hold_seq = strmh->seq;
		strmh->hold_asm_gen = strmh->asm_open ? strmh->asm_gen : 0;

		/* Offer the frame to the USB-thread publish callback.  The sequence
		 * is claimed before the lock is dropped so the callback thread, if
		 * something else wakes it, does not deliver the same frame; the claim
		 * is withdrawn below when the callback declines. */
		if (strmh->publish_cb && !strmh->hold_bfh_err) {
			_uvc_populate_frame_into(strmh, &strmh->publish_frame);
			strmh->consumed_seq = strmh->hold_seq;
			strmh->consumed_valid = 1;
			offer = 1;
		}

		if (_uvc_frame_pick_out_slot_locked(strmh, &next_out_slot)) {
			strmh->out_slot = (uint8_t)next_out_slot;
			strmh->outbuf = strmh->frame_pool[strmh->out_slot];
		} else {
			/* No free producer slot (all retained by consumers): drop until one is released. */
			strmh->outbuf = NULL;
			strmh->bfh_err |= UVC_STREAM_ERR;
		}
	}
	pthread_mutex_unlock(&strmh->cb_mutex);

	if (strmh->asm_open) {
		/* A frame carrying the error bit is "published" only to be skipped by
		 * its consumers: for anyone decoding ahead that is a discard. */
		if (strmh->hold_bfh_err)
			_uvc_asm_discard(strmh, strmh->hold_slot);
		strmh->asm_open = 0;
	}

	if (offer) {
		taken = strmh->publish_cb(&strmh->publish_frame, strmh->usb_cb_user_ptr) != 0;
		uvc_frame_release(&strmh->publish_frame);
		strmh->publish_frame.library_frame_owner = NULL;
		strmh->publish_frame.library_hardware_buffer = NULL;
		strmh->publish_frame.library_hardware_buffer_stride = 0;
		strmh->publish_frame.library_hardware_buffer_id = 0;
		if (!taken) {
			pthread_mutex_lock(&strmh->cb_mutex);
			strmh->consumed_valid = 0;
			pthread_mutex_unlock(&strmh->cb_mutex);
		}
	}
	/* Signal after unlock: bionic has no wait morphing, so a waiter woken
	 * while the mutex is still held just blocks on it again (two context
	 * switches instead of one).  A frame the publish callback took needs no
	 * wake-up at all: that hop is what the callback exists to remove. */
	if (!taken)
		pthread_cond_broadcast(&strmh->cb_cond);

	strmh->seq++;
	strmh->got_bytes = 0;
	strmh->frame_start_monotonic_ns = 0;
	strmh->frame_untimed = 0;
	strmh->frame_complete_monotonic_ns = 0;
	strmh->last_scr = 0;
	strmh->pts = 0;
	strmh->bfh_err = 0;	// XXX
	_uvc_diag_iso_frame_reset(strmh);
	_uvc_mjpeg_scan_reset(strmh);
	strmh->iso_trace_count = 0;
}

/* Unified transfer-slot cleanup:
 * - transfer_bufs[i] is the canonical owner of heap payload memory.
 * - transfer->buffer usually aliases transfer_bufs[i], but may be set independently.
 * Always null slot pointers after cleanup to prevent stale ownership state. */
static void _uvc_release_transfer_slot(uvc_stream_handle_t *strmh, int transfer_id) {
	struct libusb_transfer *transfer;
	uint8_t *buffer;

	if (UNLIKELY(transfer_id < 0 || transfer_id >= LIBUVC_MAX_TRANSFER_BUFS))
		return;

	transfer = strmh->transfers[transfer_id];
	buffer = strmh->transfer_bufs[transfer_id];
	if (!buffer && transfer) {
		buffer = transfer->buffer;
	}

	if (buffer) {
		free(buffer);
	}
	strmh->transfer_bufs[transfer_id] = NULL;

	if (transfer) {
		/* Avoid dangling pointer inside libusb transfer before free. */
		transfer->buffer = NULL;
		libusb_free_transfer(transfer);
	}
	strmh->transfers[transfer_id] = NULL;
}

static void _uvc_delete_transfer(struct libusb_transfer *transfer) {
	ENTER();

//	MARK("");
	uvc_stream_handle_t *strmh = transfer->user_data;
	if (UNLIKELY(!strmh)) EXIT();		// XXX
	int i;

	pthread_mutex_lock(&strmh->cb_mutex);	// XXX crash while calling uvc_stop_streaming
	{
		// Mark transfer as deleted.
		for (i = 0; i < LIBUVC_MAX_TRANSFER_BUFS; i++) {
			if (strmh->transfers[i] == transfer) {
				libusb_cancel_transfer(strmh->transfers[i]);	// XXX 20141112追加
				UVC_DEBUG("Freeing transfer %d (%p)", i, transfer);
				_uvc_release_transfer_slot(strmh, i);
				break;
			}
		}
		if (UNLIKELY(i == LIBUVC_MAX_TRANSFER_BUFS)) {
			UVC_DEBUG("transfer %p not found; not freeing!", transfer);
		}

		pthread_cond_broadcast(&strmh->cb_cond);
	}
	pthread_mutex_unlock(&strmh->cb_mutex);
	EXIT();
}

static void _uvc_release_stalled_transfers_locked(uvc_stream_handle_t *strmh) {
	int i;

	for (i = 0; i < LIBUVC_MAX_TRANSFER_BUFS; i++) {
		if (strmh->stalled_transfer_slots[i]) {
			strmh->stalled_transfer_slots[i] = 0;
			_uvc_release_transfer_slot(strmh, i);
		}
	}
	strmh->pending_clear_halt_ep = 0;
	pthread_cond_broadcast(&strmh->cb_cond);
}

static int _uvc_find_transfer_id(uvc_stream_handle_t *strmh,
		struct libusb_transfer *transfer) {
	int i;

	for (i = 0; i < LIBUVC_MAX_TRANSFER_BUFS; i++) {
		if (strmh->transfers[i] == transfer)
			return i;
	}
	return -1;
}

/* Park a stalled transfer until the recovery thread has cleared the halt.
 * Returns 0 when there is no recovery thread left to take it: that thread exits
 * as soon as a stop begins, so a stall reported later would stay parked forever
 * and uvc_stream_stop() would never finish waiting.  The caller deletes it then.
 * Once parked, the transfer belongs to the recovery thread, which may free it at
 * any moment: do not touch it again. */
static int _uvc_mark_stalled_transfer(uvc_stream_handle_t *strmh,
		struct libusb_transfer *transfer) {
	int transfer_id;
	int parked = 0;

	pthread_mutex_lock(&strmh->cb_mutex);
	{
		transfer_id = _uvc_find_transfer_id(strmh, transfer);
		/* Same condition, under the same lock, as the recovery thread's exit. */
		if (LIKELY(transfer_id >= 0 && _uvc_is_running(strmh)
				&& !strmh->stall_recovery_stop)) {
			strmh->stalled_transfer_slots[transfer_id] = 1;
			strmh->pending_clear_halt_ep = transfer->endpoint;
			parked = 1;
			pthread_cond_broadcast(&strmh->cb_cond);
		}
	}
	pthread_mutex_unlock(&strmh->cb_mutex);
	return parked;
}

/* Resubmit from the completion callback, or delete the transfer if that fails.
 *
 * The caller has seen `running` set, but uvc_stream_stop() may clear it and
 * cancel every transfer before this submit goes in.  This one was not in flight
 * at that point, so its cancel did nothing, and stream transfers have no timeout:
 * the stop would wait until the device happened to send more data, or forever.
 * Looking at `running` again afterwards closes that gap without a lock: libusb
 * takes the transfer's own lock to submit and to cancel, so either the stop's
 * cancel came later and caught it, or `running` is already seen cleared here.
 * The transfer cannot complete in the meantime, as completions are delivered on
 * the thread running this callback. */
static void _uvc_resubmit_transfer(uvc_stream_handle_t *strmh,
		struct libusb_transfer *transfer) {
	if (UNLIKELY(libusb_submit_transfer(transfer) != LIBUSB_SUCCESS))
		_uvc_delete_transfer(transfer);
	else if (UNLIKELY(!_uvc_is_running(strmh)))
		libusb_cancel_transfer(transfer);
}

#define UVC_ISO_PENDING_COMPLETE 1
#define UVC_ISO_PENDING_GAP 2
#define UVC_ISO_PENDING_STOP 3

static void _uvc_discard_iso_transfer_gap(uvc_stream_handle_t *strmh,
		struct libusb_transfer *transfer, const char *reason) {
	if (LIKELY(!transfer || !transfer->num_iso_packets || !strmh->got_bytes))
		return;

	/* A failed ISO transfer means one or more service intervals were not
	 * represented in the payload stream. Keeping already assembled bytes lets
	 * the next FID/EOF publish a truncated MJPEG that may still decode with
	 * damaged lower bands. Drop now and wait for the next complete JPEG. */
	_uvc_discard_assembled_frame(strmh, reason);
}

/** @internal
 * @brief Whether to timestamp transfers and frames (the frame timeline).
 *
 * As the application asked (uvc_set_frame_timeline_enabled), unless forced:
 *   adb shell setprop debug.consolation.frame_timeline 1    on regardless
 *   adb shell setprop debug.consolation.frame_timeline 0    off regardless
 * The first to measure without whatever makes the application ask for it,
 * the second to measure what the timestamps themselves cost.  Read when a
 * stream starts and whenever the application asks.
 */
static uint8_t _uvc_timeline_enabled(const uvc_device_handle_t *devh) {
#ifdef __ANDROID__
	char value[PROP_VALUE_MAX] = {0};

	if (__system_property_get("debug.consolation.frame_timeline", value) > 0
			&& value[0])
		return value[0] != '0';
#endif
	return devh && devh->frame_timeline_requested;
}

void uvc_set_frame_timeline_enabled(uvc_device_handle_t *devh, int enabled) {
	uvc_stream_handle_t *strmh;

	if (UNLIKELY(!devh))
		return;
	devh->frame_timeline_requested = enabled ? 1 : 0;
	/* Read by the USB thread once per transfer: a plain byte will do. */
	strmh = devh->streams;
	if (strmh)
		strmh->timeline_enabled = _uvc_timeline_enabled(devh);
}

static void _uvc_drain_ordered_iso_transfers(uvc_stream_handle_t *strmh,
		uint64_t now_ns) {
	uint32_t guard = 0;

	while (strmh->num_transfer_bufs && guard++ < strmh->num_transfer_bufs) {
		const uint32_t transfer_id = strmh->next_iso_transfer_id;
		struct libusb_transfer *ready = strmh->transfers[transfer_id];
		uint8_t pending;
		int resubmit;

		if (UNLIKELY(!ready)) {
			/* Slot was deleted (submit failure / stop).  A deleted slot never
			 * becomes pending again, so waiting on it would stall the ordered
			 * drain forever and freeze the stream once every other transfer
			 * had completed once.  Skip it and keep draining behind it. */
			strmh->iso_transfer_pending[transfer_id] = 0;
			strmh->next_iso_transfer_id =
				(transfer_id + 1) % strmh->num_transfer_bufs;
			continue;
		}

		pending = strmh->iso_transfer_pending[transfer_id];
		if (!pending)
			break;
		resubmit = pending != UVC_ISO_PENDING_STOP;

		strmh->iso_transfer_pending[transfer_id] = 0;
		strmh->next_iso_transfer_id =
			(transfer_id + 1) % strmh->num_transfer_bufs;

		if (pending == UVC_ISO_PENDING_COMPLETE) {
			_uvc_diag_first_xfer_completed(strmh, ready);
			_uvc_stream_try_acquire_outbuf(strmh);
			strmh->xfer_monotonic_ns =
				strmh->iso_transfer_done_monotonic_ns[transfer_id];
			strmh->xfer_wait_ns = now_ns > strmh->xfer_monotonic_ns
				? now_ns - strmh->xfer_monotonic_ns : 0;
			_uvc_process_payload_iso(strmh, ready);
		} else {
			_uvc_discard_iso_transfer_gap(strmh, ready,
				pending == UVC_ISO_PENDING_STOP
					? "iso-transfer-stop" : "iso-transfer-gap");
		}

		if (LIKELY(_uvc_is_running(strmh) && resubmit)) {
			_uvc_resubmit_transfer(strmh, ready);
		} else {
			_uvc_delete_transfer(ready);
		}
	}
}

static void _uvc_queue_ordered_iso_transfer(uvc_stream_handle_t *strmh,
		struct libusb_transfer *transfer, uint8_t pending, uint64_t now_ns) {
	int transfer_id = _uvc_find_transfer_id(strmh, transfer);

	if (UNLIKELY(transfer_id < 0)) {
		_uvc_delete_transfer(transfer);
		return;
	}

	strmh->iso_transfer_pending[transfer_id] = pending;
	strmh->iso_transfer_done_monotonic_ns[transfer_id] = now_ns;
	_uvc_drain_ordered_iso_transfers(strmh, now_ns);
}

void _uvc_free_transfer(uvc_stream_handle_t *strmh, int transfer_id) {
	_uvc_release_transfer_slot(strmh, transfer_id);
}

/* Keep early returns in the dispatcher inside the callback lifetime. */
static void _uvc_dispatch_transfer(uvc_stream_handle_t *strmh,
		struct libusb_transfer *transfer, uint64_t now_ns) {
	int resubmit = 1;
	int stalled = 0;

#ifndef NDEBUG
	static int cnt = 0;
	if UNLIKELY((++cnt % 1000) == 0)
		MARK("cnt=%d", cnt);
#endif
	switch (transfer->status) {
	case LIBUSB_TRANSFER_COMPLETED:
		if (transfer->num_iso_packets) {
			_uvc_queue_ordered_iso_transfer(strmh, transfer,
				UVC_ISO_PENDING_COMPLETE, now_ns);
			return;
		}
		strmh->xfer_monotonic_ns = now_ns;
		strmh->xfer_wait_ns = 0;
		_uvc_diag_first_xfer_completed(strmh, transfer);
		_uvc_stream_try_acquire_outbuf(strmh);
		/* Bulk mode: a payload is one transfer or a run of them. */
		_uvc_process_bulk_transfer(strmh, transfer->buffer,
			(size_t)transfer->actual_length, (size_t)transfer->length);
	    break;
	case LIBUSB_TRANSFER_NO_DEVICE:
		/* The device is gone.  Clearing `running` stops resubmission and lets
		 * the worker threads wind down; the teardown itself still happens in
		 * uvc_stream_stop(), which keys off `started`, not `running`. */
		strmh->device_gone = 1;
		if (transfer->num_iso_packets) {
			_uvc_set_running(strmh, 0);
			_uvc_queue_ordered_iso_transfer(strmh, transfer,
				UVC_ISO_PENDING_STOP, now_ns);
			return;
		}
		_uvc_discard_iso_transfer_gap(strmh, transfer, "iso-no-device");
		_uvc_set_running(strmh, 0);	// this needs for unexpected disconnect of cable otherwise hangup
		// pass through to following lines
	case LIBUSB_TRANSFER_CANCELLED:
	case LIBUSB_TRANSFER_ERROR:
		if (transfer->num_iso_packets) {
			_uvc_queue_ordered_iso_transfer(strmh, transfer,
				UVC_ISO_PENDING_STOP, now_ns);
			return;
		}
		_uvc_discard_iso_transfer_gap(strmh, transfer, "iso-transfer-error");
		UVC_DEBUG("not retrying transfer, status = %d", transfer->status);
//		MARK("not retrying transfer, status = %d", transfer->status);
//		_uvc_delete_transfer(transfer);
		resubmit = 0;
		if (transfer->status != LIBUSB_TRANSFER_CANCELLED)
			_uvc_diag_first_xfer_issue(strmh, transfer);
		break;
	case LIBUSB_TRANSFER_TIMED_OUT:
		if (transfer->num_iso_packets) {
			_uvc_diag_first_xfer_issue(strmh, transfer);
			_uvc_queue_ordered_iso_transfer(strmh, transfer,
				UVC_ISO_PENDING_GAP, now_ns);
			return;
		}
		_uvc_discard_iso_transfer_gap(strmh, transfer, "iso-transfer-timeout");
		_uvc_diag_bulk_timeout_before_payload(strmh, transfer);
		_uvc_diag_first_xfer_issue(strmh, transfer);
		UVC_DEBUG("retrying transfer, status = %d", transfer->status);
		break;
	case LIBUSB_TRANSFER_STALL:
		if (transfer->num_iso_packets) {
			_uvc_diag_first_xfer_issue(strmh, transfer);
			_uvc_queue_ordered_iso_transfer(strmh, transfer,
				UVC_ISO_PENDING_STOP, now_ns);
			return;
		}
		_uvc_discard_iso_transfer_gap(strmh, transfer, "iso-transfer-stall");
		_uvc_diag_first_xfer_issue(strmh, transfer);
		UVC_DEBUG("deferring halt-clear for stalled transfer, status = %d", transfer->status);
		resubmit = 0;
		stalled = 1;
		break;
	case LIBUSB_TRANSFER_OVERFLOW:
		if (transfer->num_iso_packets) {
			_uvc_diag_first_xfer_issue(strmh, transfer);
			_uvc_queue_ordered_iso_transfer(strmh, transfer,
				UVC_ISO_PENDING_GAP, now_ns);
			return;
		}
		_uvc_discard_iso_transfer_gap(strmh, transfer, "iso-transfer-overflow");
		_uvc_diag_first_xfer_issue(strmh, transfer);
		UVC_DEBUG("retrying transfer, status = %d", transfer->status);
		break;
	}

	/* Only bulk transfers get here with a status other than completed. */
	if (UNLIKELY(transfer->status != LIBUSB_TRANSFER_COMPLETED))
		_uvc_bulk_transfer_failed(strmh, transfer);

	if (LIKELY(_uvc_is_running(strmh) && resubmit)) {
		_uvc_resubmit_transfer(strmh, transfer);
	} else if (!stalled || !_uvc_mark_stalled_transfer(strmh, transfer)) {
		// XXX delete non-reusing transfer
		// real implementation of deleting transfer moves to _uvc_delete_transfer
		_uvc_delete_transfer(transfer);
	}
}

/* libusb serializes event dispatch. A single callback normally changes the
 * count from 0 to 1 and back, without taking cb_mutex. Stop sets the high
 * bit under cb_mutex so the last callback must signal before stop can free
 * the stream. A callback that drops the count first never touches strmh again. */
#define UVC_CALLBACK_STOPPING (1u << 31)

void _uvc_stream_callback(struct libusb_transfer *transfer) {
	if (UNLIKELY(!transfer || !transfer->user_data))
		return;
	uvc_stream_handle_t *strmh = transfer->user_data;
	const uint64_t now_ns = strmh->timeline_enabled ? uvc_diag_now_ns() : 0;

	/* The slot pins strmh until entry. The ISO drain can delete the final
	 * slot and still access strmh, so keep the reference across dispatch. */
	__atomic_fetch_add(&strmh->active_callbacks, 1u, __ATOMIC_RELAXED);
	_uvc_dispatch_transfer(strmh, transfer, now_ns);

	unsigned int expected = 1;
	if (__atomic_compare_exchange_n(&strmh->active_callbacks, &expected, 0u,
			0, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
		return;

	/* Stop or overlapping callbacks. Decrement and wake under the same lock
	 * as the wait predicate. The transfer itself may already be gone. */
	pthread_mutex_lock(&strmh->cb_mutex);
	if (__atomic_sub_fetch(&strmh->active_callbacks, 1u, __ATOMIC_RELEASE)
			== UVC_CALLBACK_STOPPING)
		pthread_cond_broadcast(&strmh->cb_cond);
	pthread_mutex_unlock(&strmh->cb_mutex);
}

static void *_uvc_stall_recovery_caller(void *arg) {
	uvc_stream_handle_t *strmh = (uvc_stream_handle_t *)arg;
	uint8_t endpoint;
	int i;

	for (;;) {
		pthread_mutex_lock(&strmh->cb_mutex);
		{
			while (_uvc_is_running(strmh) && !strmh->stall_recovery_stop
					&& !strmh->pending_clear_halt_ep) {
				pthread_cond_wait(&strmh->cb_cond, &strmh->cb_mutex);
			}

			if (UNLIKELY(!_uvc_is_running(strmh) || strmh->stall_recovery_stop)) {
				_uvc_release_stalled_transfers_locked(strmh);
				pthread_mutex_unlock(&strmh->cb_mutex);
				break;
			}

			endpoint = strmh->pending_clear_halt_ep;
		}
		pthread_mutex_unlock(&strmh->cb_mutex);

		UVC_DEBUG("clearing halted stream endpoint 0x%02x", endpoint);
		if (UNLIKELY(libusb_clear_halt(strmh->devh->usb_devh, endpoint) != LIBUSB_SUCCESS)) {
			UVC_DEBUG("libusb_clear_halt failed for endpoint 0x%02x", endpoint);
		}

		pthread_mutex_lock(&strmh->cb_mutex);
		{
			if (LIKELY(_uvc_is_running(strmh) && !strmh->stall_recovery_stop)) {
				for (i = 0; i < LIBUVC_MAX_TRANSFER_BUFS; i++) {
					if (strmh->stalled_transfer_slots[i] && strmh->transfers[i]) {
						if (UNLIKELY(libusb_submit_transfer(strmh->transfers[i])
								!= LIBUSB_SUCCESS)) {
							UVC_DEBUG("resubmit after halt-clear failed");
							_uvc_release_transfer_slot(strmh, i);
						}
						strmh->stalled_transfer_slots[i] = 0;
					}
				}
				strmh->pending_clear_halt_ep = 0;
			} else {
				_uvc_release_stalled_transfers_locked(strmh);
			}
			pthread_cond_broadcast(&strmh->cb_cond);
		}
		pthread_mutex_unlock(&strmh->cb_mutex);
	}

	return NULL;
}

/** Begin streaming video from the camera into the callback function.
 * @ingroup streaming
 *
 * @param devh UVC device
 * @param ctrl Control block, processed using {uvc_probe_stream_ctrl} or
 *             {uvc_get_stream_ctrl_format_size}
 * @param cb   User callback function. See {uvc_frame_callback_t} for restrictions.
 * @param flags Stream setup flags, currently undefined. Set this to zero. The lower bit
 * is reserved for backward compatibility.
 */
uvc_error_t uvc_start_streaming(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, uvc_frame_callback_t *cb, void *user_ptr,
		uint8_t flags) {
	return uvc_start_streaming_bandwidth(devh, ctrl, cb, user_ptr, 0, flags);
}

/** Begin streaming video from the camera into the callback function.
 * @ingroup streaming
 *
 * @param devh UVC device
 * @param ctrl Control block, processed using {uvc_probe_stream_ctrl} or
 *             {uvc_get_stream_ctrl_format_size}
 * @param cb   User callback function. See {uvc_frame_callback_t} for restrictions.
 * @param bandwidth_factor [0.0f, 1.0f]
 * @param flags Stream setup flags, currently undefined. Set this to zero. The lower bit
 * is reserved for backward compatibility.
 */
uvc_error_t uvc_start_streaming_bandwidth(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, uvc_frame_callback_t *cb, void *user_ptr,
		float bandwidth_factor,
		uint8_t flags) {
	uvc_error_t ret;
	uvc_stream_handle_t *strmh;
	const uint64_t t_start = uvc_diag_now_ns();

	const uint64_t t_open_ctrl = uvc_diag_now_ns();
	ret = uvc_stream_open_ctrl(devh, &strmh, ctrl);
	LOGI("startup-diag:libuvc uvc_stream_open_ctrl %llu ms ret=%d",
		(unsigned long long)((uvc_diag_now_ns() - t_open_ctrl) / 1000000ULL), ret);
	if (UNLIKELY(ret != UVC_SUCCESS))
		return ret;

	const uint64_t t_stream_start = uvc_diag_now_ns();
	ret = uvc_stream_start_bandwidth(strmh, cb, user_ptr, bandwidth_factor, flags);
	LOGI("startup-diag:libuvc uvc_stream_start_bandwidth %llu ms ret=%d",
		(unsigned long long)((uvc_diag_now_ns() - t_stream_start) / 1000000ULL), ret);
	if (UNLIKELY(ret != UVC_SUCCESS)) {
		uvc_stream_close(strmh);
		return ret;
	}

	LOGI("startup-diag:libuvc uvc_start_streaming_bandwidth total %llu ms",
		(unsigned long long)((uvc_diag_now_ns() - t_start) / 1000000ULL));
	return UVC_SUCCESS;
}

/** Begin streaming video from the camera into the callback function.
 * @ingroup streaming
 *
 * @deprecated The stream type (bulk vs. isochronous) will be determined by the
 * type of interface associated with the uvc_stream_ctrl_t parameter, regardless
 * of whether the caller requests isochronous streaming. Please switch to
 * uvc_start_streaming().
 *
 * @param devh UVC device
 * @param ctrl Control block, processed using {uvc_probe_stream_ctrl} or
 *             {uvc_get_stream_ctrl_format_size}
 * @param cb   User callback function. See {uvc_frame_callback_t} for restrictions.
 */
uvc_error_t uvc_start_iso_streaming(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, uvc_frame_callback_t *cb, void *user_ptr) {
	return uvc_start_streaming_bandwidth(devh, ctrl, cb, user_ptr, 0.0f, 0);
}

static uvc_stream_handle_t *_uvc_get_stream_by_interface(
		uvc_device_handle_t *devh, int interface_idx) {
	uvc_stream_handle_t *strmh;

	DL_FOREACH(devh->streams, strmh)
	{
		if (strmh->stream_if->bInterfaceNumber == interface_idx)
			return strmh;
	}

	return NULL;
}

static uvc_streaming_interface_t *_uvc_get_stream_if(uvc_device_handle_t *devh,
		int interface_idx) {
	uvc_streaming_interface_t *stream_if;

	DL_FOREACH(devh->info->stream_ifs, stream_if)
	{
		if (stream_if->bInterfaceNumber == interface_idx)
			return stream_if;
	}

	return NULL;
}

#define LIBUVC_FRAME_BUF_MIN_SIZE (64 * 1024)
#define LIBUVC_FRAME_BUF_MARGIN_SIZE (64 * 1024)
#define LIBUVC_FRAME_BUF_ALIGNMENT 4096
#define LIBUVC_AHB_SLOT_WIDTH_PIXELS 4096

static void _uvc_release_frame_pool_slot(uvc_stream_handle_t *strmh, uint32_t slot) {
	if (!strmh || slot >= LIBUVC_FRAME_POOL_SLOTS)
		return;
#if defined(__ANDROID__) && LIBUVC_USE_AHARDWAREBUFFER_FRAME_POOL
	if (strmh->frame_pool_hardware_buffers[slot]) {
		if (strmh->frame_pool_hardware_buffer_locked[slot])
			AHardwareBuffer_unlock(
				(AHardwareBuffer *)strmh->frame_pool_hardware_buffers[slot],
				NULL);
		AHardwareBuffer_release(
			(AHardwareBuffer *)strmh->frame_pool_hardware_buffers[slot]);
		strmh->frame_pool_hardware_buffers[slot] = NULL;
		strmh->frame_pool[slot] = NULL;
		strmh->frame_pool_hardware_buffer_strides[slot] = 0;
		strmh->frame_pool_hardware_buffer_locked[slot] = 0;
		return;
	}
#endif
	if (strmh->frame_pool[slot]) {
		free(strmh->frame_pool[slot]);
		strmh->frame_pool[slot] = NULL;
	}
	strmh->frame_pool_hardware_buffer_strides[slot] = 0;
}

/* gpu_sampleable: back the slot with an AHardwareBuffer so the renderer can
 * sample the frame without an upload.  Only raw pixel formats are ever
 * sampled; a compressed stream's slots hold bitstream bytes that go to a
 * decoder, so for those graphics memory (and a gralloc round trip per slot at
 * stream start) buys nothing and plain heap memory is used. */
static int _uvc_allocate_frame_pool_slot(uvc_stream_handle_t *strmh,
		uint32_t slot, size_t bytes, int gpu_sampleable) {
	if (!strmh || slot >= LIBUVC_FRAME_POOL_SLOTS || !bytes)
		return 0;
#if defined(__ANDROID__) && LIBUVC_USE_AHARDWAREBUFFER_FRAME_POOL
	if (gpu_sampleable) {
		AHardwareBuffer_Desc desc;
		AHardwareBuffer *buffer = NULL;
		void *mapped = NULL;
		const uint32_t width = LIBUVC_AHB_SLOT_WIDTH_PIXELS;
		const uint32_t row_bytes = width * 4u;
		uint32_t height = (uint32_t)((bytes + row_bytes - 1u) / row_bytes);
		if (!height)
			height = 1;
		memset(&desc, 0, sizeof(desc));
		desc.width = width;
		desc.height = height;
		desc.layers = 1;
		desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
		desc.usage = AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN
			| AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN
			| AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
		if (AHardwareBuffer_allocate(&desc, &buffer) == 0 && buffer) {
			AHardwareBuffer_describe(buffer, &desc);
			if (AHardwareBuffer_lock(buffer,
					AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN
						| AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN,
					-1, NULL, &mapped) == 0 && mapped) {
				const size_t stride_bytes = (size_t)desc.stride * 4u;
				const size_t total_bytes = stride_bytes * (size_t)desc.height;
				if (desc.stride == width && total_bytes >= bytes) {
					strmh->frame_pool_hardware_buffers[slot] = buffer;
					strmh->frame_pool_hardware_buffer_strides[slot] = stride_bytes;
					strmh->frame_pool_hardware_buffer_locked[slot] = 1;
					strmh->frame_pool[slot] = (uint8_t *)mapped;
					return 1;
				}
				AHardwareBuffer_unlock(buffer, NULL);
			}
			AHardwareBuffer_release(buffer);
		}
	}
#endif
	(void)gpu_sampleable;
	strmh->frame_pool[slot] = malloc(bytes);
	strmh->frame_pool_hardware_buffers[slot] = NULL;
	strmh->frame_pool_hardware_buffer_strides[slot] = 0;
	strmh->frame_pool_hardware_buffer_locked[slot] = 0;
	return strmh->frame_pool[slot] != NULL;
}

static size_t _uvc_stream_frame_buffer_size(const uvc_stream_ctrl_t *ctrl,
		uvc_streaming_interface_t *stream_if) {
	uint64_t frame_size = ctrl->dwMaxVideoFrameSize;
	const uvc_frame_desc_t *frame_desc = _uvc_find_frame_desc_stream_if(stream_if,
		ctrl->bFormatIndex, ctrl->bFrameIndex);

	if (frame_desc && frame_desc->dwMaxVideoFrameBufferSize > frame_size)
		frame_size = frame_desc->dwMaxVideoFrameBufferSize;

	if (!frame_size)
		return LIBUVC_XFER_BUF_SIZE;

	uint64_t wanted = frame_size + (frame_size / 8) + LIBUVC_FRAME_BUF_MARGIN_SIZE;
	if (wanted < LIBUVC_FRAME_BUF_MIN_SIZE)
		wanted = LIBUVC_FRAME_BUF_MIN_SIZE;

	if (frame_size <= LIBUVC_XFER_BUF_SIZE && wanted > LIBUVC_XFER_BUF_SIZE)
		wanted = LIBUVC_XFER_BUF_SIZE;

	if (wanted > (uint64_t)((size_t)-1))
		wanted = (uint64_t)((size_t)-1);

	size_t result = (size_t)wanted;
	if (result <= (size_t)-1 - (LIBUVC_FRAME_BUF_ALIGNMENT - 1))
		result = (result + (LIBUVC_FRAME_BUF_ALIGNMENT - 1))
			& ~((size_t)LIBUVC_FRAME_BUF_ALIGNMENT - 1);

	return result;
}

/** Open a new video stream.
 * @ingroup streaming
 *
 * @param devh UVC device
 * @param ctrl Control block, processed using {uvc_probe_stream_ctrl} or
 *             {uvc_get_stream_ctrl_format_size}
 */
uvc_error_t uvc_stream_open_ctrl(uvc_device_handle_t *devh,
		uvc_stream_handle_t **strmhp, uvc_stream_ctrl_t *ctrl) {
	/* Chosen frame and format descriptors */
	uvc_stream_handle_t *strmh = NULL;
	uvc_streaming_interface_t *stream_if;
	uvc_error_t ret;
	int claimed = 0;
	size_t stream_buf_size;

	UVC_ENTER();
	const uint64_t t_open = uvc_diag_now_ns();

	if (UNLIKELY(_uvc_get_stream_by_interface(devh, ctrl->bInterfaceNumber) != NULL)) {
		ret = UVC_ERROR_BUSY; /* Stream is already opened */
		goto fail;
	}

	stream_if = _uvc_get_stream_if(devh, ctrl->bInterfaceNumber);
	if (UNLIKELY(!stream_if)) {
		ret = UVC_ERROR_INVALID_PARAM;
		goto fail;
	}

	strmh = calloc(1, sizeof(*strmh));
	if (UNLIKELY(!strmh)) {
		ret = UVC_ERROR_NO_MEM;
		goto fail;
	}
	strmh->devh = devh;
	strmh->stream_if = stream_if;
	strmh->frame.library_owns_data = 1;

	const uint64_t t_claim = uvc_diag_now_ns();
	ret = uvc_claim_if(strmh->devh, strmh->stream_if->bInterfaceNumber);
	LOGI("startup-diag:libuvc stream claim_if=%d %llu ms ret=%d",
		strmh->stream_if->bInterfaceNumber,
		(unsigned long long)((uvc_diag_now_ns() - t_claim) / 1000000ULL),
		ret);
	if (UNLIKELY(ret != UVC_SUCCESS))
		goto fail;
	claimed = 1;

	const uint64_t t_ctrl = uvc_diag_now_ns();
	ret = uvc_stream_ctrl(strmh, ctrl);
	LOGI("startup-diag:libuvc uvc_stream_ctrl %llu ms ret=%d",
		(unsigned long long)((uvc_diag_now_ns() - t_ctrl) / 1000000ULL), ret);
	if (UNLIKELY(ret != UVC_SUCCESS))
		goto fail;

	// Set up the streaming status and data space
	_uvc_set_running(strmh, 0);
	stream_buf_size = _uvc_stream_frame_buffer_size(ctrl, stream_if);
	{
		uint32_t i;
		uint32_t ahb_slots = 0;
		/* Unknown formats keep the hardware-buffer backing: start() rejects
		 * them anyway, and "raw unless proven compressed" cannot take the
		 * zero-upload path away from a pixel format. */
		const uvc_frame_desc_t *pool_frame_desc = _uvc_find_frame_desc_stream_if(
			stream_if, ctrl->bFormatIndex, ctrl->bFrameIndex);
		const enum uvc_frame_format pool_format = pool_frame_desc && pool_frame_desc->parent
			? uvc_frame_format_for_guid(pool_frame_desc->parent->guidFormat)
			: UVC_FRAME_FORMAT_UNKNOWN;
		const int gpu_sampleable = pool_format != UVC_FRAME_FORMAT_MJPEG
			&& pool_format != UVC_FRAME_FORMAT_H264;
		static uint32_t pool_generations;
		strmh->frame_pool_generation =
			__atomic_add_fetch(&pool_generations, 1, __ATOMIC_RELAXED);
		for (i = 0; i < LIBUVC_FRAME_POOL_SLOTS; i++) {
			if (UNLIKELY(!_uvc_allocate_frame_pool_slot(strmh, i, stream_buf_size,
					gpu_sampleable))) {
				ret = UVC_ERROR_NO_MEM;
				goto fail;
			}
			if (strmh->frame_pool_hardware_buffers[i])
				ahb_slots++;
			strmh->frame_pool_refs[i] = 0;
			strmh->frame_pool_asm_gen[i] = 0;
		}
		LOGI("startup-diag:libuvc frame_pool backing=%s slots=%u/%u bytes=%zu",
			ahb_slots == LIBUVC_FRAME_POOL_SLOTS ? "ahardwarebuffer"
				: (ahb_slots ? "mixed" : "malloc"),
			ahb_slots,
			(unsigned)LIBUVC_FRAME_POOL_SLOTS,
			stream_buf_size);
	}
	strmh->hold_slot = 0;
	strmh->out_slot = 1 % LIBUVC_FRAME_POOL_SLOTS;
	strmh->holdbuf = strmh->frame_pool[strmh->hold_slot];
	strmh->outbuf = strmh->frame_pool[strmh->out_slot];
	strmh->size_buf = stream_buf_size;	// xxx for boundary check

	pthread_mutex_init(&strmh->cb_mutex, NULL);
	pthread_cond_init(&strmh->cb_cond, NULL);

	DL_APPEND(devh->streams, strmh);

	*strmhp = strmh;
	LOGI("startup-diag:libuvc uvc_stream_open_ctrl total %llu ms",
		(unsigned long long)((uvc_diag_now_ns() - t_open) / 1000000ULL));

	UVC_EXIT(0);
	return UVC_SUCCESS;

fail:
	if (strmh) {
		uint32_t i;
		for (i = 0; i < LIBUVC_FRAME_POOL_SLOTS; i++) {
			_uvc_release_frame_pool_slot(strmh, i);
		}
		strmh->outbuf = NULL;
		strmh->holdbuf = NULL;
		if (claimed)
			uvc_release_if(strmh->devh, strmh->stream_if->bInterfaceNumber);
		free(strmh);
	}
	UVC_EXIT(ret);
	return ret;
}

/** Begin streaming video from the stream into the callback function.
 * @ingroup streaming
 *
 * @param strmh UVC stream
 * @param cb   User callback function. See {uvc_frame_callback_t} for restrictions.
 * @param flags Stream setup flags, currently undefined. Set this to zero. The lower bit
 * is reserved for backward compatibility.
 */
uvc_error_t uvc_stream_start(uvc_stream_handle_t *strmh,
		uvc_frame_callback_t *cb, void *user_ptr, uint8_t flags) {
	return uvc_stream_start_bandwidth(strmh, cb, user_ptr, 0, flags);
}

/** Begin streaming video from the stream into the callback function.
 * @ingroup streaming
 *
 * @param strmh UVC stream
 * @param cb   User callback function. See {uvc_frame_callback_t} for restrictions.
 * @param bandwidth_factor [0.0f, 1.0f]
 * @param flags Stream setup flags, currently undefined. Set this to zero. The lower bit
 * is reserved for backward compatibility.
 */
uvc_error_t uvc_stream_start_bandwidth(uvc_stream_handle_t *strmh,
		uvc_frame_callback_t *cb, void *user_ptr, float bandwidth_factor, uint8_t flags) {
	/* USB interface we'll be using */
	const struct libusb_interface *interface;
	int interface_id;
	char isochronous;
	uvc_frame_desc_t *frame_desc;
	uvc_format_desc_t *format_desc;
	uvc_stream_ctrl_t *ctrl;
	uvc_error_t ret;
	int transfer_id;
	int submitted_transfers = 0;
	int cb_thread_started = 0;

	ctrl = &strmh->cur_ctrl;

	UVC_ENTER();

	if (UNLIKELY(_uvc_is_running(strmh))) {
		UVC_EXIT(UVC_ERROR_BUSY);
		return UVC_ERROR_BUSY;
	}

	_uvc_set_running(strmh, 1);
	strmh->started = 1;
	strmh->device_gone = 0;
	strmh->cb_thread_started = 0;
	strmh->seq = 0;
	strmh->timeline_enabled = _uvc_timeline_enabled(strmh->devh);
	strmh->frame_untimed = 0;
	strmh->xfer_monotonic_ns = 0;
	strmh->xfer_wait_ns = 0;
	strmh->fid = 0;
	strmh->pts = 0;
	strmh->last_scr = 0;
	strmh->bfh_err = 0;	// XXX
	strmh->stall_recovery_stop = 0;
	strmh->pending_clear_halt_ep = 0;
	strmh->num_transfer_bufs = 0;
	strmh->next_iso_transfer_id = 0;
	memset(strmh->stalled_transfer_slots, 0, sizeof(strmh->stalled_transfer_slots));
	memset(strmh->iso_transfer_pending, 0, sizeof(strmh->iso_transfer_pending));
	strmh->diag_bfh_err_packets = 0;
	strmh->mjpeg_eoi_skip_valid = 0;
	_uvc_diag_iso_frame_reset(strmh);
	_uvc_mjpeg_scan_reset(strmh);
	strmh->iso_trace_count = 0;
	strmh->publish_cb = strmh->devh->publish_cb;
	strmh->assembly_cb = strmh->devh->assembly_cb;
	strmh->usb_cb_user_ptr = strmh->devh->usb_cb_user_ptr;
	strmh->consumed_valid = 0;
	strmh->asm_open = 0;
	strmh->asm_reported_bytes = 0;
	strmh->bulk_payload_open = 0;
	strmh->bulk_payload_bytes = 0;

	frame_desc = uvc_find_frame_desc_stream(strmh, ctrl->bFormatIndex, ctrl->bFrameIndex);
	if (UNLIKELY(!frame_desc)) {
		ret = UVC_ERROR_INVALID_PARAM;
		LOGE("UVC_ERROR_INVALID_PARAM");
		goto fail;
	}
	format_desc = frame_desc->parent;

	strmh->frame_format = uvc_frame_format_for_guid(format_desc->guidFormat);
	if (UNLIKELY(strmh->frame_format == UVC_FRAME_FORMAT_UNKNOWN)) {
		ret = UVC_ERROR_NOT_SUPPORTED;
		LOGE("unlnown frame format");
		goto fail;
	}
	if (strmh->frame_format == UVC_FRAME_FORMAT_MJPEG)
		_uvc_diag_mjpeg_log_stream_start(ctrl, frame_desc);

	UVC_DIAG_LOGI("stream-ctrl: fmt=%u frm=%u %ux%u interval=%u "
		"dwMaxVideoFrameSize=%u dwMaxPayloadTransferSize=%u "
		"wCompQuality=%u bmFramingInfo=%02x bPreferedVersion=%u",
		(unsigned)ctrl->bFormatIndex, (unsigned)ctrl->bFrameIndex,
		(unsigned)frame_desc->wWidth, (unsigned)frame_desc->wHeight,
		(unsigned)ctrl->dwFrameInterval,
		(unsigned)ctrl->dwMaxVideoFrameSize,
		(unsigned)ctrl->dwMaxPayloadTransferSize,
		(unsigned)ctrl->wCompQuality,
		(unsigned)ctrl->bmFramingInfo,
		(unsigned)ctrl->bPreferedVersion);

	uint32_t dwMaxVideoFrameSize = ctrl->dwMaxVideoFrameSize;
	if (frame_desc->dwMaxVideoFrameBufferSize > dwMaxVideoFrameSize)
		dwMaxVideoFrameSize = frame_desc->dwMaxVideoFrameBufferSize;

	// Get the interface that provides the chosen format and frame configuration
	interface_id = strmh->stream_if->bInterfaceNumber;
	interface = _uvc_find_usb_interface(strmh->devh->info->config, interface_id);
	if (UNLIKELY(!interface)) {
		ret = UVC_ERROR_INVALID_DEVICE;
		LOGE("streaming interface %d not in the configuration", interface_id);
		goto fail;
	}

	/* A VS interface uses isochronous transfers if it has multiple altsettings.
	 * (UVC 1.5: 2.4.3. VideoStreaming Interface, on page 19) */
	isochronous = interface->num_altsetting > 1;
	strmh->diag_selected_isochronous = isochronous ? 1 : 0;

	if (isochronous) {
		ret = _uvc_stream_setup_iso_transfers(strmh, interface, format_desc,
				dwMaxVideoFrameSize, bandwidth_factor);
		if (UNLIKELY(ret))
			goto fail;
	} else {
		ret = _uvc_stream_setup_bulk_transfers(strmh, interface, format_desc);
		if (UNLIKELY(ret))
			goto fail;
	}

	strmh->user_cb = cb;
	strmh->user_ptr = user_ptr;
	strmh->diag_selected_frame_interval_100ns = strmh->cur_ctrl.dwFrameInterval;

	if (UNLIKELY(pthread_create(&strmh->stall_recovery_thread, NULL,
			_uvc_stall_recovery_caller, (void*) strmh))) {
		ret = UVC_ERROR_NO_MEM;
		goto fail;
	}
	strmh->stall_recovery_thread_started = 1;

	/* If the user wants it, set up a thread that calls the user's function
	 * with the contents of each frame.
	 */
	MARK("create callback thread");
	if LIKELY(cb) {
		if (UNLIKELY(pthread_create(&strmh->cb_thread, NULL, _uvc_user_caller, (void*) strmh))) {
			ret = UVC_ERROR_NO_MEM;
			goto fail;
		}
		cb_thread_started = 1;
		strmh->cb_thread_started = 1;
	}
	MARK("submit transfers");
	for (transfer_id = 0; transfer_id < (int)strmh->num_transfer_bufs; transfer_id++) {
		ret = libusb_submit_transfer(strmh->transfers[transfer_id]);
		if (UNLIKELY(ret != UVC_SUCCESS)) {
			UVC_DEBUG("libusb_submit_transfer failed");
			break;
		}
		submitted_transfers++;
	}

	if (UNLIKELY(ret != UVC_SUCCESS)) {
		/** @todo clean up transfers and memory */
		goto fail;
	}

	_uvc_xfer_diag_arm(strmh);

	UVC_EXIT(ret);
	return ret;
fail:
	LOGE("fail");
	for (transfer_id = submitted_transfers; transfer_id < (int)strmh->num_transfer_bufs; transfer_id++) {
		_uvc_free_transfer(strmh, transfer_id);
	}
	if (submitted_transfers || cb_thread_started || strmh->stall_recovery_thread_started) {
		uvc_stream_stop(strmh);
	} else {
		_uvc_set_running(strmh, 0);
		strmh->started = 0;
	}
	UVC_EXIT(ret);
	return ret;
}

/** Begin streaming video from the stream into the callback function.
 * @ingroup streaming
 *
 * @deprecated The stream type (bulk vs. isochronous) will be determined by the
 * type of interface associated with the uvc_stream_ctrl_t parameter, regardless
 * of whether the caller requests isochronous streaming. Please switch to
 * uvc_stream_start().
 *
 * @param strmh UVC stream
 * @param cb   User callback function. See {uvc_frame_callback_t} for restrictions.
 */
uvc_error_t uvc_stream_start_iso(uvc_stream_handle_t *strmh,
		uvc_frame_callback_t *cb, void *user_ptr) {
	return uvc_stream_start(strmh, cb, user_ptr, 0);
}

/** @internal
 * @brief User callback runner thread
 * @note There should be at most one of these per currently streaming device
 * @param arg Device handle
 */
static void *_uvc_user_caller(void *arg) {
	uvc_stream_handle_t *strmh = (uvc_stream_handle_t *) arg;

	uint32_t last_seq = 0;
	int deliver;

#if defined(__ANDROID__)
	/* This thread only hands published frames to the consumer, but it sits
	 * between the USB thread (nice -18) and the decoder (nice -4); at default
	 * priority it was the one hop that UI work could preempt.  Keep it above
	 * the decoder so a published frame is queued for decode without delay. */
	pthread_setname_np(pthread_self(), "UVC-cb");
	(void)setpriority(PRIO_PROCESS, (id_t)gettid(), -8);
#endif

	for (; 1 ;) {
		pthread_mutex_lock(&strmh->cb_mutex);
		{
			/* Nothing to do while the held frame is one already delivered,
			 * or one the USB-thread publish callback took. */
			for (; _uvc_is_running(strmh) && ((last_seq == strmh->hold_seq)
					|| (strmh->consumed_valid
						&& strmh->consumed_seq == strmh->hold_seq)) ;) {
				pthread_cond_wait(&strmh->cb_cond, &strmh->cb_mutex);
			}

			if (UNLIKELY(!_uvc_is_running(strmh))) {
				pthread_mutex_unlock(&strmh->cb_mutex);
				break;
			}

			last_seq = strmh->hold_seq;
			/* Snapshot the error flag once, under the lock, and use that same
			 * decision for populate, callback, and release.  hold_bfh_err is
			 * rewritten by the USB thread on every publish; re-reading it after
			 * unlock let a set->clear flip deliver the *previous* (already
			 * released) frame to the user while the USB thread refilled its
			 * slot, and a clear->set flip leak a slot reference.  ISO on USB 2.0
			 * sets the error bit often enough to hit both regularly. */
			deliver = !strmh->hold_bfh_err;
			if (LIKELY(deliver))
				_uvc_populate_frame(strmh);
		}
		pthread_mutex_unlock(&strmh->cb_mutex);

		if (LIKELY(deliver)) {
			strmh->user_cb(&strmh->frame, strmh->user_ptr);	// call user callback function
			uvc_frame_release(&strmh->frame);
			strmh->frame.library_frame_owner = NULL;
			strmh->frame.library_hardware_buffer = NULL;
			strmh->frame.library_hardware_buffer_stride = 0;
			strmh->frame.library_hardware_buffer_id = 0;
		}
	}

	return NULL; // return value ignored
}

/** @internal
 * @brief Populate the fields of a frame to be handed to user code
 * must be called with stream cb lock held!
 */
void _uvc_populate_frame(uvc_stream_handle_t *strmh) {
	_uvc_populate_frame_into(strmh, &strmh->frame);
}

static void _uvc_populate_frame_into(uvc_stream_handle_t *strmh, uvc_frame_t *frame) {
	uvc_frame_desc_t *frame_desc;

	/** @todo this stuff that hits the main config cache should really happen
	 * in start() so that only one thread hits these data. all of this stuff
	 * is going to be reopen_on_change anyway
	 */

	frame_desc = uvc_find_frame_desc(strmh->devh, strmh->cur_ctrl.bFormatIndex,
			strmh->cur_ctrl.bFrameIndex);
	if (UNLIKELY(!frame_desc))
		frame_desc = uvc_find_frame_desc_stream(strmh, strmh->cur_ctrl.bFormatIndex,
				strmh->cur_ctrl.bFrameIndex);

	frame->frame_format = strmh->frame_format;

	if (LIKELY(frame_desc)) {
		frame->width = frame_desc->wWidth;
		frame->height = frame_desc->wHeight;
	} else {
		UVC_DEBUG("_uvc_populate_frame: no frame desc (fmt %u frm %u)", (unsigned)
			strmh->cur_ctrl.bFormatIndex, (unsigned) strmh->cur_ctrl.bFrameIndex);
		frame->width = 0;
		frame->height = 0;
	}
	// XXX set actual_bytes to zero when erro bits is on
	frame->actual_bytes = LIKELY(!strmh->hold_bfh_err) ? strmh->hold_bytes : 0;

	switch (frame->frame_format) {
	case UVC_FRAME_FORMAT_YUYV:
		frame->step = frame->width * 2;
		break;
	case UVC_FRAME_FORMAT_MJPEG:
		frame->step = 0;
		break;
	default:
		frame->step = 0;
		break;
	}

	if (frame->data && frame->library_owns_data) {
		free(frame->data);
		frame->data = NULL;
	}
	if (frame->library_frame_owner == strmh && _uvc_frame_slot_valid(frame->library_frame_slot))
		_uvc_frame_release_locked(strmh, frame->library_frame_slot);
	frame->data = strmh->holdbuf;
	frame->data_bytes = strmh->hold_bytes ? strmh->hold_bytes : 1;
	frame->library_owns_data = 0;
	frame->library_frame_owner = strmh;
	frame->library_frame_slot = strmh->hold_slot;
	frame->library_hardware_buffer =
		strmh->frame_pool_hardware_buffers[strmh->hold_slot];
	frame->library_hardware_buffer_stride =
		strmh->frame_pool_hardware_buffer_strides[strmh->hold_slot];
	frame->library_hardware_buffer_id = frame->library_hardware_buffer
		? ((uint64_t)strmh->frame_pool_generation << 32) | (strmh->hold_slot + 1u)
		: 0;
	_uvc_frame_retain_locked(strmh, strmh->hold_slot);
	frame->sequence = strmh->hold_seq;
	frame->capture_time.tv_sec = 0;
	frame->capture_time.tv_usec = 0;
	frame->arrival_monotonic_ns = strmh->hold_start_monotonic_ns;
	frame->first_data_monotonic_ns = strmh->hold_first_data_monotonic_ns;
	frame->last_data_monotonic_ns = strmh->hold_last_data_monotonic_ns;
	frame->publish_monotonic_ns = strmh->hold_publish_monotonic_ns;
	frame->transfer_wait_max_ns = strmh->hold_xfer_wait_max_ns;
	frame->integrity_sample_hash = strmh->hold_sample_hash;
	frame->assembly_generation = strmh->hold_asm_gen;
	frame->iso_trace_count = strmh->hold_iso_trace_count;
	memcpy(frame->iso_trace_len, strmh->hold_iso_trace_len,
		(size_t)strmh->hold_iso_trace_count * sizeof(frame->iso_trace_len[0]));
	memcpy(frame->iso_trace_flags, strmh->hold_iso_trace_flags,
		(size_t)strmh->hold_iso_trace_count * sizeof(frame->iso_trace_flags[0]));

	/** @todo set the frame time */
}

/** Poll for a frame
 * @ingroup streaming
 *
 * @param devh UVC device
 * @param[out] frame Location to store pointer to captured frame (NULL on error)
 * @param timeout_us >0: Wait at most N microseconds; 0: Wait indefinitely; -1: return immediately
 */
uvc_error_t uvc_stream_get_frame(uvc_stream_handle_t *strmh,
		uvc_frame_t **frame, int32_t timeout_us) {
	time_t add_secs;
	time_t add_nsecs;
	struct timespec ts;
	struct timeval tv;

	if (UNLIKELY(!_uvc_is_running(strmh)))
		return UVC_ERROR_INVALID_PARAM;

	if (UNLIKELY(strmh->user_cb))
		return UVC_ERROR_CALLBACK_EXISTS;

	pthread_mutex_lock(&strmh->cb_mutex);
	{
		if (strmh->frame.library_frame_owner == strmh
				&& _uvc_frame_slot_valid(strmh->frame.library_frame_slot)) {
			_uvc_frame_release_locked(strmh, strmh->frame.library_frame_slot);
			strmh->frame.library_frame_owner = NULL;
			strmh->frame.library_hardware_buffer = NULL;
			strmh->frame.library_hardware_buffer_stride = 0;
			strmh->frame.library_hardware_buffer_id = 0;
		}
		if (strmh->last_polled_seq < strmh->hold_seq) {
			_uvc_populate_frame(strmh);
			*frame = &strmh->frame;
			strmh->last_polled_seq = strmh->hold_seq;
		} else if (timeout_us != -1) {
			if (!timeout_us) {
				pthread_cond_wait(&strmh->cb_cond, &strmh->cb_mutex);
			} else {
				add_secs = timeout_us / 1000000;
				add_nsecs = (timeout_us % 1000000) * 1000;
				ts.tv_sec = 0;
				ts.tv_nsec = 0;

#if _POSIX_TIMERS > 0
				clock_gettime(CLOCK_REALTIME, &ts);
#else
				gettimeofday(&tv, NULL);
				ts.tv_sec = tv.tv_sec;
				ts.tv_nsec = tv.tv_usec * 1000;
#endif

				ts.tv_sec += add_secs;
				ts.tv_nsec += add_nsecs;
				/* Two sub-second parts can sum past one second, and
				 * pthread_cond_timedwait rejects (EINVAL, no wait at all)
				 * a tv_nsec outside [0, 1e9). */
				if (ts.tv_nsec >= 1000000000L) {
					ts.tv_sec += 1;
					ts.tv_nsec -= 1000000000L;
				}

				pthread_cond_timedwait(&strmh->cb_cond, &strmh->cb_mutex, &ts);
			}

			if (LIKELY(strmh->last_polled_seq < strmh->hold_seq)) {
				_uvc_populate_frame(strmh);
				*frame = &strmh->frame;
				strmh->last_polled_seq = strmh->hold_seq;
			} else {
				*frame = NULL;
			}
		} else {
			*frame = NULL;
		}
	}
	pthread_mutex_unlock(&strmh->cb_mutex);

	return UVC_SUCCESS;
}

/** @brief Stop streaming video
 * @ingroup streaming
 *
 * Closes all streams, ends threads and cancels pollers
 *
 * @param devh UVC device
 */
void uvc_stop_streaming(uvc_device_handle_t *devh) {
	uvc_stream_handle_t *strmh, *strmh_tmp;

	UVC_ENTER();
	DL_FOREACH_SAFE(devh->streams, strmh, strmh_tmp)
	{
		uvc_stream_close(strmh);
	}
	UVC_EXIT_VOID();
}

/** @brief Stop stream.
 * @ingroup streaming
 *
 * Stops stream, ends threads and cancels pollers
 *
 * @param devh UVC device
 */
uvc_error_t uvc_stream_stop(uvc_stream_handle_t *strmh) {

	int i;
	ENTER();

	if (!strmh) RETURN(UVC_SUCCESS, uvc_error_t);

	/* `running` may already be 0 because the device was unplugged (the USB
	 * thread clears it).  The threads and any transfers not yet called back
	 * still exist then and still reference strmh, so the teardown below must
	 * run regardless; `started` records that it is owed. */
	if (UNLIKELY(!strmh->started)) {
		UVC_EXIT(UVC_ERROR_INVALID_PARAM);
		RETURN(UVC_ERROR_INVALID_PARAM, uvc_error_t);
	}

	strmh->started = 0;
	_uvc_set_running(strmh, 0);

	pthread_mutex_lock(&strmh->cb_mutex);
	{
		strmh->stall_recovery_stop = 1;
		__atomic_fetch_or(&strmh->active_callbacks, UVC_CALLBACK_STOPPING, __ATOMIC_ACQ_REL);
		pthread_cond_broadcast(&strmh->cb_cond);

		for (i = 0; i < LIBUVC_MAX_TRANSFER_BUFS; i++) {
			if (strmh->transfers[i]) {
				int res = libusb_cancel_transfer(strmh->transfers[i]);
				if ((res < 0) && (res != LIBUSB_ERROR_NOT_FOUND)) {
					UVC_DEBUG("libusb_cancel_transfer failed");
					// XXX originally freed buffers and transfer here
					// but this could lead to crash in _uvc_callback
					// therefore we comment out these lines
					// and free these objects in _uvc_iso_callback when the stream stops
/*					free(strmh->transfers[i]->buffer);
					libusb_free_transfer(strmh->transfers[i]);
					strmh->transfers[i] = NULL; */
				}
			}
		}

		/* Wait for all transfers and the callbacks retiring them. */
		for (; 1 ;) {
			for (i = 0; i < LIBUVC_MAX_TRANSFER_BUFS; i++) {
				if (strmh->transfers[i] != NULL)
					break;
			}
			if (i == LIBUVC_MAX_TRANSFER_BUFS &&
					__atomic_load_n(&strmh->active_callbacks, __ATOMIC_ACQUIRE) == UVC_CALLBACK_STOPPING)
				break;
			pthread_cond_wait(&strmh->cb_cond, &strmh->cb_mutex);
		}
		/* No slot can start another callback. Allow reuse on restart. */
		__atomic_store_n(&strmh->active_callbacks, 0u, __ATOMIC_RELAXED);
		/* Defensive sweep: callbacks should have released all transfer buffers by now.
		 * Keep this in stop path so failed/partial starts cannot retain orphaned buffers. */
		for (i = 0; i < LIBUVC_MAX_TRANSFER_BUFS; i++) {
			if (UNLIKELY(strmh->transfer_bufs[i] != NULL)) {
				UVC_DEBUG("reclaiming orphaned transfer buffer %d", i);
				free(strmh->transfer_bufs[i]);
				strmh->transfer_bufs[i] = NULL;
			}
		}
		// Kick the user thread awake
		pthread_cond_broadcast(&strmh->cb_cond);
	}
	pthread_mutex_unlock(&strmh->cb_mutex);

	if (strmh->stall_recovery_thread_started) {
		pthread_join(strmh->stall_recovery_thread, NULL);
		strmh->stall_recovery_thread_started = 0;
	}

	if (strmh->cb_thread_started) {
		/* wait for the thread to stop (triggered by LIBUSB_TRANSFER_CANCELLED transfer) */
		pthread_join(strmh->cb_thread, NULL);
		strmh->cb_thread_started = 0;
	}

	/* Tell the device to stop sending.  An isochronous stream ends when the
	 * interface returns to its zero-bandwidth alternate setting, which the
	 * kernel does when the interface is released in uvc_stream_close().  A
	 * bulk interface has a single alternate setting, so nothing would signal
	 * the device; resetting the endpoint (CLEAR_FEATURE(ENDPOINT_HALT)) is the
	 * stop signal bulk UVC devices are written against.  Done after every
	 * transfer has been reaped and the stall-recovery thread has exited, so
	 * nothing else is using the endpoint. */
	if (!strmh->diag_selected_isochronous && !strmh->device_gone
			&& strmh->stream_if->bEndpointAddress) {
		const int halt_ret = libusb_clear_halt(strmh->devh->usb_devh,
			strmh->stream_if->bEndpointAddress);
		if (UNLIKELY(halt_ret != LIBUSB_SUCCESS))
			UVC_DEBUG("bulk stream stop: clear_halt(0x%02x) = %d",
				strmh->stream_if->bEndpointAddress, halt_ret);
	}

	RETURN(UVC_SUCCESS, uvc_error_t);
}

/** @brief Close stream.
 * @ingroup streaming
 *
 * Closes stream, frees handle and all streaming resources.
 *
 * @param strmh UVC stream handle
 */
void uvc_stream_close(uvc_stream_handle_t *strmh) {
	UVC_ENTER();

	if (!strmh) { UVC_EXIT_VOID() };

	if (strmh->started)
		uvc_stream_stop(strmh);

	uvc_release_if(strmh->devh, strmh->stream_if->bInterfaceNumber);

	if (strmh->frame.data) {
		if (strmh->frame.library_owns_data)
			free(strmh->frame.data);
		strmh->frame.data = NULL;
	}

	{
		uint32_t i;
		for (i = 0; i < LIBUVC_FRAME_POOL_SLOTS; i++) {
			_uvc_release_frame_pool_slot(strmh, i);
			strmh->frame_pool_refs[i] = 0;
			strmh->frame_pool_asm_gen[i] = 0;
		}
		strmh->outbuf = NULL;
		strmh->holdbuf = NULL;
	}

	pthread_cond_destroy(&strmh->cb_cond);
	pthread_mutex_destroy(&strmh->cb_mutex);

	DL_DELETE(strmh->devh->streams, strmh);
	free(strmh);

	UVC_EXIT_VOID();
}

/** @brief Install callbacks that run on the USB event thread.
 * @ingroup streaming
 *
 * See uvc_publish_callback_t and uvc_assembly_callback_t.  Takes effect for
 * streams started afterwards; pass NULLs to remove.
 */
void uvc_set_usb_thread_callbacks(uvc_device_handle_t *devh,
		uvc_publish_callback_t *publish_cb,
		uvc_assembly_callback_t *assembly_cb,
		void *user_ptr) {
	if (UNLIKELY(!devh))
		return;
	devh->publish_cb = publish_cb;
	devh->assembly_cb = assembly_cb;
	devh->usb_cb_user_ptr = user_ptr;
}

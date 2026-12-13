#ifndef LIBUVC_STREAM_DIAG_H
#define LIBUVC_STREAM_DIAG_H

#ifdef __ANDROID__
#include <android/log.h>
#endif

#include "libuvc/stream_log.h"
#include "libuvc/libuvc.h"
#include "libuvc/libuvc_internal.h"
#include <libusb/libusb.h>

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

uint64_t uvc_diag_now_ns(void);

/** Image bytes from the transfer in hand were added to the frame under assembly. */
static inline void _uvc_note_frame_data(uvc_stream_handle_t *strmh) {
	const uint64_t at = strmh->xfer_monotonic_ns;

	if (!at) {
		strmh->frame_untimed = 1;
		return;
	}
	if (strmh->frame_untimed)
		return;
	/* Transfers are processed in bus order but can complete out of it. */
	if (!strmh->frame_start_monotonic_ns) {
		strmh->frame_start_monotonic_ns = at;
		strmh->frame_last_data_monotonic_ns = at;
		strmh->frame_xfer_wait_max_ns = strmh->xfer_wait_ns;
		return;
	}
	if (at < strmh->frame_start_monotonic_ns)
		strmh->frame_start_monotonic_ns = at;
	if (at > strmh->frame_last_data_monotonic_ns)
		strmh->frame_last_data_monotonic_ns = at;
	if (strmh->xfer_wait_ns > strmh->frame_xfer_wait_max_ns)
		strmh->frame_xfer_wait_max_ns = strmh->xfer_wait_ns;
}
void _uvc_xfer_diag_arm(uvc_stream_handle_t *strmh);
void _uvc_diag_first_xfer_completed(uvc_stream_handle_t *strmh,
		struct libusb_transfer *xfer);
void _uvc_diag_first_xfer_issue(uvc_stream_handle_t *strmh,
		struct libusb_transfer *xfer);
void _uvc_diag_first_swap(uvc_stream_handle_t *strmh);
void _uvc_diag_bulk_timeout_before_payload(uvc_stream_handle_t *strmh,
		struct libusb_transfer *transfer);
void _uvc_diag_first_payload(uvc_stream_handle_t *strmh,
		size_t nbytes, const char *path);

#endif /* LIBUVC_STREAM_DIAG_H */

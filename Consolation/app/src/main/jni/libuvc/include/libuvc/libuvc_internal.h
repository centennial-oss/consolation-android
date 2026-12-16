/** @file libuvc_internal.h
  * @brief Implementation-specific UVC constants and structures.
  * @cond include_hidden
  */
#ifndef LIBUVC_INTERNAL_H
#define LIBUVC_INTERNAL_H

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <signal.h>
#include "utilbase.h"
#include "utlist.h"

//#define UVC_DEBUGGING

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

/** Converts an unaligned 8-byte little-endian integer into an int64 */
#define QW_TO_LONG(p) \
 ((uint64_t)DW_TO_INT(p) | ((uint64_t)DW_TO_INT((p) + 4) << 32))
/** Converts an unaligned four-byte little-endian integer into a uint32.
 * Each byte is widened to uint32_t before shifting: a uint8_t operand promotes
 * to (signed) int, and shifting a byte >= 0x80 by 24 would overflow it, which
 * is undefined and, where it "works", sign-extends when widened to 64 bits. */
#define DW_TO_INT(p) \
 ((uint32_t)(p)[0] | ((uint32_t)(p)[1] << 8) \
  | ((uint32_t)(p)[2] << 16) | ((uint32_t)(p)[3] << 24))
/** Converts an unaligned four-byte little-endian integer into an signed int32 */
/** Converts an unaligned two-byte little-endian integer into an int16 */
#define SW_TO_SHORT(p) ((p)[0] | ((p)[1] << 8))
/** Converts an unaligned two-byte little-endian integer into an int16 as a signed value */
/** Converts an int16 into an unaligned two-byte little-endian integer */
#define SHORT_TO_SW(s, p) \
  (p)[0] = (s); \
  (p)[1] = (s) >> 8;
/** Converts an int32 into an unaligned four-byte little-endian integer */
#define INT_TO_DW(i, p) \
  (p)[0] = (i); \
  (p)[1] = (i) >> 8; \
  (p)[2] = (i) >> 16; \
  (p)[3] = (i) >> 24;
/** Converts an int64 into an unaligned 8-byte little-endian integer */
#define LONG_TO_QW(i, p) \
  (p)[0] = (i); \
  (p)[1] = (i) >> 8; \
  (p)[2] = (i) >> 16; \
  (p)[3] = (i) >> 24; \
  (p)[4] = (i) >> 32; \
  (p)[5] = (i) >> 40; \
  (p)[6] = (i) >> 48; \
  (p)[7] = (i) >> 56;


/** Selects the nth item in a doubly linked list. n=-1 selects the last item. */
#define DL_NTH(head, out, n) \
  do { \
    int dl_nth_i = 0; \
    LDECLTYPE(head) dl_nth_p = (head); \
    if ((n) < 0) { \
      while (dl_nth_p && dl_nth_i > (n)) { \
        dl_nth_p = dl_nth_p->prev; \
        dl_nth_i--; \
      } \
    } else { \
      while (dl_nth_p && dl_nth_i < (n)) { \
        dl_nth_p = dl_nth_p->next; \
        dl_nth_i++; \
      } \
    } \
    (out) = dl_nth_p; \
  } while (0);

#ifdef UVC_DEBUGGING
#include <libgen.h>
#ifdef __ANDROID__	// add for android saki@sereneginat
	#define UVC_DEBUG(...) LOGD(__VA_ARGS__)
	#define UVC_ENTER() LOGD("[%s:%d] begin %s", basename(__FILE__), __LINE__, __FUNCTION__)
	#define UVC_EXIT(code) LOGD("[%s:%d] end %s (%d)", basename(__FILE__), __LINE__, __FUNCTION__, code)
	#define UVC_EXIT_VOID() LOGD("[%s:%d] end %s", basename(__FILE__), __LINE__, __FUNCTION__)
#else
	#define UVC_DEBUG(format, ...) fprintf(stderr, "[%s:%d/%s] " format "\n", basename(__FILE__), __LINE__, __FUNCTION__, ##__VA_ARGS__)
	#define UVC_ENTER() fprintf(stderr, "[%s:%d] begin %s\n", basename(__FILE__), __LINE__, __FUNCTION__)
	#define UVC_EXIT(code) fprintf(stderr, "[%s:%d] end %s (%d)\n", basename(__FILE__), __LINE__, __FUNCTION__, code)
	#define UVC_EXIT_VOID() fprintf(stderr, "[%s:%d] end %s\n", basename(__FILE__), __LINE__, __FUNCTION__)
#endif
#else
	#define UVC_DEBUG(...)
	#define UVC_ENTER()
	#define UVC_EXIT(code)
	#define UVC_EXIT_VOID()
#endif

/* http://stackoverflow.com/questions/19452971/array-size-macro-that-rejects-pointers */
#define IS_INDEXABLE(arg) (sizeof(arg[0]))
#define IS_ARRAY(arg) (IS_INDEXABLE(arg) && (((void *) &arg) == ((void *) arg)))
#define ARRAYSIZE(arr) (sizeof(arr) / (IS_ARRAY(arr) ? sizeof(arr[0]) : 0))

/* USB descriptor type constants removed or renamed in libusb-1.0.29.
 * Values are from the USB 2.0 specification table 9-5. */
#ifndef LIBUSB_DT_DEVICE_QUALIFIER
#define LIBUSB_DT_DEVICE_QUALIFIER          0x06  /* deprecated on USB 3.0 */
#endif
#ifndef LIBUSB_DT_OTHER_SPEED_CONFIGURATION
#define LIBUSB_DT_OTHER_SPEED_CONFIGURATION 0x07  /* deprecated on USB 3.0 */
#endif
#ifndef LIBUSB_DT_INTERFACE_POWER
#define LIBUSB_DT_INTERFACE_POWER           0x08
#endif
#ifndef LIBUSB_DT_OTG
#define LIBUSB_DT_OTG                       0x09
#endif
#ifndef LIBUSB_DT_DEBUG
#define LIBUSB_DT_DEBUG                     0x0a
#endif
/* libusb-1.0.29 renamed this to LIBUSB_DT_INTERFACE_ASSOCIATION */
#ifndef LIBUSB_DT_ASSOCIATION
#define LIBUSB_DT_ASSOCIATION               0x0b
#endif
/* libusb-1.0.29 renamed these, dropping the HID_ prefix */
#ifndef LIBUSB_DT_HID_REPORT
#define LIBUSB_DT_HID_REPORT                LIBUSB_DT_REPORT
#endif
#ifndef LIBUSB_DT_HID_PHYSICAL
#define LIBUSB_DT_HID_PHYSICAL              LIBUSB_DT_PHYSICAL
#endif
#ifndef LIBUSB_DT_CS_INTERFACE
#define LIBUSB_DT_CS_INTERFACE              0x24
#endif
#ifndef LIBUSB_DT_CS_ENDPOINT
#define LIBUSB_DT_CS_ENDPOINT               0x25
#endif

/** Video interface subclass code (A.2) */
enum uvc_int_subclass_code {
  UVC_SC_UNDEFINED = 0x00,
  UVC_SC_VIDEOCONTROL = 0x01,
  UVC_SC_VIDEOSTREAMING = 0x02,
  UVC_SC_VIDEO_INTERFACE_COLLECTION = 0x03
};

/** Video interface protocol code (A.3) */
enum uvc_int_proto_code {
  UVC_PC_PROTOCOL_UNDEFINED = 0x00
};

/** VideoControl interface descriptor subtype (A.5) */
enum uvc_vc_desc_subtype {
  UVC_VC_DESCRIPTOR_UNDEFINED = 0x00,
  UVC_VC_HEADER = 0x01,
  UVC_VC_INPUT_TERMINAL = 0x02,
  UVC_VC_OUTPUT_TERMINAL = 0x03,
  UVC_VC_SELECTOR_UNIT = 0x04,
  UVC_VC_PROCESSING_UNIT = 0x05,
  UVC_VC_EXTENSION_UNIT = 0x06,
  UVC_VC_ENCODING_UNIT = 0x07	/* UVC 1.5 */
};

/** UVC endpoint descriptor subtype (A.7) */
enum uvc_ep_desc_subtype {
  UVC_EP_UNDEFINED = 0x00,
  UVC_EP_GENERAL = 0x01,
  UVC_EP_ENDPOINT = 0x02,
  UVC_EP_INTERRUPT = 0x03
};

/** VideoControl interface control selector (A.9.1) */
enum uvc_vc_ctrl_selector {
  UVC_VC_CONTROL_UNDEFINED = 0x00,
  UVC_VC_VIDEO_POWER_MODE_CONTROL = 0x01,
  UVC_VC_REQUEST_ERROR_CODE_CONTROL = 0x02
};

/** Terminal control selector (A.9.2) */
enum uvc_term_ctrl_selector {
  UVC_TE_CONTROL_UNDEFINED = 0x00
};

/** Selector unit control selector (A.9.3) */
enum uvc_su_ctrl_selector {
  UVC_SU_CONTROL_UNDEFINED = 0x00,
  UVC_SU_INPUT_SELECT_CONTROL = 0x01
};

/** Extension unit control selector (A.9.6) */
enum uvc_xu_ctrl_selector {
  UVC_XU_CONTROL_UNDEFINED = 0x00
};

/** VideoStreaming interface control selector (A.9.7) */
enum uvc_vs_ctrl_selector {
  UVC_VS_CONTROL_UNDEFINED = 0x00,
  UVC_VS_PROBE_CONTROL = 0x01,
  UVC_VS_COMMIT_CONTROL = 0x02,
  UVC_VS_STILL_PROBE_CONTROL = 0x03,
  UVC_VS_STILL_COMMIT_CONTROL = 0x04,
  UVC_VS_STILL_IMAGE_TRIGGER_CONTROL = 0x05,
  UVC_VS_STREAM_ERROR_CODE_CONTROL = 0x06,
  UVC_VS_GENERATE_KEY_FRAME_CONTROL = 0x07,
  UVC_VS_UPDATE_FRAME_SEGMENT_CONTROL = 0x08,
  UVC_VS_SYNC_DELAY_CONTROL = 0x09
};

/** Status packet type (2.4.2.2) */
enum uvc_status_type {
  UVC_STATUS_TYPE_CONTROL = 1,
  UVC_STATUS_TYPE_STREAMING = 2
};

/** Payload header flags (2.4.3.3) */
#define UVC_STREAM_EOH (1 << 7)
#define UVC_STREAM_ERR (1 << 6)
#define UVC_STREAM_STI (1 << 5)
#define UVC_STREAM_RES (1 << 4)
#define UVC_STREAM_SCR (1 << 3)
#define UVC_STREAM_PTS (1 << 2)
#define UVC_STREAM_EOF (1 << 1)
#define UVC_STREAM_FID (1 << 0)

/** Control capabilities (4.1.2) */
#define UVC_CONTROL_CAP_GET (1 << 0)
#define UVC_CONTROL_CAP_SET (1 << 1)
#define UVC_CONTROL_CAP_DISABLED (1 << 2)
#define UVC_CONTROL_CAP_AUTOUPDATE (1 << 3)
#define UVC_CONTROL_CAP_ASYNCHRONOUS (1 << 4)

struct uvc_streaming_interface;
struct uvc_device_info;

/** VideoStream interface */
typedef struct uvc_streaming_interface {
  struct uvc_device_info *parent;
  struct uvc_streaming_interface *prev, *next;
  /** Interface number */
  uint8_t bInterfaceNumber;
  /** Video formats that this interface provides */
  struct uvc_format_desc *format_descs;
  /** USB endpoint to use when communicating with this interface */
  uint8_t bEndpointAddress;
  uint8_t bTerminalLink;
  uint8_t bmInfo;	// XXX
  uint8_t bStillCaptureMethod;	// XXX
  uint8_t bTriggerSupport;	// XXX
  uint8_t bTriggerUsage;	// XXX
  uint64_t *bmaControls;	// XXX
} uvc_streaming_interface_t;

/** VideoControl interface */
typedef struct uvc_control_interface {
  struct uvc_device_info *parent;
  struct uvc_input_terminal *input_term_descs;
  struct uvc_output_terminal *output_term_descs;
  struct uvc_processing_unit *processing_unit_descs;
  struct uvc_extension_unit *extension_unit_descs;
  uint16_t bcdUVC;
  uint8_t bEndpointAddress;
  /** Interface number */
  uint8_t bInterfaceNumber;
} uvc_control_interface_t;

struct uvc_stream_ctrl;

struct uvc_device {
  struct uvc_context *ctx;
  int ref;
  libusb_device *usb_dev;
  /* Pre-opened handle from libusb_wrap_sys_device(); consumed by uvc_open(). */
  libusb_device_handle *wrapped_usb_devh;
};

typedef struct uvc_device_info {
  /** Configuration descriptor for USB device */
  struct libusb_config_descriptor *config;
  /** VideoControl interface provided by device */
  uvc_control_interface_t ctrl_if;
  /** VideoStreaming interfaces on the device */
  uvc_streaming_interface_t *stream_ifs;
} uvc_device_info_t;

/*
  set a high number of transfer buffers. This uses a lot of ram, but
  avoids problems with scheduling delays on slow boards causing missed
  transfers. A better approach may be to make the transfer thread FIFO
  scheduled (if we have root).
  We could/should change this to allow reduce it to, say, 5 by default
  and then allow the user to change the number of buffers as required.

  Override at **ndk-build compile time**, e.g. `LOCAL_CPPFLAGS += -DLIBUVC_NUM_TRANSFER_BUFS=12`

  This is the default number of bulk transfer buffers. The fixed capacity of
  uvc_stream_handle::transfers, transfer_bufs, and stalled_transfer_slots is
  LIBUVC_MAX_TRANSFER_BUFS below. Any mode-specific transfer count, such as
  LIBUVC_NUM_ISO_TRANSFER_BUFS in stream_iso.c, must stay at or below
  LIBUVC_MAX_TRANSFER_BUFS unless those backing arrays are resized too.
	 */
#ifndef LIBUVC_NUM_TRANSFER_BUFS
#define LIBUVC_NUM_TRANSFER_BUFS 24
#endif
/* Sized for the ISO ring (stream_iso.c: 128 transfers x 8 packets).  The
 * per-slot arrays are pointers and bytes, so 128 costs ~2.5 KB per stream. */
#ifndef LIBUVC_MAX_TRANSFER_BUFS
#define LIBUVC_MAX_TRANSFER_BUFS 128
#endif
#if LIBUVC_NUM_TRANSFER_BUFS > LIBUVC_MAX_TRANSFER_BUFS
#error "LIBUVC_NUM_TRANSFER_BUFS cannot exceed LIBUVC_MAX_TRANSFER_BUFS array capacity"
#endif
#ifndef LIBUVC_FRAME_POOL_SLOTS
#define LIBUVC_FRAME_POOL_SLOTS 6
#endif
#ifndef LIBUVC_USE_AHARDWAREBUFFER_FRAME_POOL
#define LIBUVC_USE_AHARDWAREBUFFER_FRAME_POOL 1
#endif

#define LIBUVC_XFER_BUF_SIZE	( 16 * 1024 * 1024 )

struct uvc_stream_handle {
  struct uvc_device_handle *devh;
  struct uvc_stream_handle *prev, *next;
  struct uvc_streaming_interface *stream_if;

  /** if true, stream is running (streaming video to host).  Cleared by
   * uvc_stream_stop() and also by the USB thread when the device vanishes. */
  uint8_t running;  /* Access only through the atomic helpers in stream.c. */
  /** Set by a successful-enough uvc_stream_start*(): threads and transfers
   * exist and uvc_stream_stop() still owes their teardown.  Unlike `running`
   * only the starting/stopping thread writes it, so a device unplug cannot
   * make stop/close skip the teardown. */
  uint8_t started;
  /** cb_thread was created and must be joined. */
  uint8_t cb_thread_started;
  /** A transfer completed with NO_DEVICE: skip requests to the device. */
  uint8_t device_gone;
  /** Current control block */
  struct uvc_stream_ctrl cur_ctrl;

  /* listeners may only access hold*, and only when holding a 
   * lock on cb_mutex (probably signaled with cb_cond) */
  uint8_t bfh_err, hold_bfh_err;	// XXX added to keep UVC_STREAM_ERR
  uint8_t fid;
  uint32_t seq, hold_seq;
  uint32_t pts, hold_pts;
  uint32_t last_scr, hold_last_scr;
  uint64_t frame_start_monotonic_ns, frame_complete_monotonic_ns, hold_start_monotonic_ns;
  /* Frame timeline (CLOCK_MONOTONIC ns; all 0 when timeline_enabled is
   * not set).  xfer_monotonic_ns is when the completion callback was entered
   * for the transfer being processed, which for ISO can be well before its
   * turn in the ordered drain: xfer_wait_ns is that gap.
   * frame_start/frame_last_data are the earliest and latest completion among
   * the transfers that carried the frame's image bytes, frame_xfer_wait_max_ns
   * the longest gap among them.  The hold_ copies belong to the published
   * frame. */
  uint8_t timeline_enabled;
  /* Part of the frame under assembly arrived while the timeline was off. */
  uint8_t frame_untimed;
  uint64_t xfer_monotonic_ns, xfer_wait_ns;
  uint64_t frame_last_data_monotonic_ns, frame_xfer_wait_max_ns;
  uint64_t hold_first_data_monotonic_ns, hold_last_data_monotonic_ns, hold_publish_monotonic_ns;
  uint64_t hold_xfer_wait_max_ns;
  uint64_t iso_transfer_done_monotonic_ns[LIBUVC_MAX_TRANSFER_BUFS];
  uint32_t hold_sample_hash;
  uint16_t iso_trace_len[UVC_ISO_TRACE_MAX], hold_iso_trace_len[UVC_ISO_TRACE_MAX];
  uint8_t iso_trace_flags[UVC_ISO_TRACE_MAX], hold_iso_trace_flags[UVC_ISO_TRACE_MAX];
  uint16_t iso_trace_count, hold_iso_trace_count;
  size_t got_bytes, hold_bytes;
  /* Incremental MJPEG marker scan of outbuf (see _uvc_mjpeg_note_payload_append):
   * mjpeg_scan_pos = next pair index to examine; flags accumulate per frame.
   * Lets _uvc_swap_buffers validate without a second full pass over the JPEG. */
  size_t mjpeg_scan_pos;
  uint8_t mjpeg_scan_found_sos;
  uint8_t mjpeg_scan_embedded_soi;
  /* After an MJPEG frame is published on its EOI marker, remaining payloads
   * with the same FID (padding, header-only EOF packets) are ignored until the
   * FID flips, so they cannot start a bogus SOI-less frame. */
  uint8_t mjpeg_eoi_skip_valid;
  uint8_t mjpeg_eoi_skip_fid;
  /* EOI seen but the frame is held until its trailing UVC status is known:
   * a later header-only payload may still carry EOF/ERR for this frame. */
  uint8_t mjpeg_eoi_pending;
  /* USB-thread callbacks (see uvc_set_usb_thread_callbacks), latched at start. */
  uvc_publish_callback_t *publish_cb;
  uvc_assembly_callback_t *assembly_cb;
  void *usb_cb_user_ptr;
  /* Frame handed to publish_cb; separate from `frame`, which belongs to the
   * callback thread. */
  struct uvc_frame publish_frame;
  /* Sequence the publish callback took; the callback thread skips it. */
  uint32_t consumed_seq;
  uint8_t consumed_valid;
  /* Assembly progress reporting.  asm_gen names the frame under assembly and
   * is bumped when its first bytes land; asm_open is set from then until the
   * frame is published or discarded. */
  uint32_t asm_gen, hold_asm_gen;
  uint8_t asm_open;
  size_t asm_reported_bytes;
  /* Bulk payload reassembly (stream_bulk.c).  A payload may span several
   * transfers; these describe the one currently crossing the endpoint. */
  size_t bulk_max_payload;	/* a payload ends on reaching this; 0 = not known */
  size_t bulk_payload_bytes;	/* received so far, header included */
  uint8_t bulk_payload_open;	/* header taken, more of it may follow */
  uint8_t bulk_payload_skip;	/* the rest of it is not wanted */
  uint8_t bulk_payload_bfh;	/* bmHeaderInfo from its header */
  uint8_t bulk_payload_has_data;	/* it carried image bytes */
  uint8_t bulk_payload_overflow;	/* it did not fit the frame buffer */
  const char *mjpeg_eoi_pending_reason;
  size_t size_buf;	// XXX add for boundary check
  uint8_t *outbuf, *holdbuf;
  uint8_t *frame_pool[LIBUVC_FRAME_POOL_SLOTS];
  void *frame_pool_hardware_buffers[LIBUVC_FRAME_POOL_SLOTS];
  /* Distinguishes this pool's buffers from those of every other pool. */
  uint32_t frame_pool_generation;
  size_t frame_pool_hardware_buffer_strides[LIBUVC_FRAME_POOL_SLOTS];
  uint8_t frame_pool_hardware_buffer_locked[LIBUVC_FRAME_POOL_SLOTS];
  uint32_t frame_pool_refs[LIBUVC_FRAME_POOL_SLOTS];
  /* Assembly generation whose bytes each slot holds, 0 = none (cb_mutex). */
  uint32_t frame_pool_asm_gen[LIBUVC_FRAME_POOL_SLOTS];
  uint8_t out_slot, hold_slot;
  pthread_mutex_t cb_mutex;
  pthread_cond_t cb_cond;
  unsigned int active_callbacks;  /* Atomic count, high bit set during stop (stream.c). */
  pthread_t cb_thread;
  pthread_t stall_recovery_thread;
  uint8_t stall_recovery_thread_started;
  uint8_t stall_recovery_stop;
  uint8_t pending_clear_halt_ep;
  uint8_t stalled_transfer_slots[LIBUVC_MAX_TRANSFER_BUFS];
  uint8_t iso_transfer_pending[LIBUVC_MAX_TRANSFER_BUFS];
  uint32_t last_polled_seq;
  uvc_frame_callback_t *user_cb;
  void *user_ptr;
  uint32_t num_transfer_bufs;
  uint32_t next_iso_transfer_id;
  struct libusb_transfer *transfers[LIBUVC_MAX_TRANSFER_BUFS];
  uint8_t *transfer_bufs[LIBUVC_MAX_TRANSFER_BUFS];
  struct uvc_frame frame;
  enum uvc_frame_format frame_format;

  /** Set to 1 once the first bulk/iso payload with real video data has been
   *  received.  Used to suppress clear_halt on ERR packets that arrive before
   *  streaming is established — many devices set ERR=1 on their startup header
   *  to signal "no prior frame was complete", which is not a real stall. */
  uint8_t first_video_payload_received;

  /** CLOCK_MONOTONIC ns when streaming transfers were submitted (diag); 0 = unset */
  uint64_t diag_xfer_epoch_ns;
  uint8_t diag_logged_first_xfer_done;
  uint8_t diag_logged_first_xfer_issue;
  uint8_t diag_logged_first_payload;
  uint8_t diag_logged_first_swap;
  /** Bulk-only: count TIMEOUT completions before first video payload */
  uint16_t diag_bulk_timeout_count_before_payload;
  uint32_t diag_mjpeg_publish_count;
  uint32_t diag_mjpeg_drop_count;
  /* Payload headers seen with the BFH ERR bit set (rate-limits the log line). */
  uint32_t diag_bfh_err_packets;
  uint32_t diag_selected_frame_interval_100ns;
  int32_t diag_selected_altsetting;
  uint8_t diag_selected_isochronous;
  size_t diag_last_mjpeg_bytes;
  uint32_t diag_last_mjpeg_pts;
  uint32_t diag_last_mjpeg_scr;
  uint32_t diag_last_mjpeg_sample_hash;
  uint32_t diag_last_mjpeg_header_hash;
  uint16_t diag_last_mjpeg_restart_interval;
  size_t diag_iso_payload_bytes;
  uint32_t diag_iso_payload_hash;
  uint32_t diag_iso_payload_packets;
  uint32_t diag_iso_packet_errors;
  uint32_t diag_iso_zero_packets;
  uint32_t diag_iso_overflow_count;
  uint32_t diag_iso_eof_empty_count;
  uint32_t diag_iso_short_packets;
  uint32_t diag_iso_min_packet_len;
  uint32_t diag_iso_max_packet_len;
  uint32_t diag_iso_packet_len_hash;
  /* Per-transaction size of a high-bandwidth ISO endpoint (0 otherwise), and
   * how many host-merged packets were split back apart (see stream_iso.c). */
  uint32_t iso_txn_size;
  uint32_t diag_iso_demerged;
};

/** Handle on an open UVC device
 *
 * @todo move most of this into a uvc_device struct?
 */
struct uvc_device_handle {
  struct uvc_device *dev;
  /** What uvc_set_frame_timeline_enabled() last asked for; streams start with it. */
  uint8_t frame_timeline_requested;
  struct uvc_device_handle *prev, *next;
  /** Underlying USB device handle */
  libusb_device_handle *usb_devh;
  struct uvc_device_info *info;
  struct libusb_transfer *status_xfer;
  pthread_mutex_t status_mutex;	// XXX saki
  /** status_xfer was handed to libusb at least once. */
  uint8_t status_xfer_submitted;
  /** Set (under status_mutex) once the handle is closing: the status callback
   * must neither run user callbacks nor resubmit. */
  uint8_t status_closing;
  /** The status transfer could not be reaped before close; it and this
   * handle's memory are deliberately left allocated (see uvc_free_devh). */
  uint8_t status_xfer_orphaned;
  /** Set by the status callback when it leaves the transfer idle for good.
   * An int because libusb polls it as a "completed" flag. */
  int status_xfer_idle;
  uint8_t status_buf[32];
  /** Function to call when we receive status updates from the camera */
  uvc_status_callback_t *status_cb;
  void *status_user_ptr;
  /** Function to call when we receive button events from the camera */
  uvc_button_callback_t *button_cb;
  void *button_user_ptr;

  uvc_stream_handle_t *streams;
  uvc_publish_callback_t *publish_cb;
  uvc_assembly_callback_t *assembly_cb;
  void *usb_cb_user_ptr;
  uint8_t reset_on_release_if;	// XXX whether interface alt setting needs to reset to 0.
};

/** Context within which we communicate with devices */
struct uvc_context {
  /** Underlying context for USB communication */
  struct libusb_context *usb_ctx;
  /** True if libuvc initialized the underlying USB context */
  uint8_t own_usb_ctx;
  /** List of open devices in this context */
  uvc_device_handle_t *open_devices;
  pthread_t handler_thread;
  uint8_t kill_handler_thread;
};

uvc_error_t uvc_query_stream_ctrl(
    uvc_device_handle_t *devh,
    uvc_stream_ctrl_t *ctrl,
    uint8_t probe,
    enum uvc_req_code req);

uvc_error_t uvc_start_handler_thread(uvc_context_t *ctx);
const struct libusb_interface *_uvc_find_usb_interface(
    const struct libusb_config_descriptor *config, int interface_number);
uvc_error_t uvc_claim_if(uvc_device_handle_t *devh, int idx);
uvc_error_t uvc_release_if(uvc_device_handle_t *devh, int idx);

#endif // !def(LIBUVC_INTERNAL_H)
/** @endcond */

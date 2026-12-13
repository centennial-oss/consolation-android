#ifndef LIBUVC_H
#define LIBUVC_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h> // FILE
#include <libusb/libusb.h>
#include <libuvc/libuvc_config.h>

/** UVC error types, based on libusb errors
 * @ingroup diag
 */
typedef enum uvc_error {
	/** Success (no error) */
	UVC_SUCCESS = 0,
	/** Input/output error */
	UVC_ERROR_IO = -1,
	/** Invalid parameter */
	UVC_ERROR_INVALID_PARAM = -2,
	/** Access denied */
	UVC_ERROR_ACCESS = -3,
	/** No such device */
	UVC_ERROR_NO_DEVICE = -4,
	/** Entity not found */
	UVC_ERROR_NOT_FOUND = -5,
	/** Resource busy */
	UVC_ERROR_BUSY = -6,
	/** Operation timed out */
	UVC_ERROR_TIMEOUT = -7,
	/** Overflow */
	UVC_ERROR_OVERFLOW = -8,
	/** Pipe error */
	UVC_ERROR_PIPE = -9,
	/** System call interrupted */
	UVC_ERROR_INTERRUPTED = -10,
	/** Insufficient memory */
	UVC_ERROR_NO_MEM = -11,
	/** Operation not supported */
	UVC_ERROR_NOT_SUPPORTED = -12,
	/** Device is not UVC-compliant */
	UVC_ERROR_INVALID_DEVICE = -50,
	/** Mode not supported */
	UVC_ERROR_INVALID_MODE = -51,
	/** Resource has a callback (can't use polling and async) */
	UVC_ERROR_CALLBACK_EXISTS = -52,
	/** Undefined error */
	UVC_ERROR_OTHER = -99
} uvc_error_t;

/**
 * Table 4-7 VC Request Error Code Control XXX add saki@serenegiant.com
 */
typedef enum uvc_vc_error_code_control {
	UVC_ERROR_CODECTRL_NO_ERROR = 0x00,
	UVC_ERROR_CODECTRL_NOT_READY = 0x01,
	UVC_ERROR_CODECTRL_WRONG_STATE = 0x02,
	UVC_ERROR_CODECTRL_POWER = 0x03,
	UVC_ERROR_CODECTRL_OUT_OF_RANGE = 0x04,
	UVC_ERROR_CODECTRL_INVALID_UINT = 0x05,
	UVC_ERROR_CODECTRL_INVALID_CONTROL = 0x06,
	UVC_ERROR_CODECTRL_INVALID_REQUEST = 0x07,
	UVC_ERROR_CODECTRL_INVALID_VALUE = 0x08,
	UVC_ERROR_CODECTRL_UNKNOWN = 0xff
} uvc_vc_error_code_control_t;

/**
 * VS Request Error Code Control XXX add saki@serenegiant.com
 */
typedef enum uvc_vs_error_code_control {
	UVC_VS_ERROR_CODECTRL_NO_ERROR = 0,
	UVC_VS_ERROR_CODECTRL_PROTECTED = 1,
	UVC_VS_ERROR_CODECTRL_IN_BUFEER_UNDERRUN = 2,
	UVC_VS_ERROR_CODECTRL_DATA_DISCONTINUITY = 3,
	UVC_VS_ERROR_CODECTRL_OUT_BUFEER_UNDERRUN = 4,
	UVC_VS_ERROR_CODECTRL_OUT_BUFEER_OVERRUN = 5,
	UVC_VS_ERROR_CODECTRL_FORMAT_CHANGE = 6,
	UVC_VS_ERROR_CODECTRL_STILL_CAPTURE_ERROR = 7,
	UVC_VS_ERROR_CODECTRL_UNKNOWN = 8,
} uvc_vs_error_code_control_t;

/** Color coding of stream, transport-independent
 * @ingroup streaming
 */
enum uvc_frame_format {
	UVC_FRAME_FORMAT_UNKNOWN = 0,
	/** Any supported format */
	UVC_FRAME_FORMAT_ANY = 0,
	UVC_FRAME_FORMAT_UNCOMPRESSED,
	UVC_FRAME_FORMAT_COMPRESSED,
	/** YUYV/YUV2/YUV422: YUV encoding with one luminance value per pixel and
	 * one UV (chrominance) pair for every two pixels.
	 */
	UVC_FRAME_FORMAT_YUYV,
	UVC_FRAME_FORMAT_UYVY,
	/** 16-bits RGB */
	UVC_FRAME_FORMAT_RGB565,	// RGB565
	/** 24-bit RGB */
	UVC_FRAME_FORMAT_RGB,		// RGB888
	UVC_FRAME_FORMAT_BGR,		// BGR888
	/* 32-bits RGB */
	UVC_FRAME_FORMAT_RGBX,		// RGBX8888
	/** Motion-JPEG (or JPEG) encoded images */
	UVC_FRAME_FORMAT_MJPEG,
	/** H.264 encoded frame-based stream */
	UVC_FRAME_FORMAT_H264,
	/** NV12 4:2:0 semi-planar YUV */
	UVC_FRAME_FORMAT_NV12,
	/** YU12 / I420 4:2:0 planar YUV */
	UVC_FRAME_FORMAT_YU12,
	/** P010 4:2:0 semi-planar 10-bit YUV in 16-bit containers */
	UVC_FRAME_FORMAT_P010,
	UVC_FRAME_FORMAT_GRAY8,
	UVC_FRAME_FORMAT_BY8,
	/** Internal first-party planar YUV output from TurboJPEG MJPEG decode. */
	UVC_FRAME_FORMAT_MJPEG_YUV_PLANAR,
	/** Number of formats understood */
	UVC_FRAME_FORMAT_COUNT,
};

typedef enum uvc_rgbx_converter_backend {
	UVC_RGBX_CONVERTER_BACKEND_INTERNAL = 0,
	UVC_RGBX_CONVERTER_BACKEND_LIBYUV = 1,
} uvc_rgbx_converter_backend_t;

/* UVC_COLOR_FORMAT_* have been replaced with UVC_FRAME_FORMAT_*. Please use
 * UVC_FRAME_FORMAT_* instead of using these. */
#define UVC_COLOR_FORMAT_UNKNOWN UVC_FRAME_FORMAT_UNKNOWN
#define UVC_COLOR_FORMAT_UNCOMPRESSED UVC_FRAME_FORMAT_UNCOMPRESSED
#define UVC_COLOR_FORMAT_COMPRESSED UVC_FRAME_FORMAT_COMPRESSED
#define UVC_COLOR_FORMAT_YUYV UVC_FRAME_FORMAT_YUYV
#define UVC_COLOR_FORMAT_UYVY UVC_FRAME_FORMAT_UYVY
#define UVC_COLOR_FORMAT_RGB UVC_FRAME_FORMAT_RGB
#define UVC_COLOR_FORMAT_BGR UVC_FRAME_FORMAT_BGR
#define UVC_COLOR_FORMAT_RGB565 UVC_FRAME_FORMAT_RGB565	// XXX
#define UVC_COLOR_FORMAT_RGBX UVC_FRAME_FORMAT_RGBX		// XXX
#define UVC_COLOR_FORMAT_MJPEG UVC_FRAME_FORMAT_MJPEG
#define UVC_COLOR_FORMAT_H264 UVC_FRAME_FORMAT_H264
#define UVC_COLOR_FORMAT_NV12 UVC_FRAME_FORMAT_NV12
#define UVC_COLOR_FORMAT_YU12 UVC_FRAME_FORMAT_YU12
#define UVC_COLOR_FORMAT_P010 UVC_FRAME_FORMAT_P010
#define UVC_COLOR_FORMAT_GRAY8 UVC_FRAME_FORMAT_GRAY8

/** VideoStreaming interface descriptor subtype (A.6) */
enum uvc_vs_desc_subtype {
  UVC_VS_UNDEFINED = 0x00,
  UVC_VS_INPUT_HEADER = 0x01,
  UVC_VS_OUTPUT_HEADER = 0x02,
  UVC_VS_STILL_IMAGE_FRAME = 0x03,
  UVC_VS_FORMAT_UNCOMPRESSED = 0x04,
  UVC_VS_FRAME_UNCOMPRESSED = 0x05,
  UVC_VS_FORMAT_MJPEG = 0x06,
  UVC_VS_FRAME_MJPEG = 0x07,
  UVC_VS_FORMAT_MPEG2TS = 0x0a,
  UVC_VS_FORMAT_DV = 0x0c,
  UVC_VS_COLORFORMAT = 0x0d,
  UVC_VS_FORMAT_FRAME_BASED = 0x10,
  UVC_VS_FRAME_FRAME_BASED = 0x11,
  UVC_VS_FORMAT_STREAM_BASED = 0x12
};

struct uvc_format_desc;
struct uvc_frame_desc;

/** Frame descriptor
 *
 * A "frame" is a configuration of a streaming format
 * for a particular image size at one of possibly several
 * available frame rates.
 */
typedef struct uvc_frame_desc {
  struct uvc_format_desc *parent;
  struct uvc_frame_desc *prev, *next;
  /** Type of frame, such as JPEG frame or uncompressed frme */
  enum uvc_vs_desc_subtype bDescriptorSubtype;
  /** Index of the frame within the list of specs available for this format */
  uint8_t bFrameIndex;
  uint8_t bmCapabilities;
  /** Image width */
  uint16_t wWidth;
  /** Image height */
  uint16_t wHeight;
  /** Bitrate of corresponding stream at minimal frame rate */
  uint32_t dwMinBitRate;
  /** Bitrate of corresponding stream at maximal frame rate */
  uint32_t dwMaxBitRate;
  /** Maximum number of bytes for a video frame */
  uint32_t dwMaxVideoFrameBufferSize;
  /** Default frame interval (in 100ns units) */
  uint32_t dwDefaultFrameInterval;
  /** Minimum frame interval for continuous mode (100ns units) */
  uint32_t dwMinFrameInterval;
  /** Maximum frame interval for continuous mode (100ns units) */
  uint32_t dwMaxFrameInterval;
  /** Granularity of frame interval range for continuous mode (100ns) */
  uint32_t dwFrameIntervalStep;
  /** Frame intervals */
  uint8_t bFrameIntervalType;
  /** number of bytes per line */
  uint32_t dwBytesPerLine;
  /** Available frame rates, zero-terminated (in 100ns units) */
  uint32_t *intervals;
} uvc_frame_desc_t;

/** Format descriptor
 *
 * A "format" determines a stream's image type (e.g., raw YUYV or JPEG)
 * and includes many "frame" configurations.
 */
typedef struct uvc_format_desc {
  struct uvc_streaming_interface *parent;
  struct uvc_format_desc *prev, *next;
  /** Type of image stream, such as JPEG or uncompressed. */
  enum uvc_vs_desc_subtype bDescriptorSubtype;
  /** Identifier of this format within the VS interface's format list */
  uint8_t bFormatIndex;
  uint8_t bNumFrameDescriptors;
  /** Format specifier */
  union {
    uint8_t guidFormat[16];
    uint8_t fourccFormat[4];
  };
  /** Format-specific data */
  union {
    /** BPP for uncompressed stream */
    uint8_t bBitsPerPixel;
    /** Flags for JPEG stream */
    uint8_t bmFlags;
  };
  /** Default {uvc_frame_desc} to choose given this format */
  uint8_t bDefaultFrameIndex;
  uint8_t bAspectRatioX;
  uint8_t bAspectRatioY;
  uint8_t bmInterlaceFlags;
  uint8_t bCopyProtect;
  uint8_t bVariableSize;
  /** Available frame specifications for this format */
  struct uvc_frame_desc *frame_descs;
} uvc_format_desc_t;

/** UVC request code (A.8) */
enum uvc_req_code {
	UVC_RC_UNDEFINED = 0x00,
	UVC_SET_CUR = 0x01,			// bmRequestType=0x21
	UVC_GET_CUR = 0x81,			// bmRequestType=0xa1
	UVC_GET_MIN = 0x82,			// ↑
	UVC_GET_MAX = 0x83,			// ↑
	UVC_GET_RES = 0x84,			// ↑
	UVC_GET_LEN = 0x85,			// ↑
	UVC_GET_INFO = 0x86,		// ↑
	UVC_GET_DEF = 0x87			// ↑
};

enum uvc_device_power_mode {
	UVC_VC_VIDEO_POWER_MODE_FULL = 0x000b,
	UVC_VC_VIDEO_POWER_MODE_DEVICE_DEPENDENT = 0x001b,
};

/** Camera terminal control selector (A.9.4) */
enum uvc_ct_ctrl_selector {
	UVC_CT_CONTROL_UNDEFINED = 0x00,
	UVC_CT_SCANNING_MODE_CONTROL = 0x01,
	UVC_CT_AE_MODE_CONTROL = 0x02,
	UVC_CT_AE_PRIORITY_CONTROL = 0x03,
	UVC_CT_EXPOSURE_TIME_ABSOLUTE_CONTROL = 0x04,
	UVC_CT_EXPOSURE_TIME_RELATIVE_CONTROL = 0x05,
	UVC_CT_FOCUS_ABSOLUTE_CONTROL = 0x06,
	UVC_CT_FOCUS_RELATIVE_CONTROL = 0x07,
	UVC_CT_FOCUS_AUTO_CONTROL = 0x08,
	UVC_CT_IRIS_ABSOLUTE_CONTROL = 0x09,
	UVC_CT_IRIS_RELATIVE_CONTROL = 0x0a,
	UVC_CT_ZOOM_ABSOLUTE_CONTROL = 0x0b,
	UVC_CT_ZOOM_RELATIVE_CONTROL = 0x0c,
	UVC_CT_PANTILT_ABSOLUTE_CONTROL = 0x0d,
	UVC_CT_PANTILT_RELATIVE_CONTROL = 0x0e,
	UVC_CT_ROLL_ABSOLUTE_CONTROL = 0x0f,
	UVC_CT_ROLL_RELATIVE_CONTROL = 0x10,
	UVC_CT_PRIVACY_CONTROL = 0x11,
	UVC_CT_FOCUS_SIMPLE_CONTROL = 0x12,
	UVC_CT_DIGITAL_WINDOW_CONTROL = 0x13,
	UVC_CT_REGION_OF_INTEREST_CONTROL = 0x14
};

/** Processing unit control selector (A.9.5) */
enum uvc_pu_ctrl_selector {
	UVC_PU_CONTROL_UNDEFINED = 0x00,
	UVC_PU_BACKLIGHT_COMPENSATION_CONTROL = 0x01,
	UVC_PU_BRIGHTNESS_CONTROL = 0x02,
	UVC_PU_CONTRAST_CONTROL = 0x03,
	UVC_PU_GAIN_CONTROL = 0x04,
	UVC_PU_POWER_LINE_FREQUENCY_CONTROL = 0x05,
	UVC_PU_HUE_CONTROL = 0x06,
	UVC_PU_SATURATION_CONTROL = 0x07,
	UVC_PU_SHARPNESS_CONTROL = 0x08,
	UVC_PU_GAMMA_CONTROL = 0x09,
	UVC_PU_WHITE_BALANCE_TEMPERATURE_CONTROL = 0x0a,
	UVC_PU_WHITE_BALANCE_TEMPERATURE_AUTO_CONTROL = 0x0b,
	UVC_PU_WHITE_BALANCE_COMPONENT_CONTROL = 0x0c,
	UVC_PU_WHITE_BALANCE_COMPONENT_AUTO_CONTROL = 0x0d,
	UVC_PU_DIGITAL_MULTIPLIER_CONTROL = 0x0e,
	UVC_PU_DIGITAL_MULTIPLIER_LIMIT_CONTROL = 0x0f,
	UVC_PU_HUE_AUTO_CONTROL = 0x10,
	UVC_PU_ANALOG_VIDEO_STANDARD_CONTROL = 0x11,
	UVC_PU_ANALOG_LOCK_STATUS_CONTROL = 0x12,
	UVC_PU_CONTRAST_AUTO_CONTROL = 0x13,		// XXX
};

/** USB terminal type (B.1) */
enum uvc_term_type {
	UVC_TT_VENDOR_SPECIFIC = 0x0100,
	UVC_TT_STREAMING = 0x0101
};

/** Input terminal type (B.2) */
enum uvc_it_type {
	UVC_ITT_VENDOR_SPECIFIC = 0x0200,
	UVC_ITT_CAMERA = 0x0201,
	UVC_ITT_MEDIA_TRANSPORT_INPUT = 0x0202
};

/** Output terminal type (B.3) */
enum uvc_ot_type {
	UVC_OTT_VENDOR_SPECIFIC = 0x0300,
	UVC_OTT_DISPLAY = 0x0301,
	UVC_OTT_MEDIA_TRANSPORT_OUTPUT = 0x0302
};

/** External terminal type (B.4) */
enum uvc_et_type {
	UVC_EXTERNAL_VENDOR_SPECIFIC = 0x0400,
	UVC_COMPOSITE_CONNECTOR = 0x0401,
	UVC_SVIDEO_CONNECTOR = 0x0402,
	UVC_COMPONENT_CONNECTOR = 0x0403
};

/** Context, equivalent to libusb's contexts.
 *
 * May either own a libusb context or use one that's already made.
 *
 * Always create these with uvc_get_context.
 */
struct uvc_context;
typedef struct uvc_context uvc_context_t;

/** UVC device.
 *
 * Get this from uvc_get_device_list() or uvc_find_device().
 */
struct uvc_device;
typedef struct uvc_device uvc_device_t;

/** Handle on an open UVC device.
 *
 * Get one of these from uvc_open(). Once you uvc_close()
 * it, it's no longer valid.
 */
struct uvc_device_handle;
typedef struct uvc_device_handle uvc_device_handle_t;

/** Handle on an open UVC stream.
 *
 * Get one of these from uvc_stream_open*().
 * Once you uvc_stream_close() it, it will no longer be valid.
 */
struct uvc_stream_handle;
typedef struct uvc_stream_handle uvc_stream_handle_t;

/** Representation of the interface that brings data into the UVC device */
typedef struct uvc_input_terminal {
	struct uvc_input_terminal *prev, *next;
	/** Index of the terminal within the device */
	uint8_t bTerminalID;
	/** Type of terminal (e.g., camera) */
	enum uvc_it_type wTerminalType;
	uint16_t wObjectiveFocalLengthMin;
	uint16_t wObjectiveFocalLengthMax;
	uint16_t wOcularFocalLength;
	/** Camera controls (meaning of bits given in {uvc_ct_ctrl_selector}) */
	uint64_t bmControls;
	/** request code(wIndex) */
	uint16_t request;
} uvc_input_terminal_t;

typedef struct uvc_output_terminal {
	struct uvc_output_terminal *prev, *next;
	/** @todo */
	/** Index of the terminal within the device */
	uint8_t bTerminalID;
	/** Type of terminal (e.g., camera) */
	enum uvc_ot_type wTerminalType;
	uint16_t bAssocTerminal;
	uint8_t bSourceID;
	uint8_t iTerminal;
	/** request code(wIndex) */
	uint16_t request;
} uvc_output_terminal_t;

/** Represents post-capture processing functions */
typedef struct uvc_processing_unit {
	struct uvc_processing_unit *prev, *next;
	/** Index of the processing unit within the device */
	uint8_t bUnitID;
	/** Index of the terminal from which the device accepts images */
	uint8_t bSourceID;
	/** Processing controls (meaning of bits given in {uvc_pu_ctrl_selector}) */
	uint64_t bmControls;
	/** request code(wIndex) */
	uint16_t request;
} uvc_processing_unit_t;

/** Custom processing or camera-control functions */
typedef struct uvc_extension_unit {
	struct uvc_extension_unit *prev, *next;
	/** Index of the extension unit within the device */
	uint8_t bUnitID;
	/** GUID identifying the extension unit */
	uint8_t guidExtensionCode[16];
	/** Bitmap of available controls (manufacturer-dependent) */
	uint64_t bmControls;
	/** request code(wIndex) */
	uint16_t request;
} uvc_extension_unit_t;

enum uvc_status_class {
	UVC_STATUS_CLASS_CONTROL = 0x10,
	UVC_STATUS_CLASS_CONTROL_CAMERA = 0x11,
	UVC_STATUS_CLASS_CONTROL_PROCESSING = 0x12,
};

enum uvc_status_attribute {
	UVC_STATUS_ATTRIBUTE_VALUE_CHANGE = 0x00,
	UVC_STATUS_ATTRIBUTE_INFO_CHANGE = 0x01,
	UVC_STATUS_ATTRIBUTE_FAILURE_CHANGE = 0x02,
	UVC_STATUS_ATTRIBUTE_UNKNOWN = 0xff
};

/** A callback function to accept status updates
 * @ingroup device
 */
typedef void (uvc_status_callback_t)(enum uvc_status_class status_class,
		int event, int selector, enum uvc_status_attribute status_attribute,
		void *data, size_t data_len, void *user_ptr);

/** A callback function to accept button events
 * @ingroup device
 */
typedef void(uvc_button_callback_t)(int button,
                                    int state,
                                    void *user_ptr);

/** Structure representing a UVC device descriptor.
 *
 * (This isn't a standard structure.)
 */
typedef struct uvc_device_descriptor {
	/** Vendor ID */
	uint16_t idVendor;
	/** Product ID */
	uint16_t idProduct;
	/** UVC compliance level, e.g. 0x0100 (1.0), 0x0110 */
	uint16_t bcdUVC;
	/** Serial number (null if unavailable) */
	const char *serialNumber;
	/** Device-reported manufacturer name (or null) */
	const char *manufacturer;
	/** Device-reporter product name (or null) */
	const char *product;
} uvc_device_descriptor_t;

/** An image frame received from the UVC device
 * @ingroup streaming
 */
typedef struct uvc_frame {
	/** Image data for this frame */
	void *data;
	/** Size of image data buffer */
	size_t data_bytes;
	/** XXX Size of actual received data to confirm whether the received bytes is same
	 * as expected on user function when some microframes dropped */
	size_t actual_bytes;
	/** Width of image in pixels */
	uint32_t width;
	/** Height of image in pixels */
	uint32_t height;
	/** Pixel data format */
	enum uvc_frame_format frame_format;
	/** Number of bytes per horizontal line (undefined for compressed format) */
	size_t step;
	/** Frame number (may skip, but is strictly monotonically increasing) */
	uint32_t sequence;
	/** Estimate of system time when the device started capturing the image */
	struct timeval capture_time;
	/** CLOCK_MONOTONIC ns when libuvc completed assembly of this frame payload. */
	uint64_t arrival_monotonic_ns;
	/** Frame timeline, CLOCK_MONOTONIC ns, 0 when unknown: the completion
	 * callback was entered for the transfer carrying the frame's first image
	 * bytes, for the one carrying its last, and libuvc published the frame.
	 * Unlike arrival_monotonic_ns these cover reception and the wait for a
	 * frame boundary. */
	uint64_t first_data_monotonic_ns;
	uint64_t last_data_monotonic_ns;
	uint64_t publish_monotonic_ns;
	/** Longest time (ns) one of the frame's transfers waited between its
	 * completion callback and being processed (ISO ordered drain). */
	uint64_t transfer_wait_max_ns;
	/** Handle on the device that produced the image.
	 * @warning You must not call any uvc_* functions during a callback. */
	uvc_device_handle_t *source;
	/** Is the data buffer owned by the library?
	 * If 1, the data buffer can be arbitrarily reallocated by frame conversion
	 * functions.
	 * If 0, the data buffer will not be reallocated or freed by the library.
	 * Set this field to zero if you are supplying the buffer.
	 */
	uint8_t library_owns_data;
	/** @internal Borrowed frame slot owner (set by streaming path). */
	void *library_frame_owner;
	/** @internal Borrowed frame slot index (set by streaming path). */
	uint32_t library_frame_slot;
	/** @internal Optional native hardware buffer backing this borrowed slot. */
	void *library_hardware_buffer;
	/** @internal Hardware-buffer row stride in bytes when library_hardware_buffer is set. */
	size_t library_hardware_buffer_stride;
	/** @internal Identifies library_hardware_buffer for as long as it exists and
	 * is never given to another buffer (pointers are); 0 without one.  The upper
	 * 32 bits are the same for all buffers of one frame pool and differ between
	 * pools, so something cached per buffer can be dropped when they change. */
	uint64_t library_hardware_buffer_id;
	/** @internal Planar YUV metadata for UVC_FRAME_FORMAT_MJPEG_YUV_PLANAR. */
	int yuv_subsampling;
	/** Sparse content hash taken when the frame was published/produced.
	 * Consumers re-sample before use to detect the buffer changing underneath
	 * them (see uvc_frame_sample_hash). 0 = not recorded. */
	uint32_t integrity_sample_hash;
	/** Which assembly this frame came from: matches the generation reported by
	 * uvc_assembly_callback_t while the frame was still arriving.  0 when the
	 * stream reports no assembly progress. */
	uint32_t assembly_generation;
	/** Diagnostic: USB packet trace for the payloads that built this frame
	 * (ISO only).  len = actual_length incl. UVC header; flags: bit0 first
	 * packet of a libusb transfer, bit1 EOF bit set, bit2 header_len != 12,
	 * bit3 header-only (no image data).  count saturates at the array size. */
	/** Planar-MJPEG frames decoded straight into GPU-sampleable memory: one
	 * R8 AHardwareBuffer per plane (NULL past the plane count, e.g. gray).
	 * data is NULL for such frames; the renderer binds them via EGLImage.
	 * ids are unique per allocation so a renderer cache never confuses a
	 * recycled pointer with the buffer it previously mapped. */
	void *yuv_hardware_buffers[3];
	uint64_t yuv_hardware_buffer_ids[3];
	/** 1 = R8 buffers (one byte per texel); 4 = RGBA8 buffers a quarter as
	 * wide with four consecutive plane bytes packed into one texel. */
	uint32_t yuv_hardware_buffer_bytes_per_texel;
#define UVC_ISO_TRACE_MAX 512
	uint16_t iso_trace_len[UVC_ISO_TRACE_MAX];
	uint8_t iso_trace_flags[UVC_ISO_TRACE_MAX];
	uint16_t iso_trace_count;
	size_t yuv_plane_offsets[3];
	size_t yuv_plane_strides[3];
	uint32_t yuv_plane_widths[3];
	uint32_t yuv_plane_heights[3];
} uvc_frame_t;

/** A callback function to handle incoming assembled UVC frames
 * @ingroup streaming
 */
typedef void(uvc_frame_callback_t)(struct uvc_frame *frame, void *user_ptr);

/** Streaming mode, includes all information needed to select stream
 * @ingroup streaming
 */
typedef struct uvc_stream_ctrl {
	uint16_t bmHint;
	uint8_t bFormatIndex;
	uint8_t bFrameIndex;
	uint32_t dwFrameInterval;
	uint16_t wKeyFrameRate;
	uint16_t wPFrameRate;
	uint16_t wCompQuality;
	uint16_t wCompWindowSize;
	uint16_t wDelay;
	uint32_t dwMaxVideoFrameSize;
	uint32_t dwMaxPayloadTransferSize;
	/** XXX add UVC 1.1 parameters */
	uint32_t dwClockFrequency;
	uint8_t bmFramingInfo;
	uint8_t bPreferedVersion;
	uint8_t bMinVersion;
	uint8_t bMaxVersion;
	/** XXX add UVC 1.5 parameters */
	uint8_t bUsage;
	uint8_t bBitDepthLuma;
	uint8_t bmSettings;
	uint8_t bMaxNumberOfRefFramesPlus1;
	uint16_t bmRateControlModes;
	uint64_t bmLayoutPerStream;
	//
	uint8_t bInterfaceNumber;
} uvc_stream_ctrl_t;

uvc_error_t uvc_init(uvc_context_t **ctx, struct libusb_context *usb_ctx);
uvc_error_t uvc_init2(uvc_context_t **ctx, struct libusb_context *usb_ctx, const char *usbfs);
void uvc_exit(uvc_context_t *ctx);

uvc_error_t uvc_get_device_list(uvc_context_t *ctx, uvc_device_t ***list);
void uvc_free_device_list(uvc_device_t **list, uint8_t unref_devices);

uvc_error_t uvc_get_device_descriptor(uvc_device_t *dev,
		uvc_device_descriptor_t **desc);
void uvc_free_device_descriptor(uvc_device_descriptor_t *desc);

uint8_t uvc_get_bus_number(uvc_device_t *dev);
uint8_t uvc_get_device_address(uvc_device_t *dev);

uvc_error_t uvc_find_device(uvc_context_t *ctx, uvc_device_t **dev, int vid,
		int pid, const char *sn);

uvc_error_t uvc_find_device2(uvc_context_t *ctx, uvc_device_t **dev, int vid,
		int pid, const char *sn, int fd);
// XXX
uvc_error_t uvc_get_device_with_fd(uvc_context_t *ctx, uvc_device_t **device,
		int vid, int pid, const char *serial, int fd, int busnum, int devaddr);

uvc_error_t uvc_open(uvc_device_t *dev, uvc_device_handle_t **devh);
void uvc_close(uvc_device_handle_t *devh);
// XXX
uvc_error_t uvc_set_reset_altsetting(uvc_device_handle_t *devh, uint8_t reset_on_release_if);

uvc_device_t *uvc_get_device(uvc_device_handle_t *devh);
libusb_device_handle *uvc_get_libusb_handle(uvc_device_handle_t *devh);

void uvc_ref_device(uvc_device_t *dev);
void uvc_unref_device(uvc_device_t *dev);

void uvc_set_status_callback(uvc_device_handle_t *devh,
		uvc_status_callback_t cb, void *user_ptr);

void uvc_set_button_callback(uvc_device_handle_t *devh,
                             uvc_button_callback_t cb,
                             void *user_ptr);

/* ---- Callbacks that run on the USB event thread ----
 *
 * The frame callback given to uvc_start_streaming() runs on a helper thread,
 * one wake-up behind the USB thread.  These two run on the USB thread itself,
 * so they must be short and must never block on work: hand off and return.
 * Both are optional and apply to streams started after they are set.
 */

/** A complete, valid frame was just published.  `frame` borrows a pool slot
 * for the duration of the call only; uvc_frame_retain() it to keep the bytes.
 * Return non-zero to take the frame: the regular frame callback is then not
 * invoked (and its thread not woken) for it.  Return 0 to let the frame go to
 * the regular callback as usual. */
typedef int (uvc_publish_callback_t)(struct uvc_frame *frame, void *user_ptr);

enum uvc_assembly_event_type {
	/** More bytes of the frame being assembled are readable. */
	UVC_ASSEMBLY_PROGRESS = 1,
	/** The frame being assembled was thrown away (transport error, bad
	 * markers, ...).  Nothing read from it may be shown. */
	UVC_ASSEMBLY_DISCARDED = 2
};

/** Progress of the (MJPEG) frame currently being assembled.
 *
 * Reported every time bytes are added to the frame, which on isochronous
 * streams is once per packet: keep the callback to a few stores.  Whether a
 * report is worth waking a reader for is the listener's call.
 *
 * data[0 .. bytes) is stable and may be read from any thread until the frame
 * of this generation is published or discarded; bytes past that are still
 * being written.  A reader that is still going when the generation changes
 * must discard what it produced.  A published frame carries the same number
 * in uvc_frame_t::assembly_generation, and its data pointer equals `data`.
 *
 * The memory is reused for a later frame once this one is discarded, or
 * published and let go of by its consumers.  A reader on another thread keeps
 * it from being reused under it by bracketing its reads of a generation with
 * uvc_assembly_retain() and uvc_assembly_release(), passing the `owner` and
 * `slot` of a progress event.  While the reference is held the library writes
 * nothing there but the rest of that same frame: after a discard it assembles
 * elsewhere (or drops input while it has nowhere to).
 */
typedef struct uvc_assembly_event {
	enum uvc_assembly_event_type type;
	uint32_t generation;
	const uint8_t *data;
	size_t bytes;
	/** The JPEG end-of-image marker has arrived: `bytes` is the whole image.
	 * The frame is still not known to be valid until it is published. */
	uint8_t complete;
	/** UVC_ASSEMBLY_PROGRESS: where `data` lives, for uvc_assembly_retain(). */
	void *owner;
	uint32_t slot;
} uvc_assembly_event_t;

typedef void (uvc_assembly_callback_t)(const uvc_assembly_event_t *event, void *user_ptr);

/** Take a reference on the memory of the frame of `generation`, from any
 * thread.  Returns 1 if taken; 0 if that frame is no longer there (it was
 * discarded, or its memory already reused), in which case nothing may be
 * read.  Each 1 is paired with one uvc_assembly_release(), made before the
 * stream is stopped. */
int uvc_assembly_retain(void *owner, uint32_t slot, uint32_t generation);
void uvc_assembly_release(void *owner, uint32_t slot);

void uvc_set_usb_thread_callbacks(uvc_device_handle_t *devh,
		uvc_publish_callback_t *publish_cb,
		uvc_assembly_callback_t *assembly_cb,
		void *user_ptr);

const uvc_input_terminal_t *uvc_get_input_terminals(uvc_device_handle_t *devh);
const uvc_output_terminal_t *uvc_get_output_terminals(uvc_device_handle_t *devh);
const uvc_processing_unit_t *uvc_get_processing_units(uvc_device_handle_t *devh);
const uvc_extension_unit_t *uvc_get_extension_units(uvc_device_handle_t *devh);

uvc_error_t uvc_get_stream_ctrl_format_size(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, enum uvc_frame_format format, int width,
		int height, int fps);
uvc_error_t uvc_get_stream_ctrl_format_size_fps(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, enum uvc_frame_format cf, int width,
		int height, int min_fps, int max_fps);	// XXX added

uvc_error_t uvc_probe_stream_ctrl(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl);

uvc_error_t uvc_get_frame_desc(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, uvc_frame_desc_t **desc);

uvc_error_t uvc_start_streaming(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, uvc_frame_callback_t *cb, void *user_ptr,
		uint8_t flags);
uvc_error_t uvc_start_streaming_bandwidth(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, uvc_frame_callback_t *cb, void *user_ptr,
		float bandwidth,
		uint8_t flags);	// XXX added saki

uvc_error_t uvc_start_iso_streaming(uvc_device_handle_t *devh,
		uvc_stream_ctrl_t *ctrl, uvc_frame_callback_t *cb, void *user_ptr);

void uvc_stop_streaming(uvc_device_handle_t *devh);

uvc_error_t uvc_stream_open_ctrl(uvc_device_handle_t *devh,
		uvc_stream_handle_t **strmh, uvc_stream_ctrl_t *ctrl);
uvc_error_t uvc_stream_ctrl(uvc_stream_handle_t *strmh,
		uvc_stream_ctrl_t *ctrl);
uvc_error_t uvc_stream_start(uvc_stream_handle_t *strmh,
		uvc_frame_callback_t *cb, void *user_ptr, uint8_t flags);
uvc_error_t uvc_stream_start_bandwidth(uvc_stream_handle_t *strmh,
		uvc_frame_callback_t *cb, void *user_ptr, float bandwidth, uint8_t flags);	// XXX added saki
uvc_error_t uvc_stream_start_iso(uvc_stream_handle_t *strmh,
		uvc_frame_callback_t *cb, void *user_ptr);
uvc_error_t uvc_stream_get_frame(uvc_stream_handle_t *strmh,
		uvc_frame_t **frame, int32_t timeout_us);
uvc_error_t uvc_stream_stop(uvc_stream_handle_t *strmh);
void uvc_stream_close(uvc_stream_handle_t *strmh);
/** Turn timestamping of transfers and frames (the frame timeline: the
 * first_data/last_data/publish times of uvc_frame) on or off, for the running
 * stream and for streams started later.  Off until asked for.  The system
 * property debug.consolation.frame_timeline overrides it: 1 forces it on, 0
 * off.  A frame partly received when it changes carries no times. */
void uvc_set_frame_timeline_enabled(uvc_device_handle_t *devh, int enabled);
uvc_error_t uvc_get_stream_runtime_diag(uvc_device_handle_t *devh,
		uint32_t *frame_interval_100ns,
		int *altsetting,
		uint8_t *is_isochronous,
		uint32_t *published_count,
		uint32_t *dropped_before_cb_count);

// Generic Controls
int uvc_get_ctrl_len(uvc_device_handle_t *devh, uint8_t unit, uint8_t ctrl);
int uvc_get_ctrl(uvc_device_handle_t *devh, uint8_t unit, uint8_t ctrl,
		void *data, int len, enum uvc_req_code req_code);
int uvc_set_ctrl(uvc_device_handle_t *devh, uint8_t unit, uint8_t ctrl,
		void *data, int len);

// Camera Controls
uvc_error_t uvc_vc_get_error_code(uvc_device_handle_t *devh,
		uvc_vc_error_code_control_t *error_code, enum uvc_req_code req_code);	// XXX added saki
uvc_error_t uvc_vs_get_error_code(uvc_device_handle_t *devh,
		uvc_vs_error_code_control_t *error_code, enum uvc_req_code req_code);	// XXX added saki
uvc_error_t uvc_get_power_mode(uvc_device_handle_t *devh,
		enum uvc_device_power_mode *mode, enum uvc_req_code req_code);
uvc_error_t uvc_set_power_mode(uvc_device_handle_t *devh,
		enum uvc_device_power_mode mode);
//----------------------------------------------------------------------
uvc_error_t uvc_get_scanning_mode(uvc_device_handle_t *devh, uint8_t *mode,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_scanning_mode(uvc_device_handle_t *devh, uint8_t mode);
//----------------------------------------------------------------------
uvc_error_t uvc_get_ae_mode(uvc_device_handle_t *devh, uint8_t *mode,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_ae_mode(uvc_device_handle_t *devh, uint8_t mode);
//----------------------------------------------------------------------
uvc_error_t uvc_get_ae_priority(uvc_device_handle_t *devh, uint8_t *priority,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_ae_priority(uvc_device_handle_t *devh, uint8_t priority);
//----------------------------------------------------------------------
uvc_error_t uvc_get_exposure_abs(uvc_device_handle_t *devh, int *time,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_exposure_abs(uvc_device_handle_t *devh, int time);
//----------------------------------------------------------------------
uvc_error_t uvc_get_exposure_rel(uvc_device_handle_t *devh, int *step,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_exposure_rel(uvc_device_handle_t *devh, int step);
//----------------------------------------------------------------------
uvc_error_t uvc_get_focus_abs(uvc_device_handle_t *devh, short *focus,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_focus_abs(uvc_device_handle_t *devh, short focus);
//----------------------------------------------------------------------
uvc_error_t uvc_get_focus_rel(uvc_device_handle_t *devh, int8_t *focus, uint8_t *speed,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_focus_rel(uvc_device_handle_t *devh, int8_t focus, uint8_t speed);
//----------------------------------------------------------------------
uvc_error_t uvc_get_focus_simple_range(uvc_device_handle_t *devh, uint8_t* focus,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_focus_simple_range(uvc_device_handle_t *devh, uint8_t focus);
//----------------------------------------------------------------------
uvc_error_t uvc_get_focus_auto(uvc_device_handle_t *devh, uint8_t *autofocus,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_focus_auto(uvc_device_handle_t *devh, uint8_t autofocus);
//----------------------------------------------------------------------
uvc_error_t uvc_get_iris_abs(uvc_device_handle_t *devh, uint16_t *iris,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_iris_abs(uvc_device_handle_t *devh, uint16_t iris);
//----------------------------------------------------------------------
uvc_error_t uvc_get_iris_rel(uvc_device_handle_t *devh, uint8_t *iris,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_iris_rel(uvc_device_handle_t *devh, uint8_t iris);
//----------------------------------------------------------------------
uvc_error_t uvc_get_zoom_abs(uvc_device_handle_t *devh, uint16_t *zoom,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_zoom_abs(uvc_device_handle_t *devh, uint16_t zoom);
//----------------------------------------------------------------------
uvc_error_t uvc_get_zoom_rel(uvc_device_handle_t *devh, int8_t *zoom, uint8_t *isdigital, uint8_t *speed,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_zoom_rel(uvc_device_handle_t *devh, int8_t zoom, uint8_t isdigital, uint8_t speed);
//----------------------------------------------------------------------
uvc_error_t uvc_get_pantilt_abs(uvc_device_handle_t *devh, int32_t* pan, int32_t* tilt, enum uvc_req_code req_code);
uvc_error_t uvc_set_pantilt_abs(uvc_device_handle_t *devh, int32_t pan, int32_t tilt);
uvc_error_t uvc_get_pantilt_rel(uvc_device_handle_t *devh, int8_t* pan_rel, uint8_t* pan_speed, int8_t* tilt_rel, uint8_t* tilt_speed, enum uvc_req_code req_code);
uvc_error_t uvc_set_pantilt_rel(uvc_device_handle_t *devh, int8_t pan_rel, uint8_t pan_speed, int8_t tilt_rel, uint8_t tilt_speed);
//----------------------------------------------------------------------
uvc_error_t uvc_get_roll_abs(uvc_device_handle_t *devh, int16_t* roll, enum uvc_req_code req_code);
uvc_error_t uvc_set_roll_abs(uvc_device_handle_t *devh, int16_t roll);
uvc_error_t uvc_get_roll_rel(uvc_device_handle_t *devh, int8_t* roll_rel, uint8_t* speed, enum uvc_req_code req_code);
uvc_error_t uvc_set_roll_rel(uvc_device_handle_t *devh, int8_t roll_rel, uint8_t speed);
//----------------------------------------------------------------------
uvc_error_t uvc_get_privacy(uvc_device_handle_t *devh, uint8_t* privacy, enum uvc_req_code req_code);
uvc_error_t uvc_set_privacy(uvc_device_handle_t *devh, uint8_t privacy);
//----------------------------------------------------------------------
uvc_error_t uvc_get_digital_window(uvc_device_handle_t *devh, uint16_t* window_top, uint16_t* window_left, uint16_t* window_bottom, uint16_t* window_right, uint16_t* num_steps, uint16_t* num_steps_units, enum uvc_req_code req_code);
uvc_error_t uvc_set_digital_window(uvc_device_handle_t *devh, uint16_t window_top, uint16_t window_left, uint16_t window_bottom, uint16_t window_right, uint16_t num_steps, uint16_t num_steps_units);
//----------------------------------------------------------------------
uvc_error_t uvc_get_digital_roi(uvc_device_handle_t *devh, uint16_t* roi_top, uint16_t* roi_left, uint16_t* roi_bottom, uint16_t* roi_right, uint16_t* auto_controls, enum uvc_req_code req_code);
uvc_error_t uvc_set_digital_roi(uvc_device_handle_t *devh, uint16_t roi_top, uint16_t roi_left, uint16_t roi_bottom, uint16_t roi_right, uint16_t auto_controls);

//----------------------------------------------------------------------
// Processing Unit Controls
uvc_error_t uvc_get_backlight_compensation(uvc_device_handle_t *devh, int16_t *comp,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_backlight_compensation(uvc_device_handle_t *devh, int16_t comp);
//----------------------------------------------------------------------
uvc_error_t uvc_get_brightness(uvc_device_handle_t *devh, int16_t *brightness,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_brightness(uvc_device_handle_t *devh, int16_t brightness);
//----------------------------------------------------------------------
uvc_error_t uvc_get_contrast(uvc_device_handle_t *devh, uint16_t *contrast,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_contrast(uvc_device_handle_t *devh, uint16_t contrast);
//----------------------------------------------------------------------
uvc_error_t uvc_get_contrast_auto(uvc_device_handle_t *devh, uint8_t *autoContrast,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_contrast_auto(uvc_device_handle_t *devh, uint8_t autoContrast);
//----------------------------------------------------------------------
uvc_error_t uvc_get_gain(uvc_device_handle_t *devh, uint16_t *gain,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_gain(uvc_device_handle_t *devh, uint16_t gain);
//----------------------------------------------------------------------
uvc_error_t uvc_get_powerline_freqency(uvc_device_handle_t *devh, uint8_t *power_line_frequency,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_powerline_freqency(uvc_device_handle_t *devh, uint8_t power_line_frequency);
//----------------------------------------------------------------------
uvc_error_t uvc_get_hue(uvc_device_handle_t *devh, int16_t *hue,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_hue(uvc_device_handle_t *devh, int16_t hue);
//----------------------------------------------------------------------
uvc_error_t uvc_get_hue_auto(uvc_device_handle_t *devh, uint8_t *autoHue,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_hue_auto(uvc_device_handle_t *devh, uint8_t autoHue);
//----------------------------------------------------------------------
uvc_error_t uvc_get_saturation(uvc_device_handle_t *devh, uint16_t *saturation,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_saturation(uvc_device_handle_t *devh, uint16_t saturation);
//----------------------------------------------------------------------
uvc_error_t uvc_get_sharpness(uvc_device_handle_t *devh, uint16_t *sharpness,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_sharpness(uvc_device_handle_t *devh, uint16_t sharpness);
//----------------------------------------------------------------------
uvc_error_t uvc_get_gamma(uvc_device_handle_t *devh, uint16_t *gamma,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_gamma(uvc_device_handle_t *devh, uint16_t gamma);
//----------------------------------------------------------------------
uvc_error_t uvc_get_white_balance_temperature(uvc_device_handle_t *devh, uint16_t *wb_temperature,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_white_balance_temperature(uvc_device_handle_t *devh, uint16_t wb_temperature);
//----------------------------------------------------------------------
uvc_error_t uvc_get_white_balance_temperature_auto(uvc_device_handle_t *devh, uint8_t *autoWbTemp,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_white_balance_temperature_auto(uvc_device_handle_t *devh, uint8_t autoWbTemp);
//----------------------------------------------------------------------
uvc_error_t uvc_get_white_balance_component(uvc_device_handle_t *devh, uint32_t *wb_compo,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_white_balance_component(uvc_device_handle_t *devh, uint32_t wb_compo);
//----------------------------------------------------------------------
uvc_error_t uvc_get_white_balance_component_auto(uvc_device_handle_t *devh, uint8_t *autoWbCompo,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_white_balance_component_auto(uvc_device_handle_t *devh, uint8_t autoWbCompo);
//----------------------------------------------------------------------
uvc_error_t uvc_get_digital_multiplier(uvc_device_handle_t *devh, uint16_t *multiplier,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_digital_multiplier(uvc_device_handle_t *devh, uint16_t multiplier);
//----------------------------------------------------------------------
uvc_error_t uvc_get_digital_multiplier_limit(uvc_device_handle_t *devh, uint16_t *limit,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_digital_multiplier_limit(uvc_device_handle_t *devh, uint16_t limit);
//----------------------------------------------------------------------
uvc_error_t uvc_get_analog_video_standard(uvc_device_handle_t *devh, uint8_t *standard,
		enum uvc_req_code req_code);
uvc_error_t uvc_set_analog_video_standard(uvc_device_handle_t *devh, uint8_t standard);
//----------------------------------------------------------------------
uvc_error_t uvc_get_analog_video_lockstate(uvc_device_handle_t *devh, uint8_t* state, enum uvc_req_code req_code);
uvc_error_t uvc_set_analog_video_lockstate(uvc_device_handle_t *devh, uint8_t status);
//----------------------------------------------------------------------
uvc_error_t uvc_get_input_select(uvc_device_handle_t *devh, uint8_t* selector, enum uvc_req_code req_code);
uvc_error_t uvc_set_input_select(uvc_device_handle_t *devh, uint8_t selector);
//----------------------------------------------------------------------

void uvc_perror(uvc_error_t err, const char *msg);
const char* uvc_strerror(uvc_error_t err);
void uvc_print_diag(uvc_device_handle_t *devh, FILE *stream);
void uvc_print_stream_ctrl(uvc_stream_ctrl_t *ctrl, FILE *stream);

uvc_frame_t *uvc_allocate_frame(size_t data_bytes);
void uvc_free_frame(uvc_frame_t *frame);
void uvc_cleanup_frame_caches(void);
void uvc_set_rgbx_converter_backend(uvc_rgbx_converter_backend_t backend);

uvc_error_t uvc_duplicate_frame(uvc_frame_t *in, uvc_frame_t *out);
//----------------------------------------------------------------------
uvc_error_t uvc_yuyv2rgb(uvc_frame_t *in, uvc_frame_t *out);
uvc_error_t uvc_uyvy2rgb(uvc_frame_t *in, uvc_frame_t *out);
uvc_error_t uvc_any2rgb(uvc_frame_t *in, uvc_frame_t *out);
//----------------------------------------------------------------------
uvc_error_t uvc_yuyv2bgr(uvc_frame_t *in, uvc_frame_t *out);
uvc_error_t uvc_uyvy2bgr(uvc_frame_t *in, uvc_frame_t *out);
uvc_error_t uvc_any2bgr(uvc_frame_t *in, uvc_frame_t *out);

#ifdef LIBUVC_HAS_JPEG
uvc_error_t uvc_mjpeg2rgb(uvc_frame_t *in, uvc_frame_t *out);
uvc_error_t uvc_mjpeg2bgr(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_mjpeg2rgb565(uvc_frame_t *in, uvc_frame_t *out);	// XXX
uvc_error_t uvc_mjpeg2rgbx(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_mjpeg2yuyv(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_mjpeg2yuv_planar(uvc_frame_t *in, uvc_frame_t *out);
/** Parse the MJPEG header and report the planar layout tj would produce:
 * widths/heights per plane (0 for absent chroma planes on gray). */
uvc_error_t uvc_mjpeg_planar_layout(uvc_frame_t *in, uint32_t widths[3],
	uint32_t heights[3], int *subsamp);
/** Decode into caller-supplied planes (row strides in bytes). planes[1..2]
 * may be NULL for gray.  Applies the corrupt-frame warning policy. */
/* ---- Incremental MJPEG -> planar YUV decoder ----
 *
 * Decodes a JPEG while its bytes are still arriving (see
 * uvc_assembly_callback_t), reading the caller's buffer in place and writing
 * straight into the caller's planes: no intermediate copy of either.  One
 * instance decodes one image at a time and must be driven from one thread.
 *
 *   begin(data, w, h)
 *   advance(bytes) ... -> NEED_OUTPUT     header parsed: layout() is valid
 *   set_output(planes, strides)
 *   advance(bytes) ... -> NEED_DATA       call again when more bytes exist
 *   advance(bytes, no_more_data=1) -> DONE
 *   finish(frame)                         applies the corrupt-frame policy
 */
typedef struct uvc_mjpeg_stream_decoder uvc_mjpeg_stream_decoder_t;

enum uvc_mjpeg_stream_status {
	UVC_MJPEG_STREAM_UNSUPPORTED = -2,	/**< valid JPEG this decoder will not handle; use uvc_mjpeg2yuv_planes */
	UVC_MJPEG_STREAM_FAILED = -1,		/**< corrupt or truncated */
	UVC_MJPEG_STREAM_NEED_DATA = 0,
	UVC_MJPEG_STREAM_NEED_OUTPUT = 1,
	UVC_MJPEG_STREAM_DONE = 2
};

uvc_mjpeg_stream_decoder_t *uvc_mjpeg_stream_decoder_create(void);
void uvc_mjpeg_stream_decoder_destroy(uvc_mjpeg_stream_decoder_t *dec);
/** Start a new image at `data`; any image in progress is abandoned. */
void uvc_mjpeg_stream_begin(uvc_mjpeg_stream_decoder_t *dec, const uint8_t *data,
		uint32_t expected_width, uint32_t expected_height);
/** Decode as far as data[0 .. bytes_available) allows.  `no_more_data` says
 * the image will not grow further, turning "need data" into a failure. */
int uvc_mjpeg_stream_advance(uvc_mjpeg_stream_decoder_t *dec, size_t bytes_available,
		int no_more_data);
/** Plane geometry, identical to uvc_mjpeg_planar_layout(); valid from NEED_OUTPUT on. */
uvc_error_t uvc_mjpeg_stream_layout(const uvc_mjpeg_stream_decoder_t *dec,
		uint32_t widths[3], uint32_t heights[3], int *subsamp_out);
/** Row stride each plane needs at least (the decoder writes whole DCT blocks). */
uvc_error_t uvc_mjpeg_stream_min_strides(const uvc_mjpeg_stream_decoder_t *dec,
		uint32_t min_strides[3]);
uvc_error_t uvc_mjpeg_stream_set_output(uvc_mjpeg_stream_decoder_t *dec,
		unsigned char *planes[3], const int strides[3]);
/** After DONE: judge the decode the same way uvc_mjpeg2yuv_planes does
 * (libjpeg warnings mean a damaged bitstream).  `frame` is the published
 * frame the bytes turned out to belong to. */
uvc_error_t uvc_mjpeg_stream_finish(uvc_mjpeg_stream_decoder_t *dec, const uvc_frame_t *frame);
void uvc_mjpeg_stream_abort(uvc_mjpeg_stream_decoder_t *dec);

uvc_error_t uvc_mjpeg2yuv_planes(uvc_frame_t *in, unsigned char *planes[3],
	const int strides[3]);	// XXX
#endif

uvc_error_t uvc_yuyv2rgb565(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_uyvy2rgb565(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_rgb2rgb565(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_any2rgb565(uvc_frame_t *in, uvc_frame_t *out);		// XXX

uvc_error_t uvc_yuyv2rgbx(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_uyvy2rgbx(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_rgb2rgbx(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_nv122rgbx(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_yu122rgbx(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_bgr2rgbx(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_p0102rgbx(uvc_frame_t *in, uvc_frame_t *out);		// XXX
uvc_error_t uvc_any2rgbx(uvc_frame_t *in, uvc_frame_t *out);		// XXX

uvc_error_t uvc_yuyv2yuv420P(uvc_frame_t *in, uvc_frame_t *out);	// XXX
uvc_error_t uvc_yuyv2yuv420SP(uvc_frame_t *in, uvc_frame_t *out);	// XXX
uvc_error_t uvc_any2yuv420SP(uvc_frame_t *in, uvc_frame_t *out);	// XXX

uvc_error_t uvc_yuyv2iyuv420SP(uvc_frame_t *in, uvc_frame_t *out);	// XXX
uvc_error_t uvc_yuyv2iyuv420SP(uvc_frame_t *in, uvc_frame_t *out);	// XXX
uvc_error_t uvc_any2iyuv420SP(uvc_frame_t *in, uvc_frame_t *out);	// XXX

uvc_error_t uvc_any2yuyv(uvc_frame_t *in, uvc_frame_t *out);		// XXX

uvc_error_t uvc_ensure_frame_size(uvc_frame_t *frame, size_t need_bytes); // XXX
/** Retain/release borrowed stream frame buffers returned by callback/get_frame.
 * For copied/allocated frames these are no-ops.
 * uvc_frame_retain returns 1 when a library slot reference was taken, 0 when
 * the frame borrows no library slot (so the buffer is NOT protected from reuse). */
int uvc_frame_retain(uvc_frame_t *frame);
/** Sparse FNV-1a over 16 x 64-byte windows spread across [data, data+len).
 * ~1 KiB of reads regardless of frame size; cheap enough for every frame. */
/* Frame-buffer integrity probe: the producer fingerprints ~1 KiB of each
 * published frame and every later hop re-samples and compares, to catch a
 * buffer written while in flight.  It costs a handful of hash passes per frame
 * (one of them under the stream's publish lock), so it follows the runtime
 * diagnostics switch; force it with -DUVC_FRAME_INTEGRITY_CHECK=1.  When off,
 * integrity_sample_hash stays 0, which consumers read as "not recorded". */
#ifndef UVC_FRAME_INTEGRITY_CHECK
#if defined(UVC_RUNTIME_DIAG_ENABLED) && UVC_RUNTIME_DIAG_ENABLED
#define UVC_FRAME_INTEGRITY_CHECK 1
#else
#define UVC_FRAME_INTEGRITY_CHECK 0
#endif
#endif
uint32_t uvc_frame_sample_hash(const void *data, size_t len);
void uvc_frame_release(uvc_frame_t *frame);
/** Synchronize an optional AHardwareBuffer-backed borrowed frame for GPU use.
 * These are no-ops for malloc-backed frames and non-Android builds.
 * unlock makes the hardware buffer available to GPU consumers; lock reacquires
 * a CPU pointer and updates frame->data. */
uvc_error_t uvc_frame_hardware_buffer_unlock(uvc_frame_t *frame);
uvc_error_t uvc_frame_hardware_buffer_lock(uvc_frame_t *frame);
/** As uvc_frame_hardware_buffer_lock, waiting first on fence_fd (a sync fence
 * for the GPU's reads of the buffer; -1 for none).  Takes the fd. */
uvc_error_t uvc_frame_hardware_buffer_lock_after(uvc_frame_t *frame, int fence_fd);

//**********************************************************************
// added for diagnostic
// t_saki@serenegiant.com
void uvc_print_format_desc_one(uvc_format_desc_t *format_descriptors, FILE *stream);
void uvc_print_format_desc(uvc_format_desc_t *format_descriptors, FILE *stream);
void uvc_print_device_desc(uvc_device_handle_t *devh, FILE *stream);
void uvc_print_configuration_desc(uvc_device_handle_t *devh, FILE *stream);
void uvc_print_interface_desc(
	const struct libusb_interface *interface, const int num_interface,
	const char *prefix, FILE *stream);
void uvc_print_endpoint_desc(
	const struct libusb_endpoint_descriptor *endpoint, const int num_endpoint,
	const char *prefix, FILE *stream);

#define uvc_print_format_descriptor_one uvc_print_format_desc_one
#define uvc_print_format_descriptor uvc_print_format_desc
#define uvc_print_device_descriptor uvc_print_device_desc
#define uvc_print_configuration_descriptor uvc_print_configuration_desc
#define uvc_print_interface_descriptor uvc_print_interface_desc
#define uvc_print_endpoint_descriptor uvc_print_endpoint_desc;

#ifdef __cplusplus
}

#endif

#endif // !def(LIBUVC_H)

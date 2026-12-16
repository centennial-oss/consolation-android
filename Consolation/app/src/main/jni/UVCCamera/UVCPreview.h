/*
 * UVCCamera
 * library and sample to access to UVC web camera on non-rooted Android device
 *
 * Copyright (c) 2014-2017 saki t_saki@serenegiant.com
 *
 * File name: UVCPreview.h
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 * All files in the folder are under this Apache License, Version 2.0.
 * Files in the jni/libjpeg, jni/libusb, jin/libuvc, jni/rapidjson folder may have a different license, see the respective files.
*/

#ifndef UVCPREVIEW_H_
#define UVCPREVIEW_H_

#include "libUVCCamera.h"
#include <stdint.h>
#include <atomic>
#include <pthread.h>
#include <android/native_window.h>
#include "bounded_pointer_ring.h"
#include "objectarray.h"
#include "UVCGpuPreviewRenderer.h"

#pragma interface

/** Preview FIFO capacity; drop-oldest on overflow (see BoundedPointerRing).
 * Only H264 uses the depth: encoded access units must not be skipped.  Every
 * other mode enqueues latest-wins (addPreviewFrame drains older entries), so
 * a renderer that falls behind never shows a frame older than the newest. */
#define PREVIEW_QUEUE_MAX 4
/** MJPEG decode input depth: 1 = the decoder always picks up the newest frame,
 * the ring never adds more than one frame of latency under load. */
#define MJPEG_DECODE_QUEUE_MAX 1

#define DEFAULT_PREVIEW_WIDTH 640
#define DEFAULT_PREVIEW_HEIGHT 480
#define DEFAULT_PREVIEW_FPS_MIN 1
#define DEFAULT_PREVIEW_FPS_MAX 30
#define DEFAULT_PREVIEW_MODE 0
#define DEFAULT_BANDWIDTH 1.0f
#define UVC_PROCESSING_STATS_COUNT 60
/* Frame timeline: samples kept per series between two stats reads, for the
 * percentiles.  A read every second covers 240 fps. */
#define UVC_TIMELINE_WINDOW_SAMPLES 256

typedef uvc_error_t (*convFunc_t)(uvc_frame_t *in, uvc_frame_t *out);

#define PIXEL_FORMAT_RAW 0		// same as PIXEL_FORMAT_YUV
#define PIXEL_FORMAT_YUV 1
#define PIXEL_FORMAT_RGB565 2
#define PIXEL_FORMAT_RGBX 3
#define PIXEL_FORMAT_YUV20SP 4
#define PIXEL_FORMAT_NV21 5		// YVU420SemiPlanar

// for callback to Java object
typedef struct {
	jmethodID onFrame;
} Fields_iframecallback;

class UVCPreview {
private:
	uvc_device_handle_t *mDeviceHandle;
	ANativeWindow *mPreviewWindow;
	volatile bool mIsRunning;
	int requestWidth, requestHeight, requestMode;
	int requestMinFps, requestMaxFps;
	float requestBandwidth;
	int frameWidth, frameHeight;
	int frameMode;
	size_t frameBytes;
	pthread_t preview_thread;
	/** Guards mPreviewWindow and the GPU/CPU render into it. */
	pthread_mutex_t preview_mutex;
	/** Guards preview_frame_ring + preview_sync only. Kept separate from
	 * preview_mutex so a producer's enqueue never blocks behind the preview
	 * thread's render + eglSwapBuffers (which hold preview_mutex). */
	pthread_mutex_t preview_queue_mutex;
	pthread_cond_t preview_sync;
	/** Incoming frames; fixed ring, O(1) enqueue with drop-oldest on overflow */
	BoundedPointerRing<uvc_frame_t *> preview_frame_ring;
	pthread_t mjpeg_decode_thread;
	volatile bool mjpeg_decode_thread_joinable;
	pthread_mutex_t mjpeg_decode_mutex;
	pthread_cond_t mjpeg_decode_sync;
	BoundedPointerRing<uvc_frame_t *> mjpeg_decode_frame_ring;
	/** Fixed pool of frame headers handed to the async MJPEG decoder (ring depth
	 * + one in flight on each side).  Replaces a malloc/free pair per frame. */
#define MJPEG_HEADER_POOL_SZ (MJPEG_DECODE_QUEUE_MAX + 2)
	uvc_frame_t mjpeg_header_slots[MJPEG_HEADER_POOL_SZ];
	bool mjpeg_header_used[MJPEG_HEADER_POOL_SZ];
	uvc_frame_t *mjpeg_header_get();
	void mjpeg_header_put_locked(uvc_frame_t *header);
	void mjpeg_header_put(uvc_frame_t *header);
	/** Planar MJPEG decode targets in GPU-sampleable memory: one R8
	 * AHardwareBuffer per plane, bound by the renderer as EGLImages, so a
	 * decoded frame reaches the GPU with no upload copy.  Depth: one queued
	 * (latest-wins) + one rendering + one decoding + one of slack. */
#define GPU_PLANAR_POOL_SZ 4
	struct GpuPlanarFrame {
		uvc_frame_t frame;
		void *ahb[3];
		uint64_t ids[3];
		uint32_t w[3], h[3], stride[3];
		int fence_fd;		/**< GPU read fence from the last render, -1 = none */
		bool in_use;
	};
	GpuPlanarFrame mGpuPlanar[GPU_PLANAR_POOL_SZ];
	unsigned mGpuPlanarNext;
	unsigned mGpuPlanarRenderFailures;
	volatile bool mGpuPlanarEnabled;
	uint32_t mGpuPlanarFormat;		/**< AHARDWAREBUFFER_FORMAT_* chosen by the probe */
	uint64_t mGpuPlanarUsage;
	uint32_t mGpuPlanarBytesPerTexel;	/**< 1 for R8, 4 for packed RGBA8 */
	static void gpu_planar_free_slot(GpuPlanarFrame *g);
	bool gpu_planar_alloc_plane(GpuPlanarFrame *g, int i, uint32_t width, uint32_t height);
	uvc_frame_t *gpu_planar_get(const uint32_t widths[3], const uint32_t heights[3]);
	void gpu_planar_put(uvc_frame_t *frame, int fence_fd);
	void gpu_planar_release_all();
	static bool gpu_planar_is(const uvc_frame_t *frame) {
		return frame && frame->yuv_hardware_buffers[0] != NULL;
	}
	bool decode_mjpeg_to_gpu_planar(uvc_frame_t *frame);
	/** Stamp a decoded GPU planar target with the source frame's identity and
	 * hand it on for presentation. */
	void emitGpuPlanarFrame(uvc_frame_t *out, const uvc_frame_t *frame,
		const uint32_t widths[3], const uint32_t heights[3], int subsamp);

	/* ---- Frames taken on the USB thread (no callback-thread hop) ---- */
	static int uvc_preview_publish_hook(uvc_frame_t *frame, void *vptr_args);
	static void uvc_preview_assembly_hook(const uvc_assembly_event_t *event, void *vptr_args);
	/** Per-frame bookkeeping and validation shared by the callback and the
	 * publish hook.  false = drop the frame. */
	bool admitFrame(uvc_frame_t *frame);
	/** True when MJPEG frames go to the async decoder and nowhere else. */
	bool mjpegFastPathActive() const;
	std::atomic<int> mUsbThreadTid;

	/* ---- Decode-ahead: decode an MJPEG frame while it is still arriving ----
	 * The USB thread reports assembly progress (guarded by mjpeg_decode_mutex);
	 * the decode thread follows it with an incremental decoder writing into a
	 * GPU planar target.  Nothing is shown until the frame is published: a
	 * frame that is discarded, or carries the error bit, is dropped with it.
	 * Progress is recorded on every report, so a decode thread that is busy
	 * always picks up the latest count when it next looks; it is only
	 * signalled when it is asleep and there is enough new to work on. */
	volatile bool mStreamDecodeEnabled;
	struct LiveAssembly {
		uint32_t gen;			/**< generation of the latest progress report */
		const uint8_t *data;
		size_t bytes;
		bool complete;
		uint32_t discarded_gen;	/**< latest generation reported discarded */
		bool dirty;				/**< enough has changed to be worth the decode thread's attention */
		bool waiting;			/**< the decode thread is asleep, waiting to be signalled */
		/** When the first bytes of each recent generation were reported.
		 * More than one is kept: a frame can be dequeued after its
		 * successors have begun arriving. */
		struct { uint32_t gen; uint64_t start_ns; } starts[8];
		uint32_t starts_next;
		size_t wake_bytes;		/**< byte count at which more progress becomes worth attention */
		void *owner;			/**< where `data` lives, for uvc_assembly_retain() */
		uint32_t slot;
	} mLive;
	struct StreamDecode {
		uvc_mjpeg_stream_decoder_t *dec;
		uint32_t gen;			/**< generation this state refers to (0 = none) */
		const uint8_t *data;	/**< where that generation's bytes live */
		bool pinned;			/**< holding a reference on that memory while reading it */
		void *pin_owner;
		uint32_t pin_slot;
		bool active;			/**< decoder holds an image in progress */
		bool done;				/**< image fully decoded, waiting for its verdict */
		bool dead;				/**< this generation is left to the whole-frame path */
		uvc_frame_t *out;		/**< GPU planar target, NULL until the header is in */
		int locked;				/**< planes currently CPU-locked */
		uint32_t widths[3], heights[3];
		int subsamp;
		uint64_t work_ns;		/**< decode time spent on this generation so far */
		size_t fed;				/**< bytes the decoder has been shown so far */
		uint32_t failures;		/**< consecutive frames the whole-frame path had to redo */
		bool missed;			/**< the latest published frame was complete before it was ever looked at */
	} mStream;
	bool waitMjpegWork(uvc_frame_t **final_frame, LiveAssembly *live);
	void streamDecodeUnpin();
	void streamDecodeFollow(const LiveAssembly &live);
	void streamDecodeAdvance(size_t bytes, bool no_more_data);
	bool streamDecodeAcquireOutput();
	void streamDecodeReleaseOutput(bool unlock_only);
	void streamDecodeAbort();
	/** Finish a published frame.  true = handled (presented or dropped). */
	bool streamDecodeComplete(uvc_frame_t *frame);
	void decodeWholeMjpegFrame(uvc_frame_t *frame);

	/* ---- CPU performance hints (ADPF), decode thread only ---- */
	void *mPerfHintSession;
	bool mPerfHintTried;
	void perfHintReport(uint64_t work_ns);
	void perfHintClose();
	/** Render a decoded planar frame and return it to its pool.  Used by the
	 * preview thread, or directly by the decode thread when merged rendering
	 * is on (saves the ring hand-off; costs the decode/render overlap). */
	void presentPlanarFrame(uvc_frame_t *frame);
	volatile bool mMergedRender;
	/* ---- Which thread renders (decode thread only) ----
	 * Rendering on the decode thread saves a thread hand-off per frame, but
	 * while it renders it is not decoding.  That is free as long as the next
	 * frame has not started to arrive, or the decoder has the slack to catch
	 * up; otherwise the next frame is ready later by the time lost.  That
	 * loss is measured per frame, and when it is worth more than the hand-off
	 * the rendering moves to the preview thread for the rest of the stream. */
	struct RenderPlacement {
		bool pinned;			/**< fixed by debug.consolation.merged_render */
		uint64_t render_begin_ns;	/**< the latest render on this thread, not yet */
		uint64_t render_end_ns;		/**< charged to a frame (end 0 = none) */
		uint64_t lost_ns;		/**< this window: latency the renders cost */
		uint32_t frames;		/**< this window: frames counted */
		uint64_t render_ns;		/**< how long the latest render on this thread took */
	} mPlacement;
	/** Render `frame` here or hand it to the preview thread. */
	void deliverPlanarFrame(uvc_frame_t *frame);
	/** A frame finished decoding `tail_ns` after it was published, with
	 * `tail_bytes` still undecoded at that point: account for how much of
	 * that the previous frame's render caused. */
	void notePlacementCost(const uvc_frame_t *frame, uint64_t tail_ns, size_t tail_bytes);
	/** How much of a frame's `tail_ns` of late decoding a render that kept
	 * this thread busy for `overlap_ns` accounts for. */
	static uint64_t placementLoss(uint64_t tail_ns, size_t tail_bytes, uint64_t overlap_ns);
	/** How long the latest render kept this thread from `frame`, going by when
	 * that frame itself began to arrive.  Charges the render: a second call
	 * returns 0 until there has been another one. */
	uint64_t placementTakeOverlap(const uvc_frame_t *frame);
	/** Count a frame and what it lost; move the rendering if it is not paying. */
	void placementCount(uint64_t lost_ns);
	int previewFormat;
	size_t previewBytes;
//
	volatile bool mIsCapturing;
	ANativeWindow *mCaptureWindow;
	pthread_t capture_thread;
	/** Set only after successful pthread_create for capture_thread (safe pthread_join). */
	volatile bool capture_thread_joinable;
	pthread_mutex_t capture_mutex;
	pthread_cond_t capture_sync;
	uvc_frame_t *captureQueu;			// keep latest frame
	UVCGpuPreviewRenderer *mGpuPreviewRenderer;
	/** UI updates take only transform_mutex. The renderer snapshots these
	 * fields under it before calling any window or graphics API. */
	pthread_mutex_t transform_mutex;
	float mPreviewXform[9];
	/** Fit-to-screen content box as a fraction of the preview surface (<= 1 per axis);
	 * the CPU fallback pads its buffers to this shape.  Guarded by transform_mutex. */
	float mPreviewFitX;
	float mPreviewFitY;
	bool mPreviewSurfaceSizeDirty;
	/** Buffer geometry last applied to mPreviewWindow; 0x0 = the window's own size
	 * (GPU path).  Guarded by preview_mutex. */
	int32_t mPreviewGeomWidth;
	int32_t mPreviewGeomHeight;
	uvc_frame_t *mMjpegPreviewYuvFrame;
	jobject mFrameCallbackObj;
	convFunc_t mFrameCallbackFunc;
	Fields_iframecallback iframecallback_fields;
	int mPixelFormat;
	size_t callbackPixelBytes;
	jobject mPreviewFrameCallbackObj;
	Fields_iframecallback preview_iframecallback_fields;
	int mPreviewPixelFormat;
	size_t previewCallbackPixelBytes;
	volatile bool preview_frame_callback_enabled;
	volatile bool capture_frame_callback_enabled;
	/* Processing statistics are written from the hot frame path (UVC callback,
	 * preview, and capture threads) and snapshot+reset from getAndResetProcessingStats.
	 * They are independent relaxed atomics so the per-frame record* helpers take no
	 * lock; the readout is a per-field atomic snapshot (eventually consistent across
	 * fields, which is fine for diagnostics). */
	std::atomic<uint64_t> processingPreviewConvertCount;
	std::atomic<uint64_t> processingPreviewConvertTotalNs;
	std::atomic<uint64_t> processingPreviewConvertMaxNs;
	std::atomic<uint64_t> processingCallbackConvertCount;
	std::atomic<uint64_t> processingCallbackConvertTotalNs;
	std::atomic<uint64_t> processingCallbackConvertMaxNs;
	std::atomic<uint64_t> processingCopyCount;
	std::atomic<uint64_t> processingCopyTotalNs;
	std::atomic<uint64_t> processingCopyMaxNs;
	std::atomic<uint64_t> processingEndToEndLatencyCount;
	std::atomic<uint64_t> processingEndToEndLatencyTotalNs;
	std::atomic<uint64_t> processingEndToEndLatencyMaxNs;
	/* Frame timeline.  The first three series cover every frame libuvc
	 * delivers, the last two only frames that reached the screen.  Stats
	 * slots 30.. hold count, avg, max, p50, p95, p99 for each, in this order. */
	enum {
		TIMELINE_RECEPTION,		// first to last image bytes (transfer completions)
		TIMELINE_BOUNDARY_WAIT,	// last image bytes to publication by libuvc
		TIMELINE_TRANSFER_WAIT,	// longest completion-to-processing wait of the frame's transfers
		TIMELINE_CAPTURE_TO_PRESENT,	// first image bytes to the swap/post call returning
		TIMELINE_PRESENT_CALL,	// duration of the swap/post call
		TIMELINE_SERIES_COUNT
	};
	struct TimelineSeries {
		uint32_t count;
		uint64_t total_ns;
		uint64_t max_ns;
		uint32_t sample_us[UVC_TIMELINE_WINDOW_SAMPLES];
	};
	/* One lock for all series, so a stats read never splits a frame. */
	pthread_mutex_t mTimelineMutex;
	TimelineSeries mTimeline[TIMELINE_SERIES_COUNT];
	static void timelineAdd(TimelineSeries &series, uint64_t duration_ns);
	std::atomic<uint64_t> processingPayloadCount;
	std::atomic<uint64_t> processingPayloadTotalBytes;
	std::atomic<uint64_t> processingPayloadMaxBytes;
	std::atomic<uint64_t> processingPreviewQueueDropCount;
	std::atomic<uint64_t> processingPreviewQueueDepthSampleCount;
	std::atomic<uint64_t> processingPreviewQueueDepthTotalMilli;
	std::atomic<uint64_t> processingPreviewQueueDepthMaxMilli;
	std::atomic<uint64_t> processingPreviewEnqueueDepthSampleCount;
	std::atomic<uint64_t> processingPreviewEnqueueDepthTotalMilli;
	std::atomic<uint64_t> processingPreviewEnqueueDepthMaxMilli;
	std::atomic<uint64_t> processingUvcCallbackCount;
	std::atomic<uint64_t> processingUvcCallbackTotalNs;
	std::atomic<uint64_t> processingUvcCallbackMaxNs;
	std::atomic<uint64_t> processingCallbackLagCount;
	std::atomic<uint64_t> processingCallbackLagTotalNs;
	std::atomic<uint64_t> processingCallbackLagMaxNs;
	std::atomic<uint64_t> processingPreCallbackSkippedFrames;
	/* Packed UVC sequence-gap tracker: bit63 = valid, bits0..31 = last sequence.
	 * One atomic so (valid, sequence) is always read coherently — separate atomics
	 * would let a concurrent reset zero the sequence between the two reads and
	 * produce a bogus skipped-frame count. */
	std::atomic<uint64_t> processingUvcSeqState;
	std::atomic<uint32_t> diagMjpegDecodedCount;
	std::atomic<uint32_t> diagMjpegLastLuma;
	volatile uint64_t streamingStartMonotonicNs;
	volatile bool firstFrameLogged;
	/* java.lang.Runnable (global ref) to run once, when the first frame of the
	 * session has been put on screen; taken, and so cleared, when it fires. */
	std::atomic<jobject> mFirstFrameListener;
	void notifyFirstFramePresented();
// improve performance by reducing memory allocation
	pthread_mutex_t pool_mutex;
	ObjectArray<uvc_frame_t *> mFramePool;
	ObjectArray<uvc_frame_t *> mNotificationFramePool;
	uvc_frame_t *get_frame(size_t data_bytes);
	uvc_frame_t *get_notification_frame();
	void recycle_frame(uvc_frame_t *frame);
	void init_pool(size_t data_bytes);
	void clear_pool();
//
	void clearDisplay();
	static void uvc_preview_frame_callback(uvc_frame_t *frame, void *vptr_args);
	uvc_frame_t *convertPreviewFrameToRgbx(uvc_frame_t *frame);
	bool renderFrameDirectToSurface(uvc_frame_t *frame, ANativeWindow **window,
		pthread_mutex_t *window_mutex, uint64_t *frame_ready_ns = NULL,
		uint64_t *surface_wait_ns = NULL);
	uvc_frame_t *createFrameNotification(uvc_frame_t *frame);
	bool startMjpegDecodeWorker();
	void stopMjpegDecodeWorker();
	void addMjpegDecodeFrame(uvc_frame_t *frame);
	uvc_frame_t *waitMjpegDecodeFrame();
	void clearMjpegDecodeFrame();
	static void *mjpeg_decode_thread_func(void *vptr_args);
	void do_mjpeg_decode();
	void addPreviewFrame(uvc_frame_t *frame);
	uvc_frame_t *waitPreviewFrame();
	void clearPreviewFrame();
	static void *preview_thread_func(void *vptr_args);
	int prepare_preview(uvc_stream_ctrl_t *ctrl);
	void do_preview(uvc_stream_ctrl_t *ctrl);
	uvc_frame_t *draw_preview_one(uvc_frame_t *frame, ANativeWindow **window, convFunc_t func, int pixelBytes);
//
	void addCaptureFrame(uvc_frame_t *frame);
	uvc_frame_t *waitCaptureFrame();
	void clearCaptureFrame();
	static void *capture_thread_func(void *vptr_args);
	void do_capture(JNIEnv *env);
	void do_capture_surface(JNIEnv *env);
	void do_capture_idle_loop(JNIEnv *env);
	void do_capture_callback(JNIEnv *env, uvc_frame_t *frame,
		bool fused_rgbx = false, uvc_frame_t *rgbx_ready = NULL);
	void do_preview_frame_callback(JNIEnv *env, uvc_frame_t *frame);
	void callbackPixelFormatChanged();
	bool hasCaptureConsumers() const;
	bool hasPreviewFrameCallback() const;
	void recordPreviewConversionTiming(uint64_t duration_ns);
	void recordCallbackConversionTiming(uint64_t duration_ns);
	void recordSurfaceCopyTiming(uint64_t duration_ns);
	void recordEndToEndLatencyDuration(uint64_t duration_ns);
	void recordEndToEndLatencyTiming(uint64_t start_ns, uint64_t end_ns);
	/** Once for each frame libuvc delivers, presented or not. */
	void recordFrameDelivered(const uvc_frame_t *frame);
	/** On the thread that presented the frame, once the swap or post returned. */
	void recordFramePresented(const uvc_frame_t *frame);
	void recordPayloadBytes(size_t bytes);
	void recordPreviewQueueDepthSample(uint64_t depth_frames);
	void recordMjpegDecodedVisualSample(uint32_t sequence, size_t bytes,
		const uint8_t *rgbx, size_t stride_bytes, uint32_t width, uint32_t height);
public:
	UVCPreview(uvc_device_handle_t *devh);
	~UVCPreview();

	inline const bool isRunning() const;
	int setPreviewSize(int width, int height, int min_fps, int max_fps, int mode, float bandwidth = 1.0f);
	int setPreviewDisplay(ANativeWindow *preview_window);
	/** Rotation (0/90/180/270, clockwise on screen), mirror flags, zoom scale,
	 * pan in surface NDC units, and the fit-to-screen content box as a fraction
	 * of the surface (fit_x, fit_y <= 1), applied by the GPU renderer.  Lets the
	 * preview live in a full-screen SurfaceView, which cannot be rotated or
	 * mirrored by the View system, while zooming into the letterbox area. */
	int setPreviewTransform(int rotation_degrees, bool flip_h, bool flip_v,
		float scale, float pan_x_ndc, float pan_y_ndc, float fit_x, float fit_y);
	int setPreviewFrameCallback(JNIEnv *env, jobject frame_callback_obj, int pixel_format);
	/** Takes ownership of the global ref (may be NULL to clear). */
	void setFirstFrameListener(JNIEnv *env, jobject listener_obj);
	int setFrameCallback(JNIEnv *env, jobject frame_callback_obj, int pixel_format);
	int startPreview();
	int stopPreview();
	inline const bool isCapturing() const;
	int setCaptureDisplay(ANativeWindow *capture_window);
	void getAndResetProcessingStats(uint64_t stats[UVC_PROCESSING_STATS_COUNT]);
};

#endif /* UVCPREVIEW_H_ */

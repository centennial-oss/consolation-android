package org.centennialoss.consolation.core.telemetry

data class TelemetrySnapshot(
    val fps: Int,
    val droppedFrames: Int,
    val width: Int,
    val height: Int,
    val configuredFps: Int,
    val pixelFormat: String,
    val backendName: String,
    val nativeEndToEndLatencyAvgMs: Double = 0.0,
    val nativeQueuedAvgFrames: Double = 0.0,
    /** Average compressed/frame payload size in KiB from native aggregation. */
    val nativePayloadAvgKb: Double = 0.0,
    val nativePreviewConvAvgMs: Double = 0.0,
    val nativeEndToEndMaxMs: Double = 0.0,
    val nativeQueueDeqMaxFrames: Double = 0.0,
    val nativeQueueEnqAvgFrames: Double = 0.0,
    val nativeQueueEnqMaxFrames: Double = 0.0,
    val nativeUvcCbAvgMs: Double = 0.0,
    val nativeUvcCbMaxMs: Double = 0.0,
    val nativeCbLagAvgMs: Double = 0.0,
    val nativeCbLagMaxMs: Double = 0.0,
    val nativeCbLagCount: Long = 0L,
    val nativePubFps: Double = 0.0,
    val nativePreCbSkip: Long = 0L,
    val nativeStreamDrop: Long = 0L,
    val nativeFrameInterval100ns: Long = 0L,
    val nativeAltSetting: Long = 0L,
    val nativeIsIsochronous: Boolean = false,
    /*
     * Frame timeline. Null when nothing was measured in the window, which is not the same as
     * zero. The first three cover every frame libuvc delivered, the last two only frames that
     * reached the screen.
     */
    /** First to last image bytes of a frame, by USB transfer completion. */
    val nativeReception: TimingStats? = null,
    /** Last image bytes of a frame to its publication by libuvc. */
    val nativeBoundaryWait: TimingStats? = null,
    /** Longest wait of one of the frame's transfers between completing and being processed. */
    val nativeTransferWait: TimingStats? = null,
    /** First image bytes of a frame to its swap or post call returning. */
    val nativeCaptureToPresent: TimingStats? = null,
    /** Duration of the swap or post call. */
    val nativePresentCall: TimingStats? = null,
)

/** One telemetry window of a duration measured per frame. */
data class TimingStats(
    val count: Long,
    val avgMs: Double,
    val maxMs: Double,
    val p50Ms: Double,
    val p95Ms: Double,
    val p99Ms: Double,
)

interface LatencyTelemetry {
    fun snapshot(): TelemetrySnapshot
}

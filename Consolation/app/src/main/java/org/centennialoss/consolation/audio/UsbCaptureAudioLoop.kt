package org.centennialoss.consolation.audio

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.hardware.usb.UsbDevice
import android.os.Build
import android.os.Process
import android.os.SystemClock
import android.media.AudioAttributes
import android.media.AudioDeviceInfo
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.AudioTimestamp
import android.media.AudioTrack
import android.media.MediaRecorder
import androidx.core.content.ContextCompat
import org.centennialoss.consolation.logging.AppLog as Log
import java.nio.ByteBuffer
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Captures PCM from the USB gadget's audio interface and plays it on the default playback device
 * (typically the built-in speaker when no wired headset is active).
 *
 * Uses a bounded queue between record and playback threads (default depth 2, tuned for low latency).
 */
class UsbCaptureAudioLoop(
    context: Context,
    private val queueDepth: Int = DEFAULT_QUEUE_DEPTH,
) {
    private val appContext = context.applicationContext
    private val audioManager = appContext.getSystemService(Context.AUDIO_SERVICE) as AudioManager

    private val running = AtomicBoolean(false)
    private var recordThread: Thread? = null
    private var playThread: Thread? = null
    private var audioRecord: AudioRecord? = null
    private var audioTrack: AudioTrack? = null
    private var pcmQueue: PcmChunkQueue? = null

    private var volumeLinear: Float = 1f

    /** Written by the record thread, only read for the periodic diagnostics line. */
    @Volatile
    private var captureBacklogMs: Long = -1L

    /**
     * Starts capture/playback for [usbDevice]. Returns false if [Manifest.permission.RECORD_AUDIO]
     * is missing, no USB input is found, or hardware cannot be opened (video may still run).
     */
    @Synchronized
    fun start(usbDevice: UsbDevice): Boolean {
        Log.i(
            routeLogTag,
            "$routeLogPrefix audio_loop_start requested videoDeviceName=${usbDevice.deviceName} " +
                "videoProduct=${usbDevice.productName ?: "null"}",
        )
        if (running.get()) {
            Log.i(routeLogTag, "$routeLogPrefix audio_loop_start skipped_already_running")
            return true
        }
        if (ContextCompat.checkSelfPermission(appContext, Manifest.permission.RECORD_AUDIO) !=
            PackageManager.PERMISSION_GRANTED
        ) {
            Log.i(logTag, "RECORD_AUDIO not granted; skipping USB capture audio.")
            Log.w(routeLogTag, "$routeLogPrefix audio_loop_start failed_missing_record_audio_permission")
            return false
        }
        val inputDevice = UsbAudioInputDeviceMatcher.resolve(audioManager, usbDevice) ?: run {
            Log.i(logTag, "No USB audio input for ${usbDevice.deviceName}; skipping capture audio.")
            Log.w(
                routeLogTag,
                "$routeLogPrefix audio_loop_start failed_no_matched_input videoDeviceName=${usbDevice.deviceName}",
            )
            return false
        }
        Log.i(
            routeLogTag,
            "$routeLogPrefix audio_loop_start matched_input ${inputDevice.describeForRouteLog()}",
        )
        val sampleRate = pickSampleRate(inputDevice)
        val (inMask, channelCount) = pickInputChannelMask(inputDevice)
        val outMask = if (channelCount >= 2) {
            AudioFormat.CHANNEL_OUT_STEREO
        } else {
            AudioFormat.CHANNEL_OUT_MONO
        }

        val minRecord = AudioRecord.getMinBufferSize(sampleRate, inMask, AudioFormat.ENCODING_PCM_16BIT)
        if (minRecord <= 0) {
            Log.w(logTag, "Invalid AudioRecord min buffer for rate=$sampleRate inMask=$inMask")
            Log.w(
                routeLogTag,
                "$routeLogPrefix audio_loop_start failed_invalid_record_min_buffer " +
                    "rate=$sampleRate inMask=$inMask minRecord=$minRecord",
            )
            return false
        }
        val minPlay = AudioTrack.getMinBufferSize(sampleRate, outMask, AudioFormat.ENCODING_PCM_16BIT)
        if (minPlay <= 0) {
            Log.w(logTag, "Invalid AudioTrack min buffer for rate=$sampleRate outMask=$outMask")
            Log.w(
                routeLogTag,
                "$routeLogPrefix audio_loop_start failed_invalid_track_min_buffer " +
                    "rate=$sampleRate outMask=$outMask minPlay=$minPlay",
            )
            return false
        }

        val bytesPerFrameIn = channelCount * BYTES_PER_SAMPLE
        val chunkBytes = (sampleRate / CHUNKS_PER_SECOND).coerceAtLeast(32) * bytesPerFrameIn
        val recordBufferSize = (minRecord * 2).coerceAtLeast(chunkBytes * RECORD_RING_CHUNKS)

        val inputCapture: AudioRecord? = try {
            AudioRecord.Builder()
                .apply {
                    // setContext() is API 31+. Below that AudioRecord uses the process context,
                    // which is what appContext is anyway, so there is nothing to substitute.
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                        setContext(appContext)
                    }
                }
                .setAudioSource(MediaRecorder.AudioSource.UNPROCESSED)
                .setAudioFormat(
                    AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setSampleRate(sampleRate)
                        .setChannelMask(inMask)
                        .build(),
                )
                .setBufferSizeInBytes(recordBufferSize)
                .build()
        } catch (e: UnsupportedOperationException) {
            Log.w(logTag, "AudioRecord.Builder rejected parameters", e)
            null
        } catch (e: IllegalArgumentException) {
            Log.w(logTag, "AudioRecord open failed", e)
            null
        }
        if (inputCapture == null || inputCapture.state != AudioRecord.STATE_INITIALIZED) {
            inputCapture?.release()
            Log.w(logTag, "AudioRecord not initialized for USB input.")
            Log.w(routeLogTag, "$routeLogPrefix audio_loop_start failed_audiorecord_not_initialized")
            return false
        }
        inputCapture.preferredDevice = inputDevice
        val routed = inputCapture.preferredDevice?.id == inputDevice.id
        Log.i(
            routeLogTag,
            "$routeLogPrefix preferredDevice routed=$routed preferred=${inputDevice.describeForRouteLog()}",
        )
        if (!routed) {
            Log.w(logTag, "Could not route AudioRecord to USB input; capture may use wrong microphone.")
        }

        val trackBufferSize = minPlay * 2
        val attributes = AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_MEDIA)
            .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE)
            .build()
        val outFormat = AudioFormat.Builder()
            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
            .setSampleRate(sampleRate)
            .setChannelMask(outMask)
            .build()
        val audioTrackBuilt = AudioTrack.Builder()
            .setAudioAttributes(attributes)
            .setAudioFormat(outFormat)
            .setBufferSizeInBytes(trackBufferSize)
            .setTransferMode(AudioTrack.MODE_STREAM)
            .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
            .build()
        val track = audioTrackBuilt
        if (track.state != AudioTrack.STATE_INITIALIZED) {
            track.release()
            inputCapture.release()
            Log.w(logTag, "AudioTrack not initialized.")
            Log.w(routeLogTag, "$routeLogPrefix audio_loop_start failed_audiotrack_not_initialized")
            return false
        }

        val growStepFrames = shrinkTrackBufferForLowLatency(track, sampleRate)

        audioRecord = inputCapture
        audioTrack = track
        val queue = PcmChunkQueue(queueDepth)
        val pcmBufferPool = ArrayBlockingQueue<PcmChunk>(queueDepth + PCM_POOL_EXTRA_BUFFERS)
        repeat(queueDepth + PCM_POOL_EXTRA_BUFFERS) {
            pcmBufferPool.add(PcmChunk(ByteBuffer.allocateDirect(chunkBytes)))
        }
        pcmQueue = queue
        running.set(true)

        playThread = Thread(
            {
                playLoop(
                    track,
                    queue,
                    pcmBufferPool,
                    growStepFrames,
                    sampleRate,
                    channelCount * BYTES_PER_SAMPLE,
                )
            },
            "usb-cap-audio-play",
        ).also {
            it.start()
        }
        recordThread = Thread(
            { recordLoop(inputCapture, queue, pcmBufferPool, chunkBytes, sampleRate, bytesPerFrameIn) },
            "usb-cap-audio-rec",
        ).also { it.start() }

        track.play()
        applyVolumeToTrack(track)
        val chLabel = if (channelCount >= 2) "stereo" else "mono"
        Log.i(
            logTag,
            "USB capture audio started: rate=$sampleRate chIn=$chLabel inMask=$inMask " +
                "queueDepth=$queueDepth chunkBytes=$chunkBytes",
        )
        Log.i(
            routeLogTag,
            "$routeLogPrefix audio_loop_start success rate=$sampleRate chIn=$chLabel inMask=$inMask " +
                "outMask=$outMask minRecord=$minRecord minPlay=$minPlay recordBufferSize=$recordBufferSize " +
                "trackBufferSize=$trackBufferSize chunkBytes=$chunkBytes queueDepth=$queueDepth",
        )
        logOutputAudioPropertiesForLogcat(track, sampleRate)
        return true
    }

    @Synchronized
    fun stop() {
        val t0 = SystemClock.elapsedRealtime()
        Log.i(logTag, "stop enter thread=${Thread.currentThread().name}")
        if (!running.getAndSet(false)) {
            Log.i(logTag, "stop skip (already stopped)")
            return
        }
        pcmQueue?.clear()
        recordThread?.interrupt()
        playThread?.interrupt()
        runCatching { audioRecord?.stop() }
        Log.i(logTag, "stop after audioRecord.stop offsetMs=${SystemClock.elapsedRealtime() - t0}")
        recordThread.joinSafely("record")
        runCatching { audioTrack?.stop() }
        Log.i(logTag, "stop after audioTrack.stop offsetMs=${SystemClock.elapsedRealtime() - t0}")
        playThread.joinSafely("play")
        recordThread = null
        playThread = null
        pcmQueue = null
        audioRecord?.release()
        audioTrack?.release()
        audioRecord = null
        audioTrack = null
        Log.i(logTag, "USB capture audio stopped totalMs=${SystemClock.elapsedRealtime() - t0}")
    }

    @Synchronized
    fun setVolume(linear: Float) {
        volumeLinear = linear.coerceIn(0f, 1f)
        audioTrack?.let { applyVolumeToTrack(it) }
    }

    /**
     * A streaming AudioTrack does not start until its buffer has filled once, and with blocking
     * writes fed at the playback rate it then stays that full for the whole session. So the
     * buffer size is a constant audio delay. Keep the large capacity (headroom for
     * [TrackBufferTuner]) but shrink the level actually used to a couple of mixer
     * bursts.
     *
     * @return frames to grow by when playback keeps underrunning.
     */
    private fun shrinkTrackBufferForLowLatency(track: AudioTrack, sampleRate: Int): Int {
        val capacityFrames = track.bufferCapacityInFrames
        val mixerRate = audioManager.getProperty("android.media.property.OUTPUT_SAMPLE_RATE")
            ?.toIntOrNull()?.takeIf { it > 0 } ?: sampleRate
        val mixerBurst = audioManager.getProperty("android.media.property.OUTPUT_FRAMES_PER_BUFFER")
            ?.toIntOrNull()?.takeIf { it > 0 }
        val burstFrames = mixerBurst
            ?.let { ((it.toLong() * sampleRate) / mixerRate).toInt() }
            ?: (sampleRate / CHUNKS_PER_SECOND)
        val floorFrames = (sampleRate * TRACK_TARGET_BUFFER_MS) / 1000
        val targetFrames = maxOf(burstFrames * 2, floorFrames).coerceAtMost(capacityFrames)
        val appliedFrames = runCatching { track.setBufferSizeInFrames(targetFrames) }
            .getOrDefault(AudioTrack.ERROR)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            // Start playing as soon as one capture chunk has landed instead of a full buffer.
            val threshold = (sampleRate / CHUNKS_PER_SECOND)
                .coerceAtMost(track.bufferSizeInFrames)
                .coerceAtLeast(1)
            runCatching { track.setStartThresholdInFrames(threshold) }
        }
        Log.i(
            logTag,
            "usb_cap_audio_latency track buffer capacityFrames=$capacityFrames " +
                "targetFrames=$targetFrames appliedFrames=$appliedFrames " +
                "effectiveFrames=${track.bufferSizeInFrames} burstFrames=$burstFrames",
        )
        return burstFrames.coerceAtLeast(1)
    }

    private fun applyVolumeToTrack(track: AudioTrack) {
        runCatching { track.setVolume(volumeLinear) }
    }

    private fun recordLoop(
        inputCapture: AudioRecord,
        queue: PcmChunkQueue,
        pcmBufferPool: ArrayBlockingQueue<PcmChunk>,
        chunkBytes: Int,
        sampleRate: Int,
        bytesPerFrame: Int,
    ) {
        try {
            runCatching { Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO) }
            val timestamp = AudioTimestamp()
            var framesRead = 0L
            var lastBacklogCheckMs = SystemClock.elapsedRealtime()
            inputCapture.startRecording()
            Log.i(
                routeLogTag,
                "$routeLogPrefix AudioRecord.startRecording routed=${inputCapture.routedDevice?.describeForRouteLog() ?: "null"} " +
                    "preferred=${inputCapture.preferredDevice?.describeForRouteLog() ?: "null"} " +
                    "recordingState=${inputCapture.recordingState}",
            )
            while (running.get()) {
                val chunk = acquirePcmBuffer(queue, pcmBufferPool) ?: break
                val buffer = chunk.buffer
                buffer.clear()
                buffer.limit(chunkBytes)
                var filled = 0
                while (filled < chunkBytes && running.get()) {
                    buffer.position(filled)
                    val n = inputCapture.read(buffer, chunkBytes - filled)
                    if (n < 0) {
                        Log.w(logTag, "AudioRecord.read error=$n")
                        recyclePcmBuffer(pcmBufferPool, chunk)
                        running.set(false)
                        return
                    }
                    if (n == 0) {
                        continue
                    }
                    filled += n
                }
                chunk.sizeBytes = filled
                framesRead += filled / bytesPerFrame
                val nowMs = SystemClock.elapsedRealtime()
                if (nowMs - lastBacklogCheckMs >= CAPTURE_BACKLOG_CHECK_MS) {
                    lastBacklogCheckMs = nowMs
                    captureBacklogMs =
                        measureCaptureBacklogMs(inputCapture, timestamp, framesRead, sampleRate)
                }
                if (!running.get()) {
                    recyclePcmBuffer(pcmBufferPool, chunk)
                    break
                }
                if (queue.isFull) {
                    // Playback is not keeping up (clock drift or a stall). Dropping only the
                    // oldest chunk would leave the queue permanently full, i.e. a standing
                    // delay of the whole queue; flush it so audio snaps back to live.
                    var dropped = 0
                    while (true) {
                        val stale = queue.dropOldest() ?: break
                        recyclePcmBuffer(pcmBufferPool, stale)
                        dropped++
                    }
                    Log.v(logTag, "Audio queue full; flushed $dropped chunks to maintain sync.")
                }
                queue.offerDroppingOldest(chunk)?.let {
                    recyclePcmBuffer(pcmBufferPool, it)
                }
            }
        } catch (e: Exception) {
            Log.w(logTag, "Record loop failed", e)
        } finally {
            running.set(false)
            runCatching { inputCapture.stop() }
        }
    }

    private fun playLoop(
        track: AudioTrack,
        queue: PcmChunkQueue,
        pcmBufferPool: ArrayBlockingQueue<PcmChunk>,
        growStepFrames: Int,
        sampleRate: Int,
        bytesPerFrame: Int,
    ) {
        try {
            runCatching { Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO) }
            val tuner = TrackBufferTuner(
                track,
                growStepFrames,
                maxExtraFrames = (sampleRate * TRACK_MAX_EXTRA_BUFFER_MS) / 1000,
            )
            val timestamp = AudioTimestamp()
            var framesWritten = 0L
            var trimmedChunks = 0L
            // Smallest number of chunks left waiting behind the one just taken, over the current
            // window. Above zero for a whole window means this thread never once had to wait:
            // that many chunks are a standing delay, not jitter absorption.
            var minBacklog = Int.MAX_VALUE
            // The capture side also discards queued audio (a full-queue flush, a starved buffer
            // pool). Whatever was measured before that says nothing about what is queued now.
            var backlogWindowDrops = queue.producerDrops
            var backlogWindowStartMs = SystemClock.elapsedRealtime()
            var lastStatsMs = backlogWindowStartMs
            while (true) {
                val chunk = try {
                    queue.poll(POLL_TIMEOUT_MS)
                } catch (_: InterruptedException) {
                    if (!running.get() && queue.isEmpty) break
                    continue
                }
                if (chunk == null) {
                    minBacklog = 0
                    if (!running.get() && queue.isEmpty) break
                    continue
                }
                minBacklog = minOf(minBacklog, queue.size)
                val buffer = chunk.buffer
                buffer.position(0)
                buffer.limit(chunk.sizeBytes)
                try {
                    while (buffer.hasRemaining()) {
                        val w = track.write(buffer, buffer.remaining(), AudioTrack.WRITE_BLOCKING)
                        if (w < 0) {
                            Log.w(logTag, "AudioTrack.write error=$w")
                            running.set(false)
                            return
                        }
                        framesWritten += w / bytesPerFrame
                    }
                } finally {
                    recyclePcmBuffer(pcmBufferPool, chunk)
                }
                val nowMs = SystemClock.elapsedRealtime()
                tuner.onChunkWritten(nowMs)
                if (nowMs - backlogWindowStartMs >= BACKLOG_WINDOW_MS) {
                    if (minBacklog in 1 until Int.MAX_VALUE) {
                        var dropped = 0
                        while (dropped < minBacklog) {
                            // Refused once capture has discarded anything this window: the
                            // chunks queued now may be fresh ones, not the standing backlog.
                            val stale = queue.pollUnlessProducerDropped(backlogWindowDrops) ?: break
                            recyclePcmBuffer(pcmBufferPool, stale)
                            dropped++
                        }
                        if (dropped > 0) {
                            trimmedChunks += dropped
                            Log.v(logTag, "Standing audio backlog; trimmed $dropped chunks to maintain sync.")
                        }
                    }
                    minBacklog = Int.MAX_VALUE
                    backlogWindowDrops = queue.producerDrops
                    backlogWindowStartMs = nowMs
                }
                if (nowMs - lastStatsMs >= STATS_LOG_INTERVAL_MS) {
                    lastStatsMs = nowMs
                    val outputPendingMs =
                        measureOutputPendingMs(track, timestamp, framesWritten, sampleRate)
                    Log.i(
                        logTag,
                        "usb_cap_audio_latency stats captureBacklogMs=$captureBacklogMs " +
                            "queuedChunks=${queue.size} outputPendingMs=$outputPendingMs " +
                            "trackBufferFrames=${track.bufferSizeInFrames} " +
                            "underruns=${track.underrunCount} trimmedChunks=$trimmedChunks",
                    )
                }
            }
        } catch (e: Exception) {
            Log.w(logTag, "Play loop failed", e)
        }
    }

    /**
     * Audio captured by the device but not yet read by us, in ms; -1 when unavailable.
     * Diagnostic only.
     */
    private fun measureCaptureBacklogMs(
        record: AudioRecord,
        timestamp: AudioTimestamp,
        framesRead: Long,
        sampleRate: Int,
    ): Long = runCatching {
        if (record.getTimestamp(timestamp, AudioTimestamp.TIMEBASE_MONOTONIC) != AudioRecord.SUCCESS) {
            return@runCatching -1L
        }
        val elapsedFrames = ((System.nanoTime() - timestamp.nanoTime) * sampleRate) / NANOS_PER_SECOND
        ((timestamp.framePosition + elapsedFrames - framesRead) * 1000L) / sampleRate
    }.getOrDefault(-1L)

    /**
     * Audio written to the track but not yet audible (track buffer + mixer + output device),
     * in ms; -1 when unavailable. Diagnostic only.
     */
    private fun measureOutputPendingMs(
        track: AudioTrack,
        timestamp: AudioTimestamp,
        framesWritten: Long,
        sampleRate: Int,
    ): Long = runCatching {
        if (!track.getTimestamp(timestamp)) return@runCatching -1L
        val elapsedFrames = ((System.nanoTime() - timestamp.nanoTime) * sampleRate) / NANOS_PER_SECOND
        ((framesWritten - timestamp.framePosition - elapsedFrames) * 1000L) / sampleRate
    }.getOrDefault(-1L)

    /**
     * Keeps the AudioTrack's working buffer as small as this device tolerates. Grows it a step
     * when playback keeps underrunning, but, unlike a grow-only tuner, gives the step back after
     * a clean stretch and never exceeds the starting size by more than maxExtraFrames. Otherwise
     * every transient stall (source signal change, a busy system) over a long session would add
     * delay that is never recovered.
     */
    private class TrackBufferTuner(
        private val track: AudioTrack,
        private val stepFrames: Int,
        maxExtraFrames: Int,
    ) {
        private var floorFrames = track.bufferSizeInFrames
        private val maxFrames =
            (floorFrames + maxExtraFrames).coerceAtMost(track.bufferCapacityInFrames)
        private var tunedFrames = floorFrames
        private var lastUnderruns = track.underrunCount
        private var windowUnderruns = 0
        private var windowStartMs = SystemClock.elapsedRealtime()
        private var lastTroubleMs = windowStartMs
        private var lastShrinkMs = 0L
        private var hasShrunk = false // a shrink has not yet been judged a failure or a success
        private var shrunkToFrames = 0
        private var failedShrinkFrames = 0 // size a shrink has failed at once already

        fun onChunkWritten(nowMs: Long) {
            val underruns = track.underrunCount
            windowUnderruns += (underruns - lastUnderruns).coerceAtLeast(0)
            lastUnderruns = underruns
            if (nowMs - windowStartMs < UNDERRUN_WINDOW_MS) return
            // An isolated underrun is just clock drift between the capture device and the
            // speaker; several in one window mean the buffer is too small for this device.
            val needsMore = windowUnderruns >= UNDERRUNS_PER_WINDOW_TO_GROW
            if (windowUnderruns > 1) lastTroubleMs = nowMs
            windowUnderruns = 0
            windowStartMs = nowMs

            // The platform recreates the track on output route changes, which can restore the
            // full-capacity buffer (and with it the full-capacity delay).
            val actualFrames = track.bufferSizeInFrames
            if (actualFrames != tunedFrames) {
                Log.i(
                    logTag,
                    "usb_cap_audio_latency track buffer changed underneath us " +
                        "($actualFrames frames); restoring $tunedFrames",
                )
                apply(tunedFrames)
            }

            if (needsMore && tunedFrames < maxFrames) {
                val before = tunedFrames
                apply((tunedFrames + stepFrames).coerceAtMost(maxFrames))
                if (hasShrunk) {
                    hasShrunk = false
                    if (nowMs - lastShrinkMs >= SHRINK_PROBATION_MS) {
                        if (failedShrinkFrames == shrunkToFrames) failedShrinkFrames = 0
                    } else if (failedShrinkFrames == shrunkToFrames) {
                        // Shrinking to that size proved too small twice; stop retrying it.
                        floorFrames = tunedFrames
                        failedShrinkFrames = 0
                    } else {
                        // Once can be a stall that had nothing to do with the size (a source
                        // signal change, a busy system): let it be tried one more time.
                        failedShrinkFrames = shrunkToFrames
                    }
                }
                Log.i(
                    logTag,
                    "usb_cap_audio_latency repeated underruns; track buffer $before -> " +
                        "$tunedFrames frames (floor=$floorFrames max=$maxFrames)",
                )
            } else if (tunedFrames > floorFrames && nowMs - lastTroubleMs >= SHRINK_AFTER_CLEAN_MS) {
                val before = tunedFrames
                // The previous shrink, if still unjudged, held for a whole clean stretch.
                if (hasShrunk && failedShrinkFrames == shrunkToFrames) failedShrinkFrames = 0
                apply((tunedFrames - stepFrames).coerceAtLeast(floorFrames))
                // The track may refuse or clamp the request. Only a size that really went
                // down is on trial; an underrun after a refused one says nothing about it.
                hasShrunk = tunedFrames < before
                if (hasShrunk) {
                    shrunkToFrames = tunedFrames
                    lastShrinkMs = nowMs
                }
                lastTroubleMs = nowMs // either way, wait a full clean stretch before retrying
                Log.i(
                    logTag,
                    "usb_cap_audio_latency playback stable; track buffer $before -> " +
                        "$tunedFrames frames (floor=$floorFrames)",
                )
            }
        }

        private fun apply(wantedFrames: Int) {
            runCatching { track.setBufferSizeInFrames(wantedFrames) }
            tunedFrames = track.bufferSizeInFrames
        }
    }

    private fun acquirePcmBuffer(
        queue: PcmChunkQueue,
        pcmBufferPool: ArrayBlockingQueue<PcmChunk>,
    ): PcmChunk? =
        pcmBufferPool.poll()
            ?: queue.dropOldest()?.also {
                Log.v(logTag, "Audio buffer pool empty; dropped oldest queued chunk to reuse buffer.")
            }
            ?: run {
                Log.w(logTag, "Audio buffer pool exhausted; dropping capture chunk.")
                null
            }

    private fun recyclePcmBuffer(pcmBufferPool: ArrayBlockingQueue<PcmChunk>, chunk: PcmChunk) {
        chunk.sizeBytes = 0
        chunk.buffer.clear()
        if (!pcmBufferPool.offer(chunk)) {
            Log.w(logTag, "Audio buffer pool full while recycling chunk.")
        }
    }

    private class PcmChunk(val buffer: ByteBuffer) {
        var sizeBytes: Int = 0
    }

    private class PcmChunkQueue(private val capacity: Int) {
        private val lock = Object()
        private val chunks = ArrayDeque<PcmChunk>(capacity)

        val isEmpty: Boolean
            get() = synchronized(lock) { chunks.isEmpty() }

        val isFull: Boolean
            get() = synchronized(lock) { chunks.size >= capacity }

        val size: Int
            get() = synchronized(lock) { chunks.size }

        // Chunks the producer took back out instead of leaving them for the consumer.
        private var producerDropCount = 0

        val producerDrops: Int
            get() = synchronized(lock) { producerDropCount }

        fun offerDroppingOldest(chunk: PcmChunk): PcmChunk? =
            synchronized(lock) {
                val dropped = if (chunks.size >= capacity) chunks.removeFirst() else null
                if (dropped != null) producerDropCount++
                chunks.addLast(chunk)
                lock.notify()
                dropped
            }

        /** Producer side: discard the oldest queued chunk. */
        fun dropOldest(): PcmChunk? =
            synchronized(lock) {
                chunks.removeFirstOrNull()?.also { producerDropCount++ }
            }

        /**
         * Consumer side: take the oldest queued chunk, unless the producer has discarded any
         * since [seenDrops] was read. Checked and taken under one lock, so a flush cannot slip
         * in between.
         */
        fun pollUnlessProducerDropped(seenDrops: Int): PcmChunk? =
            synchronized(lock) {
                if (producerDropCount != seenDrops) null else chunks.removeFirstOrNull()
            }

        @Throws(InterruptedException::class)
        fun poll(timeoutMs: Long): PcmChunk? =
            synchronized(lock) {
                if (chunks.isEmpty()) {
                    lock.wait(timeoutMs)
                }
                chunks.removeFirstOrNull()
            }

        fun clear() {
            synchronized(lock) {
                chunks.clear()
                lock.notifyAll()
            }
        }
    }

    private fun pickSampleRate(device: AudioDeviceInfo): Int {
        val rates = device.sampleRates
        if (rates.isNotEmpty()) {
            preferredRates.forEach { preferred ->
                if (rates.contains(preferred)) {
                    return preferred
                }
            }
            return rates.maxOrNull() ?: DEFAULT_SAMPLE_RATE
        }
        return DEFAULT_SAMPLE_RATE
    }

    private fun pickInputChannelMask(device: AudioDeviceInfo): Pair<Int, Int> {
        val counts = device.channelCounts
        if (counts.isNotEmpty()) {
            if (counts.contains(2)) {
                return AudioFormat.CHANNEL_IN_STEREO to 2
            }
            if (counts.contains(1)) {
                return AudioFormat.CHANNEL_IN_MONO to 1
            }
        }
        return AudioFormat.CHANNEL_IN_STEREO to 2
    }

    private fun AudioDeviceInfo.describeForRouteLog(): String {
        val sampleRateLabel = sampleRates.takeIf { it.isNotEmpty() }?.joinToString() ?: "any"
        val channelCountLabel = channelCounts.takeIf { it.isNotEmpty() }?.joinToString() ?: "unknown"
        return "id=$id type=$type name=${productName} address=$address " +
            "sampleRates=[$sampleRateLabel] channelCounts=[$channelCountLabel]"
    }

    private fun Thread?.joinSafely(label: String) {
        if (this == null) return
        try {
            join(JOIN_TIMEOUT_MS)
            if (isAlive) {
                Log.w(
                    logTag,
                    "join $label still alive after ${JOIN_TIMEOUT_MS}ms (possible blocking read/write)",
                )
            }
        } catch (_: InterruptedException) {
            interrupt()
        }
    }

    /**
     * One line for Logcat; grep for `usb_cap_audio_latency` or tag `UsbCapAudio`.
     *
     * [AudioManager.getProperty] for `OUTPUT_LATENCY_MS` is often **null** (OEMs omit it); we also
     * log AudioTrack buffer duration; [AudioManager] OUTPUT_LATENCY_MS is often omitted by OEMs.
     */
    private fun logOutputAudioPropertiesForLogcat(track: AudioTrack, playbackSampleRateHz: Int) {
        // String keys match android.media.AudioManager public property constants (API 17+).
        val propertyLatencyMs = audioManager.getProperty("android.media.property.OUTPUT_LATENCY_MS")
        val globalSampleRate = audioManager.getProperty("android.media.property.OUTPUT_SAMPLE_RATE")
        val framesPerBuffer = audioManager.getProperty("android.media.property.OUTPUT_FRAMES_PER_BUFFER")
        val bufferFrames = track.bufferSizeInFrames
        val bufferDurationMs =
            if (playbackSampleRateHz > 0 && bufferFrames > 0) {
                (bufferFrames * 1000L) / playbackSampleRateHz
            } else {
                null
            }
        val globalHz = globalSampleRate?.toIntOrNull() ?: playbackSampleRateHz
        val framesPerBufInt = framesPerBuffer?.toIntOrNull()
        val mixerPeriodMs =
            if (globalHz > 0 && framesPerBufInt != null && framesPerBufInt > 0) {
                (framesPerBufInt * 1000L) / globalHz
            } else {
                null
            }
        Log.i(
            logTag,
            "usb_cap_audio_latency OUTPUT_LATENCY_MS=$propertyLatencyMs " +
                "(null is common — OEMs often omit this property) " +
                "OUTPUT_SAMPLE_RATE=$globalSampleRate OUTPUT_FRAMES_PER_BUFFER=$framesPerBuffer " +
                "mixerPeriodMs=$mixerPeriodMs " +
                "AudioTrack_bufferFrames=$bufferFrames " +
                "AudioTrack_bufferDurationMs=$bufferDurationMs",
        )
    }

    companion object {
        private const val logTag = "UsbCapAudio"
        private const val routeLogTag = UsbAudioInputDeviceMatcher.logTag
        private const val routeLogPrefix = "usb_audio_route"
        private const val BYTES_PER_SAMPLE: Int = 2
        private const val RECORD_RING_CHUNKS: Int = 4
        private const val PCM_POOL_EXTRA_BUFFERS: Int = 2
        private const val CHUNKS_PER_SECOND: Int = 100
        private const val DEFAULT_SAMPLE_RATE: Int = 48_000
        private val preferredRates: IntArray = intArrayOf(48_000, 44_100, 96_000, 32_000)
        private const val POLL_TIMEOUT_MS: Long = 60L
        private const val JOIN_TIMEOUT_MS: Long = 2500L
        private const val DEFAULT_QUEUE_DEPTH: Int = 4
        private const val TRACK_TARGET_BUFFER_MS: Int = 20
        private const val UNDERRUN_WINDOW_MS: Long = 5_000L
        private const val UNDERRUNS_PER_WINDOW_TO_GROW: Int = 3
        private const val TRACK_MAX_EXTRA_BUFFER_MS: Int = 60
        private const val SHRINK_AFTER_CLEAN_MS: Long = 120_000L
        private const val SHRINK_PROBATION_MS: Long = 60_000L
        private const val BACKLOG_WINDOW_MS: Long = 2_000L
        private const val CAPTURE_BACKLOG_CHECK_MS: Long = 10_000L
        private const val STATS_LOG_INTERVAL_MS: Long = 300_000L
        private const val NANOS_PER_SECOND: Long = 1_000_000_000L
    }
}

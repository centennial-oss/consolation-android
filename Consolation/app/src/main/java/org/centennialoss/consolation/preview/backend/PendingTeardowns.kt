package org.centennialoss.consolation.preview.backend

import java.util.concurrent.CancellationException
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.ExecutionException
import java.util.concurrent.ExecutorService
import java.util.concurrent.Future
import java.util.concurrent.FutureTask
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException

/**
 * Teardowns still running in the background that hold the capture device. Whoever wants to open
 * the device next waits for them here, so that whoever started them need not.
 */
internal class PendingTeardowns {
    private val pending = CopyOnWriteArrayList<Future<*>>()

    /** Keep synchronous native probes visible through their finally blocks, even on cancellation. */
    inline fun <T> trackProbe(probe: () -> T): T {
        val finished = FutureTask<Unit> { }
        add(finished)
        try {
            return probe()
        } finally {
            finished.run()
            pending.remove(finished)
        }
    }

    /** Register before scheduling. A running native open or stop must finish before cleanup. */
    fun retire(executor: ExecutorService, cleanup: () -> Unit) {
        val task = FutureTask<Unit> { cleanup() }
        add(task)
        executor.execute(task)
        executor.shutdown()
    }

    fun add(teardown: Future<*>) {
        pending.removeIf { it.isDone }
        pending.add(teardown)
    }

    /**
     * Waits until every teardown added so far has ended, however it ended, or [timeoutMs] has
     * passed for all of them together. One that did not end in time is given up on: it is most
     * likely stuck for good, and later calls do not wait for it again.
     *
     * @return false if any was given up on.
     */
    @Throws(InterruptedException::class)
    fun await(timeoutMs: Long, stillNeeded: () -> Boolean = { true }): Boolean {
        // Snapshot first so a retiring worker cannot wait on its own queued cleanup.
        val snapshot = pending.iterator()
        if (!stillNeeded()) return true
        val deadlineNs = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(timeoutMs)
        var allEnded = true
        for (teardown in snapshot) {
            try {
                teardown.get((deadlineNs - System.nanoTime()).coerceAtLeast(0L), TimeUnit.NANOSECONDS)
            } catch (_: ExecutionException) {
                // It failed, but it is over.
            } catch (_: CancellationException) {
                // Likewise.
            } catch (_: TimeoutException) {
                allEnded = false
            }
            pending.remove(teardown)
        }
        return allEnded
    }
}

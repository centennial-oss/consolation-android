package org.centennialoss.consolation.preview.backend

import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.FutureTask
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.runInterruptible
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class PendingTeardownsTest {
    private fun neverEnds() = FutureTask<Unit> { }

    private fun elapsedMs(block: () -> Unit): Long {
        val start = System.nanoTime()
        block()
        return TimeUnit.NANOSECONDS.toMillis(System.nanoTime() - start)
    }

    @Test
    fun nothingPendingDoesNotWait() {
        assertTrue(PendingTeardowns().await(0L))
    }

    @Test
    fun waitsForEveryTeardownNotJustTheLatest() {
        val executor = Executors.newSingleThreadExecutor()
        try {
            val release = CountDownLatch(1)
            val slow = executor.submit { release.await() }
            val teardowns = PendingTeardowns()
            teardowns.add(slow)
            teardowns.add(FutureTask<Unit> { }.apply { run() })

            Thread {
                Thread.sleep(50L)
                release.countDown()
            }.start()

            assertTrue(teardowns.await(10_000L))
            assertTrue(slow.isDone)
        } finally {
            executor.shutdownNow()
        }
    }

    @Test
    fun retiredWorkerFinishesOpenBeforeReleasingDevice() {
        val pending = PendingTeardowns()
        val worker = Executors.newSingleThreadExecutor()
        val opening = CountDownLatch(1)
        val finishOpen = CountDownLatch(1)
        val opened = AtomicBoolean()
        val released = AtomicBoolean()
        try {
            worker.execute {
                opening.countDown()
                finishOpen.await()
                opened.set(true)
            }
            assertTrue(opening.await(5, TimeUnit.SECONDS))
            pending.retire(worker) { released.set(opened.get()) }
            assertTrue(worker.isShutdown)
            assertFalse(released.get())
            // The retiring worker must not consume the wait owed by the next session.
            assertTrue(pending.await(0L) { false })
            finishOpen.countDown()
            assertTrue(pending.await(5_000L))
            assertTrue(released.get())
        } finally {
            finishOpen.countDown()
            worker.shutdownNow()
        }
    }

    @Test
    fun failedProbeBlocksNextResetThroughCameraDestruction() {
        val pending = PendingTeardowns()
        val worker = Executors.newSingleThreadExecutor()
        val destroying = CountDownLatch(1)
        val finishDestroy = CountDownLatch(1)
        val waiting = CountDownLatch(1)
        val waiter = Executors.newSingleThreadExecutor()
        try {
            val probe = worker.submit {
                try {
                    pending.trackProbe {
                        try {
                            throw InterruptedException()
                        } finally {
                            destroying.countDown()
                            finishDestroy.await()
                        }
                    }
                } catch (_: InterruptedException) {
                    // Cancelled probe.
                }
            }
            assertTrue(destroying.await(5, TimeUnit.SECONDS))
            val nextOpen = waiter.submit<Boolean> {
                pending.await(5_000L) {
                    waiting.countDown()
                    true
                }
            }
            assertTrue(waiting.await(5, TimeUnit.SECONDS))
            assertFalse(nextOpen.isDone)
            finishDestroy.countDown()
            assertTrue(nextOpen.get(5, TimeUnit.SECONDS))
            probe.get(5, TimeUnit.SECONDS)
            assertTrue(pending.await(0L))
        } finally {
            finishDestroy.countDown()
            worker.shutdownNow()
            waiter.shutdownNow()
        }
    }

    @Test
    fun failedAndCancelledTeardownsCountAsEnded() {
        val teardowns = PendingTeardowns()
        teardowns.add(neverEnds().apply { cancel(false) })
        assertTrue(teardowns.await(0L))
        teardowns.add(FutureTask<Unit> { error("teardown failed") }.apply { run() })
        assertTrue(teardowns.await(0L))
    }

    @Test
    fun interruptedWaitLeavesTeardownForNextOpen() {
        val teardowns = PendingTeardowns()
        teardowns.add(neverEnds())
        Thread.currentThread().interrupt()
        try {
            teardowns.await(0L)
            throw AssertionError("interrupted wait should abort the open")
        } catch (_: InterruptedException) {
            assertFalse(teardowns.await(0L))
        } finally {
            Thread.interrupted()
        }
    }

    @Test
    fun cancellingProbeInterruptsWaitWithoutConsumingCleanup() = runBlocking {
        val pending = PendingTeardowns()
        pending.add(neverEnds())
        val waiting = CountDownLatch(1)
        val proceededToReset = AtomicBoolean()
        val probe = launch(Dispatchers.IO) {
            runInterruptible {
                pending.await(5_000L) {
                    waiting.countDown()
                    true
                }
                proceededToReset.set(true)
            }
        }
        assertTrue(waiting.await(5, TimeUnit.SECONDS))
        probe.cancelAndJoin()
        assertFalse(proceededToReset.get())
        assertFalse(pending.await(0L))
    }

    @Test
    fun stuckTeardownsShareOneTimeoutAndAreWaitedForOnce() {
        val teardowns = PendingTeardowns()
        repeat(5) { teardowns.add(neverEnds()) }

        val firstMs = elapsedMs { assertFalse(teardowns.await(200L)) }
        assertTrue("waited ${firstMs}ms", firstMs in 190L..900L)

        val secondMs = elapsedMs { assertTrue(teardowns.await(10_000L)) }
        assertTrue("waited ${secondMs}ms", secondMs < 5_000L)
    }
}

package org.centennialoss.consolation

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class ThirdPartyNoticesTest {
    private val rule = "=".repeat(80)

    @Test
    fun headingsAreTheLinesBetweenRules() {
        val blocks = ThirdPartyNotices.parse(
            "intro line\n\n$rule\nlibfoo\n$rule\n\nfirst\nsecond\n\nthird\n",
        )
        assertEquals(
            listOf(
                ThirdPartyNotices.Block("intro line", isHeading = false),
                ThirdPartyNotices.Block("libfoo", isHeading = true),
                ThirdPartyNotices.Block("first\nsecond", isHeading = false),
                ThirdPartyNotices.Block("third", isHeading = false),
            ),
            blocks,
        )
    }

    @Test
    fun shorterMarkdownUnderlinesAreBodyText() {
        val blocks = ThirdPartyNotices.parse("Title\n=====\ntext\n")
        assertEquals(1, blocks.size)
        assertFalse(blocks[0].isHeading)
    }

    @Test
    fun formFeedsAreDropped() {
        val blocks = ThirdPartyNotices.parse("a\n\u000C\nb\n")
        assertTrue(blocks.none { it.text.contains('\u000C') })
    }

    /** The committed notices file must name every component the app ships. */
    @Test
    fun committedNoticesListEveryComponent() {
        val file = generateSequence(File("").absoluteFile) { it.parentFile }
            .map { File(it, "THIRD_PARTY_NOTICES.txt") }
            .firstOrNull { it.isFile }
        assertTrue("THIRD_PARTY_NOTICES.txt not found above the test working directory", file != null)
        val headings = ThirdPartyNotices.parse(file!!.readText()).filter { it.isHeading }.map { it.text }
        for (name in listOf("UVCCamera", "libuvc", "libusb", "libjpeg-turbo", "libyuv", "RapidJSON", "Apache License")) {
            assertTrue("no section for $name", headings.any { it.startsWith(name) })
        }
    }
}

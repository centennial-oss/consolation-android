package org.centennialoss.consolation

import android.content.Context

/**
 * The third-party license notices shown under About > Open-source licenses.
 *
 * The text is the repository's THIRD_PARTY_NOTICES.txt, packaged as an asset by the
 * `packageThirdPartyNotices` Gradle task, so the app shows exactly what the repository
 * ships. It is split into small blocks here so a lazy list can display ~1,000 lines of
 * license text without laying all of it out at once.
 */
object ThirdPartyNotices {
    const val ASSET_NAME = "third_party_notices.txt"

    /** One heading or one paragraph of the notices file. */
    data class Block(val text: String, val isHeading: Boolean)

    /** The line the generator script puts above and below each component's name. */
    private val RULE = "=".repeat(80)

    fun load(context: Context): List<Block> =
        try {
            parse(context.assets.open(ASSET_NAME).bufferedReader().use { it.readText() })
        } catch (_: java.io.IOException) {
            emptyList()
        }

    /**
     * A heading is a single line between two [RULE] lines. Everything else is body text,
     * broken into paragraphs at blank lines; line breaks inside a paragraph are kept
     * because license texts and their tables are pre-formatted.
     */
    fun parse(text: String): List<Block> {
        // Form feeds are page breaks in the LGPL text; they render as stray glyphs.
        val lines = text.replace("\u000C", "").lines()
        val blocks = ArrayList<Block>()
        val paragraph = StringBuilder()

        fun flush() {
            if (paragraph.isNotEmpty()) {
                blocks += Block(paragraph.toString().trimEnd(), isHeading = false)
                paragraph.setLength(0)
            }
        }

        var i = 0
        while (i < lines.size) {
            val line = lines[i]
            when {
                line == RULE && i + 2 < lines.size && lines[i + 2] == RULE -> {
                    flush()
                    blocks += Block(lines[i + 1].trim(), isHeading = true)
                    i += 2
                }
                line.isBlank() -> flush()
                else -> paragraph.append(line).append('\n')
            }
            i++
        }
        flush()
        return blocks
    }
}

package com.yihuijian.mobile.core.data.pipeline

import com.yihuijian.mobile.core.data.net.AsrWord
import com.yihuijian.mobile.core.data.net.Utterance

data class TimedCaption(val text: String, val startMs: Int, val endMs: Int)

data class CaptionStylePreset(
    val font: String,
    val fontSize: Int,
    val textColor: String,
    val borderColor: String,
    val inAnimation: String,
)

object Captioner {
    const val MAX_CHARS = 15
    private const val BREAKS = "，。！？；：、,.!?;:…—\n"
    private const val NUMERIC_SEPARATORS = ".,:：，-"
    private const val NUMERIC_CONNECTORS = ".,:/，-／"

    val STYLES: List<CaptionStylePreset> = listOf(
        CaptionStylePreset("新青年体", 8, "#ffffff", "#000000", ""),
        CaptionStylePreset("飞扬行书", 8, "#ffde00", "#000000", ""),
        CaptionStylePreset("荔枝体", 8, "#ffffff", "#000000", "打字机 II"),
        CaptionStylePreset("金陵体", 8, "#000000", "#ffffff", "向右缓入"),
        CaptionStylePreset("后现代体", 8, "#ffffff", "#fe8a80", ""),
        CaptionStylePreset("墩墩体", 8, "#ffffff", "#ff1837", "打字光标"),
        CaptionStylePreset("文研体", 8, "#ffffff", "#ff1837", "向右擦除"),
        CaptionStylePreset("古印宋简", 8, "#ffffff", "#000000", "日出"),
        CaptionStylePreset("山雁体", 8, "#ffffff", "#000000", "波浪弹入"),
        CaptionStylePreset("俊雅体", 8, "#ffffff", "#000000", ""),
        CaptionStylePreset("风雅宋", 8, "#ab4a37", "#ffffff", ""),
        CaptionStylePreset("挥墨体", 8, "#ab4a37", "#ffffff", "渐显"),
    )

    private data class CaptionClause(val displayText: String, val alignmentText: String)

    private data class WrapUnit(val text: String, val chars: Int, val spaceBefore: Boolean)

    private fun codePoints(text: String): IntArray {
        val result = ArrayList<Int>()
        var index = 0
        while (index < text.length) {
            val cp = text.codePointAt(index)
            result.add(cp)
            index += Character.charCount(cp)
        }
        return result.toIntArray()
    }

    private fun fromCodePoints(cps: IntArray, from: Int = 0, to: Int = cps.size): String {
        val builder = StringBuilder()
        for (i in from until to) builder.appendCodePoint(cps[i])
        return builder.toString()
    }

    private fun utf16Len(text: String): Int = text.length

    private fun isPunctuation(cp: Int): Boolean {
        return when (Character.getType(cp).toByte()) {
            Character.CONNECTOR_PUNCTUATION,
            Character.DASH_PUNCTUATION,
            Character.START_PUNCTUATION,
            Character.END_PUNCTUATION,
            Character.INITIAL_QUOTE_PUNCTUATION,
            Character.FINAL_QUOTE_PUNCTUATION,
            Character.OTHER_PUNCTUATION -> true
            else -> false
        }
    }

    private fun isCaptionBreak(cp: Int): Boolean = BREAKS.indexOf(cp.toChar()) >= 0

    private fun isNumericSeparator(cps: IntArray, index: Int): Boolean {
        if (index <= 0 || index + 1 >= cps.size) return false
        val ch = cps[index]
        if (NUMERIC_SEPARATORS.indexOf(ch.toChar()) < 0) return false
        return Character.isDigit(cps[index - 1]) && Character.isDigit(cps[index + 1])
    }

    private fun stripCaptionPunctuation(text: String): String {
        val cps = codePoints(text)
        val cleaned = ArrayList<Int>()
        for (index in cps.indices) {
            val cp = cps[index]
            if (Character.isWhitespace(cp) || Character.isSpaceChar(cp)) {
                if (cleaned.isNotEmpty() && cleaned.last() != ' '.code) cleaned.add(' '.code)
                continue
            }
            if (isPunctuation(cp) && !isNumericSeparator(cps, index)) continue
            cleaned.add(cp)
        }
        val builder = StringBuilder()
        cleaned.forEach { builder.appendCodePoint(it) }
        return builder.toString().trim()
    }

    private fun stripAlignmentText(displayText: String): String {
        val builder = StringBuilder()
        for (cp in codePoints(displayText)) {
            if (!Character.isWhitespace(cp) && !Character.isSpaceChar(cp)) builder.appendCodePoint(cp)
        }
        return builder.toString()
    }

    private fun isCjkOrKana(cp: Int): Boolean {
        return (cp in 0x3040..0x30FF) ||
            (cp in 0x3400..0x4DBF) ||
            (cp in 0x4E00..0x9FFF) ||
            (cp in 0xAC00..0xD7AF) ||
            (cp in 0xF900..0xFAFF)
    }

    private fun isWordCharacter(cp: Int): Boolean {
        if (isCjkOrKana(cp)) return false
        return when (Character.getType(cp).toByte()) {
            Character.UPPERCASE_LETTER,
            Character.LOWERCASE_LETTER,
            Character.TITLECASE_LETTER,
            Character.MODIFIER_LETTER,
            Character.OTHER_LETTER,
            Character.DECIMAL_DIGIT_NUMBER,
            Character.LETTER_NUMBER,
            Character.OTHER_NUMBER -> true
            else -> false
        }
    }

    private fun isPercentSign(cp: Int): Boolean = cp == '%'.code || cp == '％'.code

    private fun isNumericConnector(cp: Int): Boolean = NUMERIC_CONNECTORS.indexOf(cp.toChar()) >= 0

    private fun tokenizeForWrapping(text: String): List<WrapUnit> {
        val cps = codePoints(text)
        val units = ArrayList<WrapUnit>()
        var index = 0
        var pendingSpace = false
        while (index < cps.size) {
            val cp = cps[index]
            if (Character.isWhitespace(cp) || Character.isSpaceChar(cp)) {
                pendingSpace = units.isNotEmpty()
                index += 1
                continue
            }
            val spaceBefore = pendingSpace && units.isNotEmpty()
            pendingSpace = false
            var unitText: String
            if (cp > 0xFFFF) {
                unitText = String(Character.toChars(cp))
                index += 1
            } else if (isWordCharacter(cp)) {
                val start = index
                index += 1
                while (index < cps.size) {
                    val next = cps[index]
                    if (isWordCharacter(next)) {
                        index += 1
                        continue
                    }
                    if (isPercentSign(next) && index > start && Character.isDigit(cps[index - 1])) {
                        index += 1
                        continue
                    }
                    if (isNumericConnector(next) && index > start && index + 1 < cps.size &&
                        Character.isDigit(cps[index - 1]) && Character.isDigit(cps[index + 1])
                    ) {
                        index += 1
                        continue
                    }
                    break
                }
                unitText = fromCodePoints(cps, start, index)
            } else {
                unitText = String(Character.toChars(cp))
                index += 1
            }
            units.add(WrapUnit(unitText, utf16Len(unitText), spaceBefore))
        }
        return units
    }

    private fun splitTextBalanced(text: String, maxCharsPerCaption: Int): List<String> {
        if (maxCharsPerCaption <= 0 || text.isEmpty()) return listOf(text.trim())
        val units = tokenizeForWrapping(text)
        val totalChars = units.sumOf { it.chars }
        if (totalChars <= maxCharsPerCaption || units.isEmpty()) return listOf(text.trim())
        val pieces = ArrayList<String>()
        var unitIndex = 0
        var remainingChars = totalChars
        while (unitIndex < units.size) {
            val piecesLeft = maxOf(1, (remainingChars + maxCharsPerCaption - 1) / maxCharsPerCaption)
            val target = (remainingChars + piecesLeft - 1) / piecesLeft
            val piece = StringBuilder()
            var pieceChars = 0
            while (unitIndex < units.size) {
                val unit = units[unitIndex]
                if (piece.isNotEmpty() && pieceChars + unit.chars > target) break
                if (piece.isNotEmpty() && unit.spaceBefore) piece.append(' ')
                piece.append(unit.text)
                pieceChars += unit.chars
                unitIndex += 1
            }
            pieces.add(piece.toString())
            remainingChars -= pieceChars
        }
        return pieces
    }

    private fun splitClauses(text: String, maxCharsPerCaption: Int): List<CaptionClause> {
        val clauses = ArrayList<CaptionClause>()
        if (text.isEmpty()) return clauses
        val cps = codePoints(text)
        var clauseStart = 0
        for (index in cps.indices) {
            var boundary = index + 1 == cps.size
            if (!boundary && isCaptionBreak(cps[index])) {
                boundary = !isNumericSeparator(cps, index)
            }
            if (!boundary) continue
            val clauseEnd = index + 1
            val display = stripCaptionPunctuation(fromCodePoints(cps, clauseStart, clauseEnd))
            for (piece in splitTextBalanced(display, maxCharsPerCaption)) {
                if (piece.isEmpty()) continue
                clauses.add(CaptionClause(piece, stripAlignmentText(piece)))
            }
            clauseStart = clauseEnd
        }
        return clauses
    }

    private class WordCursor(words: List<AsrWord>) {
        private val words = words
        private val wordCps: List<IntArray> = words.map { codePoints(it.text) }
        private var wordIndex = 0
        private var charOffset = 0

        fun consume(need: String): Pair<Int, Int>? {
            if (need.isEmpty()) return null
            var hasStart = false
            var start = 0
            var end = 0
            for (needCp in codePoints(need)) {
                var matched = false
                while (wordIndex < words.size) {
                    val word = words[wordIndex]
                    val cps = wordCps[wordIndex]
                    if (cps.isEmpty() || charOffset >= cps.size) {
                        wordIndex += 1
                        charOffset = 0
                        continue
                    }
                    val wordCp = cps[charOffset]
                    if (wordCp == needCp) {
                        if (isWordValid(word)) {
                            val charStart = interpolatedStart(word, cps, charOffset)
                            val charEnd = interpolatedEnd(word, cps, charOffset)
                            if (!hasStart) {
                                start = charStart
                                hasStart = true
                            }
                            end = charEnd
                        }
                        charOffset += 1
                        matched = true
                        break
                    }
                    if (isWordFiller(wordCp)) {
                        charOffset += 1
                        continue
                    }
                    return null
                }
                if (!matched) return null
            }
            if (!hasStart || end <= start) return null
            return start to end
        }

        private fun isWordValid(word: AsrWord): Boolean = word.startMs >= 0 && word.endMs > word.startMs

        private fun interpolatedStart(word: AsrWord, cps: IntArray, offset: Int): Int {
            val length = utf16Len(word.text)
            if (length <= 1) return word.startMs
            val offset16 = utf16Len(fromCodePoints(cps, 0, offset))
            return word.startMs + (word.endMs - word.startMs) * offset16 / length
        }

        private fun interpolatedEnd(word: AsrWord, cps: IntArray, offset: Int): Int {
            val length = utf16Len(word.text)
            if (length <= 0) return word.endMs
            val offset16 = utf16Len(fromCodePoints(cps, 0, offset + 1))
            if (offset16 >= length) return word.endMs
            return word.startMs + (word.endMs - word.startMs) * offset16 / length
        }

        private fun isWordFiller(cp: Int): Boolean =
            Character.isWhitespace(cp) || Character.isSpaceChar(cp) || isPunctuation(cp)
    }

    private fun assignWordTimes(utterance: Utterance, clauses: List<CaptionClause>): List<TimedCaption>? {
        val cursor = WordCursor(utterance.words)
        val result = ArrayList<TimedCaption>()
        val uttStart = utterance.startMs
        val uttEnd = utterance.endMs
        var previousEnd = uttStart
        for (clause in clauses) {
            if (clause.alignmentText.isEmpty()) continue
            val consumed = cursor.consume(clause.alignmentText) ?: return null
            var start = maxOf(uttStart, minOf(consumed.first, uttEnd))
            var end = maxOf(uttStart, minOf(consumed.second, uttEnd))
            start = maxOf(start, previousEnd)
            if (end <= start) return null
            result.add(TimedCaption(clause.displayText, start, end))
            previousEnd = end
        }
        return result.ifEmpty { null }
    }

    private fun assignProportionalTimes(utterance: Utterance, clauses: List<CaptionClause>): List<TimedCaption> {
        val weights = clauses.map { maxOf(1, utf16Len(it.alignmentText)) }
        val totalWeight = weights.sum()
        if (totalWeight <= 0) return emptyList()
        val uttStart = utterance.startMs
        val uttEnd = utterance.endMs
        val duration = uttEnd - uttStart
        var consumed = 0
        val result = ArrayList<TimedCaption>()
        clauses.forEachIndexed { index, clause ->
            val weight = weights[index]
            val start = uttStart + duration * consumed / totalWeight
            consumed += weight
            var end = uttStart + duration * consumed / totalWeight
            if (end <= start) end = minOf(uttEnd, start + 1)
            if (end > start) result.add(TimedCaption(clause.displayText, start, end))
        }
        return result
    }

    fun splitUtterance(utterance: Utterance, maxCharsPerCaption: Int = MAX_CHARS): List<TimedCaption> {
        val text = utterance.text
        if (text.isEmpty() || utterance.endMs <= utterance.startMs) return emptyList()
        val clauses = splitClauses(text, maxCharsPerCaption)
        if (clauses.isEmpty()) return emptyList()
        if (utterance.words.isNotEmpty()) {
            val captions = assignWordTimes(utterance, clauses)
            if (captions != null) return captions
        }
        return assignProportionalTimes(utterance, clauses)
    }
}

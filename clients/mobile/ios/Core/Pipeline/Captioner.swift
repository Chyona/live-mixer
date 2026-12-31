import Foundation

struct TimedCaption {
    let text: String
    let startMs: Int
    let endMs: Int
}

struct CaptionStylePreset {
    let font: String
    let fontSize: Int
    let textColor: String
    let borderColor: String
    let inAnimation: String
}

enum Captioner {
    static let maxChars = 15
    private static let breaks: Set<Unicode.Scalar> = Set("，。！？；：、,.!?;:…—\n".unicodeScalars)
    private static let numericSeparators: Set<Unicode.Scalar> = Set(".,:：，-".unicodeScalars)
    private static let numericConnectors: Set<Unicode.Scalar> = Set(".,:/，-／".unicodeScalars)
    private static let punctSet = CharacterSet.punctuationCharacters
    private static let whitespaceSet = CharacterSet.whitespacesAndNewlines
    private static let digitSet = CharacterSet.decimalDigits
    private static let letterSet = CharacterSet.letters

    static let styles: [CaptionStylePreset] = [
        CaptionStylePreset(font: "新青年体", fontSize: 8, textColor: "#ffffff", borderColor: "#000000", inAnimation: ""),
        CaptionStylePreset(font: "飞扬行书", fontSize: 8, textColor: "#ffde00", borderColor: "#000000", inAnimation: ""),
        CaptionStylePreset(font: "荔枝体", fontSize: 8, textColor: "#ffffff", borderColor: "#000000", inAnimation: "打字机 II"),
        CaptionStylePreset(font: "金陵体", fontSize: 8, textColor: "#000000", borderColor: "#ffffff", inAnimation: "向右缓入"),
        CaptionStylePreset(font: "后现代体", fontSize: 8, textColor: "#ffffff", borderColor: "#fe8a80", inAnimation: ""),
        CaptionStylePreset(font: "墩墩体", fontSize: 8, textColor: "#ffffff", borderColor: "#ff1837", inAnimation: "打字光标"),
        CaptionStylePreset(font: "文研体", fontSize: 8, textColor: "#ffffff", borderColor: "#ff1837", inAnimation: "向右擦除"),
        CaptionStylePreset(font: "古印宋简", fontSize: 8, textColor: "#ffffff", borderColor: "#000000", inAnimation: "日出"),
        CaptionStylePreset(font: "山雁体", fontSize: 8, textColor: "#ffffff", borderColor: "#000000", inAnimation: "波浪弹入"),
        CaptionStylePreset(font: "俊雅体", fontSize: 8, textColor: "#ffffff", borderColor: "#000000", inAnimation: ""),
        CaptionStylePreset(font: "风雅宋", fontSize: 8, textColor: "#ab4a37", borderColor: "#ffffff", inAnimation: ""),
        CaptionStylePreset(font: "挥墨体", fontSize: 8, textColor: "#ab4a37", borderColor: "#ffffff", inAnimation: "渐显")
    ]

    private struct CaptionClause {
        let displayText: String
        let alignmentText: String
    }

    private struct WrapUnit {
        let text: String
        let chars: Int
        let spaceBefore: Bool
    }

    private static func scalars(_ text: String) -> [Unicode.Scalar] {
        Array(text.unicodeScalars)
    }

    private static func stringFrom(_ scalars: [Unicode.Scalar], from: Int = 0, to: Int? = nil) -> String {
        let end = to ?? scalars.count
        if from >= end { return "" }
        var view = String.UnicodeScalarView()
        view.append(contentsOf: scalars[from..<end])
        return String(view)
    }

    private static func utf16Len(_ text: String) -> Int {
        text.utf16.count
    }

    private static func utf16Len(_ scalars: ArraySlice<Unicode.Scalar>) -> Int {
        scalars.reduce(0) { $0 + $1.utf16.count }
    }

    private static func isPunctuation(_ scalar: Unicode.Scalar) -> Bool {
        punctSet.contains(scalar)
    }

    private static func isWhitespace(_ scalar: Unicode.Scalar) -> Bool {
        whitespaceSet.contains(scalar)
    }

    private static func isDigit(_ scalar: Unicode.Scalar) -> Bool {
        digitSet.contains(scalar)
    }

    private static func isLetter(_ scalar: Unicode.Scalar) -> Bool {
        letterSet.contains(scalar)
    }

    private static func isCaptionBreak(_ scalar: Unicode.Scalar) -> Bool {
        breaks.contains(scalar)
    }

    private static func isNumericSeparator(_ scalars: [Unicode.Scalar], _ index: Int) -> Bool {
        if index <= 0 || index + 1 >= scalars.count { return false }
        let scalar = scalars[index]
        if !numericSeparators.contains(scalar) { return false }
        return isDigit(scalars[index - 1]) && isDigit(scalars[index + 1])
    }

    private static func stripCaptionPunctuation(_ text: String) -> String {
        let chars = scalars(text)
        var cleaned: [Unicode.Scalar] = []
        for index in chars.indices {
            let scalar = chars[index]
            if isWhitespace(scalar) {
                if let last = cleaned.last, last != " " {
                    cleaned.append(" ")
                } else if cleaned.isEmpty {
                    // 丢弃前导空白
                }
                continue
            }
            if isPunctuation(scalar) && !isNumericSeparator(chars, index) { continue }
            cleaned.append(scalar)
        }
        return stringFrom(cleaned).trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private static func stripAlignmentText(_ displayText: String) -> String {
        stringFrom(scalars(displayText).filter { !isWhitespace($0) })
    }

    private static func isCjkOrKana(_ scalar: Unicode.Scalar) -> Bool {
        let value = scalar.value
        return (0x3040...0x30FF).contains(value) ||
            (0x3400...0x4DBF).contains(value) ||
            (0x4E00...0x9FFF).contains(value) ||
            (0xAC00...0xD7AF).contains(value) ||
            (0xF900...0xFAFF).contains(value)
    }

    private static func isWordCharacter(_ scalar: Unicode.Scalar) -> Bool {
        if isCjkOrKana(scalar) { return false }
        return isLetter(scalar) || isDigit(scalar)
    }

    private static func isPercentSign(_ scalar: Unicode.Scalar) -> Bool {
        scalar == "%" || scalar == "％"
    }

    private static func isNumericConnector(_ scalar: Unicode.Scalar) -> Bool {
        numericConnectors.contains(scalar)
    }

    private static func tokenizeForWrapping(_ text: String) -> [WrapUnit] {
        let chars = scalars(text)
        var units: [WrapUnit] = []
        var index = 0
        var pendingSpace = false
        while index < chars.count {
            let scalar = chars[index]
            if isWhitespace(scalar) {
                pendingSpace = !units.isEmpty
                index += 1
                continue
            }
            let spaceBefore = pendingSpace && !units.isEmpty
            pendingSpace = false
            let unitText: String
            if scalar.value > 0xFFFF {
                unitText = String(scalar)
                index += 1
            } else if isWordCharacter(scalar) {
                let start = index
                index += 1
                while index < chars.count {
                    let next = chars[index]
                    if isWordCharacter(next) {
                        index += 1
                        continue
                    }
                    if isPercentSign(next) && index > start && isDigit(chars[index - 1]) {
                        index += 1
                        continue
                    }
                    if isNumericConnector(next) && index > start && index + 1 < chars.count &&
                        isDigit(chars[index - 1]) && isDigit(chars[index + 1]) {
                        index += 1
                        continue
                    }
                    break
                }
                unitText = stringFrom(chars, from: start, to: index)
            } else {
                unitText = String(scalar)
                index += 1
            }
            units.append(WrapUnit(text: unitText, chars: utf16Len(unitText), spaceBefore: spaceBefore))
        }
        return units
    }

    private static func splitTextBalanced(_ text: String, maxCharsPerCaption: Int) -> [String] {
        if maxCharsPerCaption <= 0 || text.isEmpty {
            return [text.trimmingCharacters(in: .whitespacesAndNewlines)]
        }
        let units = tokenizeForWrapping(text)
        let totalChars = units.reduce(0) { $0 + $1.chars }
        if totalChars <= maxCharsPerCaption || units.isEmpty {
            return [text.trimmingCharacters(in: .whitespacesAndNewlines)]
        }
        var pieces: [String] = []
        var unitIndex = 0
        var remainingChars = totalChars
        while unitIndex < units.count {
            let piecesLeft = max(1, (remainingChars + maxCharsPerCaption - 1) / maxCharsPerCaption)
            let target = (remainingChars + piecesLeft - 1) / piecesLeft
            var piece = ""
            var pieceChars = 0
            while unitIndex < units.count {
                let unit = units[unitIndex]
                if !piece.isEmpty && pieceChars + unit.chars > target { break }
                if !piece.isEmpty && unit.spaceBefore { piece += " " }
                piece += unit.text
                pieceChars += unit.chars
                unitIndex += 1
            }
            pieces.append(piece)
            remainingChars -= pieceChars
        }
        return pieces
    }

    private static func splitClauses(_ text: String, _ maxCharsPerCaption: Int) -> [CaptionClause] {
        var clauses: [CaptionClause] = []
        if text.isEmpty { return clauses }
        let chars = scalars(text)
        var clauseStart = 0
        for index in chars.indices {
            var boundary = index + 1 == chars.count
            if !boundary && isCaptionBreak(chars[index]) {
                boundary = !isNumericSeparator(chars, index)
            }
            if !boundary { continue }
            let clauseEnd = index + 1
            let display = stripCaptionPunctuation(stringFrom(chars, from: clauseStart, to: clauseEnd))
            for piece in splitTextBalanced(display, maxCharsPerCaption: maxCharsPerCaption) {
                if piece.isEmpty { continue }
                clauses.append(CaptionClause(displayText: piece, alignmentText: stripAlignmentText(piece)))
            }
            clauseStart = clauseEnd
        }
        return clauses
    }

    private final class WordCursor {
        private let words: [AsrWord]
        private let wordScalars: [[Unicode.Scalar]]
        private var wordIndex = 0
        private var charOffset = 0

        init(_ words: [AsrWord]) {
            self.words = words
            self.wordScalars = words.map { Array($0.text.unicodeScalars) }
        }

        func consume(_ need: String) -> (Int, Int)? {
            if need.isEmpty { return nil }
            var hasStart = false
            var start = 0
            var end = 0
            for needScalar in need.unicodeScalars {
                var matched = false
                while wordIndex < words.count {
                    let word = words[wordIndex]
                    let chars = wordScalars[wordIndex]
                    if chars.isEmpty || charOffset >= chars.count {
                        wordIndex += 1
                        charOffset = 0
                        continue
                    }
                    let wordScalar = chars[charOffset]
                    if wordScalar == needScalar {
                        if isValid(word) {
                            let charStart = interpolatedStart(word, chars, charOffset)
                            let charEnd = interpolatedEnd(word, chars, charOffset)
                            if !hasStart {
                                start = charStart
                                hasStart = true
                            }
                            end = charEnd
                        }
                        charOffset += 1
                        matched = true
                        break
                    }
                    if isWordFiller(wordScalar) {
                        charOffset += 1
                        continue
                    }
                    return nil
                }
                if !matched { return nil }
            }
            if !hasStart || end <= start { return nil }
            return (start, end)
        }

        private func isValid(_ word: AsrWord) -> Bool {
            word.startMs >= 0 && word.endMs > word.startMs
        }

        private func interpolatedStart(_ word: AsrWord, _ chars: [Unicode.Scalar], _ offset: Int) -> Int {
            let length = word.text.utf16.count
            if length <= 1 { return word.startMs }
            let offset16 = utf16Len(chars[0..<offset])
            return word.startMs + (word.endMs - word.startMs) * offset16 / length
        }

        private func interpolatedEnd(_ word: AsrWord, _ chars: [Unicode.Scalar], _ offset: Int) -> Int {
            let length = word.text.utf16.count
            if length <= 0 { return word.endMs }
            let offset16 = utf16Len(chars[0...(min(offset, chars.count - 1))])
            if offset16 >= length { return word.endMs }
            return word.startMs + (word.endMs - word.startMs) * offset16 / length
        }

        private func isWordFiller(_ scalar: Unicode.Scalar) -> Bool {
            isWhitespace(scalar) || isPunctuation(scalar)
        }
    }

    private static func assignWordTimes(_ utterance: Utterance, _ clauses: [CaptionClause]) -> [TimedCaption]? {
        let cursor = WordCursor(utterance.words)
        var result: [TimedCaption] = []
        let uttStart = utterance.startMs
        let uttEnd = utterance.endMs
        var previousEnd = uttStart
        for clause in clauses {
            if clause.alignmentText.isEmpty { continue }
            guard let consumed = cursor.consume(clause.alignmentText) else { return nil }
            var start = max(uttStart, min(consumed.0, uttEnd))
            var end = max(uttStart, min(consumed.1, uttEnd))
            start = max(start, previousEnd)
            if end <= start { return nil }
            result.append(TimedCaption(text: clause.displayText, startMs: start, endMs: end))
            previousEnd = end
        }
        return result.isEmpty ? nil : result
    }

    private static func assignProportionalTimes(_ utterance: Utterance, _ clauses: [CaptionClause]) -> [TimedCaption] {
        let weights = clauses.map { max(1, utf16Len($0.alignmentText)) }
        let totalWeight = weights.reduce(0, +)
        if totalWeight <= 0 { return [] }
        let uttStart = utterance.startMs
        let uttEnd = utterance.endMs
        let duration = uttEnd - uttStart
        var consumed = 0
        var result: [TimedCaption] = []
        for (index, clause) in clauses.enumerated() {
            let weight = weights[index]
            let start = uttStart + duration * consumed / totalWeight
            consumed += weight
            var end = uttStart + duration * consumed / totalWeight
            if end <= start { end = min(uttEnd, start + 1) }
            if end > start {
                result.append(TimedCaption(text: clause.displayText, startMs: start, endMs: end))
            }
        }
        return result
    }

    static func splitUtterance(_ utterance: Utterance, maxCharsPerCaption: Int = maxChars) -> [TimedCaption] {
        if utterance.text.isEmpty || utterance.endMs <= utterance.startMs { return [] }
        let clauses = splitClauses(utterance.text, maxCharsPerCaption)
        if clauses.isEmpty { return [] }
        if !utterance.words.isEmpty {
            if let captions = assignWordTimes(utterance, clauses) { return captions }
        }
        return assignProportionalTimes(utterance, clauses)
    }
}

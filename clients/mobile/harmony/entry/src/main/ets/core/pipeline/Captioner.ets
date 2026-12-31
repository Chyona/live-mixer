import { AsrWord, Utterance } from '../net/Gateway';

export class TimedCaption {
  text: string = '';
  startMs: number = 0;
  endMs: number = 0;

  constructor(text: string, startMs: number, endMs: number) {
    this.text = text;
    this.startMs = startMs;
    this.endMs = endMs;
  }
}

export class CaptionStylePreset {
  font: string = '';
  fontSize: number = 8;
  textColor: string = '#ffffff';
  borderColor: string = '#000000';
  inAnimation: string = '';

  constructor(font: string, textColor: string, borderColor: string, inAnimation: string) {
    this.font = font;
    this.textColor = textColor;
    this.borderColor = borderColor;
    this.inAnimation = inAnimation;
  }
}

export const CAPTION_STYLES: CaptionStylePreset[] = [
  new CaptionStylePreset('新青年体', '#ffffff', '#000000', ''),
  new CaptionStylePreset('飞扬行书', '#ffde00', '#000000', ''),
  new CaptionStylePreset('荔枝体', '#ffffff', '#000000', '打字机 II'),
  new CaptionStylePreset('金陵体', '#000000', '#ffffff', '向右缓入'),
  new CaptionStylePreset('后现代体', '#ffffff', '#fe8a80', ''),
  new CaptionStylePreset('墩墩体', '#ffffff', '#ff1837', '打字光标'),
  new CaptionStylePreset('文研体', '#ffffff', '#ff1837', '向右擦除'),
  new CaptionStylePreset('古印宋简', '#ffffff', '#000000', '日出'),
  new CaptionStylePreset('山雁体', '#ffffff', '#000000', '波浪弹入'),
  new CaptionStylePreset('俊雅体', '#ffffff', '#000000', ''),
  new CaptionStylePreset('风雅宋', '#ab4a37', '#ffffff', ''),
  new CaptionStylePreset('挥墨体', '#ab4a37', '#ffffff', '渐显')
];

const BREAKS: string = '，。！？；：、,.!?;:…—\n';
const NUMERIC_SEPARATORS: string = '.,:：，-';
const NUMERIC_CONNECTORS: string = '.,:/，-／';

class CaptionClause {
  displayText: string = '';
  alignmentText: string = '';

  constructor(displayText: string, alignmentText: string) {
    this.displayText = displayText;
    this.alignmentText = alignmentText;
  }
}

class WrapUnit {
  text: string = '';
  chars: number = 0;
  spaceBefore: boolean = false;

  constructor(text: string, chars: number, spaceBefore: boolean) {
    this.text = text;
    this.chars = chars;
    this.spaceBefore = spaceBefore;
  }
}

export function codePoints(text: string): string[] {
  const result: string[] = [];
  for (let i = 0; i < text.length; i++) {
    const code = text.charCodeAt(i);
    if (code >= 0xD800 && code <= 0xDBFF && i + 1 < text.length) {
      result.push(text.slice(i, i + 2));
      i += 1;
    } else {
      result.push(text.charAt(i));
    }
  }
  return result;
}

function cpOf(s: string): number {
  if (s.length === 0) {
    return 0;
  }
  const code = s.codePointAt(0);
  return code === undefined ? 0 : code;
}

function isWhitespaceCp(cp: number): boolean {
  return cp === 0x20 || (cp >= 0x09 && cp <= 0x0D) || cp === 0xA0 || cp === 0x3000 ||
    (cp >= 0x2000 && cp <= 0x200A) || cp === 0x2028 || cp === 0x2029 || cp === 0x202F || cp === 0x205F;
}

function isDigitCp(cp: number): boolean {
  return (cp >= 0x30 && cp <= 0x39) || (cp >= 0xFF10 && cp <= 0xFF19);
}

function isPunctuationCp(cp: number): boolean {
  if ((cp >= 0x21 && cp <= 0x2F) || (cp >= 0x3A && cp <= 0x40) ||
    (cp >= 0x5B && cp <= 0x60) || (cp >= 0x7B && cp <= 0x7E)) {
    return true;
  }
  if (cp >= 0x2000 && cp <= 0x206F) {
    return !isWhitespaceCp(cp);
  }
  if (cp >= 0x3001 && cp <= 0x303F) {
    return true;
  }
  if ((cp >= 0xFF01 && cp <= 0xFF0F) || (cp >= 0xFF1A && cp <= 0xFF20) ||
    (cp >= 0xFF3B && cp <= 0xFF40) || (cp >= 0xFF5B && cp <= 0xFF65)) {
    return true;
  }
  return false;
}

function isCjkOrKanaCp(cp: number): boolean {
  return (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x3400 && cp <= 0x4DBF) ||
    (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF);
}

function isLetterCp(cp: number): boolean {
  return (cp >= 0x41 && cp <= 0x5A) || (cp >= 0x61 && cp <= 0x7A) ||
    (cp >= 0xC0 && cp <= 0x24F && cp !== 0xD7 && cp !== 0xF7) ||
    (cp >= 0x391 && cp <= 0x3C9) || (cp >= 0x410 && cp <= 0x44F);
}

function isWordCharacterCp(cp: number): boolean {
  if (isCjkOrKanaCp(cp)) {
    return false;
  }
  return isLetterCp(cp) || isDigitCp(cp);
}

function isPercentSignCp(cp: number): boolean {
  return cp === 0x25 || cp === 0xFF05;
}

function isNumericConnectorCp(cp: number): boolean {
  const ch = String.fromCharCode(cp);
  return cp <= 0xFFFF && NUMERIC_CONNECTORS.indexOf(ch) >= 0;
}

function isCaptionBreakCp(cp: number): boolean {
  const ch = String.fromCharCode(cp);
  return cp <= 0xFFFF && BREAKS.indexOf(ch) >= 0;
}

function isNumericSeparator(cps: string[], index: number): boolean {
  if (index <= 0 || index + 1 >= cps.length) {
    return false;
  }
  const cp = cpOf(cps[index]);
  if (cp > 0xFFFF || NUMERIC_SEPARATORS.indexOf(String.fromCharCode(cp)) < 0) {
    return false;
  }
  return isDigitCp(cpOf(cps[index - 1])) && isDigitCp(cpOf(cps[index + 1]));
}

function stripCaptionPunctuation(text: string): string {
  const cps = codePoints(text);
  const cleaned: string[] = [];
  for (let i = 0; i < cps.length; i++) {
    const cp = cpOf(cps[i]);
    if (isWhitespaceCp(cp)) {
      if (cleaned.length > 0 && cleaned[cleaned.length - 1] !== ' ') {
        cleaned.push(' ');
      }
      continue;
    }
    if (isPunctuationCp(cp) && !isNumericSeparator(cps, i)) {
      continue;
    }
    cleaned.push(cps[i]);
  }
  return cleaned.join('').trim();
}

function stripAlignmentText(displayText: string): string {
  const cps = codePoints(displayText);
  let result = '';
  for (let i = 0; i < cps.length; i++) {
    if (!isWhitespaceCp(cpOf(cps[i]))) {
      result += cps[i];
    }
  }
  return result;
}

function tokenizeForWrapping(text: string): WrapUnit[] {
  const cps = codePoints(text);
  const units: WrapUnit[] = [];
  let index = 0;
  let pendingSpace = false;
  while (index < cps.length) {
    const cp = cpOf(cps[index]);
    if (isWhitespaceCp(cp)) {
      pendingSpace = units.length > 0;
      index += 1;
      continue;
    }
    const spaceBefore = pendingSpace && units.length > 0;
    pendingSpace = false;
    let unitText = '';
    if (cp > 0xFFFF) {
      unitText = cps[index];
      index += 1;
    } else if (isWordCharacterCp(cp)) {
      const start = index;
      index += 1;
      while (index < cps.length) {
        const nextCp = cpOf(cps[index]);
        if (isWordCharacterCp(nextCp)) {
          index += 1;
          continue;
        }
        if (isPercentSignCp(nextCp) && index > start && isDigitCp(cpOf(cps[index - 1]))) {
          index += 1;
          continue;
        }
        if (isNumericConnectorCp(nextCp) && index > start && index + 1 < cps.length &&
          isDigitCp(cpOf(cps[index - 1])) && isDigitCp(cpOf(cps[index + 1]))) {
          index += 1;
          continue;
        }
        break;
      }
      unitText = cps.slice(start, index).join('');
    } else {
      unitText = cps[index];
      index += 1;
    }
    units.push(new WrapUnit(unitText, unitText.length, spaceBefore));
  }
  return units;
}

function splitTextBalanced(text: string, maxCharsPerCaption: number): string[] {
  if (maxCharsPerCaption <= 0 || text.length === 0) {
    return [text.trim()];
  }
  const units = tokenizeForWrapping(text);
  let totalChars = 0;
  for (let i = 0; i < units.length; i++) {
    totalChars += units[i].chars;
  }
  if (totalChars <= maxCharsPerCaption || units.length === 0) {
    return [text.trim()];
  }
  const pieces: string[] = [];
  let unitIndex = 0;
  let remainingChars = totalChars;
  while (unitIndex < units.length) {
    const piecesLeft = Math.max(1, Math.floor((remainingChars + maxCharsPerCaption - 1) / maxCharsPerCaption));
    const target = Math.floor((remainingChars + piecesLeft - 1) / piecesLeft);
    let piece = '';
    let pieceChars = 0;
    while (unitIndex < units.length) {
      const unit = units[unitIndex];
      if (piece.length > 0 && pieceChars + unit.chars > target) {
        break;
      }
      if (piece.length > 0 && unit.spaceBefore) {
        piece += ' ';
      }
      piece += unit.text;
      pieceChars += unit.chars;
      unitIndex += 1;
    }
    pieces.push(piece);
    remainingChars -= pieceChars;
  }
  return pieces;
}

function splitClauses(text: string, maxCharsPerCaption: number): CaptionClause[] {
  const clauses: CaptionClause[] = [];
  if (text.length === 0) {
    return clauses;
  }
  const cps = codePoints(text);
  let clauseStart = 0;
  for (let index = 0; index < cps.length; index++) {
    let boundary = index + 1 === cps.length;
    if (!boundary && isCaptionBreakCp(cpOf(cps[index]))) {
      boundary = !isNumericSeparator(cps, index);
    }
    if (!boundary) {
      continue;
    }
    const clauseEnd = index + 1;
    const display = stripCaptionPunctuation(cps.slice(clauseStart, clauseEnd).join(''));
    const pieces = splitTextBalanced(display, maxCharsPerCaption);
    for (let i = 0; i < pieces.length; i++) {
      if (pieces[i].length === 0) {
        continue;
      }
      clauses.push(new CaptionClause(pieces[i], stripAlignmentText(pieces[i])));
    }
    clauseStart = clauseEnd;
  }
  return clauses;
}

class WordCursor {
  private words: AsrWord[];
  private wordCps: string[][] = [];
  private wordIndex: number = 0;
  private charOffset: number = 0;

  constructor(words: AsrWord[]) {
    this.words = words;
    for (let i = 0; i < words.length; i++) {
      this.wordCps.push(codePoints(words[i].text));
    }
  }

  private isValid(word: AsrWord): boolean {
    return word.startMs >= 0 && word.endMs > word.startMs;
  }

  private interpolatedStart(word: AsrWord, cps: string[], offset: number): number {
    const length = word.text.length;
    if (length <= 1) {
      return word.startMs;
    }
    const offset16 = cps.slice(0, offset).join('').length;
    return word.startMs + Math.trunc((word.endMs - word.startMs) * offset16 / length);
  }

  private interpolatedEnd(word: AsrWord, cps: string[], offset: number): number {
    const length = word.text.length;
    if (length <= 0) {
      return word.endMs;
    }
    const offset16 = cps.slice(0, Math.min(offset + 1, cps.length)).join('').length;
    if (offset16 >= length) {
      return word.endMs;
    }
    return word.startMs + Math.trunc((word.endMs - word.startMs) * offset16 / length);
  }

  private isWordFiller(cp: number): boolean {
    return isWhitespaceCp(cp) || isPunctuationCp(cp);
  }

  consume(need: string): number[] | null {
    if (need.length === 0) {
      return null;
    }
    const needCps = codePoints(need);
    let hasStart = false;
    let start = 0;
    let end = 0;
    for (let n = 0; n < needCps.length; n++) {
      const needCp = cpOf(needCps[n]);
      let matched = false;
      while (this.wordIndex < this.words.length) {
        const word = this.words[this.wordIndex];
        const cps = this.wordCps[this.wordIndex];
        if (cps.length === 0 || this.charOffset >= cps.length) {
          this.wordIndex += 1;
          this.charOffset = 0;
          continue;
        }
        const wordCp = cpOf(cps[this.charOffset]);
        if (wordCp === needCp) {
          if (this.isValid(word)) {
            const charStart = this.interpolatedStart(word, cps, this.charOffset);
            const charEnd = this.interpolatedEnd(word, cps, this.charOffset);
            if (!hasStart) {
              start = charStart;
              hasStart = true;
            }
            end = charEnd;
          }
          this.charOffset += 1;
          matched = true;
          break;
        }
        if (this.isWordFiller(wordCp)) {
          this.charOffset += 1;
          continue;
        }
        return null;
      }
      if (!matched) {
        return null;
      }
    }
    if (!hasStart || end <= start) {
      return null;
    }
    return [start, end];
  }
}

function assignWordTimes(utterance: Utterance, clauses: CaptionClause[]): TimedCaption[] | null {
  const cursor = new WordCursor(utterance.words);
  const result: TimedCaption[] = [];
  const uttStart = utterance.startMs;
  const uttEnd = utterance.endMs;
  let previousEnd = uttStart;
  for (let i = 0; i < clauses.length; i++) {
    const clause = clauses[i];
    if (clause.alignmentText.length === 0) {
      continue;
    }
    const consumed = cursor.consume(clause.alignmentText);
    if (consumed === null) {
      return null;
    }
    let start = Math.max(uttStart, Math.min(consumed[0], uttEnd));
    let end = Math.max(uttStart, Math.min(consumed[1], uttEnd));
    start = Math.max(start, previousEnd);
    if (end <= start) {
      return null;
    }
    result.push(new TimedCaption(clause.displayText, start, end));
    previousEnd = end;
  }
  return result.length === 0 ? null : result;
}

function assignProportionalTimes(utterance: Utterance, clauses: CaptionClause[]): TimedCaption[] {
  const weights: number[] = [];
  let totalWeight = 0;
  for (let i = 0; i < clauses.length; i++) {
    const weight = Math.max(1, clauses[i].alignmentText.length);
    weights.push(weight);
    totalWeight += weight;
  }
  if (totalWeight <= 0) {
    return [];
  }
  const uttStart = utterance.startMs;
  const uttEnd = utterance.endMs;
  const duration = uttEnd - uttStart;
  let consumed = 0;
  const result: TimedCaption[] = [];
  for (let i = 0; i < clauses.length; i++) {
    const start = uttStart + Math.trunc(duration * consumed / totalWeight);
    consumed += weights[i];
    let end = uttStart + Math.trunc(duration * consumed / totalWeight);
    if (end <= start) {
      end = Math.min(uttEnd, start + 1);
    }
    if (end > start) {
      result.push(new TimedCaption(clauses[i].displayText, start, end));
    }
  }
  return result;
}

export function splitUtterance(utterance: Utterance, maxCharsPerCaption: number = 15): TimedCaption[] {
  if (utterance.text.length === 0 || utterance.endMs <= utterance.startMs) {
    return [];
  }
  const clauses = splitClauses(utterance.text, maxCharsPerCaption);
  if (clauses.length === 0) {
    return [];
  }
  if (utterance.words.length > 0) {
    const timed = assignWordTimes(utterance, clauses);
    if (timed !== null) {
      return timed;
    }
  }
  return assignProportionalTimes(utterance, clauses);
}

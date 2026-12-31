import {
  CancelFlag,
  CancelledError,
  getArray,
  getNumber,
  getObject,
  getString,
  httpGetText,
  httpPostJson,
  httpPostMultipart,
  HttpResponse,
  MultipartField,
  parseJsonObject
} from './Http';
import { API_ADDRESS } from './Endpoints';

export class AsrWord {
  text: string = '';
  startMs: number = 0;
  endMs: number = 0;

  constructor(text: string, startMs: number, endMs: number) {
    this.text = text;
    this.startMs = startMs;
    this.endMs = endMs;
  }
}

export class Utterance {
  text: string = '';
  startMs: number = 0;
  endMs: number = 0;
  words: AsrWord[] = [];

  constructor(text: string, startMs: number, endMs: number, words: AsrWord[]) {
    this.text = text;
    this.startMs = startMs;
    this.endMs = endMs;
    this.words = words;
  }
}

export class Transcript {
  text: string = '';
  utterances: Utterance[] = [];

  durationMs(): number {
    if (this.utterances.length === 0) {
      return 0;
    }
    return this.utterances[this.utterances.length - 1].endMs;
  }

  static fromVerboseJson(payload: Record<string, Object>): Transcript {
    const transcript = new Transcript();
    transcript.text = getString(payload, 'text').trim();
    const segments = getArray(payload, 'segments');
    if (segments !== null) {
      for (let i = 0; i < segments.length; i++) {
        const seg = toRecord(segments[i]);
        if (seg === null) {
          continue;
        }
        const segText = getString(seg, 'text').trim();
        const startMs = Math.round(getNumber(seg, 'start') * 1000);
        const endMs = Math.round(getNumber(seg, 'end') * 1000);
        if (segText.length === 0 || endMs <= startMs) {
          continue;
        }
        const words: AsrWord[] = [];
        const rawWords = getArray(seg, 'words');
        if (rawWords !== null) {
          for (let w = 0; w < rawWords.length; w++) {
            const word = toRecord(rawWords[w]);
            if (word === null) {
              continue;
            }
            let wordText = getString(word, 'word');
            if (wordText.length === 0) {
              wordText = getString(word, 'text');
            }
            if (wordText.length === 0) {
              continue;
            }
            const wordStart = Math.round(getNumber(word, 'start') * 1000);
            const wordEnd = Math.round(getNumber(word, 'end') * 1000);
            if (wordStart < 0 || wordEnd <= wordStart) {
              continue;
            }
            words.push(new AsrWord(wordText, wordStart, wordEnd));
          }
        }
        transcript.utterances.push(new Utterance(segText, startMs, endMs, words));
      }
    }
    if (transcript.utterances.length === 0 && transcript.text.length > 0) {
      const durationMs = Math.round(getNumber(payload, 'duration') * 1000);
      transcript.utterances.push(new Utterance(transcript.text, 0, Math.max(durationMs, 0), []));
    }
    return transcript;
  }
}

function toRecord(value: Object | null | undefined): Record<string, Object> | null {
  return asRecordValue(value);
}

function asRecordValue(value: Object | null | undefined): Record<string, Object> | null {
  if (value === null || value === undefined) {
    return null;
  }
  if (typeof value !== 'object') {
    return null;
  }
  return value as Record<string, Object>;
}

export class LlmSelection {
  indices: number[] = [];
  title: string = '';
  description: string = '';
  topics: string[] = [];

  constructor(indices: number[], title: string, description: string, topics: string[]) {
    this.indices = indices;
    this.title = title;
    this.description = description;
    this.topics = topics;
  }
}

export class GatewayError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'GatewayError';
  }
}

export class LlmParseError extends GatewayError {
  constructor(message: string) {
    super(message);
    this.name = 'LlmParseError';
  }
}

class ChatMessage {
  role: string = '';
  content: string = '';

  constructor(role: string, content: string) {
    this.role = role;
    this.content = content;
  }
}

class ChatPayload {
  model: string = '';
  messages: ChatMessage[] = [];
  temperature: number = 0.2;
  stream: boolean = false;
  max_tokens?: number;

  constructor(model: string, messages: ChatMessage[]) {
    this.model = model;
    this.messages = messages;
  }
}

class ChatCompletionSnapshot {
  content: string = '';
  reasoning: string = '';
  finishReason: string = '';
  promptTokens: number = 0;
  completionTokens: number = 0;
  totalTokens: number = 0;

  constructor(content: string, reasoning: string, finishReason: string,
              promptTokens: number, completionTokens: number, totalTokens: number) {
    this.content = content;
    this.reasoning = reasoning;
    this.finishReason = finishReason;
    this.promptTokens = promptTokens;
    this.completionTokens = completionTokens;
    this.totalTokens = totalTokens;
  }
}

const OUTPUT_FORMAT: string = '## 输出格式\n' +
  '- 仅输出一个 JSON 对象，不要输出任何额外文字、注释或角色标记。\n' +
  '- 字段：\n' +
  '  - indices：选中的句段索引（整数数组），按原顺序递增。索引必须来自 视频ASR 列表的行号（从 0 开始）。\n' +
  '  - title：短视频标题，2～12 个汉字。\n' +
  '  - description：短视频内容介绍，128 个字以内，概括成片核心观点。\n' +
  '  - topics：短视频话题字符串数组，共 2～6 个；每个话题 2～12 个汉字，不要带 # 号。\n' +
  '- 标题、介绍与话题须依据选中句段撰写，不得编造 ASR 未出现的事实。\n' +
  '- 示例：{"indices":[2,5,9,13],"title":"利率上行的真相","description":"用公开数据拆解本轮加息如何影响资产价格与配置思路。","topics":["宏观经济","利率周期","资产配置"]}';

// 选片请求默认不传 max_tokens，让模型/网关使用自身的默认输出上限；
// 若上游仍以 finish_reason=length 截断（例如思考模型思考过长），
// 再用这个显式上限兜底重试一次，避免完全无界地重试与生成。
const SELECTION_FALLBACK_MAX_TOKENS: number = 16000;
const MAX_SELECTION_ATTEMPTS: number = 3;
const SELECTION_TRUNCATION_ERROR: string =
  '模型输出达到长度上限（finishReason=length），未生成完整选片结果，请换用其他模型或减少选片段数后重试。';
const SELECTION_TRUNCATION_RETRY_STATUS: string = '模型思考内容过长，正在扩大输出上限重试…';

function trimBase(baseUrl: string): string {
  let value = baseUrl.trim();
  while (value.endsWith('/')) {
    value = value.slice(0, value.length - 1);
  }
  return value;
}

function sleep(ms: number): Promise<void> {
  return new Promise<void>((resolve: () => void) => {
    setTimeout(() => {
      resolve();
    }, ms);
  });
}

export function httpErrorMessage(response: HttpResponse): string {
  const json = parseJsonObject(response.text());
  if (json !== null) {
    const error = getObject(json, 'error');
    if (error !== null) {
      const message = getString(error, 'message').trim();
      if (message.length > 0) {
        return message;
      }
    }
    const message = getString(json, 'message').trim();
    if (message.length > 0) {
      return message;
    }
  }
  if (response.error.length > 0) {
    return response.error;
  }
  return 'HTTP ' + response.code;
}

export async function verifyKey(key: string, baseUrl: string = API_ADDRESS): Promise<string> {
  const headers = new Map<string, string>();
  headers.set('Authorization', 'Bearer ' + key);
  const response = await httpGetText(trimBase(baseUrl) + '/models', headers, 8000, 1024 * 1024);
  if (response.code === 200 && response.error.length === 0) {
    return '';
  }
  if (response.code === 401 || response.code === 403) {
    return 'API 密钥无效，请检查后重试';
  }
  if (response.code === 0) {
    return '连接失败：' + (response.error.length > 0 ? response.error : '网络错误');
  }
  return '连接失败（HTTP ' + response.code + '），请检查网络或 API 地址';
}

export async function asrSubmit(audioUrl: string, key: string, cancel: CancelFlag | null,
                                 baseUrl: string = API_ADDRESS): Promise<string> {
  if (cancel !== null) {
    cancel.throwIfCancelled();
  }
  const headers = new Map<string, string>();
  headers.set('Authorization', 'Bearer ' + key);
  const fields: MultipartField[] = [
    new MultipartField('file_url', audioUrl),
    new MultipartField('model', 'volc.seedasr.auc'),
    new MultipartField('language', 'zh'),
    new MultipartField('response_format', 'verbose_json'),
    new MultipartField('timestamp_granularities[]', 'word')
  ];
  const response = await httpPostMultipart(trimBase(baseUrl) + '/audio/transcriptions/tasks',
    fields, null, headers, 6 * 60 * 1000, 1024 * 1024);
  if (!response.ok()) {
    throw new GatewayError('ASR 识别失败：' + httpErrorMessage(response));
  }
  const json = parseJsonObject(response.text());
  if (json === null) {
    throw new GatewayError('ASR 识别失败：返回格式异常');
  }
  if (json['error'] !== undefined) {
    throw new GatewayError('ASR 识别失败：' + httpErrorMessage(response));
  }
  let taskId = getString(json, 'task_id').trim();
  if (taskId.length === 0) {
    taskId = getString(json, 'id').trim();
  }
  if (taskId.length === 0) {
    throw new GatewayError('ASR 识别失败：异步识别接口未返回任务 ID');
  }
  return taskId;
}

export async function asrPoll(taskId: string, key: string, cancel: CancelFlag | null,
                              onWait: (message: string) => void,
                              baseUrl: string = API_ADDRESS): Promise<Transcript> {
  const pollUrl = trimBase(baseUrl) + '/audio/transcriptions/tasks/' + taskId;
  const startedAt = Date.now();
  let failures = 0;
  let delayMs = 3000 + Math.floor(Math.random() * 1000);
  const headers = new Map<string, string>();
  headers.set('Authorization', 'Bearer ' + key);
  while (true) {
    if (cancel !== null) {
      cancel.throwIfCancelled();
    }
    const elapsed = Date.now() - startedAt;
    if (elapsed >= 60 * 60 * 1000) {
      throw new GatewayError('ASR 识别失败：异步识别任务等待超时（60 分钟，任务 ' + taskId + '）');
    }
    await sleep(delayMs);
    if (cancel !== null) {
      cancel.throwIfCancelled();
    }
    const waited = Math.floor((Date.now() - startedAt) / 1000);
    onWait('ASR 识别中 · 已等待 ' + waited + ' 秒');
    const response = await httpGetText(pollUrl, headers, 60000, 4 * 1024 * 1024);
    if (cancel !== null) {
      cancel.throwIfCancelled();
    }
    if (response.code === 0 || response.code === 429 || response.code >= 500) {
      failures += 1;
      const shift = Math.min(Math.max(0, failures - 1), 4);
      delayMs = Math.min(20000, 3000 * Math.pow(2, shift));
      continue;
    }
    if (!response.ok()) {
      throw new GatewayError('ASR 识别失败：' + httpErrorMessage(response));
    }
    const json = parseJsonObject(response.text());
    if (json === null) {
      failures += 1;
      const shift = Math.min(Math.max(0, failures - 1), 4);
      delayMs = Math.min(20000, 3000 * Math.pow(2, shift));
      continue;
    }
    failures = 0;
    delayMs = 3000 + Math.floor(Math.random() * 1000);
    const status = getString(json, 'status').trim().toLowerCase();
    if (status === 'failed' || status === 'expired' || status === 'cancelled' || status === 'canceled') {
      const message = httpErrorMessage(response);
      throw new GatewayError('ASR 识别失败（taskId=' + taskId + ', status=' + status + '）：' +
        (message.length > 0 ? message : '识别任务失败。'));
    }
    if (json['segments'] !== undefined || json['text'] !== undefined) {
      return Transcript.fromVerboseJson(json);
    }
    if (status === 'succeeded') {
      throw new GatewayError('ASR 返回格式异常');
    }
  }
}

function contentText(value: Object | undefined): string {
  if (value === undefined || value === null) {
    return '';
  }
  if (typeof value === 'string') {
    return value as string;
  }
  if (Array.isArray(value)) {
    const parts = value as Object[];
    let text = '';
    for (let i = 0; i < parts.length; i++) {
      const part = asRecordValue(parts[i]);
      if (part !== null) {
        text += getString(part, 'text');
      }
    }
    return text;
  }
  const single = asRecordValue(value);
  if (single !== null) {
    return getString(single, 'text');
  }
  return '';
}

function buildUserPrompt(segments: Utterance[], strictJson: boolean): string {
  let prompt = '';
  if (strictJson) {
    prompt += '上一次输出不是合法 JSON。本次必须只输出一个 JSON 对象，不要使用 Markdown 代码块，不要输出任何解释。\n\n';
  }
  prompt += '## 视频ASR\n';
  for (let i = 0; i < segments.length; i++) {
    const start = (segments[i].startMs / 1000).toFixed(2);
    const end = (segments[i].endMs / 1000).toFixed(2);
    prompt += '[' + i + '] (' + start + ' - ' + end + ') ' + segments[i].text.trim() + '\n';
  }
  prompt += '\n';
  prompt += OUTPUT_FORMAT;
  return prompt;
}

export async function selectProject(key: string, modelId: string, systemPrompt: string,
                                    segments: Utterance[], strictJson: boolean, cancel: CancelFlag | null,
                                    onStatus: (status: string) => void,
                                    baseUrl: string = API_ADDRESS): Promise<LlmSelection> {
  const url = trimBase(baseUrl) + '/chat/completions';
  const messages: ChatMessage[] = [];
  if (systemPrompt.trim().length > 0) {
    messages.push(new ChatMessage('system', systemPrompt));
  }
  messages.push(new ChatMessage('user', buildUserPrompt(segments, strictJson)));
  const payload = new ChatPayload(modelId, messages);
  const headers = new Map<string, string>();
  headers.set('Authorization', 'Bearer ' + key);
  let lastError = '';
  // 0 表示不传 max_tokens（使用上游默认上限）；>0 为截断兜底时的显式上限。
  let explicitMaxTokens = 0;
  let truncationFallbackUsed = false;
  for (let attempt = 0; attempt < MAX_SELECTION_ATTEMPTS; attempt++) {
    if (cancel !== null) {
      cancel.throwIfCancelled();
    }
    if (explicitMaxTokens > 0) {
      payload.max_tokens = explicitMaxTokens;
    }
    const response = await httpPostJson(url, payload as Object, headers, 5 * 60 * 1000, 4 * 1024 * 1024);
    if (response.ok()) {
      const snapshot = parseChatCompletion(response.text());
      const bodyBytes = response.buffer.byteLength;
      const truncated = snapshot.finishReason.toLowerCase() === 'length';
      const content = snapshot.content.trim();
      const maxTokensLabel = explicitMaxTokens > 0 ? '' + explicitMaxTokens : 'default';
      if (content.length === 0) {
        logSelectionDiagnostics('empty content', modelId, attempt, response.code, snapshot,
          'maxTokens=' + maxTokensLabel + ' bodyBytes=' + bodyBytes);
        if (truncated && !truncationFallbackUsed && attempt + 1 < MAX_SELECTION_ATTEMPTS) {
          truncationFallbackUsed = true;
          explicitMaxTokens = SELECTION_FALLBACK_MAX_TOKENS;
          onStatus(SELECTION_TRUNCATION_RETRY_STATUS);
          logSelectionDiagnostics('selection truncated', modelId, attempt, response.code, snapshot,
            'maxTokens=' + maxTokensLabel + ' bodyBytes=' + bodyBytes + '; retrying with maxTokens=' + SELECTION_FALLBACK_MAX_TOKENS);
          continue;
        }
        throw new GatewayError(truncated ? SELECTION_TRUNCATION_ERROR : 'LLM 未返回最终选片结果。');
      }
      try {
        return parseSelection(content);
      } catch (parseError) {
        let parseMessage = '';
        if (parseError instanceof Error) {
          parseMessage = (parseError as Error).message;
        }
        logSelectionDiagnostics('unparsable response', modelId, attempt, response.code, snapshot,
          'maxTokens=' + maxTokensLabel + ' bodyBytes=' + bodyBytes + ' parseError=' + parseMessage.slice(0, 160));
        if (truncated && !truncationFallbackUsed && attempt + 1 < MAX_SELECTION_ATTEMPTS) {
          truncationFallbackUsed = true;
          explicitMaxTokens = SELECTION_FALLBACK_MAX_TOKENS;
          onStatus(SELECTION_TRUNCATION_RETRY_STATUS);
          logSelectionDiagnostics('selection truncated', modelId, attempt, response.code, snapshot,
            'maxTokens=' + maxTokensLabel + ' bodyBytes=' + bodyBytes + '; retrying with maxTokens=' + SELECTION_FALLBACK_MAX_TOKENS);
          continue;
        }
        if (truncated) {
          throw new GatewayError(SELECTION_TRUNCATION_ERROR);
        }
        throw parseError as Error;
      }
    }
    lastError = 'LLM 请求失败：' + httpErrorMessage(response);
    const overloaded = response.code === 429 || (response.code >= 500 && response.code < 600);
    const network = response.code === 0;
    if (overloaded || network) {
      const allowed = (network && !overloaded) ? 2 : 3;
      if (attempt + 1 < allowed) {
        const waitSeconds = overloaded ? (attempt === 0 ? 2 : 5) : 2;
        let reason = '请求未完成';
        if (response.code === 429) {
          reason = '模型服务繁忙';
        } else if (overloaded) {
          reason = '模型服务暂时不可用';
        }
        onStatus(reason + '，' + waitSeconds + ' 秒后重试…');
        await sleep(waitSeconds * 1000);
        continue;
      }
    }
    throw new GatewayError(lastError);
  }
  throw new GatewayError(lastError.length > 0 ? lastError : 'LLM 请求失败。');
}

function logSelectionDiagnostics(kind: string, modelId: string, attempt: number, code: number,
                                 snapshot: ChatCompletionSnapshot, extra: string = ''): void {
  const finishReason = snapshot.finishReason.length > 0 ? snapshot.finishReason : '-';
  let message = '[LiveMix][LLM] selection ' + kind + ': model=' + modelId +
    ' attempt=' + (attempt + 1) + '/' + MAX_SELECTION_ATTEMPTS +
    ' http=' + code +
    ' finishReason=' + finishReason +
    ' contentChars=' + snapshot.content.length +
    ' reasoningChars=' + snapshot.reasoning.length +
    ' promptTokens=' + snapshot.promptTokens +
    ' completionTokens=' + snapshot.completionTokens +
    ' totalTokens=' + snapshot.totalTokens;
  if (extra.length > 0) {
    message += ' ' + extra;
  }
  console.warn(message);
}

function reasoningText(obj: Record<string, Object>): string {
  const primary = contentText(obj['reasoning_content']);
  return primary.length > 0 ? primary : contentText(obj['reasoning']);
}

function parseChatCompletion(body: string): ChatCompletionSnapshot {
  let content = '';
  let reasoning = '';
  let finishReason = '';
  let promptTokens = 0;
  let completionTokens = 0;
  let totalTokens = 0;
  const json = parseJsonObject(body);
  if (json !== null) {
    const choices = getArray(json, 'choices');
    if (choices !== null && choices.length > 0) {
      const first = asRecordValue(choices[0]);
      if (first !== null) {
        finishReason = getString(first, 'finish_reason').trim();
        const message = getObject(first, 'message');
        if (message !== null) {
          content = contentText(message['content']);
          reasoning = reasoningText(message);
        }
        if (content.trim().length === 0) {
          const delta = getObject(first, 'delta');
          if (delta !== null) {
            content = contentText(delta['content']);
            if (reasoning.length === 0) {
              reasoning = reasoningText(delta);
            }
          }
        }
      }
    }
    const usage = getObject(json, 'usage');
    if (usage !== null) {
      promptTokens = getNumber(usage, 'prompt_tokens');
      completionTokens = getNumber(usage, 'completion_tokens');
      totalTokens = getNumber(usage, 'total_tokens');
    }
  }
  if (content.trim().length === 0) {
    const sse = parseChatSse(body);
    if (sse.content.length > 0 || sse.finishReason.length > 0) {
      content = sse.content;
      if (reasoning.length === 0) {
        reasoning = sse.reasoning;
      }
      if (sse.finishReason.length > 0) {
        finishReason = sse.finishReason;
      }
      if (totalTokens === 0) {
        promptTokens = sse.promptTokens;
        completionTokens = sse.completionTokens;
        totalTokens = sse.totalTokens;
      }
    }
  }
  return new ChatCompletionSnapshot(content.trim(), reasoning, finishReason,
    promptTokens, completionTokens, totalTokens);
}

function parseChatSse(body: string): ChatCompletionSnapshot {
  let content = '';
  let reasoning = '';
  let finishReason = '';
  let promptTokens = 0;
  let completionTokens = 0;
  let totalTokens = 0;
  const lines = body.split('\n');
  for (let i = 0; i < lines.length; i++) {
    const line = lines[i].trim();
    if (!line.startsWith('data:')) {
      continue;
    }
    const data = line.slice(5).trim();
    if (data.length === 0 || data === '[DONE]') {
      continue;
    }
    const obj = parseJsonObject(data);
    if (obj === null) {
      continue;
    }
    const choices = getArray(obj, 'choices');
    if (choices !== null && choices.length > 0) {
      const first = asRecordValue(choices[0]);
      if (first !== null) {
        const reason = getString(first, 'finish_reason').trim();
        if (reason.length > 0) {
          finishReason = reason;
        }
        const delta = getObject(first, 'delta');
        if (delta !== null) {
          content += contentText(delta['content']);
          reasoning += reasoningText(delta);
        }
        const message = getObject(first, 'message');
        if (message !== null) {
          content += contentText(message['content']);
          reasoning += reasoningText(message);
        }
      }
    }
    const usage = getObject(obj, 'usage');
    if (usage !== null) {
      promptTokens = getNumber(usage, 'prompt_tokens');
      completionTokens = getNumber(usage, 'completion_tokens');
      totalTokens = getNumber(usage, 'total_tokens');
    }
  }
  return new ChatCompletionSnapshot(content, reasoning, finishReason, promptTokens, completionTokens, totalTokens);
}

function stripMarkdownFence(content: string): string {
  let text = content.trim();
  if (!text.startsWith('```')) {
    return text;
  }
  text = text.slice(3);
  if (text.toLowerCase().startsWith('json')) {
    text = text.slice(4);
  }
  const end = text.lastIndexOf('```');
  if (end >= 0) {
    text = text.slice(0, end);
  }
  return text.trim();
}

function extractBalanced(text: string, open: string, close: string): string {
  const start = text.indexOf(open);
  if (start < 0) {
    return '';
  }
  let depth = 0;
  let inString = false;
  let escape = false;
  for (let i = start; i < text.length; i++) {
    const ch = text.charAt(i);
    if (inString) {
      if (escape) {
        escape = false;
      } else if (ch === '\\') {
        escape = true;
      } else if (ch === '"') {
        inString = false;
      }
      continue;
    }
    if (ch === '"') {
      inString = true;
    } else if (ch === open) {
      depth += 1;
    } else if (ch === close) {
      depth -= 1;
      if (depth === 0) {
        return text.slice(start, i + 1);
      }
    }
  }
  return '';
}

function parseIntArray(value: Object | undefined): number[] {
  const result: number[] = [];
  if (value === undefined || value === null || !Array.isArray(value)) {
    return result;
  }
  const array = value as Object[];
  for (let i = 0; i < array.length; i++) {
    const item = array[i];
    if (typeof item === 'number') {
      result.push(Math.floor(item as number));
    } else if (typeof item === 'string') {
      const parsed = parseInt((item as string).trim());
      if (!isNaN(parsed)) {
        result.push(parsed);
      }
    }
  }
  return result;
}

function parseStringArray(value: Object | undefined): string[] {
  const result: string[] = [];
  if (value === undefined || value === null || !Array.isArray(value)) {
    return result;
  }
  const array = value as Object[];
  for (let i = 0; i < array.length; i++) {
    const item = array[i];
    if (typeof item === 'string') {
      const trimmed = (item as string).trim();
      if (trimmed.length > 0) {
        result.push(trimmed);
      }
    }
  }
  return result;
}

function tryParseObject(content: string): LlmSelection | null {
  const obj = parseJsonObject(content);
  if (obj === null) {
    return null;
  }
  const hasIndices = obj['indices'] !== undefined;
  const hasIndexes = obj['indexes'] !== undefined;
  if (!hasIndices && !hasIndexes) {
    return null;
  }
  return new LlmSelection(
    parseIntArray(hasIndices ? obj['indices'] : obj['indexes']),
    getString(obj, 'title').trim(),
    getString(obj, 'description').trim(),
    parseStringArray(obj['topics'])
  );
}

export function parseSelection(rawContent: string): LlmSelection {
  const content = stripMarkdownFence(rawContent);
  if (content.length === 0) {
    throw new LlmParseError('LLM 返回内容为空。');
  }
  const direct = tryParseObject(content);
  if (direct !== null) {
    return direct;
  }
  const objectText = extractBalanced(content, '{', '}');
  if (objectText.length > 0 && objectText !== content) {
    const parsed = tryParseObject(objectText);
    if (parsed !== null) {
      return parsed;
    }
  }
  const arrayText = extractBalanced(content, '[', ']');
  if (arrayText.length > 0) {
    try {
      const value: Object = JSON.parse(arrayText) as Object;
      if (Array.isArray(value)) {
        return new LlmSelection(parseIntArray(value), '', '', []);
      }
    } catch (e) {
      // fallthrough
    }
  }
  throw new LlmParseError('无法解析 LLM 返回的选片 JSON：' + content.slice(0, Math.min(256, content.length)));
}

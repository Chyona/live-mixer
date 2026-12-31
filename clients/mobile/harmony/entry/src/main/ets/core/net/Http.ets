import { http } from '@kit.NetworkKit';
import { BusinessError } from '@kit.BasicServicesKit';
import { util } from '@kit.ArkTS';
import { fileIo as fs } from '@kit.CoreFileKit';

export const BROWSER_UA: string =
  'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36';

export class CancelledError extends Error {
  constructor(message: string = '已取消') {
    super(message);
    this.name = 'CancelledError';
  }
}

export class CancelFlag {
  cancelled: boolean = false;
  private callbacks: (() => void)[] = [];

  bind(callback: () => void): void {
    if (this.cancelled) {
      try {
        callback();
      } catch (e) {
        // ignore
      }
      return;
    }
    this.callbacks.push(callback);
  }

  cancel(): void {
    if (this.cancelled) {
      return;
    }
    this.cancelled = true;
    const list: (() => void)[] = this.callbacks.slice();
    this.callbacks = [];
    for (let i = 0; i < list.length; i++) {
      try {
        list[i]();
      } catch (e) {
        // ignore
      }
    }
  }

  throwIfCancelled(): void {
    if (this.cancelled) {
      throw new CancelledError();
    }
  }
}

export function errorText(error: Object): string {
  const err = error as BusinessError;
  if (err !== null && err !== undefined && typeof err.message === 'string' && err.message.length > 0) {
    return err.message;
  }
  return '未知错误';
}

export class HttpResponse {
  code: number = 0;
  buffer: ArrayBuffer = new ArrayBuffer(0);
  headers: Map<string, string> = new Map<string, string>();
  error: string = '';

  text(): string {
    if (this.buffer.byteLength === 0) {
      return '';
    }
    try {
      const decoder = util.TextDecoder.create('utf-8');
      return decoder.decodeToString(new Uint8Array(this.buffer));
    } catch (e) {
      return '';
    }
  }

  ok(): boolean {
    return this.error.length === 0 && this.code >= 200 && this.code < 300;
  }

  headerValue(name: string): string {
    const value = this.headers.get(name.toLowerCase());
    return value === undefined ? '' : value;
  }
}

export function utf8Bytes(text: string): Uint8Array {
  const encoder = util.TextEncoder.create();
  return encoder.encodeInto(text);
}

function headersToRecord(headers: Map<string, string>): Record<string, string> {
  const record: Record<string, string> = {};
  headers.forEach((value: string, key: string) => {
    record[key] = value;
  });
  return record;
}

function responseHeaders(header: Object): Map<string, string> {
  const result = new Map<string, string>();
  if (header === null || header === undefined) {
    return result;
  }
  const record = header as Record<string, Object>;
  const keys: string[] = Object.keys(record);
  for (let i = 0; i < keys.length; i++) {
    const key = keys[i];
    const raw = record[key];
    if (typeof raw === 'string') {
      result.set(key.toLowerCase(), raw as string);
    } else if (raw !== null && raw !== undefined) {
      result.set(key.toLowerCase(), JSON.stringify(raw));
    }
  }
  return result;
}

export interface RequestConfig {
  method?: string;
  headers?: Map<string, string>;
  bodyText?: string;
  bodyBuffer?: ArrayBuffer;
  timeoutMs?: number;
  maxLimit?: number;
  expectString?: boolean;
}

export async function httpRequest(url: string, config: RequestConfig): Promise<HttpResponse> {
  const request = http.createHttp();
  const headers = config.headers !== undefined ? config.headers : new Map<string, string>();
  const timeout = config.timeoutMs !== undefined ? config.timeoutMs : 30000;
  const method = config.method !== undefined ? config.method : 'GET';
  const expectString = config.expectString !== undefined ? config.expectString : true;
  const maxLimit = config.maxLimit !== undefined ? config.maxLimit : 1024 * 1024;
  const options: http.HttpRequestOptions = {
    method: method === 'POST' ? http.RequestMethod.POST : http.RequestMethod.GET,
    header: headersToRecord(headers) as Object,
    expectDataType: expectString ? http.HttpDataType.STRING : http.HttpDataType.ARRAY_BUFFER,
    usingCache: false,
    connectTimeout: 15000,
    readTimeout: timeout,
    maxLimit: maxLimit
  };
  if (config.bodyText !== undefined) {
    options.extraData = config.bodyText;
  } else if (config.bodyBuffer !== undefined) {
    options.extraData = config.bodyBuffer;
  }
  const response = new HttpResponse();
  try {
    const result: http.HttpResponse = await request.request(url, options);
    response.code = result.responseCode as number;
    response.headers = responseHeaders(result.header);
    if (expectString) {
      const text = typeof result.result === 'string' ? result.result as string : '';
      response.buffer = utf8Bytes(text).buffer as ArrayBuffer;
    } else {
      if (result.result instanceof ArrayBuffer) {
        response.buffer = result.result as ArrayBuffer;
      } else if (typeof result.result === 'string') {
        response.buffer = utf8Bytes(result.result as string).buffer as ArrayBuffer;
      }
    }
  } catch (error) {
    response.code = 0;
    response.error = errorText(error as Object);
  } finally {
    try {
      request.destroy();
    } catch (e) {
      // ignore
    }
  }
  return response;
}

export async function httpGetText(url: string, headers: Map<string, string>, timeoutMs: number,
                                 maxLimit: number): Promise<HttpResponse> {
  const config: RequestConfig = {
    method: 'GET',
    headers: headers,
    timeoutMs: timeoutMs,
    maxLimit: maxLimit,
    expectString: true
  };
  return await httpRequest(url, config);
}

export async function httpPostJson(url: string, body: Object, headers: Map<string, string>,
                                   timeoutMs: number, maxLimit: number): Promise<HttpResponse> {
  const allHeaders = new Map<string, string>();
  allHeaders.set('Content-Type', 'application/json');
  allHeaders.set('Accept', 'application/json');
  headers.forEach((value: string, key: string) => {
    allHeaders.set(key, value);
  });
  const config: RequestConfig = {
    method: 'POST',
    headers: allHeaders,
    bodyText: JSON.stringify(body),
    timeoutMs: timeoutMs,
    maxLimit: maxLimit,
    expectString: true
  };
  return await httpRequest(url, config);
}

export class MultipartField {
  name: string = '';
  value: string = '';

  constructor(name: string, value: string) {
    this.name = name;
    this.value = value;
  }
}

export class MultipartFile {
  fieldName: string = 'file';
  filePath: string = '';
  fileName: string = 'upload.bin';
  mimeType: string = 'application/octet-stream';
}

export async function httpPostMultipart(url: string, fields: MultipartField[], file: MultipartFile | null,
                                        headers: Map<string, string>, timeoutMs: number,
                                        maxLimit: number): Promise<HttpResponse> {
  const request = http.createHttp();
  const allHeaders = new Map<string, string>();
  allHeaders.set('Accept', 'application/json');
  headers.forEach((value: string, key: string) => {
    allHeaders.set(key, value);
  });
  const parts: http.MultiFormData[] = [];
  for (let i = 0; i < fields.length; i++) {
    parts.push({
      name: fields[i].name,
      contentType: 'text/plain',
      data: fields[i].value
    });
  }
  if (file !== null) {
    parts.push({
      name: file.fieldName,
      contentType: file.mimeType,
      remoteFileName: file.fileName,
      filePath: file.filePath
    });
  }
  const options: http.HttpRequestOptions = {
    method: http.RequestMethod.POST,
    header: headersToRecord(allHeaders) as Object,
    multiFormDataList: parts,
    expectDataType: http.HttpDataType.STRING,
    usingCache: false,
    connectTimeout: 15000,
    readTimeout: timeoutMs,
    maxLimit: maxLimit
  };
  const response = new HttpResponse();
  try {
    const result: http.HttpResponse = await request.request(url, options);
    response.code = result.responseCode as number;
    response.headers = responseHeaders(result.header);
    if (typeof result.result === 'string') {
      response.buffer = utf8Bytes(result.result as string).buffer as ArrayBuffer;
    }
  } catch (error) {
    response.code = 0;
    response.error = errorText(error as Object);
  } finally {
    try {
      request.destroy();
    } catch (e) {
      // ignore
    }
  }
  return response;
}

export class HttpStreamResult {
  code: number = 0;
  handle: HttpStream | null = null;
}

export class HttpStream {
  private request: http.HttpRequest;
  private closed: boolean = false;

  constructor(request: http.HttpRequest) {
    this.request = request;
  }

  destroy(): void {
    if (this.closed) {
      return;
    }
    this.closed = true;
    try {
      this.request.off('dataReceive');
      this.request.off('dataEnd');
      this.request.off('headersReceive');
      this.request.destroy();
    } catch (e) {
      // ignore
    }
  }
}

export async function openHttpStream(
  url: string,
  headers: Map<string, string>,
  cancel: CancelFlag | null,
  onData: (data: Uint8Array) => void,
  onEnd: () => void,
  onError: (message: string) => void,
  timeoutMs: number
): Promise<HttpStreamResult> {
  const request = http.createHttp();
  const options: http.HttpRequestOptions = {
    method: http.RequestMethod.GET,
    header: headersToRecord(headers) as Object,
    usingCache: false,
    connectTimeout: 15000,
    readTimeout: timeoutMs
  };
  const result = new HttpStreamResult();
  let ended = false;
  request.on('dataReceive', (data: ArrayBuffer) => {
    if (ended) {
      return;
    }
    try {
      onData(new Uint8Array(data));
    } catch (e) {
      // 忽略消费端异常，保持流事件稳定
    }
  });
  request.on('dataEnd', () => {
    if (ended) {
      return;
    }
    ended = true;
    onEnd();
  });
  if (cancel !== null) {
    cancel.bind(() => {
      try {
        request.destroy();
      } catch (e) {
        // ignore
      }
      if (!ended) {
        ended = true;
        onError('已取消');
      }
    });
  }
  try {
    const code: number = await request.requestInStream(url, options);
    result.code = code;
    result.handle = new HttpStream(request);
    return result;
  } catch (error) {
    try {
      request.destroy();
    } catch (e) {
      // ignore
    }
    if (cancel !== null && cancel.cancelled) {
      throw new CancelledError();
    }
    throw new Error(errorText(error as Object));
  }
}

export async function downloadToFile(
  url: string,
  destPath: string,
  headers: Map<string, string>,
  cancel: CancelFlag | null,
  onProgress: (received: number, total: number) => void
): Promise<number> {
  const partPath = destPath + '.part';
  try {
    fs.unlinkSync(partPath);
  } catch (e) {
    // ignore
  }
  return await new Promise<number>((resolve, reject) => {
    let file: fs.File | null = null;
    let received = 0;
    let settled = false;
    let streamHandle: HttpStream | null = null;
    const finishError = (message: string): void => {
      if (settled) {
        return;
      }
      settled = true;
      const target = file;
      file = null;
      if (target !== null) {
        try {
          fs.closeSync(target);
        } catch (e) {
          // ignore
        }
      }
      if (streamHandle !== null) {
        streamHandle.destroy();
      }
      try {
        fs.unlinkSync(partPath);
      } catch (e) {
        // ignore
      }
      reject(new Error(message));
    };
    const finishOk = (): void => {
      if (settled) {
        return;
      }
      settled = true;
      const targetFile = file;
      file = null;
      if (targetFile !== null) {
        try {
          fs.closeSync(targetFile);
        } catch (e) {
          // ignore
        }
      }
      if (streamHandle !== null) {
        streamHandle.destroy();
      }
      try {
        fs.unlinkSync(destPath);
      } catch (e) {
        // ignore
      }
      try {
        fs.renameSync(partPath, destPath);
        resolve(received);
      } catch (e) {
        reject(new Error('写入成片文件失败'));
      }
    };
    try {
      try {
        fs.unlinkSync(partPath);
      } catch (e) {
        // ignore
      }
      file = fs.openSync(partPath, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
    } catch (e) {
      reject(new Error('无法写入目标文件'));
      return;
    }
    openHttpStream(url, headers, cancel, (data: Uint8Array) => {
      const target = file;
      if (settled || target === null) {
        return;
      }
      try {
        const copy = new Uint8Array(data.length);
        copy.set(data);
        fs.lseek(target.fd, received, fs.WhenceType.SEEK_SET);
        fs.writeSync(target.fd, copy.buffer as ArrayBuffer);
        received += data.length;
        onProgress(received, -1);
      } catch (e) {
        finishError('写入文件失败');
      }
    }, () => {
      finishOk();
    }, (message: string) => {
      if (cancel !== null && cancel.cancelled) {
        finishError('已取消');
      } else {
        finishError(message);
      }
    }, 60000).then((opened: HttpStreamResult) => {
      streamHandle = opened.handle;
      if (opened.code < 200 || opened.code >= 300) {
        finishError('HTTP ' + opened.code);
      }
    }).catch((error: Object) => {
      if (cancel !== null && cancel.cancelled) {
        finishError('已取消');
      } else {
        finishError(errorText(error));
      }
    });
  });
}

export class ProbeResult {
  status: number = 0;
  headers: Map<string, string> = new Map<string, string>();
  bytes: Uint8Array = new Uint8Array(0);
  error: string = '';

  contentType(): string {
    const value = this.headers.get('content-type');
    return value === undefined ? '' : value.toLowerCase();
  }
}

export async function probeUrl(
  url: string,
  headers: Map<string, string>,
  timeoutMs: number,
  readMax: number,
  cancel: CancelFlag | null
): Promise<ProbeResult> {
  const result = new ProbeResult();
  const collected: Uint8Array[] = [];
  let total = 0;
  let finished = false;
  let doneResolve: (() => void) | null = null;
  let handle: HttpStream | null = null;
  let failure = '';
  const finish = (): void => {
    if (finished) {
      return;
    }
    finished = true;
    if (doneResolve !== null) {
      const resolve = doneResolve;
      doneResolve = null;
      resolve();
    }
  };
  const waitDone = (): Promise<void> => {
    if (finished) {
      return Promise.resolve();
    }
    return new Promise<void>((resolve: () => void) => {
      doneResolve = resolve;
    });
  };
  try {
    const opened: HttpStreamResult = await openHttpStream(url, headers, cancel,
      (data: Uint8Array) => {
        if (finished) {
          return;
        }
        const remaining = readMax - total;
        if (remaining <= 0) {
          if (handle !== null) {
            handle.destroy();
          }
          finish();
          return;
        }
        const piece: Uint8Array = data.length > remaining ? data.slice(0, remaining) : data.slice();
        collected.push(piece);
        total += piece.length;
        if (total >= readMax) {
          if (handle !== null) {
            handle.destroy();
          }
          finish();
        }
      },
      () => {
        finish();
      },
      (message: string) => {
        failure = message;
        finish();
      },
      timeoutMs);
    handle = opened.handle;
    result.status = opened.code;
    await waitDone();
  } catch (error) {
    if (cancel !== null && cancel.cancelled) {
      result.error = '已取消';
    } else {
      result.error = errorText(error as Object);
    }
  }
  if (handle !== null) {
    handle.destroy();
  }
  if (result.error.length === 0 && failure.length > 0) {
    if (cancel !== null && cancel.cancelled) {
      result.error = '已取消';
    } else {
      result.error = failure;
    }
  }
  const merged = new Uint8Array(total);
  let offset = 0;
  for (let i = 0; i < collected.length; i++) {
    merged.set(collected[i], offset);
    offset += collected[i].length;
  }
  result.bytes = merged;
  return result;
}

// ---------------- JSON 辅助 ----------------

export function asRecord(value: Object | null | undefined): Record<string, Object> | null {
  if (value === null || value === undefined) {
    return null;
  }
  if (typeof value !== 'object') {
    return null;
  }
  return value as Record<string, Object>;
}

export function parseJsonObject(text: string): Record<string, Object> | null {
  try {
    const parsed: Object = JSON.parse(text) as Object;
    return asRecord(parsed);
  } catch (e) {
    return null;
  }
}

export function getString(record: Record<string, Object> | null, key: string): string {
  if (record === null) {
    return '';
  }
  const value = record[key];
  if (typeof value === 'string') {
    return value as string;
  }
  return '';
}

export function getNumber(record: Record<string, Object> | null, key: string): number {
  if (record === null) {
    return 0;
  }
  const value = record[key];
  if (typeof value === 'number') {
    return value as number;
  }
  if (typeof value === 'string') {
    const parsed = Number(value as string);
    return isNaN(parsed) ? 0 : parsed;
  }
  return 0;
}

export function getBool(record: Record<string, Object> | null, key: string): boolean {
  if (record === null) {
    return false;
  }
  const value = record[key];
  return value === true;
}

export function getArray(record: Record<string, Object> | null, key: string): Object[] | null {
  if (record === null) {
    return null;
  }
  const value = record[key];
  if (Array.isArray(value)) {
    return value as Object[];
  }
  return null;
}

export function getObject(record: Record<string, Object> | null, key: string): Record<string, Object> | null {
  if (record === null) {
    return null;
  }
  return asRecord(record[key]);
}

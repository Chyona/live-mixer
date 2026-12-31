import { fileIo as fs } from '@kit.CoreFileKit';
import {
  CancelFlag,
  CancelledError,
  downloadToFile,
  httpGetText,
  httpRequest,
  HttpStream,
  openHttpStream,
  RequestConfig
} from '../net/Http';
import { resolveRelativeUrl } from './LinkResolver';

export class RecordError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'RecordError';
  }
}

class HlsSegment {
  seq: number = 0;
  url: string = '';
  durationMs: number = 0;
}

class HlsPlaylist {
  segments: HlsSegment[] = [];
  targetDurationSec: number = 4;
  ended: boolean = false;
  masterUrl: string = '';
}

function sleep(ms: number): Promise<void> {
  return new Promise<void>((resolve: () => void) => {
    setTimeout(() => {
      resolve();
    }, ms);
  });
}

function ensureParentDir(path: string): void {
  const slash = path.lastIndexOf('/');
  if (slash > 0) {
    const dir = path.slice(0, slash);
    try {
      fs.mkdirSync(dir, true);
    } catch (e) {
      // ignore
    }
  }
}

export async function downloadDirect(url: string, headers: Map<string, string>, outPath: string,
                                     cancel: CancelFlag | null, onProgress: (percent: number) => void): Promise<number> {
  ensureParentDir(outPath);
  try {
    return await downloadToFile(url, outPath, headers, cancel, (received: number, total: number) => {
      if (total > 0) {
        onProgress(Math.min(100, Math.max(0, received * 100 / total)));
      } else {
        onProgress(0);
      }
    });
  } catch (error) {
    if (error instanceof CancelledError) {
      throw error;
    }
    const err = error as Error;
    throw new RecordError('下载失败：' + (err.message !== undefined ? err.message : '网络错误'));
  }
}

async function fetchPlaylist(url: string, headers: Map<string, string>, cancel: CancelFlag | null): Promise<HlsPlaylist> {
  if (cancel !== null) {
    cancel.throwIfCancelled();
  }
  const allHeaders = new Map<string, string>();
  headers.forEach((value: string, key: string) => {
    allHeaders.set(key, value);
  });
  allHeaders.set('Accept', '*/*');
  const response = await httpGetText(url, allHeaders, 20000, 4 * 1024 * 1024);
  if (cancel !== null) {
    cancel.throwIfCancelled();
  }
  if (!response.ok()) {
    const reason = response.error.length > 0 ? response.error : 'HTTP ' + response.code;
    throw new RecordError('获取直播播放列表失败：' + reason);
  }
  return parsePlaylist(response.text(), url);
}

function parsePlaylist(text: string, baseUrl: string): HlsPlaylist {
  const cleaned = text.replace(/^\uFEFF/, '');
  const rawLines = cleaned.split('\n');
  const lines: string[] = [];
  for (let i = 0; i < rawLines.length; i++) {
    const line = rawLines[i].trim();
    if (line.length > 0) {
      lines.push(line);
    }
  }
  if (lines.length === 0 || !lines[0].startsWith('#EXTM3U')) {
    throw new RecordError('直播流不是有效的 m3u8 播放列表');
  }
  let isMaster = false;
  for (let i = 0; i < lines.length; i++) {
    if (lines[i].startsWith('#EXT-X-STREAM-INF')) {
      isMaster = true;
      break;
    }
  }
  const playlist = new HlsPlaylist();
  if (isMaster) {
    let bestBandwidth = -1;
    let bestUrl = '';
    let pendingBandwidth = 0;
    let hasPending = false;
    for (let i = 0; i < lines.length; i++) {
      const line = lines[i];
      if (line.startsWith('#EXT-X-STREAM-INF')) {
        const match = line.match(/BANDWIDTH=(\d+)/);
        pendingBandwidth = match !== null && match.length > 1 ? Number(match[1]) : 0;
        hasPending = true;
      } else if (!line.startsWith('#') && hasPending) {
        if (pendingBandwidth > bestBandwidth) {
          bestBandwidth = pendingBandwidth;
          bestUrl = resolveRelativeUrl(baseUrl, line);
        }
        hasPending = false;
      }
    }
    if (bestUrl.length === 0) {
      throw new RecordError('无法从主播放列表中选择清晰度');
    }
    playlist.masterUrl = bestUrl;
    return playlist;
  }
  let mediaSequence = 0;
  let targetDuration = 4;
  let pendingDurationMs = -1;
  for (let i = 0; i < lines.length; i++) {
    const line = lines[i];
    if (line.startsWith('#EXT-X-MEDIA-SEQUENCE:')) {
      const parsed = Number(line.slice('#EXT-X-MEDIA-SEQUENCE:'.length).trim());
      mediaSequence = isNaN(parsed) ? 0 : parsed;
    } else if (line.startsWith('#EXT-X-TARGETDURATION:')) {
      const parsed = Number(line.slice('#EXT-X-TARGETDURATION:'.length).trim());
      targetDuration = isNaN(parsed) ? 4 : Math.floor(parsed);
    } else if (line.startsWith('#EXT-X-ENDLIST')) {
      playlist.ended = true;
    } else if (line.startsWith('#EXTINF:')) {
      const raw = line.slice('#EXTINF:'.length).split(',')[0].trim();
      const seconds = Number(raw);
      pendingDurationMs = isNaN(seconds) ? 0 : Math.round(seconds * 1000);
    } else if (!line.startsWith('#') && pendingDurationMs >= 0) {
      const segment = new HlsSegment();
      segment.seq = mediaSequence + playlist.segments.length;
      segment.url = resolveRelativeUrl(baseUrl, line);
      segment.durationMs = pendingDurationMs;
      playlist.segments.push(segment);
      pendingDurationMs = -1;
    }
  }
  playlist.targetDurationSec = Math.max(1, targetDuration);
  return playlist;
}

async function fetchSegment(url: string, headers: Map<string, string>, cancel: CancelFlag | null): Promise<Uint8Array> {
  const allHeaders = new Map<string, string>();
  headers.forEach((value: string, key: string) => {
    allHeaders.set(key, value);
  });
  allHeaders.set('Accept', '*/*');
  let lastError = '';
  for (let attempt = 0; attempt < 2; attempt++) {
    if (cancel !== null) {
    cancel.throwIfCancelled();
  }
    const config: RequestConfig = {
      method: 'GET',
      headers: allHeaders,
      timeoutMs: 30000,
      maxLimit: 128 * 1024 * 1024,
      expectString: false
    };
    const response = await httpRequest(url, config);
    if (response.ok() && response.buffer.byteLength > 0) {
      return new Uint8Array(response.buffer);
    }
    lastError = response.error.length > 0 ? response.error : 'HTTP ' + response.code;
    if (response.code >= 400 && response.code < 500) {
      break;
    }
    if (attempt === 0) {
      await sleep(500);
    }
  }
  throw new RecordError('下载直播分片失败：' + lastError);
}

export async function recordHls(streamUrl: string, headers: Map<string, string>, outPath: string,
                                cancel: CancelFlag | null, onTick: (sec: number) => void): Promise<number> {
  let mediaUrl = streamUrl;
  let playlist = await fetchPlaylist(mediaUrl, headers, cancel);
  let guard = 0;
  while (playlist.masterUrl.length > 0 && guard < 3) {
    mediaUrl = playlist.masterUrl;
    playlist = await fetchPlaylist(mediaUrl, headers, cancel);
    guard += 1;
  }
  ensureParentDir(outPath);
  try {
    fs.unlinkSync(outPath);
  } catch (e) {
    // ignore
  }
  let file: fs.File | null = null;
  try {
    file = fs.openSync(outPath, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
  } catch (e) {
    throw new RecordError('无法创建录制文件');
  }
  let position = 0;
  let durationMs = 0;
  let lastTickSec = -1;
  let emptyPolls = 0;
  const downloaded = new Set<number>();
  const closeFile = (): void => {
    if (file !== null) {
      try {
        fs.closeSync(file);
      } catch (e) {
        // ignore
      }
      file = null;
    }
  };
  try {
    while (true) {
      if (cancel !== null) {
    cancel.throwIfCancelled();
  }
      let newCount = 0;
      for (let i = 0; i < playlist.segments.length; i++) {
        const segment = playlist.segments[i];
        if (cancel !== null) {
    cancel.throwIfCancelled();
  }
        if (downloaded.has(segment.seq)) {
          continue;
        }
        const bytes = await fetchSegment(segment.url, headers, cancel);
        const target = file;
        if (target === null) {
          throw new RecordError('录制文件已关闭');
        }
        const exact = new Uint8Array(bytes.length);
        exact.set(bytes);
        fs.lseek(target.fd, position, fs.WhenceType.SEEK_SET);
        fs.writeSync(target.fd, exact.buffer as ArrayBuffer);
        position += bytes.length;
        downloaded.add(segment.seq);
        durationMs += segment.durationMs;
        newCount += 1;
        const sec = Math.floor(durationMs / 1000);
        if (sec !== lastTickSec) {
          lastTickSec = sec;
          onTick(Math.max(0, sec));
        }
      }
      if (playlist.ended) {
        break;
      }
      emptyPolls = newCount > 0 ? 0 : emptyPolls + 1;
      if (cancel !== null) {
    cancel.throwIfCancelled();
  }
      const pollMs = Math.max(1000, Math.min(playlist.targetDurationSec * 1000, 5000));
      await sleep(pollMs);
      let retries = 0;
      while (true) {
        if (cancel !== null) {
    cancel.throwIfCancelled();
  }
        try {
          playlist = await fetchPlaylist(mediaUrl, headers, cancel);
          break;
        } catch (error) {
          if (cancel !== null && cancel.cancelled) {
            throw new CancelledError();
          }
          retries += 1;
          if (retries >= 3 || emptyPolls >= 30) {
            throw error as Error;
          }
          await sleep(1500);
        }
      }
      if (playlist.masterUrl.length > 0) {
        mediaUrl = playlist.masterUrl;
        playlist = await fetchPlaylist(mediaUrl, headers, cancel);
      }
    }
  } catch (error) {
    closeFile();
    if (cancel !== null && cancel.cancelled) {
      throw new CancelledError();
    }
    if (error instanceof RecordError || error instanceof CancelledError) {
      throw error as Error;
    }
    const err = error as Error;
    throw new RecordError('直播录制失败：' + (err.message !== undefined ? err.message : '未知错误'));
  }
  closeFile();
  if (position <= 0) {
    try {
      fs.unlinkSync(outPath);
    } catch (e) {
      // ignore
    }
    throw new RecordError('直播录制失败：未录制到有效内容');
  }
  return Math.max(1, Math.floor(durationMs / 1000));
}

export async function recordStream(streamUrl: string, headers: Map<string, string>, outPath: string,
                                   cancel: CancelFlag | null, onTick: (sec: number) => void): Promise<number> {
  ensureParentDir(outPath);
  try {
    fs.unlinkSync(outPath);
  } catch (e) {
    // ignore
  }
  let file: fs.File | null = null;
  try {
    file = fs.openSync(outPath, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
  } catch (e) {
    throw new RecordError('无法创建录制文件');
  }
  const startedAt = Date.now();
  let received = 0;
  let lastTickSec = -1;
  let settled = false;
  let streamHandle: HttpStream | null = null;
  const destroyHandle = (handle: HttpStream | null): void => {
    if (handle !== null) {
      handle.destroy();
    }
  };
  const closeFile = (): void => {
    if (file !== null) {
      try {
        fs.closeSync(file);
      } catch (e) {
        // ignore
      }
      file = null;
    }
  };
  const allHeaders = new Map<string, string>();
  headers.forEach((value: string, key: string) => {
    allHeaders.set(key, value);
  });
  allHeaders.set('Accept', '*/*');
  try {
    await new Promise<void>((resolve, reject) => {
      openHttpStream(streamUrl, allHeaders, cancel, (data: Uint8Array) => {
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
          const elapsedSec = Math.floor((Date.now() - startedAt) / 1000);
          if (elapsedSec !== lastTickSec) {
            lastTickSec = elapsedSec;
            onTick(Math.max(1, elapsedSec));
          }
        } catch (e) {
          if (!settled) {
            settled = true;
            reject(new Error('写入文件失败'));
          }
        }
      }, () => {
        if (!settled) {
          settled = true;
          resolve();
        }
      }, (message: string) => {
        if (!settled) {
          settled = true;
          if (cancel !== null && cancel.cancelled) {
            reject(new CancelledError());
          } else {
            reject(new Error(message));
          }
        }
      }, 30000).then((opened) => {
        streamHandle = opened.handle;
        if (opened.code < 200 || opened.code >= 300) {
          if (streamHandle !== null) {
            streamHandle.destroy();
          }
          if (!settled) {
            settled = true;
            reject(new RecordError('直播录制失败：HTTP ' + opened.code));
          }
        } else if (settled && streamHandle !== null) {
          streamHandle.destroy();
        }
      }).catch((error: Object) => {
        if (!settled) {
          settled = true;
          if (cancel !== null && cancel.cancelled) {
            reject(new CancelledError());
          } else {
            reject(new Error('直播录制失败'));
          }
        }
      });
    });
  } catch (error) {
    closeFile();
    destroyHandle(streamHandle);
    if (cancel !== null && cancel.cancelled) {
      throw new CancelledError();
    }
    if (error instanceof CancelledError || error instanceof RecordError) {
      throw error as Error;
    }
    const err = error as Error;
    throw new RecordError('直播录制失败：' + (err.message !== undefined ? err.message : '连接中断'));
  }
  closeFile();
  destroyHandle(streamHandle);
  if (received <= 0) {
    try {
      fs.unlinkSync(outPath);
    } catch (e) {
      // ignore
    }
    throw new RecordError('直播录制失败：未录制到有效内容');
  }
  const elapsedSec = Math.floor((Date.now() - startedAt) / 1000);
  return Math.max(1, elapsedSec);
}

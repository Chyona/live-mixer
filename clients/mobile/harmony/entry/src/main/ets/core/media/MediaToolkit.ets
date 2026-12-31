import { fileIo as fs } from '@kit.CoreFileKit';
import {
  convertFlvToMp4,
  convertTsToMp4,
  detectContainer,
  extractAudioFromMp4,
  MediaInfo,
  Mp4ParseResult,
  parseMp4,
  RandomAccessReader,
  RandomAccessSink,
  trimMp4,
  TrimInfo
} from './MediaToolkitCore';

export class FsReader implements RandomAccessReader {
  size: number = 0;
  private file: fs.File;
  private closed: boolean = false;

  constructor(path: string) {
    this.file = fs.openSync(path, fs.OpenMode.READ_ONLY);
    const stat = fs.statSync(this.file.fd);
    this.size = stat.size;
  }

  read(offset: number, length: number): Uint8Array {
    if (length <= 0) {
      return new Uint8Array(0);
    }
    let safeLength = length;
    if (offset + safeLength > this.size) {
      safeLength = this.size - offset;
    }
    if (safeLength <= 0) {
      return new Uint8Array(0);
    }
    const buffer = new ArrayBuffer(safeLength);
    fs.lseek(this.file.fd, offset, fs.WhenceType.SEEK_SET);
    const read = fs.readSync(this.file.fd, buffer);
    return new Uint8Array(buffer, 0, read);
  }

  close(): void {
    if (this.closed) {
      return;
    }
    this.closed = true;
    try {
      fs.closeSync(this.file);
    } catch (e) {
      // ignore
    }
  }
}

function exactBuffer(data: Uint8Array): ArrayBuffer {
  if (data.byteOffset === 0 && data.byteLength === data.buffer.byteLength) {
    return data.buffer as ArrayBuffer;
  }
  const copy = new Uint8Array(data.length);
  copy.set(data);
  return copy.buffer as ArrayBuffer;
}

export class FsSink implements RandomAccessSink {
  private file: fs.File;
  private position: number = 0;
  private closed: boolean = false;

  constructor(path: string) {
    try {
      fs.unlinkSync(path);
    } catch (e) {
      // ignore
    }
    this.file = fs.openSync(path, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
  }

  write(data: Uint8Array): void {
    if (data.length === 0) {
      return;
    }
    fs.lseek(this.file.fd, this.position, fs.WhenceType.SEEK_SET);
    fs.writeSync(this.file.fd, exactBuffer(data));
    this.position += data.length;
  }

  writeAt(offset: number, data: Uint8Array): void {
    if (data.length === 0) {
      return;
    }
    fs.lseek(this.file.fd, offset, fs.WhenceType.SEEK_SET);
    fs.writeSync(this.file.fd, exactBuffer(data));
    if (offset + data.length > this.position) {
      this.position = offset + data.length;
    }
  }

  close(): void {
    if (this.closed) {
      return;
    }
    this.closed = true;
    try {
      fs.closeSync(this.file);
    } catch (e) {
      // ignore
    }
  }
}

export class MediaProbe {
  container: string = 'unknown';
  durationMs: number = 0;
  width: number = 0;
  height: number = 0;
  hasVideo: boolean = false;
  hasAudio: boolean = false;
}

export class EnsureMp4Result {
  mp4Path: string = '';
  durationMs: number = 0;
  width: number = 0;
  height: number = 0;
  hasVideo: boolean = false;
  hasAudio: boolean = false;
  converted: boolean = false;
}

export function detectPathContainer(path: string): string {
  const reader = new FsReader(path);
  try {
    return detectContainer(reader);
  } finally {
    reader.close();
  }
}

export function probeMp4File(path: string): MediaProbe {
  const reader = new FsReader(path);
  try {
    const parsed: Mp4ParseResult = parseMp4(reader);
    const probe = new MediaProbe();
    probe.container = 'mp4';
    probe.durationMs = parsed.info.durationMs;
    probe.width = parsed.info.width;
    probe.height = parsed.info.height;
    probe.hasVideo = parsed.info.hasVideo;
    probe.hasAudio = parsed.info.hasAudio;
    return probe;
  } finally {
    reader.close();
  }
}

function probeFromMediaInfo(container: string, info: MediaInfo): MediaProbe {
  const probe = new MediaProbe();
  probe.container = container;
  probe.durationMs = info.durationMs;
  probe.width = info.width;
  probe.height = info.height;
  probe.hasVideo = info.hasVideo;
  probe.hasAudio = info.hasAudio;
  return probe;
}

/** 将 TS / FLV 转换为标准 MP4（无转码复制）。 */
export function convertToMp4File(srcPath: string, dstPath: string): MediaProbe {
  const reader = new FsReader(srcPath);
  let sink: FsSink | null = null;
  try {
    const container = detectContainer(reader);
    sink = new FsSink(dstPath);
    let info: MediaInfo;
    if (container === 'flv') {
      info = convertFlvToMp4(reader, sink);
    } else if (container === 'ts') {
      info = convertTsToMp4(reader, sink);
    } else if (container === 'mp4') {
      throw new Error('源文件已经是 MP4，无需转换');
    } else {
      throw new Error('不支持的媒体格式，请使用 MP4 / FLV / TS');
    }
    return probeFromMediaInfo(container, info);
  } catch (error) {
    if (sink !== null) {
      sink.close();
    }
    throw error as Error;
  } finally {
    reader.close();
  }
}

/** 若源非 MP4 则转换到工作目录，返回可直接裁剪/抽音的 MP4 路径及媒体信息。 */
export function ensureMp4File(srcPath: string, convertedPath: string): EnsureMp4Result {
  const reader = new FsReader(srcPath);
  let container = 'unknown';
  try {
    container = detectContainer(reader);
  } finally {
    reader.close();
  }
  const result = new EnsureMp4Result();
  if (container === 'mp4') {
    const r = new FsReader(srcPath);
    let parsed: Mp4ParseResult;
    try {
      parsed = parseMp4(r);
    } finally {
      r.close();
    }
    result.mp4Path = srcPath;
    result.durationMs = parsed.info.durationMs;
    result.width = parsed.info.width;
    result.height = parsed.info.height;
    result.hasVideo = parsed.info.hasVideo;
    result.hasAudio = parsed.info.hasAudio;
    result.converted = false;
    return result;
  }
  if (container === 'flv' || container === 'ts') {
    const probe = convertToMp4File(srcPath, convertedPath);
    result.mp4Path = convertedPath;
    result.durationMs = probe.durationMs;
    result.width = probe.width;
    result.height = probe.height;
    result.hasVideo = probe.hasVideo;
    result.hasAudio = probe.hasAudio;
    result.converted = true;
    return result;
  }
  throw new Error('不支持的媒体格式，请使用 MP4 / MOV / FLV / TS');
}

export function extractAudioM4aFile(mp4Path: string, outPath: string): boolean {
  const reader = new FsReader(mp4Path);
  let sink: FsSink | null = null;
  try {
    sink = new FsSink(outPath);
    const ok = extractAudioFromMp4(reader, sink);
    if (!ok) {
      sink.close();
      try {
        fs.unlinkSync(outPath);
      } catch (e) {
        // ignore
      }
      return false;
    }
    return true;
  } catch (error) {
    if (sink !== null) {
      sink.close();
    }
    try {
      fs.unlinkSync(outPath);
    } catch (e) {
      // ignore
    }
    return false;
  } finally {
    reader.close();
  }
}

export function trimClipMp4File(mp4Path: string, startMs: number, endMs: number, outPath: string): TrimInfo {
  const reader = new FsReader(mp4Path);
  let sink: FsSink | null = null;
  try {
    sink = new FsSink(outPath);
    return trimMp4(reader, sink, startMs, endMs);
  } catch (error) {
    if (sink !== null) {
      sink.close();
    }
    try {
      fs.unlinkSync(outPath);
    } catch (e) {
      // ignore
    }
    throw error as Error;
  } finally {
    reader.close();
  }
}

export function fileSizeOf(path: string): number {
  try {
    return fs.statSync(path).size;
  } catch (e) {
    return 0;
  }
}

export function deleteFileIfExists(path: string): void {
  try {
    fs.unlinkSync(path);
  } catch (e) {
    // ignore
  }
}

export function copyFileTo(srcPath: string, dstPath: string): void {
  try {
    fs.unlinkSync(dstPath);
  } catch (e) {
    // ignore
  }
  try {
    fs.copyFileSync(srcPath, dstPath);
    return;
  } catch (e) {
    // 部分 URI 不支持 copyFileSync，改为流式复制
  }
  const src = fs.openSync(srcPath, fs.OpenMode.READ_ONLY);
  const dst = fs.openSync(dstPath, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
  try {
    const buffer = new ArrayBuffer(256 * 1024);
    let position = 0;
    while (true) {
      fs.lseek(src.fd, position, fs.WhenceType.SEEK_SET);
      const read = fs.readSync(src.fd, buffer);
      if (read <= 0) {
        break;
      }
      fs.lseek(dst.fd, position, fs.WhenceType.SEEK_SET);
      fs.writeSync(dst.fd, buffer.slice(0, read));
      position += read;
    }
  } finally {
    try {
      fs.closeSync(src);
    } catch (e) {
      // ignore
    }
    try {
      fs.closeSync(dst);
    } catch (e) {
      // ignore
    }
  }
}

export function ensureDir(path: string): void {
  try {
    fs.mkdirSync(path, true);
  } catch (e) {
    // 目录已存在或无权限时忽略
  }
}

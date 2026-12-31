// 纯 TypeScript 媒体容器处理内核（不依赖 HarmonyOS API，可在 Node 中单独验证）：
// - MP4/MOV 解复用与按区间无转码裁剪
// - FLV（H.264/AAC）→ MP4 流式转换
// - MPEG-TS（H.264/AAC）→ MP4 流式转换
// - 仅提取 AAC 音轨为 M4A

export interface RandomAccessReader {
  size: number;

  read(offset: number, length: number): Uint8Array;
}

export interface RandomAccessSink {
  write(data: Uint8Array): void;

  writeAt(offset: number, data: Uint8Array): void;

  close(): void;
}

export interface MediaInfo {
  durationMs: number;
  width: number;
  height: number;
  hasVideo: boolean;
  hasAudio: boolean;
}

export interface TrimInfo {
  actualStartMs: number;
  durationMs: number;
}

export interface SampleRecord {
  offset: number;
  size: number;
  dts: number;
  duration: number;
  ctsOffset: number;
  isSync: boolean;
}

export interface TrackRecord {
  handler: string;
  timescale: number;
  width: number;
  height: number;
  sampleEntry: Uint8Array;
  codec: string;
  sampleRate: number;
  channels: number;
  samples: SampleRecord[];
}

export interface Mp4ParseResult {
  tracks: TrackRecord[];
  info: MediaInfo;
}

export class MediaToolkitError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'MediaToolkitError';
  }
}

// ---------------- 字节工具 ----------------

export function be16(b: Uint8Array, o: number): number {
  return (b[o] << 8) | b[o + 1];
}

export function be32(b: Uint8Array, o: number): number {
  return ((b[o] << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3]) >>> 0;
}

export function be32s(b: Uint8Array, o: number): number {
  return (b[o] << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3];
}

export function be64(b: Uint8Array, o: number): number {
  return be32(b, o) * 4294967296 + be32(b, o + 4);
}

export function writeU16(b: Uint8Array, o: number, v: number): void {
  b[o] = (v >> 8) & 0xFF;
  b[o + 1] = v & 0xFF;
}

export function writeU24(b: Uint8Array, o: number, v: number): void {
  b[o] = (v >> 16) & 0xFF;
  b[o + 1] = (v >> 8) & 0xFF;
  b[o + 2] = v & 0xFF;
}

export function writeU32(b: Uint8Array, o: number, v: number): void {
  b[o] = Math.floor(v / 16777216) & 0xFF;
  b[o + 1] = (v >> 16) & 0xFF;
  b[o + 2] = (v >> 8) & 0xFF;
  b[o + 3] = v & 0xFF;
}

export function writeU64(b: Uint8Array, o: number, v: number): void {
  const hi = Math.floor(v / 4294967296);
  const lo = v - hi * 4294967296;
  writeU32(b, o, hi);
  writeU32(b, o + 4, lo);
}

export function asciiBytes(text: string): Uint8Array {
  const out = new Uint8Array(text.length);
  for (let i = 0; i < text.length; i++) {
    out[i] = text.charCodeAt(i) & 0xFF;
  }
  return out;
}

export function concatBytes(parts: Uint8Array[]): Uint8Array {
  let total = 0;
  for (let i = 0; i < parts.length; i++) {
    total += parts[i].length;
  }
  const out = new Uint8Array(total);
  let offset = 0;
  for (let i = 0; i < parts.length; i++) {
    out.set(parts[i], offset);
    offset += parts[i].length;
  }
  return out;
}

export class ByteBuilder {
  private buf: Uint8Array;
  private len: number = 0;

  constructor(capacity: number = 256) {
    this.buf = new Uint8Array(capacity);
  }

  private ensure(extra: number): void {
    if (this.len + extra <= this.buf.length) {
      return;
    }
    let cap = this.buf.length * 2;
    while (cap < this.len + extra) {
      cap *= 2;
    }
    const next = new Uint8Array(cap);
    next.set(this.buf.subarray(0, this.len));
    this.buf = next;
  }

  u8(v: number): ByteBuilder {
    this.ensure(1);
    this.buf[this.len] = v & 0xFF;
    this.len += 1;
    return this;
  }

  u16(v: number): ByteBuilder {
    this.ensure(2);
    writeU16(this.buf, this.len, v);
    this.len += 2;
    return this;
  }

  i16(v: number): ByteBuilder {
    return this.u16(v & 0xFFFF);
  }

  u24(v: number): ByteBuilder {
    this.ensure(3);
    writeU24(this.buf, this.len, v);
    this.len += 3;
    return this;
  }

  u32(v: number): ByteBuilder {
    this.ensure(4);
    writeU32(this.buf, this.len, v);
    this.len += 4;
    return this;
  }

  i32(v: number): ByteBuilder {
    const masked = v < 0 ? v + 4294967296 : v;
    return this.u32(masked);
  }

  u64(v: number): ByteBuilder {
    this.ensure(8);
    writeU64(this.buf, this.len, v);
    this.len += 8;
    return this;
  }

  zeros(count: number): ByteBuilder {
    this.ensure(count);
    for (let i = 0; i < count; i++) {
      this.buf[this.len + i] = 0;
    }
    this.len += count;
    return this;
  }

  bytes(data: Uint8Array): ByteBuilder {
    this.ensure(data.length);
    this.buf.set(data, this.len);
    this.len += data.length;
    return this;
  }

  ascii(text: string): ByteBuilder {
    return this.bytes(asciiBytes(text));
  }

  box(type: string, payload: Uint8Array): ByteBuilder {
    this.u32(8 + payload.length);
    this.ascii(type);
    this.bytes(payload);
    return this;
  }

  get length(): number {
    return this.len;
  }

  toUint8Array(): Uint8Array {
    return this.buf.slice(0, this.len);
  }
}

export function makeBox(type: string, payload: Uint8Array): Uint8Array {
  const out = new Uint8Array(8 + payload.length);
  writeU32(out, 0, out.length);
  out.set(asciiBytes(type), 4);
  out.set(payload, 8);
  return out;
}

function fourcc(bytes: Uint8Array, offset: number): string {
  let text = '';
  for (let i = 0; i < 4; i++) {
    text += String.fromCharCode(bytes[offset + i]);
  }
  return text;
}

// ---------------- Sample Entry / 编解码信息 ----------------

export class BitReader {
  private data: Uint8Array;
  private bitPos: number = 0;

  constructor(data: Uint8Array) {
    this.data = data;
  }

  readBit(): number {
    const bytePos = Math.floor(this.bitPos / 8);
    if (bytePos >= this.data.length) {
      throw new MediaToolkitError('码流解析越界');
    }
    const bit = (this.data[bytePos] >> (7 - (this.bitPos % 8))) & 1;
    this.bitPos += 1;
    return bit;
  }

  readBits(count: number): number {
    let value = 0;
    for (let i = 0; i < count; i++) {
      value = value * 2 + this.readBit();
    }
    return value;
  }

  readUE(): number {
    let zeros = 0;
    while (this.readBit() === 0 && zeros < 32) {
      zeros += 1;
    }
    if (zeros === 0) {
      return 0;
    }
    const rest = this.readBits(zeros);
    return Math.pow(2, zeros) - 1 + rest;
  }

  readSE(): number {
    const ue = this.readUE();
    if (ue % 2 === 0) {
      return -(ue / 2);
    }
    return (ue + 1) / 2;
  }
}

function removeEmulationPrevention(nal: Uint8Array): Uint8Array {
  const out: number[] = [];
  let zeros = 0;
  for (let i = 0; i < nal.length; i++) {
    const byte = nal[i];
    if (zeros >= 2 && byte === 0x03) {
      zeros = 0;
      continue;
    }
    out.push(byte);
    if (byte === 0) {
      zeros += 1;
    } else {
      zeros = 0;
    }
  }
  const result = new Uint8Array(out.length);
  for (let i = 0; i < out.length; i++) {
    result[i] = out[i];
  }
  return result;
}

export class VideoDimensions {
  width: number = 0;
  height: number = 0;
}

export function parseSpsDimensions(spsNal: Uint8Array): VideoDimensions {
  const result = new VideoDimensions();
  if (spsNal.length < 4) {
    return result;
  }
  const rbsp = removeEmulationPrevention(spsNal);
  // 跳过 NAL 头与 profile/compat/level 及 sps_id
  const reader = new BitReader(rbsp.subarray(1));
  reader.readBits(8);
  reader.readBits(8);
  reader.readBits(8);
  reader.readUE();
  let chromaFormatIdc = 1;
  const profileIdc = rbsp[1];
  const highProfiles = [100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135];
  if (highProfiles.indexOf(profileIdc) >= 0) {
    chromaFormatIdc = reader.readUE();
    if (chromaFormatIdc === 3) {
      reader.readBit();
    }
    reader.readUE();
    reader.readUE();
    reader.readBit();
    const scalingMatrix = reader.readBit();
    if (scalingMatrix === 1) {
      const count = chromaFormatIdc !== 3 ? 8 : 12;
      for (let i = 0; i < count; i++) {
        if (reader.readBit() === 1) {
          const size = i < 6 ? 16 : 64;
          let lastScale = 8;
          let nextScale = 8;
          for (let j = 0; j < size; j++) {
            if (nextScale !== 0) {
              const delta = reader.readSE();
              nextScale = (lastScale + delta + 256) % 256;
            }
            lastScale = nextScale === 0 ? lastScale : nextScale;
          }
        }
      }
    }
  }
  reader.readUE(); // log2_max_frame_num_minus4
  const picOrderCntType = reader.readUE();
  if (picOrderCntType === 0) {
    reader.readUE();
  } else if (picOrderCntType === 1) {
    reader.readBit();
    reader.readSE();
    reader.readSE();
    const cycle = reader.readUE();
    for (let i = 0; i < cycle; i++) {
      reader.readSE();
    }
  }
  reader.readUE(); // max_num_ref_frames
  reader.readBit(); // gaps_in_frame_num_value_allowed_flag
  const widthMbs = reader.readUE() + 1;
  const heightMapUnits = reader.readUE() + 1;
  const frameMbsOnly = reader.readBit();
  if (frameMbsOnly === 0) {
    reader.readBit();
  }
  reader.readBit(); // direct_8x8_inference_flag
  let cropLeft = 0;
  let cropRight = 0;
  let cropTop = 0;
  let cropBottom = 0;
  if (reader.readBit() === 1) {
    cropLeft = reader.readUE();
    cropRight = reader.readUE();
    cropTop = reader.readUE();
    cropBottom = reader.readUE();
  }
  let width = widthMbs * 16;
  let height = (2 - frameMbsOnly) * heightMapUnits * 16;
  if (cropLeft !== 0 || cropRight !== 0 || cropTop !== 0 || cropBottom !== 0) {
    let cropUnitX = 1;
    let cropUnitY = 2 - frameMbsOnly;
    if (chromaFormatIdc === 1) {
      cropUnitX = 2;
      cropUnitY = 2 * (2 - frameMbsOnly);
    } else if (chromaFormatIdc === 2) {
      cropUnitX = 2;
      cropUnitY = 2 - frameMbsOnly;
    }
    width -= (cropLeft + cropRight) * cropUnitX;
    height -= (cropTop + cropBottom) * cropUnitY;
  }
  result.width = width;
  result.height = height;
  return result;
}

export class AvcConfigInfo {
  width: number = 0;
  height: number = 0;
  sps: Uint8Array = new Uint8Array(0);
  pps: Uint8Array = new Uint8Array(0);
}

export function parseAvcC(avcC: Uint8Array): AvcConfigInfo {
  const info = new AvcConfigInfo();
  if (avcC.length < 7) {
    return info;
  }
  const numSps = avcC[5] & 0x1F;
  let pos = 6;
  if (numSps > 0 && pos + 2 <= avcC.length) {
    const spsLen = be16(avcC, pos);
    pos += 2;
    if (pos + spsLen <= avcC.length) {
      info.sps = avcC.slice(pos, pos + spsLen);
      pos += spsLen;
    }
  }
  if (pos < avcC.length) {
    const numPps = avcC[pos];
    pos += 1;
    if (numPps > 0 && pos + 2 <= avcC.length) {
      const ppsLen = be16(avcC, pos);
      pos += 2;
      if (pos + ppsLen <= avcC.length) {
        info.pps = avcC.slice(pos, pos + ppsLen);
      }
    }
  }
  if (info.sps.length > 0) {
    try {
      const dims = parseSpsDimensions(info.sps);
      info.width = dims.width;
      info.height = dims.height;
    } catch (error) {
      // 尺寸解析失败时保持 0，后续按源信息兜底
    }
  }
  return info;
}

export function buildAvcC(sps: Uint8Array, pps: Uint8Array): Uint8Array {
  const builder = new ByteBuilder();
  builder.u8(1);
  builder.u8(sps.length > 1 ? sps[1] : 0x64);
  builder.u8(sps.length > 2 ? sps[2] : 0);
  builder.u8(sps.length > 3 ? sps[3] : 0x1F);
  builder.u8(0xFF); // lengthSizeMinusOne = 3
  builder.u8(0xE1); // 1 个 SPS
  builder.u16(sps.length);
  builder.bytes(sps);
  builder.u8(1); // 1 个 PPS
  builder.u16(pps.length);
  builder.bytes(pps);
  return builder.toUint8Array();
}

export function buildAvc1(width: number, height: number, avcC: Uint8Array): Uint8Array {
  const payload = new ByteBuilder();
  payload.zeros(6);
  payload.u16(1); // data_reference_index
  payload.u16(0);
  payload.u16(0);
  payload.zeros(12);
  payload.u16(width);
  payload.u16(height);
  payload.u32(0x00480000);
  payload.u32(0x00480000);
  payload.u32(0);
  payload.u16(1); // frame_count
  payload.zeros(32); // compressorname
  payload.u16(0x0018);
  payload.i16(-1);
  payload.box('avcC', avcC);
  return makeBox('avc1', payload.toUint8Array());
}

function descriptorLength(builder: ByteBuilder, length: number): void {
  if (length < 128) {
    builder.u8(length);
    return;
  }
  const bytes: number[] = [];
  let value = length;
  while (value > 0) {
    bytes.unshift(value & 0x7F);
    value = Math.floor(value / 128);
  }
  for (let i = 0; i < bytes.length; i++) {
    let b = bytes[i];
    if (i < bytes.length - 1) {
      b = b | 0x80;
    }
    builder.u8(b);
  }
}

function buildEsdsBox(audioSpecificConfig: Uint8Array): Uint8Array {
  const decSpecific = new ByteBuilder();
  decSpecific.u8(0x05);
  descriptorLength(decSpecific, audioSpecificConfig.length);
  decSpecific.bytes(audioSpecificConfig);

  const decConfigBody = new ByteBuilder();
  decConfigBody.u8(0x40); // AAC
  decConfigBody.u8(0x15); // streamType audio
  decConfigBody.u24(0);
  decConfigBody.u32(0);
  decConfigBody.u32(0);
  decConfigBody.bytes(decSpecific.toUint8Array());

  const decConfig = new ByteBuilder();
  decConfig.u8(0x04);
  descriptorLength(decConfig, decConfigBody.length);
  decConfig.bytes(decConfigBody.toUint8Array());

  const slConfig = new ByteBuilder();
  slConfig.u8(0x06);
  slConfig.u8(1);
  slConfig.u8(0x02);

  const esBody = new ByteBuilder();
  esBody.u16(0); // ES_ID
  esBody.u8(0); // flags
  esBody.bytes(decConfig.toUint8Array());
  esBody.bytes(slConfig.toUint8Array());

  const es = new ByteBuilder();
  es.u8(0x03);
  descriptorLength(es, esBody.length);
  es.bytes(esBody.toUint8Array());

  const payload = new ByteBuilder();
  payload.u32(0); // full box version/flags
  payload.bytes(es.toUint8Array());
  return makeBox('esds', payload.toUint8Array());
}

export function buildMp4a(sampleRate: number, channels: number, asc: Uint8Array): Uint8Array {
  const payload = new ByteBuilder();
  payload.zeros(6);
  payload.u16(1);
  payload.u32(0);
  payload.u32(0);
  payload.u16(channels);
  payload.u16(16);
  payload.u16(0);
  payload.u16(0);
  payload.u32(sampleRate * 65536);
  payload.bytes(buildEsdsBox(asc));
  return makeBox('mp4a', payload.toUint8Array());
}

export class AudioConfigInfo {
  sampleRate: number = 0;
  channels: number = 0;
  objectType: number = 2;
}

const AAC_SAMPLE_RATES: number[] = [
  96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350
];

export function parseAudioSpecificConfig(asc: Uint8Array): AudioConfigInfo {
  const info = new AudioConfigInfo();
  if (asc.length < 2) {
    return info;
  }
  const reader = new BitReader(asc);
  const objectType = reader.readBits(5);
  let sampleRate = 0;
  const freqIndex = reader.readBits(4);
  if (freqIndex < AAC_SAMPLE_RATES.length) {
    sampleRate = AAC_SAMPLE_RATES[freqIndex];
  } else if (freqIndex === 15) {
    sampleRate = reader.readBits(24);
  }
  const channelConfig = reader.readBits(4);
  info.objectType = objectType;
  info.sampleRate = sampleRate;
  info.channels = channelConfig;
  return info;
}

export function buildAudioSpecificConfig(objectType: number, freqIndex: number, channels: number): Uint8Array {
  const value = (objectType << 19) | (freqIndex << 15) | (channels << 11);
  return new Uint8Array([(value >> 16) & 0xFF, (value >> 8) & 0xFF]);
}

// ---------------- MP4 写入器 ----------------

export interface WriterTrackInit {
  handler: string;
  timescale: number;
  width: number;
  height: number;
  sampleEntry: Uint8Array;
  sampleRate: number;
  channels: number;
}

class WriterTrackState {
  handler: string;
  timescale: number;
  width: number;
  height: number;
  sampleEntry: Uint8Array;
  sampleRate: number;
  channels: number;
  sizes: number[] = [];
  offsets: number[] = [];
  dts: number[] = [];
  durations: number[] = [];
  cts: number[] = [];
  syncs: boolean[] = [];

  constructor(init: WriterTrackInit) {
    this.handler = init.handler;
    this.timescale = init.timescale;
    this.width = init.width;
    this.height = init.height;
    this.sampleEntry = init.sampleEntry;
    this.sampleRate = init.sampleRate;
    this.channels = init.channels;
  }
}

export class Mp4StreamWriter {
  private sink: RandomAccessSink;
  private tracks: WriterTrackState[] = [];
  private started: boolean = false;
  private finishedFlag: boolean = false;
  private writePos: number = 0;
  private mdatStart: number = 0;

  constructor(sink: RandomAccessSink) {
    this.sink = sink;
  }

  addTrack(init: WriterTrackInit): number {
    const state = new WriterTrackState(init);
    this.tracks.push(state);
    return this.tracks.length - 1;
  }

  private beginIfNeeded(): void {
    if (this.started) {
      return;
    }
    this.started = true;
    const ftypPayload = new ByteBuilder();
    ftypPayload.ascii('isom');
    ftypPayload.u32(0x200);
    ftypPayload.ascii('isom');
    ftypPayload.ascii('iso2');
    ftypPayload.ascii('avc1');
    ftypPayload.ascii('mp41');
    const ftyp = makeBox('ftyp', ftypPayload.toUint8Array());
    this.sink.write(ftyp);
    this.writePos += ftyp.length;
    this.mdatStart = this.writePos;
    const placeholder = new Uint8Array(16);
    placeholder[3] = 1;
    placeholder[4] = 0x6D;
    placeholder[5] = 0x64;
    placeholder[6] = 0x61;
    placeholder[7] = 0x74;
    this.sink.write(placeholder);
    this.writePos += placeholder.length;
  }

  addSample(trackIndex: number, data: Uint8Array, dts: number, duration: number,
            ctsOffset: number, isSync: boolean): void {
    this.beginIfNeeded();
    if (trackIndex < 0 || trackIndex >= this.tracks.length) {
      throw new MediaToolkitError('写入轨道不存在');
    }
    const track = this.tracks[trackIndex];
    const offset = this.writePos;
    this.sink.write(data);
    this.writePos += data.length;
    track.sizes.push(data.length);
    track.offsets.push(offset);
    track.dts.push(dts);
    track.durations.push(duration);
    track.cts.push(ctsOffset);
    track.syncs.push(isSync);
  }

  finish(): void {
    if (this.finishedFlag) {
      return;
    }
    this.finishedFlag = true;
    this.beginIfNeeded();
    const mdatSize = this.writePos - this.mdatStart;
    const sizeBuf = new Uint8Array(8);
    writeU64(sizeBuf, 0, mdatSize);
    this.sink.writeAt(this.mdatStart + 8, sizeBuf);
    const moov = this.buildMoov();
    this.sink.write(moov);
    this.writePos += moov.length;
    this.sink.close();
  }

  private trackDurationMs(track: WriterTrackState): number {
    let maxTicks = 0;
    for (let i = 0; i < track.dts.length; i++) {
      let end = track.dts[i] + track.durations[i];
      if (track.cts[i] > 0) {
        end = Math.max(end, track.dts[i] + track.cts[i] + track.durations[i]);
      }
      if (end > maxTicks) {
        maxTicks = end;
      }
    }
    return Math.round(maxTicks * 1000 / track.timescale);
  }

  private buildMoov(): Uint8Array {
    let movieDurationMs = 0;
    for (let i = 0; i < this.tracks.length; i++) {
      movieDurationMs = Math.max(movieDurationMs, this.trackDurationMs(this.tracks[i]));
    }

    const mvhdPayload = new ByteBuilder();
    mvhdPayload.u32(0); // version + flags
    mvhdPayload.u32(0);
    mvhdPayload.u32(0);
    mvhdPayload.u32(1000);
    mvhdPayload.u32(movieDurationMs);
    mvhdPayload.u32(0x00010000);
    mvhdPayload.u16(0x0100);
    mvhdPayload.zeros(2);
    mvhdPayload.zeros(8);
    const matrix = [0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000];
    for (let i = 0; i < matrix.length; i++) {
      mvhdPayload.u32(matrix[i]);
    }
    mvhdPayload.zeros(24);
    mvhdPayload.u32(this.tracks.length + 1);
    const mvhd = makeBox('mvhd', mvhdPayload.toUint8Array());

    const children: Uint8Array[] = [mvhd];
    for (let i = 0; i < this.tracks.length; i++) {
      children.push(this.buildTrak(this.tracks[i], i + 1, movieDurationMs));
    }
    return makeBox('moov', concatBytes(children));
  }

  private buildTrak(track: WriterTrackState, trackId: number, movieDurationMs: number): Uint8Array {
    const isVideo = track.handler === 'vide';
    const tkhdPayload = new ByteBuilder();
    tkhdPayload.u32(3); // version 0, flags enabled + in movie
    tkhdPayload.u32(0);
    tkhdPayload.u32(0);
    tkhdPayload.u32(trackId);
    tkhdPayload.u32(0);
    tkhdPayload.u32(movieDurationMs);
    tkhdPayload.zeros(8);
    tkhdPayload.u16(0);
    tkhdPayload.u16(0);
    tkhdPayload.u16(isVideo ? 0 : 0x0100);
    tkhdPayload.u16(0);
    const matrix = [0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000];
    for (let i = 0; i < matrix.length; i++) {
      tkhdPayload.u32(matrix[i]);
    }
    tkhdPayload.u32(isVideo ? track.width * 65536 : 0);
    tkhdPayload.u32(isVideo ? track.height * 65536 : 0);
    const tkhd = makeBox('tkhd', tkhdPayload.toUint8Array());

    let trackDurationTicks = 0;
    for (let i = 0; i < track.dts.length; i++) {
      trackDurationTicks = Math.max(trackDurationTicks, track.dts[i] + track.durations[i]);
    }

    const mdhdPayload = new ByteBuilder();
    mdhdPayload.u32(0);
    mdhdPayload.u32(0);
    mdhdPayload.u32(0);
    mdhdPayload.u32(track.timescale);
    mdhdPayload.u32(trackDurationTicks);
    mdhdPayload.u16(0x55C4); // und
    mdhdPayload.u16(0);
    const mdhd = makeBox('mdhd', mdhdPayload.toUint8Array());

    const hdlrPayload = new ByteBuilder();
    hdlrPayload.u32(0);
    hdlrPayload.u32(0);
    hdlrPayload.ascii(track.handler);
    hdlrPayload.zeros(12);
    const name = isVideo ? 'VideoHandler' : 'SoundHandler';
    hdlrPayload.ascii(name);
    hdlrPayload.u8(0);
    const hdlr = makeBox('hdlr', hdlrPayload.toUint8Array());

    let mediaHeader: Uint8Array;
    if (isVideo) {
      const vmhdPayload = new ByteBuilder();
      vmhdPayload.u32(1);
      vmhdPayload.u16(0);
      vmhdPayload.zeros(6);
      mediaHeader = makeBox('vmhd', vmhdPayload.toUint8Array());
    } else {
      const smhdPayload = new ByteBuilder();
      smhdPayload.u32(0);
      smhdPayload.u16(0);
      smhdPayload.u16(0);
      mediaHeader = makeBox('smhd', smhdPayload.toUint8Array());
    }

    const urlBox = new ByteBuilder();
    urlBox.u32(1);
    const drefPayload = new ByteBuilder();
    drefPayload.u32(0);
    drefPayload.u32(1);
    drefPayload.box('url ', urlBox.toUint8Array());
    const dinf = makeBox('dinf', makeBox('dref', drefPayload.toUint8Array()));

    const stbl = this.buildStbl(track);
    const minf = makeBox('minf', concatBytes([mediaHeader, dinf, stbl]));
    const mdia = makeBox('mdia', concatBytes([mdhd, hdlr, minf]));
    return makeBox('trak', concatBytes([tkhd, mdia]));
  }

  private buildStbl(track: WriterTrackState): Uint8Array {
    const parts: Uint8Array[] = [];

    // stsd
    const stsdPayload = new ByteBuilder();
    stsdPayload.u32(0);
    stsdPayload.u32(1);
    stsdPayload.bytes(track.sampleEntry);
    parts.push(makeBox('stsd', stsdPayload.toUint8Array()));

    // stts
    const sttsEntries: number[][] = [];
    for (let i = 0; i < track.durations.length; i++) {
      const duration = Math.max(1, Math.round(track.durations[i]));
      if (sttsEntries.length > 0 && sttsEntries[sttsEntries.length - 1][0] === duration) {
        sttsEntries[sttsEntries.length - 1][1] += 1;
      } else {
        sttsEntries.push([duration, 1]);
      }
    }
    const sttsPayload = new ByteBuilder();
    sttsPayload.u32(0);
    sttsPayload.u32(sttsEntries.length);
    for (let i = 0; i < sttsEntries.length; i++) {
      sttsPayload.u32(sttsEntries[i][1]);
      sttsPayload.u32(sttsEntries[i][0]);
    }
    parts.push(makeBox('stts', sttsPayload.toUint8Array()));

    // ctts
    let hasCts = false;
    for (let i = 0; i < track.cts.length; i++) {
      if (track.cts[i] !== 0) {
        hasCts = true;
        break;
      }
    }
    if (hasCts) {
      const cttsEntries: number[][] = [];
      for (let i = 0; i < track.cts.length; i++) {
        const value = Math.round(track.cts[i]);
        if (cttsEntries.length > 0 && cttsEntries[cttsEntries.length - 1][0] === value) {
          cttsEntries[cttsEntries.length - 1][1] += 1;
        } else {
          cttsEntries.push([value, 1]);
        }
      }
      const cttsPayload = new ByteBuilder();
      cttsPayload.u32(0x01000000); // version 1，支持负偏移
      cttsPayload.u32(cttsEntries.length);
      for (let i = 0; i < cttsEntries.length; i++) {
        cttsPayload.u32(cttsEntries[i][1]);
        cttsPayload.i32(cttsEntries[i][0]);
      }
      parts.push(makeBox('ctts', cttsPayload.toUint8Array()));
    }

    // stss
    let allSync = true;
    let syncCount = 0;
    for (let i = 0; i < track.syncs.length; i++) {
      if (track.syncs[i]) {
        syncCount += 1;
      } else {
        allSync = false;
      }
    }
    if (!allSync && syncCount > 0) {
      const stssPayload = new ByteBuilder();
      stssPayload.u32(0);
      stssPayload.u32(syncCount);
      for (let i = 0; i < track.syncs.length; i++) {
        if (track.syncs[i]) {
          stssPayload.u32(i + 1);
        }
      }
      parts.push(makeBox('stss', stssPayload.toUint8Array()));
    }

    // stsc：每个样本一个 chunk
    if (track.sizes.length > 0) {
      const stscPayload = new ByteBuilder();
      stscPayload.u32(0);
      stscPayload.u32(1);
      stscPayload.u32(1);
      stscPayload.u32(1);
      stscPayload.u32(1);
      parts.push(makeBox('stsc', stscPayload.toUint8Array()));
    }

    // stsz
    const stszPayload = new ByteBuilder();
    stszPayload.u32(0);
    stszPayload.u32(0);
    stszPayload.u32(track.sizes.length);
    for (let i = 0; i < track.sizes.length; i++) {
      stszPayload.u32(track.sizes[i]);
    }
    parts.push(makeBox('stsz', stszPayload.toUint8Array()));

    // stco / co64
    let needs64 = false;
    for (let i = 0; i < track.offsets.length; i++) {
      if (track.offsets[i] > 0xFFFFFFFF) {
        needs64 = true;
        break;
      }
    }
    if (needs64) {
      const co64Payload = new ByteBuilder();
      co64Payload.u32(0);
      co64Payload.u32(track.offsets.length);
      for (let i = 0; i < track.offsets.length; i++) {
        co64Payload.u64(track.offsets[i]);
      }
      parts.push(makeBox('co64', co64Payload.toUint8Array()));
    } else {
      const stcoPayload = new ByteBuilder();
      stcoPayload.u32(0);
      stcoPayload.u32(track.offsets.length);
      for (let i = 0; i < track.offsets.length; i++) {
        stcoPayload.u32(track.offsets[i]);
      }
      parts.push(makeBox('stco', stcoPayload.toUint8Array()));
    }

    return makeBox('stbl', concatBytes(parts));
  }
}

// ---------------- MP4 解复用 ----------------

function boxHeaderAt(bytes: Uint8Array, pos: number, end: number): number[] {
  if (pos + 8 > end) {
    return [0, 0, 0];
  }
  let size = be32(bytes, pos);
  const typeStart = pos + 4;
  let headerSize = 8;
  if (size === 1) {
    if (pos + 16 > end) {
      return [0, 0, 0];
    }
    size = be64(bytes, pos + 8);
    headerSize = 16;
  }
  return [size, headerSize, typeStart];
}

function findChildBox(bytes: Uint8Array, start: number, end: number, type: string): number[] {
  let pos = start;
  while (pos + 8 <= end) {
    const header = boxHeaderAt(bytes, pos, end);
    let size = header[0];
    const headerSize = header[1];
    if (size < headerSize || pos + size > end) {
      break;
    }
    if (size === 0) {
      size = end - pos;
    }
    if (fourcc(bytes, header[2]) === type) {
      return [pos + headerSize, pos + size];
    }
    pos += size;
  }
  return [];
}

function iterChildBoxes(bytes: Uint8Array, start: number, end: number): number[][] {
  const result: number[][] = [];
  let pos = start;
  while (pos + 8 <= end) {
    const header = boxHeaderAt(bytes, pos, end);
    let size = header[0];
    const headerSize = header[1];
    if (size < headerSize || pos + size > end) {
      break;
    }
    if (size === 0) {
      size = end - pos;
    }
    result.push([header[2], pos + headerSize, pos + size]);
    pos += size;
  }
  return result;
}

function readStsd(bytes: Uint8Array, start: number, end: number): Uint8Array {
  if (start + 8 > end) {
    return new Uint8Array(0);
  }
  const entryCount = be32(bytes, start + 4);
  if (entryCount < 1) {
    return new Uint8Array(0);
  }
  const entryStart = start + 8;
  if (entryStart + 8 > end) {
    return new Uint8Array(0);
  }
  const size = be32(bytes, entryStart);
  if (size <= 0 || entryStart + size > end) {
    return new Uint8Array(0);
  }
  return bytes.slice(entryStart, entryStart + size);
}

function parseStsz(bytes: Uint8Array, start: number, end: number): number[] {
  if (start + 12 > end) {
    return [];
  }
  const sampleSize = be32(bytes, start + 4);
  const sampleCount = be32(bytes, start + 8);
  const result: number[] = [];
  if (sampleSize !== 0) {
    for (let i = 0; i < sampleCount; i++) {
      result.push(sampleSize);
    }
    return result;
  }
  const maxCount = Math.floor((end - start - 12) / 4);
  const count = Math.min(sampleCount, maxCount);
  for (let i = 0; i < count; i++) {
    result.push(be32(bytes, start + 12 + i * 4));
  }
  return result;
}

function parseStts(bytes: Uint8Array, start: number, end: number): number[] {
  if (start + 8 > end) {
    return [];
  }
  const entryCount = be32(bytes, start + 4);
  const durations: number[] = [];
  let pos = start + 8;
  for (let i = 0; i < entryCount && pos + 8 <= end; i++) {
    const count = be32(bytes, pos);
    const delta = be32(bytes, pos + 4);
    pos += 8;
    for (let j = 0; j < count; j++) {
      durations.push(delta);
    }
  }
  return durations;
}

function parseCtts(bytes: Uint8Array, start: number, end: number): number[] {
  if (start + 8 > end) {
    return [];
  }
  const version = bytes[start];
  const entryCount = be32(bytes, start + 4);
  const offsets: number[] = [];
  let pos = start + 8;
  for (let i = 0; i < entryCount && pos + 8 <= end; i++) {
    const count = be32(bytes, pos);
    const raw = version === 1 ? be32s(bytes, pos + 4) : be32(bytes, pos + 4);
    pos += 8;
    for (let j = 0; j < count; j++) {
      offsets.push(raw);
    }
  }
  return offsets;
}

function parseStss(bytes: Uint8Array, start: number, end: number): number[] {
  if (start + 8 > end) {
    return [];
  }
  const count = be32(bytes, start + 4);
  const result: number[] = [];
  const maxCount = Math.floor((end - start - 8) / 4);
  const total = Math.min(count, maxCount);
  for (let i = 0; i < total; i++) {
    result.push(be32(bytes, start + 8 + i * 4));
  }
  return result;
}

function parseStsc(bytes: Uint8Array, start: number, end: number): number[][] {
  if (start + 8 > end) {
    return [];
  }
  const count = be32(bytes, start + 4);
  const result: number[][] = [];
  let pos = start + 8;
  for (let i = 0; i < count && pos + 12 <= end; i++) {
    result.push([be32(bytes, pos), be32(bytes, pos + 4), be32(bytes, pos + 8)]);
    pos += 12;
  }
  return result;
}

function parseChunkOffsets(bytes: Uint8Array, start: number, end: number, is64: boolean): number[] {
  if (start + 8 > end) {
    return [];
  }
  const count = be32(bytes, start + 4);
  const result: number[] = [];
  if (is64) {
    let pos = start + 8;
    for (let i = 0; i < count && pos + 8 <= end; i++) {
      result.push(be64(bytes, pos));
      pos += 8;
    }
  } else {
    let pos = start + 8;
    for (let i = 0; i < count && pos + 4 <= end; i++) {
      result.push(be32(bytes, pos));
      pos += 4;
    }
  }
  return result;
}

function parseTrak(bytes: Uint8Array, trakStart: number, trakEnd: number): TrackRecord | null {
  let handler = '';
  let timescale = 0;
  let trackDuration = 0;
  let width = 0;
  let height = 0;
  const mdiaRange = findChildBox(bytes, trakStart, trakEnd, 'mdia');
  if (mdiaRange.length === 0) {
    return null;
  }
  const mdhdRange = findChildBox(bytes, mdiaRange[0], mdiaRange[1], 'mdhd');
  if (mdhdRange.length > 0) {
    const start = mdhdRange[0];
    const version = bytes[start];
    if (version === 1) {
      timescale = be32(bytes, start + 4 + 16);
      trackDuration = be64(bytes, start + 4 + 20);
    } else {
      timescale = be32(bytes, start + 4 + 8);
      trackDuration = be32(bytes, start + 4 + 12);
    }
  }
  const hdlrRange = findChildBox(bytes, mdiaRange[0], mdiaRange[1], 'hdlr');
  if (hdlrRange.length > 0) {
    handler = fourcc(bytes, hdlrRange[0] + 8);
  }
  const minfRange = findChildBox(bytes, mdiaRange[0], mdiaRange[1], 'minf');
  if (minfRange.length === 0) {
    return null;
  }
  const stblRange = findChildBox(bytes, minfRange[0], minfRange[1], 'stbl');
  if (stblRange.length === 0) {
    return null;
  }
  const stblStart = stblRange[0];
  const stblEnd = stblRange[1];

  const stsdRange = findChildBox(bytes, stblStart, stblEnd, 'stsd');
  const sampleEntry = stsdRange.length > 0 ? readStsd(bytes, stsdRange[0], stsdRange[1]) : new Uint8Array(0);
  let codec = 'other';
  let sampleRate = 0;
  let channels = 0;
  if (sampleEntry.length >= 8) {
    const format = fourcc(sampleEntry, 4);
    if (format === 'avc1' || format === 'avc3') {
      codec = 'avc';
      if (sampleEntry.length >= 36) {
        width = be16(sampleEntry, 32);
        height = be16(sampleEntry, 34);
      }
    } else if (format === 'mp4a') {
      codec = 'aac';
      if (sampleEntry.length >= 36) {
        channels = be16(sampleEntry, 24);
        sampleRate = be32(sampleEntry, 32) >>> 16;
      }
    } else if (format === 'hvc1' || format === 'hev1') {
      codec = 'hevc';
      if (sampleEntry.length >= 36) {
        width = be16(sampleEntry, 32);
        height = be16(sampleEntry, 34);
      }
    }
  }
  const sizesRange = findChildBox(bytes, stblStart, stblEnd, 'stsz');
  const timesRange = findChildBox(bytes, stblStart, stblEnd, 'stts');
  const cttsRange = findChildBox(bytes, stblStart, stblEnd, 'ctts');
  const stssRange = findChildBox(bytes, stblStart, stblEnd, 'stss');
  const stscRange = findChildBox(bytes, stblStart, stblEnd, 'stsc');
  const stcoRange = findChildBox(bytes, stblStart, stblEnd, 'stco');
  const co64Range = findChildBox(bytes, stblStart, stblEnd, 'co64');
  if (sizesRange.length === 0 || timesRange.length === 0 || stscRange.length === 0 ||
    (stcoRange.length === 0 && co64Range.length === 0)) {
    return null;
  }
  const sizes = parseStsz(bytes, sizesRange[0], sizesRange[1]);
  const durations = parseStts(bytes, timesRange[0], timesRange[1]);
  const ctts = cttsRange.length > 0 ? parseCtts(bytes, cttsRange[0], cttsRange[1]) : [];
  const stss = stssRange.length > 0 ? parseStss(bytes, stssRange[0], stssRange[1]) : [];
  const stsc = parseStsc(bytes, stscRange[0], stscRange[1]);
  const chunkOffsets = stcoRange.length > 0
    ? parseChunkOffsets(bytes, stcoRange[0], stcoRange[1], false)
    : parseChunkOffsets(bytes, co64Range[0], co64Range[1], true);
  const syncSet = new Set<number>();
  for (let i = 0; i < stss.length; i++) {
    syncSet.add(stss[i]);
  }
  const hasStss = stssRange.length > 0 && stss.length > 0;

  const samples: SampleRecord[] = [];
  let sampleIndex = 0;
  let dts = 0;
  for (let chunk = 0; chunk < chunkOffsets.length; chunk++) {
    const chunkNumber = chunk + 1;
    let samplesPerChunk = 0;
    for (let i = 0; i < stsc.length; i++) {
      if (stsc[i][0] <= chunkNumber) {
        samplesPerChunk = stsc[i][1];
      } else {
        break;
      }
    }
    let offset = chunkOffsets[chunk];
    for (let s = 0; s < samplesPerChunk; s++) {
      if (sampleIndex >= sizes.length) {
        break;
      }
      const size = sizes[sampleIndex];
      const duration = sampleIndex < durations.length ? durations[sampleIndex] : (durations.length > 0 ? durations[durations.length - 1] : 0);
      const ctsOffset = sampleIndex < ctts.length ? ctts[sampleIndex] : 0;
      const isSync = hasStss ? syncSet.has(sampleIndex + 1) : true;
      samples.push({
        offset: offset,
        size: size,
        dts: dts,
        duration: duration,
        ctsOffset: ctsOffset,
        isSync: isSync
      });
      offset += size;
      dts += duration;
      sampleIndex += 1;
    }
  }
  if (samples.length === 0) {
    return null;
  }
  return {
    handler: handler,
    timescale: timescale > 0 ? timescale : 1000,
    width: width,
    height: height,
    sampleEntry: sampleEntry,
    codec: codec,
    sampleRate: sampleRate,
    channels: channels,
    samples: samples
  };
}

function locateTopLevelBox(reader: RandomAccessReader, type: string): number[] {
  let offset = 0;
  const head = new Uint8Array(16);
  while (offset + 8 <= reader.size) {
    const len = Math.min(16, reader.size - offset);
    const chunk = reader.read(offset, len);
    if (chunk.length < 8) {
      break;
    }
    let size = be32(chunk, 0);
    let headerSize = 8;
    if (size === 1) {
      if (chunk.length < 16) {
        break;
      }
      size = be64(chunk, 8);
      headerSize = 16;
    } else if (size === 0) {
      size = reader.size - offset;
    }
    if (size < headerSize) {
      break;
    }
    if (fourcc(chunk, 4) === type) {
      return [offset + headerSize, size - headerSize];
    }
    offset += size;
  }
  return [];
}

export function parseMp4(reader: RandomAccessReader): Mp4ParseResult {
  const moovRange = locateTopLevelBox(reader, 'moov');
  if (moovRange.length === 0) {
    throw new MediaToolkitError('不是有效的 MP4 文件（缺少 moov）');
  }
  if (moovRange[1] > 128 * 1024 * 1024) {
    throw new MediaToolkitError('MP4 索引过大');
  }
  const moov = reader.read(moovRange[0], moovRange[1]);
  const tracks: TrackRecord[] = [];
  const children = iterChildBoxes(moov, 0, moov.length);
  for (let i = 0; i < children.length; i++) {
    if (fourcc(moov, children[i][0]) === 'trak') {
      const track = parseTrak(moov, children[i][1], children[i][2]);
      if (track !== null) {
        tracks.push(track);
      }
    }
  }
  let width = 0;
  let height = 0;
  let durationMs = 0;
  let hasVideo = false;
  let hasAudio = false;
  for (let i = 0; i < tracks.length; i++) {
    const track = tracks[i];
    if (track.handler === 'vide') {
      hasVideo = true;
      if (width === 0) {
        width = track.width;
        height = track.height;
      }
    } else if (track.handler === 'soun') {
      hasAudio = true;
    }
    const last = track.samples[track.samples.length - 1];
    const endTicks = last.dts + last.duration;
    const ms = Math.round(endTicks * 1000 / track.timescale);
    if (ms > durationMs) {
      durationMs = ms;
    }
  }
  return {
    tracks: tracks,
    info: {
      durationMs: durationMs,
      width: width,
      height: height,
      hasVideo: hasVideo,
      hasAudio: hasAudio
    }
  };
}

export function detectContainer(reader: RandomAccessReader): string {
  const head = reader.read(0, Math.min(512, reader.size));
  if (head.length >= 12 && fourcc(head, 4) === 'ftyp') {
    return 'mp4';
  }
  if (head.length >= 4 && head[0] === 0x46 && head[1] === 0x4C && head[2] === 0x56) {
    return 'flv';
  }
  if (head.length >= 188 && head[0] === 0x47 && head[188] === 0x47) {
    return 'ts';
  }
  if (head.length >= 4 && head[0] === 0x47) {
    return 'ts';
  }
  return 'unknown';
}

// ---------------- MP4 裁剪 / 音轨提取 ----------------

class TrimPlanTrack {
  sourceIndex: number = 0;
  samples: SampleRecord[] = [];
  startOffsetTicks: number = 0;
}

export function trimMp4(reader: RandomAccessReader, sink: RandomAccessSink,
                        startMs: number, endMs: number): TrimInfo {
  const parsed = parseMp4(reader);
  if (parsed.tracks.length === 0) {
    throw new MediaToolkitError('MP4 中没有可用轨道');
  }
  let videoIndex = -1;
  for (let i = 0; i < parsed.tracks.length; i++) {
    if (parsed.tracks[i].handler === 'vide' && videoIndex < 0) {
      videoIndex = i;
    }
  }
  if (videoIndex < 0) {
    throw new MediaToolkitError('源视频没有视频轨道');
  }
  const videoTrack = parsed.tracks[videoIndex];
  const sourceDurationMs = parsed.info.durationMs;
  const safeStartMs = Math.max(0, Math.min(startMs, Math.max(0, sourceDurationMs - 1)));
  const safeEndMs = Math.max(safeStartMs + 1, Math.min(endMs, sourceDurationMs > 0 ? sourceDurationMs : endMs));

  // 视频对齐到 start 之前最近的关键帧
  const startTicksVideo = Math.round(safeStartMs * videoTrack.timescale / 1000);
  const endTicksVideo = Math.round(safeEndMs * videoTrack.timescale / 1000);
  let syncIndex = -1;
  for (let i = 0; i < videoTrack.samples.length; i++) {
    if (videoTrack.samples[i].isSync && videoTrack.samples[i].dts <= startTicksVideo) {
      syncIndex = i;
    } else if (videoTrack.samples[i].dts > startTicksVideo) {
      break;
    }
  }
  if (syncIndex < 0) {
    for (let i = 0; i < videoTrack.samples.length; i++) {
      if (videoTrack.samples[i].isSync) {
        syncIndex = i;
        break;
      }
    }
  }
  if (syncIndex < 0) {
    syncIndex = 0;
  }
  const actualStartTicksVideo = videoTrack.samples[syncIndex].dts;
  const actualStartMs = Math.floor(actualStartTicksVideo * 1000 / videoTrack.timescale);
  const clipDurationMs = Math.max(1, safeEndMs - actualStartMs);

  const writer = new Mp4StreamWriter(sink);
  const outTrackIndexes: number[] = [];
  const planTracks: TrimPlanTrack[] = [];

  for (let t = 0; t < parsed.tracks.length; t++) {
    const track = parsed.tracks[t];
    if (track.handler !== 'vide' && track.handler !== 'soun') {
      continue;
    }
    const startTicks = Math.round(actualStartMs * track.timescale / 1000);
    const endTicks = Math.round((actualStartMs + clipDurationMs) * track.timescale / 1000);
    const selected: SampleRecord[] = [];
    for (let i = 0; i < track.samples.length; i++) {
      const sample = track.samples[i];
      if (t === videoIndex && i < syncIndex) {
        continue;
      }
      const sampleStart = sample.dts;
      const sampleEnd = sample.dts + sample.duration;
      if (sampleStart >= endTicks) {
        break;
      }
      if (sampleEnd <= startTicks) {
        continue;
      }
      let newDts = sampleStart - startTicks;
      let newDuration = sample.duration;
      if (newDts < 0) {
        newDuration = sampleEnd - startTicks;
        newDts = 0;
      }
      if (t === videoIndex) {
        // 视频裁剪末端，避免超出目标时长过多
        if (sampleStart + newDuration > endTicks) {
          newDuration = Math.max(1, endTicks - sampleStart);
        }
      }
      if (newDuration <= 0) {
        continue;
      }
      selected.push({
        offset: sample.offset,
        size: sample.size,
        dts: newDts,
        duration: newDuration,
        ctsOffset: sample.ctsOffset,
        isSync: sample.isSync
      });
    }
    if (selected.length === 0) {
      continue;
    }
    const writerIndex = writer.addTrack({
      handler: track.handler,
      timescale: track.timescale,
      width: track.width,
      height: track.height,
      sampleEntry: track.sampleEntry,
      sampleRate: track.sampleRate,
      channels: track.channels
    });
    outTrackIndexes.push(writerIndex);
    planTracks.push({
      sourceIndex: t,
      samples: selected,
      startOffsetTicks: 0
    });
  }

  for (let p = 0; p < planTracks.length; p++) {
    const plan = planTracks[p];
    const writerIndex = outTrackIndexes[p];
    for (let i = 0; i < plan.samples.length; i++) {
      const sample = plan.samples[i];
      const data = reader.read(sample.offset, sample.size);
      writer.addSample(writerIndex, data, sample.dts, sample.duration, sample.ctsOffset, sample.isSync);
    }
  }
  writer.finish();
  return {
    actualStartMs: actualStartMs,
    durationMs: clipDurationMs
  };
}

export function probeMp4(reader: RandomAccessReader): MediaInfo {
  return parseMp4(reader).info;
}

export function extractAudioFromMp4(reader: RandomAccessReader, sink: RandomAccessSink): boolean {
  const parsed = parseMp4(reader);
  let audioTrack: TrackRecord | null = null;
  for (let i = 0; i < parsed.tracks.length; i++) {
    const track = parsed.tracks[i];
    if (track.handler === 'soun' && track.codec === 'aac') {
      audioTrack = track;
      break;
    }
  }
  if (audioTrack === null) {
    return false;
  }
  const writer = new Mp4StreamWriter(sink);
  const writerIndex = writer.addTrack({
    handler: 'soun',
    timescale: audioTrack.timescale,
    width: 0,
    height: 0,
    sampleEntry: audioTrack.sampleEntry,
    sampleRate: audioTrack.sampleRate,
    channels: audioTrack.channels
  });
  for (let i = 0; i < audioTrack.samples.length; i++) {
    const sample = audioTrack.samples[i];
    const data = reader.read(sample.offset, sample.size);
    writer.addSample(writerIndex, data, sample.dts, sample.duration, sample.ctsOffset, true);
  }
  writer.finish();
  return true;
}

// ---------------- 顺序读取缓冲 ----------------

class SequentialReader {
  private reader: RandomAccessReader;
  private pos: number = 0;
  private buf: Uint8Array = new Uint8Array(0);
  private bufStart: number = 0;
  private bufLen: number = 0;

  constructor(reader: RandomAccessReader) {
    this.reader = reader;
  }

  get position(): number {
    return this.pos;
  }

  get size(): number {
    return this.reader.size;
  }

  private refill(need: number): void {
    if (this.pos >= this.bufStart && this.pos < this.bufStart + this.bufLen &&
      this.pos + need <= this.bufStart + this.bufLen) {
      return;
    }
    const chunkSize = Math.max(need, 256 * 1024);
    const remaining = this.reader.size - this.pos;
    const len = Math.min(chunkSize, remaining);
    this.buf = this.reader.read(this.pos, len);
    this.bufStart = this.pos;
    this.bufLen = this.buf.length;
  }

  eof(): boolean {
    return this.pos >= this.reader.size;
  }

  readBytes(count: number): Uint8Array {
    if (count <= 0) {
      return new Uint8Array(0);
    }
    if (this.pos + count > this.reader.size) {
      count = this.reader.size - this.pos;
    }
    if (count <= 0) {
      return new Uint8Array(0);
    }
    this.refill(count);
    if (this.pos + count <= this.bufStart + this.bufLen) {
      const start = this.pos - this.bufStart;
      const view = this.buf.subarray(start, start + count);
      this.pos += count;
      return view;
    }
    // 跨越缓冲边界：分段拼接
    const out = new Uint8Array(count);
    let filled = 0;
    while (filled < count) {
      this.refill(count - filled);
      const available = this.bufStart + this.bufLen - this.pos;
      const take = Math.min(available, count - filled);
      if (take <= 0) {
        break;
      }
      const start = this.pos - this.bufStart;
      out.set(this.buf.subarray(start, start + take), filled);
      this.pos += take;
      filled += take;
    }
    return filled === count ? out : out.slice(0, filled);
  }

  readExactly(count: number): Uint8Array {
    const data = this.readBytes(count);
    if (data.length < count) {
      throw new MediaToolkitError('文件提前结束');
    }
    return data;
  }

  skip(count: number): void {
    this.pos = Math.min(this.reader.size, this.pos + count);
  }
}

// ---------------- FLV → MP4 ----------------

class PendingSample {
  data: Uint8Array = new Uint8Array(0);
  dts: number = 0;
  ctsOffset: number = 0;
  isSync: boolean = false;
  hasValue: boolean = false;
}

export function convertFlvToMp4(reader: RandomAccessReader, sink: RandomAccessSink): MediaInfo {
  const seq = new SequentialReader(reader);
  const header = seq.readBytes(9);
  if (header.length < 9 || header[0] !== 0x46 || header[1] !== 0x4C || header[2] !== 0x56) {
    throw new MediaToolkitError('不是有效的 FLV 文件');
  }
  const dataOffset = be32(header, 5);
  if (dataOffset > seq.position) {
    seq.skip(dataOffset - seq.position);
  } else if (dataOffset < seq.position) {
    seq.skip(Math.max(0, dataOffset - seq.position));
  }
  seq.skip(4); // PreviousTagSize0

  const writer = new Mp4StreamWriter(sink);
  let videoTrackIndex = -1;
  let audioTrackIndex = -1;
  let avcConfig: Uint8Array = new Uint8Array(0);
  let audioConfig: Uint8Array = new Uint8Array(0);
  let width = 0;
  let height = 0;
  let sampleRate = 0;
  let channels = 0;
  const pendingVideo = new PendingSample();
  const pendingAudio = new PendingSample();
  let lastVideoEndMs = 0;
  let lastAudioEndMs = 0;
  let lastVideoDuration = 33;
  let lastAudioDuration = 23;
  let flvVideoStartMs = -1;
  let flvAudioStartMs = -1;

  const flushVideo = (durationMs: number): void => {
    if (!pendingVideo.hasValue || videoTrackIndex < 0) {
      return;
    }
    const dur = Math.max(1, Math.round(durationMs));
    if (flvVideoStartMs < 0) {
      flvVideoStartMs = pendingVideo.dts;
    }
    writer.addSample(videoTrackIndex, pendingVideo.data, pendingVideo.dts, dur,
      pendingVideo.ctsOffset, pendingVideo.isSync);
    const endMs = pendingVideo.dts + dur - flvVideoStartMs;
    if (endMs > lastVideoEndMs) {
      lastVideoEndMs = endMs;
    }
    lastVideoDuration = dur;
    pendingVideo.hasValue = false;
  };

  const flushAudio = (durationMs: number): void => {
    if (!pendingAudio.hasValue || audioTrackIndex < 0) {
      return;
    }
    const dur = Math.max(1, Math.round(durationMs));
    if (flvAudioStartMs < 0) {
      flvAudioStartMs = pendingAudio.dts;
    }
    writer.addSample(audioTrackIndex, pendingAudio.data, pendingAudio.dts, dur, 0, true);
    const endMs = pendingAudio.dts + dur - flvAudioStartMs;
    if (endMs > lastAudioEndMs) {
      lastAudioEndMs = endMs;
    }
    lastAudioDuration = dur;
    pendingAudio.hasValue = false;
  };

  while (true) {
    if (seq.position + 11 > seq.size) {
      break;
    }
    const tagHeader = seq.readBytes(11);
    if (tagHeader.length < 11) {
      break;
    }
    const tagType = tagHeader[0];
    const dataSize = (tagHeader[1] << 16) | (tagHeader[2] << 8) | tagHeader[3];
    const timestamp = (tagHeader[4] << 16) | (tagHeader[5] << 8) | tagHeader[6] +
      (tagHeader[7] * 16777216);
    if (seq.position + dataSize + 4 > seq.size) {
      break;
    }
    if (tagType === 9 && dataSize >= 5) {
      const data = seq.readExactly(dataSize);
      const first = data[0];
      const frameType = (first >> 4) & 0x0F;
      const codecId = first & 0x0F;
      const packetType = data[1];
      if (codecId === 7) {
        if (packetType === 0) {
          const config = data.slice(5);
          if (config.length > 7) {
            avcConfig = config;
            const info = parseAvcC(avcConfig);
            if (info.width > 0) {
              width = info.width;
            }
            if (info.height > 0) {
              height = info.height;
            }
            if (videoTrackIndex < 0) {
              videoTrackIndex = writer.addTrack({
                handler: 'vide',
                timescale: 1000,
                width: width,
                height: height,
                sampleEntry: buildAvc1(width, height, avcConfig),
                sampleRate: 0,
                channels: 0
              });
            }
          }
        } else if (packetType === 1 && avcConfig.length > 0) {
          const ctsRaw = (data[2] << 16) | (data[3] << 8) | data[4];
          const cts = ctsRaw >= 0x800000 ? ctsRaw - 0x1000000 : ctsRaw;
          if (pendingVideo.hasValue) {
            flushVideo(timestamp - pendingVideo.dts);
          }
          pendingVideo.data = data.slice(5);
          pendingVideo.dts = timestamp;
          pendingVideo.ctsOffset = cts;
          pendingVideo.isSync = frameType === 1;
          pendingVideo.hasValue = true;
        }
      }
    } else if (tagType === 8 && dataSize >= 2) {
      const data = seq.readExactly(dataSize);
      const soundFormat = (data[0] >> 4) & 0x0F;
      if (soundFormat === 10) {
        const packetType = data[1];
        if (packetType === 0 && data.length > 2) {
          audioConfig = data.slice(2);
          const info = parseAudioSpecificConfig(audioConfig);
          sampleRate = info.sampleRate;
          channels = info.channels;
          if (sampleRate > 0 && audioTrackIndex < 0) {
            audioTrackIndex = writer.addTrack({
              handler: 'soun',
              timescale: 1000,
              width: 0,
              height: 0,
              sampleEntry: buildMp4a(sampleRate, channels, audioConfig),
              sampleRate: sampleRate,
              channels: channels
            });
          }
        } else if (packetType === 1 && audioTrackIndex >= 0) {
          if (pendingAudio.hasValue) {
            flushAudio(timestamp - pendingAudio.dts);
          }
          pendingAudio.data = data.slice(2);
          pendingAudio.dts = timestamp;
          pendingAudio.ctsOffset = 0;
          pendingAudio.isSync = true;
          pendingAudio.hasValue = true;
        }
      }
    } else {
      seq.skip(dataSize);
    }
    seq.skip(4); // PreviousTagSize
  }
  flushVideo(pendingVideo.hasValue ? pendingVideo.dts + lastVideoDuration - pendingVideo.dts : 33);
  if (pendingVideo.hasValue) {
    // flushVideo 已清空；保证末尾至少一个采样
  }
  flushAudio(pendingAudio.hasValue ? lastAudioDuration : 23);
  writer.finish();
  let durationMs = Math.max(lastVideoEndMs, lastAudioEndMs);
  if (durationMs <= 0) {
    durationMs = 1;
  }
  return {
    durationMs: durationMs,
    width: width,
    height: height,
    hasVideo: videoTrackIndex >= 0,
    hasAudio: audioTrackIndex >= 0
  };
}

// ---------------- MPEG-TS → MP4 ----------------

class TsPesBuffer {
  pid: number = 0;
  kind: string = ''; // video / audio
  chunks: Uint8Array[] = [];
  total: number = 0;

  append(data: Uint8Array): void {
    if (data.length === 0) {
      return;
    }
    this.chunks.push(data);
    this.total += data.length;
  }

  take(): Uint8Array {
    const out = new Uint8Array(this.total);
    let offset = 0;
    for (let i = 0; i < this.chunks.length; i++) {
      out.set(this.chunks[i], offset);
      offset += this.chunks[i].length;
    }
    this.chunks = [];
    this.total = 0;
    return out;
  }

  reset(): void {
    this.chunks = [];
    this.total = 0;
  }
}

export function convertTsToMp4(reader: RandomAccessReader, sink: RandomAccessSink): MediaInfo {
  const seq = new SequentialReader(reader);
  const writer = new Mp4StreamWriter(sink);
  let pmtPid = -1;
  let videoPid = -1;
  let audioPid = -1;
  let videoTrackIndex = -1;
  let audioTrackIndex = -1;
  let sps: Uint8Array = new Uint8Array(0);
  let pps: Uint8Array = new Uint8Array(0);
  let width = 0;
  let height = 0;
  let audioSampleRate = 0;
  let audioChannels = 0;
  let audioAsc: Uint8Array = new Uint8Array(0);

  const videoPes = new TsPesBuffer();
  const audioPes = new TsPesBuffer();
  const pendingVideo = new PendingSample();
  let lastVideoEndMs = 0;
  let lastVideoDuration = 33;
  let audioNextDtsTicks = 0;
  let audioStartDtsTicks = -1;
  let audioEndMs = 0;
  let tsVideoStartMs = -1;

  const flushVideo = (durationMs: number): void => {
    if (!pendingVideo.hasValue || videoTrackIndex < 0) {
      return;
    }
    const dur = Math.max(1, Math.round(durationMs));
    if (tsVideoStartMs < 0) {
      tsVideoStartMs = pendingVideo.dts;
    }
    writer.addSample(videoTrackIndex, pendingVideo.data, pendingVideo.dts, dur,
      pendingVideo.ctsOffset, pendingVideo.isSync);
    const endMs = pendingVideo.dts + dur - tsVideoStartMs;
    if (endMs > lastVideoEndMs) {
      lastVideoEndMs = endMs;
    }
    lastVideoDuration = dur;
    pendingVideo.hasValue = false;
  };

  const readTimestamp = (data: Uint8Array, offset: number): number => {
    const b0 = data[offset];
    const b1 = data[offset + 1];
    const b2 = data[offset + 2];
    const b3 = data[offset + 3];
    const b4 = data[offset + 4];
    const hi = ((b0 >> 1) & 0x07) * 1073741824; // 3bit << 30
    const mid = (((b1 << 22) | ((b2 >> 1) << 15) | (b3 << 7) | (b4 >> 1)) >>> 0);
    return hi + mid; // 90kHz ticks
  };

  const findStartCode = (data: Uint8Array, from: number): number => {
    for (let i = from; i + 3 <= data.length; i++) {
      if (data[i] === 0 && data[i + 1] === 0) {
        if (data[i + 2] === 1) {
          return i;
        }
        if (data[i + 2] === 0 && i + 3 < data.length && data[i + 3] === 1) {
          return i;
        }
      }
    }
    return -1;
  };

  const processVideoPes = (pes: Uint8Array): void => {
    if (pes.length < 9) {
      return;
    }
    const ptsDtsFlags = (pes[7] >> 6) & 0x03;
    const headerLen = pes[8];
    const payloadStart = 9 + headerLen;
    if (payloadStart >= pes.length) {
      return;
    }
    let ptsMs = 0;
    let dtsMs = 0;
    if (ptsDtsFlags === 2 || ptsDtsFlags === 3) {
      ptsMs = readTimestamp(pes, 9) / 90;
      dtsMs = ptsDtsFlags === 3 ? readTimestamp(pes, 14) / 90 : ptsMs;
    }
    const payload = pes.subarray(payloadStart);

    // 拆分 Annex B NAL 单元，转换为 4 字节长度前缀
    const nalUnits: Uint8Array[] = [];
    let hasIdr = false;
    let hasVcl = false;
    let pendingNalStart = -1;
    let i = 0;
    while (i < payload.length) {
      const sc = findStartCode(payload, i);
      if (sc < 0) {
        break;
      }
      const startCodeBytes = (payload[sc + 2] === 1) ? 3 : 4;
      const nalStart = sc + startCodeBytes;
      if (pendingNalStart >= 0) {
        const nalEnd = sc;
        if (nalEnd > pendingNalStart) {
          const nal = payload.subarray(pendingNalStart, nalEnd);
          const type = nal[0] & 0x1F;
          if (type === 7) {
            sps = nal.slice();
          } else if (type === 8) {
            pps = nal.slice();
          } else if (type !== 9) {
            nalUnits.push(nal.slice());
            if (type === 5) {
              hasIdr = true;
            }
            if (type >= 1 && type <= 5) {
              hasVcl = true;
            }
          }
        }
      }
      pendingNalStart = nalStart;
      i = nalStart;
    }
    if (pendingNalStart >= 0 && pendingNalStart < payload.length) {
      const nal = payload.subarray(pendingNalStart);
      const type = nal[0] & 0x1F;
      if (type === 7) {
        sps = nal.slice();
      } else if (type === 8) {
        pps = nal.slice();
      } else if (type !== 9) {
        nalUnits.push(nal.slice());
        if (type === 5) {
          hasIdr = true;
        }
        if (type >= 1 && type <= 5) {
          hasVcl = true;
        }
      }
    }

    if (!hasVcl || sps.length === 0 || pps.length === 0) {
      // SPS/PPS 收集阶段，或非 VCL 包
      if (videoTrackIndex < 0 && sps.length > 0 && pps.length > 0) {
        const dims = parseSpsDimensions(sps);
        if (dims.width > 0) {
          width = dims.width;
          height = dims.height;
        }
        const avcC = buildAvcC(sps, pps);
        videoTrackIndex = writer.addTrack({
          handler: 'vide',
          timescale: 1000,
          width: width,
          height: height,
          sampleEntry: buildAvc1(width, height, avcC),
          sampleRate: 0,
          channels: 0
        });
      }
      return;
    }
    if (videoTrackIndex < 0) {
      const dims = parseSpsDimensions(sps);
      if (dims.width > 0) {
        width = dims.width;
        height = dims.height;
      }
      const avcC = buildAvcC(sps, pps);
      videoTrackIndex = writer.addTrack({
        handler: 'vide',
        timescale: 1000,
        width: width,
        height: height,
        sampleEntry: buildAvc1(width, height, avcC),
        sampleRate: 0,
        channels: 0
      });
    }
    // 拼接为 AVCC 样本（4 字节长度前缀）
    let totalSize = 0;
    for (let n = 0; n < nalUnits.length; n++) {
      totalSize += 4 + nalUnits[n].length;
    }
    const sampleData = new Uint8Array(totalSize);
    let sampleOffset = 0;
    for (let n = 0; n < nalUnits.length; n++) {
      const nal = nalUnits[n];
      writeU32(sampleData, sampleOffset, nal.length);
      sampleOffset += 4;
      sampleData.set(nal, sampleOffset);
      sampleOffset += nal.length;
    }
    if (pendingVideo.hasValue) {
      flushVideo(dtsMs - pendingVideo.dts);
    }
    pendingVideo.data = sampleData;
    pendingVideo.dts = dtsMs;
    pendingVideo.ctsOffset = ptsMs - dtsMs;
    pendingVideo.isSync = hasIdr;
    pendingVideo.hasValue = true;
  };

  const processAudioPes = (pes: Uint8Array): void => {
    if (pes.length < 9) {
      return;
    }
    const ptsDtsFlags = (pes[7] >> 6) & 0x03;
    const headerLen = pes[8];
    const payloadStart = 9 + headerLen;
    if (payloadStart >= pes.length) {
      return;
    }
    const ptsMs = (ptsDtsFlags === 2 || ptsDtsFlags === 3) ? readTimestamp(pes, 9) / 90 : 0;
    const payload = pes.subarray(payloadStart);
    let offset = 0;
    while (offset + 7 <= payload.length) {
      if (payload[offset] !== 0xFF || (payload[offset + 1] & 0xF0) !== 0xF0) {
        break;
      }
      const protectionAbsent = payload[offset + 1] & 0x01;
      const profile = (payload[offset + 2] >> 6) & 0x03;
      const objectType = profile + 1;
      const freqIndex = (payload[offset + 2] >> 2) & 0x0F;
      const channelConfig = ((payload[offset + 2] & 0x01) << 2) | ((payload[offset + 3] >> 6) & 0x03);
      const frameLength = ((payload[offset + 3] & 0x03) << 11) |
        (payload[offset + 4] << 3) | ((payload[offset + 5] >> 5) & 0x07);
      const headerSize = protectionAbsent === 1 ? 7 : 9;
      if (frameLength < headerSize || offset + frameLength > payload.length) {
        break;
      }
      if (freqIndex >= AAC_SAMPLE_RATES.length) {
        break;
      }
      const sampleRate = AAC_SAMPLE_RATES[freqIndex];
      if (audioTrackIndex < 0) {
        audioSampleRate = sampleRate;
        audioChannels = channelConfig;
        audioAsc = buildAudioSpecificConfig(objectType, freqIndex, channelConfig);
        audioTrackIndex = writer.addTrack({
          handler: 'soun',
          timescale: sampleRate,
          width: 0,
          height: 0,
          sampleEntry: buildMp4a(sampleRate, channelConfig, audioAsc),
          sampleRate: sampleRate,
          channels: channelConfig
        });
      }
      const raw = payload.slice(offset + headerSize, offset + frameLength);
      const ptsTicks = Math.round(ptsMs * audioSampleRate / 1000);
      let dtsTicks = ptsTicks;
      if (dtsTicks < audioNextDtsTicks) {
        dtsTicks = audioNextDtsTicks;
      }
      writer.addSample(audioTrackIndex, raw, dtsTicks, 1024, 0, true);
      if (audioStartDtsTicks < 0) {
        audioStartDtsTicks = dtsTicks;
      }
      audioNextDtsTicks = dtsTicks + 1024;
      offset += frameLength;
    }
    if (audioSampleRate > 0 && audioStartDtsTicks >= 0) {
      const endMs = (audioNextDtsTicks - audioStartDtsTicks) * 1000 / audioSampleRate;
      if (endMs > audioEndMs) {
        audioEndMs = endMs;
      }
    }
  };

  const flushPes = (pid: number): void => {
    if (pid === videoPid && videoPes.total > 0) {
      const data = videoPes.take();
      processVideoPes(data);
    } else if (pid === audioPid && audioPes.total > 0) {
      const data = audioPes.take();
      processAudioPes(data);
    }
  };

  const parsePat = (section: Uint8Array): void => {
    if (section.length < 8 || section[0] !== 0x00) {
      return;
    }
    const sectionLength = ((section[1] & 0x0F) << 8) | section[2];
    const end = Math.min(section.length, 3 + sectionLength - 4);
    let pos = 8;
    while (pos + 4 <= end) {
      const programNumber = be16(section, pos);
      const pid = be16(section, pos + 2) & 0x1FFF;
      if (programNumber !== 0 && pmtPid < 0) {
        pmtPid = pid;
      }
      pos += 4;
    }
  };

  const parsePmt = (section: Uint8Array): void => {
    if (section.length < 12 || section[0] !== 0x02) {
      return;
    }
    const sectionLength = ((section[1] & 0x0F) << 8) | section[2];
    const end = Math.min(section.length, 3 + sectionLength - 4);
    const programInfoLength = be16(section, 10) & 0x0FFF;
    let pos = 12 + programInfoLength;
    while (pos + 5 <= end) {
      const streamType = section[pos];
      const pid = be16(section, pos + 1) & 0x1FFF;
      const esInfoLength = be16(section, pos + 3) & 0x0FFF;
      if (streamType === 0x1B && videoPid < 0) {
        videoPid = pid;
      } else if (streamType === 0x0F && audioPid < 0) {
        audioPid = pid;
      }
      pos += 5 + esInfoLength;
    }
  };

  while (seq.position + 188 <= seq.size) {
    const packet = seq.readExactly(188);
    if (packet[0] !== 0x47) {
      // 失步：向后查找同步字节
      let resync = -1;
      for (let r = 1; r < 188 && seq.position + 188 <= seq.size; r++) {
        const probe = seq.readBytes(1);
        if (probe.length > 0 && probe[0] === 0x47) {
          resync = r;
          break;
        }
      }
      if (resync < 0) {
        continue;
      }
      continue;
    }
    const pusi = (packet[1] & 0x40) !== 0;
    const pid = ((packet[1] & 0x1F) << 8) | packet[2];
    const afc = (packet[3] >> 4) & 0x03;
    let payloadStart = 4;
    if (afc === 2) {
      continue;
    }
    if (afc === 3) {
      const adaptationLength = packet[4];
      payloadStart = 5 + adaptationLength;
    }
    if (payloadStart >= 188) {
      continue;
    }
    const payload = packet.subarray(payloadStart);

    if (pid === 0 && pusi) {
      const pointer = payload[0];
      const section = payload.subarray(1 + pointer);
      parsePat(section);
      continue;
    }
    if (pid === pmtPid && pmtPid >= 0 && pusi) {
      const pointer = payload[0];
      const section = payload.subarray(1 + pointer);
      parsePmt(section);
      continue;
    }
    if (pid === videoPid) {
      if (pusi) {
        flushPes(pid);
      }
      videoPes.append(payload);
    } else if (pid === audioPid) {
      if (pusi) {
        flushPes(pid);
      }
      audioPes.append(payload);
    }
  }
  flushPes(videoPid);
  flushPes(audioPid);
  if (pendingVideo.hasValue) {
    flushVideo(lastVideoDuration);
  }
  writer.finish();
  let durationMs = Math.max(lastVideoEndMs, Math.round(audioEndMs));
  if (durationMs <= 0) {
    durationMs = 1;
  }
  return {
    durationMs: durationMs,
    width: width,
    height: height,
    hasVideo: videoTrackIndex >= 0,
    hasAudio: audioTrackIndex >= 0
  };
}

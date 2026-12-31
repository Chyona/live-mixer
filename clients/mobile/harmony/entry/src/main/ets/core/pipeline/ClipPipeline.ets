import { CancelFlag, CancelledError } from '../net/Http';
import {
  LlmParseError,
  LlmSelection,
  Utterance,
  asrPoll,
  asrSubmit,
  selectProject
} from '../net/Gateway';
import {
  CapCutCaptionInfo,
  CapCutCaptionStyle,
  CapCutVideoInfo,
  addCaptions,
  addVideos,
  awaitVideo,
  createDraft,
  downloadVideo,
  genVideo,
  uploadFile
} from '../net/CapCut';
import { VIDEO_HEIGHT, VIDEO_WIDTH } from '../net/Endpoints';
import { TrimInfo } from '../media/MediaToolkitCore';
import {
  deleteFileIfExists,
  ensureDir,
  extractAudioM4aFile,
  fileSizeOf,
  ensureMp4File,
  probeMp4File,
  trimClipMp4File
} from '../media/MediaToolkit';
import { CAPTION_STYLES, CaptionStylePreset, TimedCaption, splitUtterance } from './Captioner';

export class PipelineError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'PipelineError';
  }
}

export class ClipJobRequest {
  taskId: string = '';
  sourceTitle: string = '';
  sourcePath: string = '';
  sourceDurationSec: number = 0;
  promptName: string = '';
  promptText: string = '';
  modelId: string = '';
  targetCount: number = 1;
  apiKey: string = '';
  workDir: string = '';
  worksDir: string = '';
}

export class GeneratedClip {
  title: string = '';
  description: string = '';
  topics: string[] = [];
  filePath: string = '';
  videoUrl: string = '';
  durationSec: number = 0;
  batchIndex: number = 0;
  batchTotal: number = 0;
}

class ClipRange {
  startMs: number = 0;
  endMs: number = 0;

  constructor(startMs: number, endMs: number) {
    this.startMs = startMs;
    this.endMs = endMs;
  }
}

class Project {
  ranges: ClipRange[] = [];
  captions: Utterance[] = [];
  title: string = '';
  description: string = '';
  topics: string[] = [];
}

class Piece {
  file: string = '';
  startMs: number = 0;
  endMs: number = 0;
  durationMs: number = 0;
}

function errorMessage(error: Object): string {
  const err = error as Error;
  if (err !== null && err !== undefined && typeof err.message === 'string' && err.message.length > 0) {
    return err.message;
  }
  return '未知错误';
}

export function formatMs(ms: number): string {
  const totalSec = Math.floor(Math.max(0, ms) / 1000);
  const h = Math.floor(totalSec / 3600);
  const m = Math.floor((totalSec % 3600) / 60);
  const s = totalSec % 60;
  if (h > 0) {
    return (h < 10 ? '0' + h : '' + h) + ':' + (m < 10 ? '0' + m : '' + m) + ':' + (s < 10 ? '0' + s : '' + s);
  }
  return (m < 10 ? '0' + m : '' + m) + ':' + (s < 10 ? '0' + s : '' + s);
}

export function formatSec(sec: number): string {
  return formatMs(sec * 1000);
}

export function formatBytes(bytes: number): string {
  if (bytes >= 1024 * 1024) {
    return (bytes / (1024 * 1024)).toFixed(1) + ' MB';
  }
  if (bytes >= 1024) {
    return Math.round(bytes / 1024) + ' KB';
  }
  return bytes + ' B';
}

export function clipMinCount(durationMs: number): number {
  if (durationMs <= 0) {
    return 1;
  }
  const maxMaterial = 60 * 60 * 1000;
  return Math.max(1, Math.ceil(durationMs / maxMaterial));
}

export function clipMaxCount(durationMs: number): number {
  if (durationMs <= 0) {
    return 100;
  }
  const minMaterial = 5 * 60 * 1000;
  return Math.max(1, Math.floor(durationMs / minMaterial));
}

function endsWithSentenceEnd(text: string): boolean {
  let trimmed = text.trim();
  const trailing = '”’」』）)》】"\'';
  while (trimmed.length > 0 && trailing.indexOf(trimmed.charAt(trimmed.length - 1)) >= 0) {
    trimmed = trimmed.slice(0, trimmed.length - 1);
  }
  if (trimmed.length === 0) {
    return false;
  }
  const last = trimmed.charAt(trimmed.length - 1);
  return '。！？.!?'.indexOf(last) >= 0;
}

function splitIndexNear(utterances: Utterance[], targetMs: number, searchFrom: number,
                        searchRadiusMs: number): number {
  let periodSplit = 0;
  let periodDistance = searchRadiusMs + 1;
  let nearestSplit = Math.max(1, searchFrom);
  let nearestDistance = -1;
  const start = Math.max(1, searchFrom);
  for (let index = start; index < utterances.length; index++) {
    const boundaryDistance = Math.abs(utterances[index].startMs - targetMs);
    if (nearestDistance < 0 || boundaryDistance < nearestDistance) {
      nearestDistance = boundaryDistance;
      nearestSplit = index;
    }
    if (!endsWithSentenceEnd(utterances[index - 1].text)) {
      continue;
    }
    const distance = Math.abs(utterances[index - 1].endMs - targetMs);
    if (distance <= searchRadiusMs && (periodSplit === 0 || distance < periodDistance)) {
      periodDistance = distance;
      periodSplit = index;
    }
  }
  return periodSplit > 0 ? periodSplit : nearestSplit;
}

export function buildChunks(utterances: Utterance[], chunkCount: number): Utterance[][] {
  const chunks: Utterance[][] = [];
  if (utterances.length === 0) {
    return chunks;
  }
  const asrDurationMs = utterances[utterances.length - 1].endMs;
  const count = Math.max(1, Math.min(chunkCount, utterances.length));
  if (count <= 1) {
    chunks.push(utterances.slice());
    return chunks;
  }
  const windowMs = Math.floor(asrDurationMs / Math.max(1, count));
  const searchRadiusMs = Math.min(5 * 60 * 1000, Math.max(1000, Math.floor(windowMs / 10)));
  let previousSplit = 0;
  for (let index = 1; index < count; index++) {
    const targetMs = Math.floor(asrDurationMs * index / count);
    const maxSplit = utterances.length - (count - index);
    let split = splitIndexNear(utterances, targetMs, previousSplit + 1, searchRadiusMs);
    split = Math.max(previousSplit + 1, Math.min(split, maxSplit));
    if (split > previousSplit) {
      chunks.push(utterances.slice(previousSplit, split));
    }
    previousSplit = split;
  }
  if (previousSplit < utterances.length) {
    chunks.push(utterances.slice(previousSplit));
  }
  return chunks;
}

function mergeRanges(ranges: ClipRange[]): ClipRange[] {
  const merged: ClipRange[] = [];
  if (ranges.length === 0) {
    return merged;
  }
  let current = ranges[0];
  for (let index = 1; index < ranges.length; index++) {
    const next = ranges[index];
    const gap = next.startMs - current.endMs;
    if (next.startMs >= current.startMs && gap <= 500) {
      current = new ClipRange(current.startMs, Math.max(current.endMs, next.endMs));
      continue;
    }
    merged.push(current);
    current = next;
  }
  merged.push(current);
  return merged;
}

function truncateUtf16(text: string, maxUnits: number): string {
  if (text.length <= maxUnits) {
    return text;
  }
  let result = '';
  let units = 0;
  for (let i = 0; i < text.length; i++) {
    const code = text.charCodeAt(i);
    const isHigh = code >= 0xD800 && code <= 0xDBFF && i + 1 < text.length;
    const piece = isHigh ? text.slice(i, i + 2) : text.charAt(i);
    if (units + piece.length > maxUnits) {
      break;
    }
    result += piece;
    units += piece.length;
    if (isHigh) {
      i += 1;
    }
  }
  return result;
}

export function sanitizeTitle(raw: string): string {
  const title = truncateUtf16(raw.trim(), 12);
  return title.length >= 2 ? title : '';
}

export function sanitizeDescription(raw: string): string {
  return truncateUtf16(raw.trim(), 128);
}

export function sanitizeTopics(raw: string[]): string[] {
  const topics: string[] = [];
  const seen = new Set<string>();
  for (let i = 0; i < raw.length; i++) {
    let topic = raw[i].trim();
    while (topic.startsWith('#') || topic.startsWith('＃')) {
      topic = topic.slice(1).trim();
    }
    if (topic.length === 0) {
      continue;
    }
    topic = truncateUtf16(topic, 12);
    if (topic.length < 2 || seen.has(topic)) {
      continue;
    }
    seen.add(topic);
    topics.push(topic);
    if (topics.length >= 6) {
      break;
    }
  }
  return topics;
}

export class ClipPipeline {
  private request: ClipJobRequest;
  private emit: (progress: number, log: string) => void;

  constructor(request: ClipJobRequest, emit: (progress: number, log: string) => void) {
    this.request = request;
    this.emit = emit;
  }

  async run(cancel: CancelFlag): Promise<GeneratedClip[]> {
    const request = this.request;
    if (fileSizeOf(request.sourcePath) <= 0) {
      throw new PipelineError('源视频文件不存在：' + request.sourcePath);
    }
    ensureDir(request.workDir);
    ensureDir(request.worksDir);

    this.emit(1, '准备源视频…');
    let mp4Path = request.sourcePath;
    let durationMs = request.sourceDurationSec * 1000;
    try {
      const ensured = ensureMp4File(request.sourcePath, request.workDir + '/source_converted.mp4');
      mp4Path = ensured.mp4Path;
      if (ensured.durationMs > 0) {
        durationMs = ensured.durationMs;
      }
    } catch (error) {
      throw new PipelineError('准备完整 MP4 失败：' + errorMessage(error as Object));
    }
    this.emit(2, '源视频：' + request.sourceTitle + '（' + formatMs(durationMs) + '）');

    if (durationMs > 0 && request.targetCount > 0) {
      const minAllowed = clipMinCount(durationMs);
      const maxAllowed = clipMaxCount(durationMs);
      if (request.targetCount < minAllowed || request.targetCount > maxAllowed) {
        throw new PipelineError('素材时长 ' + formatMs(durationMs) + '，成片数量需在 ' + minAllowed + '–' +
          maxAllowed + ' 条之间：每 5 分钟素材最多生成 1 条，每条最多使用 60 分钟素材。');
      }
    }

    cancel.throwIfCancelled();
    this.emit(4, '提取音频…');
    const audioPath = request.workDir + '/audio.m4a';
    const hasAudio = extractAudioM4aFile(mp4Path, audioPath);
    const uploadPath = hasAudio ? audioPath : mp4Path;
    if (hasAudio) {
      this.emit(5, '已提取 AAC 音频（' + formatBytes(fileSizeOf(audioPath)) + '）');
    } else {
      if (mp4Path.toLowerCase().endsWith('.mov') || mp4Path.toLowerCase().endsWith('.m4v')) {
        // 非 MP4 容器无法直接用于 ASR，尝试重封装
        try {
          const remuxed = request.workDir + '/source_remux.mp4';
          trimClipMp4File(mp4Path, 0, Math.max(1, durationMs), remuxed);
          mp4Path = remuxed;
        } catch (e) {
          // 保留原文件，后续 ASR 会给出明确错误
        }
      }
      this.emit(5, '未能单独提取音频，将上传源视频用于识别');
    }
    let uploadTarget = uploadPath;
    if (!hasAudio) {
      uploadTarget = mp4Path;
    }
    cancel.throwIfCancelled();
    this.emit(8, '上传音频到剪映小助手…');
    let audioUrl = '';
    try {
      audioUrl = await uploadFile(uploadTarget, request.apiKey, cancel);
    } catch (error) {
      if (error instanceof CancelledError) {
        throw error;
      }
      throw new PipelineError('上传音频失败：' + errorMessage(error as Object));
    }
    cancel.throwIfCancelled();
    this.emit(10, '音频已上传，提交 ASR 识别任务…');
    let asrTaskId = '';
    try {
      asrTaskId = await asrSubmit(audioUrl, request.apiKey, cancel);
    } catch (error) {
      if (error instanceof CancelledError) {
        throw error;
      }
      throw new PipelineError(errorMessage(error as Object));
    }
    this.emit(11, 'ASR 任务已提交：' + asrTaskId);
    let transcript: TranscriptHolder | null = null;
    try {
      const t = await asrPoll(asrTaskId, request.apiKey, cancel, (waiting: string) => {
        this.emit(14, waiting);
      });
      transcript = new TranscriptHolder(t.utterances);
    } catch (error) {
      if (error instanceof CancelledError) {
        throw error;
      }
      throw new PipelineError(errorMessage(error as Object));
    }
    if (transcript === null) {
      throw new PipelineError('ASR 识别失败');
    }

    const utterances = transcript.utterances.filter((item: Utterance) => item.endMs > item.startMs);
    if (utterances.length === 0) {
      throw new PipelineError('转写结果中没有可用于选片的语句。');
    }
    const asrDurationMs = utterances[utterances.length - 1].endMs;
    const targetTotal = Math.max(1, Math.min(Math.max(1, request.targetCount), utterances.length));
    const chunks = buildChunks(utterances, targetTotal);
    if (chunks.length === 0) {
      throw new PipelineError('转写结果中没有可用于选片的语句。');
    }
    this.emit(35, 'ASR 转写完成，共 ' + utterances.length + ' 句 · ' + formatMs(asrDurationMs));
    this.emit(36, '切分为 ' + chunks.length + ' 个时间窗，计划生成 ' + chunks.length + ' 条成片');

    const projects: Project[] = [];
    const chunkCount = chunks.length;
    for (let chunkIndex = 0; chunkIndex < chunkCount; chunkIndex++) {
      cancel.throwIfCancelled();
      const chunk = chunks[chunkIndex];
      const chunkStart = chunk[0].startMs;
      const chunkEnd = chunk[chunk.length - 1].endMs;
      const baseProgress = 38 + 30 * chunkIndex / chunkCount;
      this.emit(baseProgress, '正在分析第 ' + (chunkIndex + 1) + '/' + chunkCount + ' 条成片（' +
        formatMs(chunkStart) + ' - ' + formatMs(chunkEnd) + '）');
      let result: LlmSelection = new LlmSelection([], '', '', []);
      try {
        result = await selectProject(request.apiKey, request.modelId, request.promptText, chunk, false,
          cancel, (status: string) => {
            this.emit(baseProgress, status);
          });
      } catch (error) {
        if (error instanceof CancelledError) {
          throw error;
        }
        if (error instanceof LlmParseError) {
          this.emit(baseProgress, '首次输出无法解析，正在用严格模式重试…');
          try {
            result = await selectProject(request.apiKey, request.modelId, request.promptText, chunk, true,
              cancel, (status: string) => {
                this.emit(baseProgress, status);
              });
          } catch (retryError) {
            if (retryError instanceof CancelledError) {
              throw retryError;
            }
            throw new PipelineError('第 ' + (chunkIndex + 1) + '/' + chunkCount + ' 条成片选片失败：' +
              errorMessage(retryError as Object));
          }
        } else {
          throw new PipelineError('第 ' + (chunkIndex + 1) + '/' + chunkCount + ' 条成片选片失败：' +
            errorMessage(error as Object));
        }
      }
      if (result.indices.length === 0) {
        this.emit(baseProgress + 1, '该段没有符合提示词的片段，跳过');
        continue;
      }
      const picked = new Set<number>();
      for (let i = 0; i < result.indices.length; i++) {
        const index = result.indices[i];
        if (index >= 0 && index < chunk.length && chunk[index].endMs > chunk[index].startMs) {
          picked.add(index);
        }
      }
      if (picked.size === 0) {
        this.emit(baseProgress + 1, '该段没有有效的裁剪区间，跳过');
        continue;
      }
      const ordered: number[] = [];
      picked.forEach((value: number) => {
        ordered.push(value);
      });
      ordered.sort((a: number, b: number) => a - b);
      const selected: Utterance[] = [];
      const rawRanges: ClipRange[] = [];
      for (let i = 0; i < ordered.length; i++) {
        const utterance = chunk[ordered[i]];
        selected.push(utterance);
        rawRanges.push(new ClipRange(utterance.startMs, utterance.endMs));
      }
      const ranges = mergeRanges(rawRanges);
      if (ranges.length === 0) {
        this.emit(baseProgress + 1, '该段没有有效的裁剪区间，跳过');
        continue;
      }
      const project = new Project();
      project.ranges = ranges;
      project.captions = selected;
      project.title = sanitizeTitle(result.title);
      project.description = sanitizeDescription(result.description);
      project.topics = sanitizeTopics(result.topics);
      projects.push(project);
      let totalRangeMs = 0;
      for (let i = 0; i < ranges.length; i++) {
        totalRangeMs += ranges[i].endMs - ranges[i].startMs;
      }
      this.emit(38 + 30 * (chunkIndex + 1) / chunkCount, '第 ' + (chunkIndex + 1) + '/' + chunkCount +
        ' 条成片已选出：' + (project.title.length > 0 ? project.title : '直播切片') +
        '（' + ranges.length + ' 段，共 ' + formatMs(totalRangeMs) + '）');
    }
    if (projects.length === 0) {
      throw new PipelineError('AI 没有选出可用的切片，请更换提示词后重试。');
    }

    const results: GeneratedClip[] = [];
    const projectCount = projects.length;
    for (let projectIndex = 0; projectIndex < projectCount; projectIndex++) {
      cancel.throwIfCancelled();
      const project = projects[projectIndex];
      const base = 70 + 30 * projectIndex / projectCount;
      const span = 30 / projectCount;
      const displayTitle = project.title.length > 0 ? project.title : '直播切片';
      const sub = (fraction: number, log: string): void => {
        this.emit(Math.min(99.5, Math.max(0, base + span * fraction)), log);
      };
      sub(0.02, '生成第 ' + (projectIndex + 1) + '/' + projectCount + ' 条成片：' + displayTitle);

      const timedCaptions: TimedCaption[] = [];
      for (let i = 0; i < project.captions.length; i++) {
        const pieces = splitUtterance(project.captions[i], 15);
        for (let j = 0; j < pieces.length; j++) {
          timedCaptions.push(pieces[j]);
        }
      }

      const pieces: Piece[] = [];
      for (let rangeIndex = 0; rangeIndex < project.ranges.length; rangeIndex++) {
        cancel.throwIfCancelled();
        const range = project.ranges[rangeIndex];
        const clipPath = request.workDir + '/clip_' + (projectIndex + 1) + '_' + (rangeIndex + 1) + '.mp4';
        sub(0.03 + 0.09 * rangeIndex / project.ranges.length,
          '裁剪第 ' + (rangeIndex + 1) + '/' + project.ranges.length + ' 段 · ' +
            formatMs(range.startMs) + ' - ' + formatMs(range.endMs));
        let trim: TrimInfo;
        try {
          trim = trimClipMp4File(mp4Path, range.startMs, range.endMs, clipPath);
        } catch (error) {
          throw new PipelineError('第 ' + (projectIndex + 1) + ' 条成片裁剪失败：' + errorMessage(error as Object));
        }
        let clipDurationMs = Math.max(1, range.endMs - trim.actualStartMs);
        try {
          const probe = probeMp4File(clipPath);
          if (probe.durationMs > 0) {
            clipDurationMs = probe.durationMs;
          }
        } catch (e) {
          // 使用估算时长
        }
        const piece = new Piece();
        piece.file = clipPath;
        piece.startMs = trim.actualStartMs;
        piece.endMs = trim.actualStartMs + clipDurationMs;
        piece.durationMs = clipDurationMs;
        pieces.push(piece);
      }

      const videos: CapCutVideoInfo[] = [];
      let offsetMs = 0;
      for (let pieceIndex = 0; pieceIndex < pieces.length; pieceIndex++) {
        cancel.throwIfCancelled();
        const piece = pieces[pieceIndex];
        sub(0.12 + 0.16 * pieceIndex / pieces.length, '上传第 ' + (pieceIndex + 1) + '/' + pieces.length + ' 个切片');
        let clipUrl = '';
        try {
          clipUrl = await uploadFile(piece.file, request.apiKey, cancel);
        } catch (error) {
          if (error instanceof CancelledError) {
            throw error;
          }
          throw new PipelineError('第 ' + (projectIndex + 1) + ' 条成片上传切片失败：' + errorMessage(error as Object));
        }
        videos.push(new CapCutVideoInfo(clipUrl, offsetMs * 1000, (offsetMs + piece.durationMs) * 1000));
        offsetMs += piece.durationMs;
      }

      const captions = this.buildCaptions(pieces, timedCaptions);
      const style: CaptionStylePreset = CAPTION_STYLES[Math.floor(Math.random() * CAPTION_STYLES.length)];

      cancel.throwIfCancelled();
      sub(0.30, '新建 ' + VIDEO_WIDTH + '×' + VIDEO_HEIGHT + ' 工程');
      let draftUrl = '';
      try {
        const draft = await createDraft(VIDEO_WIDTH, VIDEO_HEIGHT, cancel);
        draftUrl = draft.draftUrl;
      } catch (error) {
        if (error instanceof CancelledError) {
          throw error;
        }
        throw new PipelineError('创建草稿失败：' + errorMessage(error as Object));
      }
      sub(0.38, '写入主视频轨（' + videos.length + ' 个片段）');
      try {
        await addVideos(draftUrl, videos, cancel);
      } catch (error) {
        if (error instanceof CancelledError) {
          throw error;
        }
        throw new PipelineError('写入主视频轨失败：' + errorMessage(error as Object));
      }
      if (captions.length > 0) {
        sub(0.44, '写入字幕（' + captions.length + ' 条 · ' + style.font + '）');
        try {
          await addCaptions(draftUrl, captions,
            new CapCutCaptionStyle(style.font, 8, style.textColor, style.borderColor, style.inAnimation),
            cancel);
        } catch (error) {
          if (error instanceof CancelledError) {
            throw error;
          }
          throw new PipelineError('写入字幕失败：' + errorMessage(error as Object));
        }
      }

      cancel.throwIfCancelled();
      sub(0.50, '提交云端合成…');
      try {
        await genVideo(draftUrl, request.apiKey, cancel);
      } catch (error) {
        if (error instanceof CancelledError) {
          throw error;
        }
        throw new PipelineError('提交云端合成失败：' + errorMessage(error as Object));
      }
      let videoUrl = '';
      try {
        videoUrl = await awaitVideo(draftUrl, cancel, (percent: number) => {
          sub(0.55 + 0.35 * percent / 100, '云端合成中：' + percent + '%');
        });
      } catch (error) {
        if (error instanceof CancelledError) {
          throw error;
        }
        throw new PipelineError('云端合成失败：' + errorMessage(error as Object));
      }

      cancel.throwIfCancelled();
      sub(0.92, '下载成片…');
      const dest = request.worksDir + '/work_' + request.taskId + '_' + (projectIndex + 1) + '_' +
        Date.now() + '.mp4';
      try {
        await downloadVideo(videoUrl, dest, cancel);
      } catch (error) {
        if (error instanceof CancelledError) {
          throw error;
        }
        throw new PipelineError('下载成片失败：' + errorMessage(error as Object));
      }
      let durationSec = Math.max(1, Math.floor(offsetMs / 1000));
      try {
        const workProbe = probeMp4File(dest);
        if (workProbe.durationMs > 0) {
          durationSec = Math.max(1, Math.round(workProbe.durationMs / 1000));
        }
      } catch (e) {
        // 使用时间线估算时长
      }
      const clip = new GeneratedClip();
      clip.title = displayTitle;
      clip.description = project.description;
      clip.topics = project.topics;
      clip.filePath = dest;
      clip.videoUrl = videoUrl;
      clip.durationSec = durationSec;
      clip.batchIndex = projectIndex + 1;
      clip.batchTotal = projectCount;
      results.push(clip);
      sub(0.99, '第 ' + (projectIndex + 1) + '/' + projectCount + ' 条成片已生成：' + displayTitle +
        ' · ' + formatSec(durationSec));

      // 清理本次任务临时切片
      for (let i = 0; i < pieces.length; i++) {
        deleteFileIfExists(pieces[i].file);
      }
    }
    this.emit(100, '全部成片已生成（' + results.length + ' 条）');
    return results;
  }

  private buildCaptions(pieces: Piece[], timedCaptions: TimedCaption[]): CapCutCaptionInfo[] {
    const captions: CapCutCaptionInfo[] = [];
    let captionOffsetMs = 0;
    let previousEndUs = -1;
    for (let p = 0; p < pieces.length; p++) {
      const piece = pieces[p];
      const rangeStart = piece.startMs;
      const rangeEnd = piece.endMs;
      const rangeEndUs = (captionOffsetMs + piece.durationMs) * 1000;
      for (let i = 0; i < timedCaptions.length; i++) {
        const timed = timedCaptions[i];
        const captionStart = Math.max(timed.startMs, rangeStart);
        const captionEnd = Math.min(timed.endMs, rangeEnd);
        if (captionEnd - captionStart < 50) {
          continue;
        }
        let startUs = (captionOffsetMs + (captionStart - rangeStart)) * 1000;
        const endUs = Math.min((captionOffsetMs + (captionEnd - rangeStart)) * 1000, rangeEndUs);
        if (previousEndUs >= 0 && startUs < previousEndUs) {
          startUs = previousEndUs;
        }
        if (endUs - startUs < 50 * 1000) {
          continue;
        }
        captions.push(new CapCutCaptionInfo(startUs, endUs, timed.text));
        previousEndUs = endUs;
      }
      captionOffsetMs += piece.durationMs;
    }
    return captions;
  }
}

class TranscriptHolder {
  utterances: Utterance[] = [];

  constructor(utterances: Utterance[]) {
    this.utterances = utterances;
  }
}

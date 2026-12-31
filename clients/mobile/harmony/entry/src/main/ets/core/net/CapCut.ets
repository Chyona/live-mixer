import {
  CancelFlag,
  CancelledError,
  downloadToFile,
  getNumber,
  getString,
  httpPostJson,
  httpPostMultipart,
  HttpResponse,
  MultipartField,
  MultipartFile,
  parseJsonObject
} from './Http';
import { CAPCUT_BASE } from './Endpoints';

export class CapCutError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'CapCutError';
  }
}

export class CapCutVideoInfo {
  url: string = '';
  startUs: number = 0;
  endUs: number = 0;

  constructor(url: string, startUs: number, endUs: number) {
    this.url = url;
    this.startUs = startUs;
    this.endUs = endUs;
  }
}

export class CapCutCaptionInfo {
  startUs: number = 0;
  endUs: number = 0;
  text: string = '';

  constructor(startUs: number, endUs: number, text: string) {
    this.startUs = startUs;
    this.endUs = endUs;
    this.text = text;
  }
}

export class CapCutCaptionStyle {
  font: string = '金陵体';
  fontSize: number = 8;
  textColor: string = '#ffffff';
  borderColor: string = '#000000';
  inAnimation: string = '';
  transformX: number = 0;
  transformY: number = -800;

  constructor(font: string, fontSize: number, textColor: string, borderColor: string,
              inAnimation: string) {
    this.font = font;
    this.fontSize = fontSize;
    this.textColor = textColor;
    this.borderColor = borderColor;
    this.inAnimation = inAnimation;
  }
}

export class CapCutVideoStatus {
  status: string = '';
  progress: number = 0;
  videoUrl: string = '';
  errorMessage: string = '';
}

export class DraftInfo {
  draftUrl: string = '';
  draftId: string = '';
}

interface CreateDraftPayload {
  width: number;
  height: number;
}

interface VideoInfoPayload {
  video_url: string;
  start: number;
  end: number;
}

interface AddVideosPayload {
  draft_url: string;
  video_infos: string;
  scale_x: number;
  scale_y: number;
}

interface CaptionInfoPayload {
  start: number;
  end: number;
  text: string;
  in_animation?: string;
}

interface AddCaptionsPayload {
  draft_url: string;
  captions: string;
  text_color: string;
  font_size: number;
  transform_x: number;
  transform_y: number;
  border_color?: string;
  font?: string;
}

interface GenVideoPayload {
  apiKey: string;
  draft_url: string;
}

interface DraftUrlPayload {
  draft_url: string;
}

function endpoint(name: string): string {
  return CAPCUT_BASE + '/' + name;
}

function sleep(ms: number): Promise<void> {
  return new Promise<void>((resolve: () => void) => {
    setTimeout(() => {
      resolve();
    }, ms);
  });
}

function checkEnvelope(response: HttpResponse): Record<string, Object> {
  if (response.code === 0) {
    throw new CapCutError(response.error.length > 0 ? response.error : '网络请求失败。');
  }
  if (response.code !== 200) {
    throw new CapCutError('服务返回 HTTP ' + response.code + '。');
  }
  const payload = parseJsonObject(response.text());
  if (payload === null || Object.keys(payload).length === 0) {
    throw new CapCutError('服务返回了无法解析的响应。');
  }
  const code = getNumber(payload, 'code');
  if (code !== 0) {
    const message = getString(payload, 'message').trim();
    throw new CapCutError(message.length > 0 ? message : '服务返回错误码 ' + code + '。');
  }
  return payload;
}

function fileMime(path: string): string {
  const dot = path.lastIndexOf('.');
  const ext = dot >= 0 ? path.slice(dot + 1).toLowerCase() : '';
  if (ext === 'mp3') {
    return 'audio/mpeg';
  }
  if (ext === 'wav') {
    return 'audio/wav';
  }
  if (ext === 'm4a') {
    return 'audio/mp4';
  }
  if (ext === 'aac') {
    return 'audio/aac';
  }
  if (ext === 'mp4' || ext === 'm4v') {
    return 'video/mp4';
  }
  if (ext === 'mov') {
    return 'video/quicktime';
  }
  if (ext === 'ts') {
    return 'video/mp2t';
  }
  if (ext === 'flv') {
    return 'video/x-flv';
  }
  return 'application/octet-stream';
}

function uploadName(path: string): string {
  const dot = path.lastIndexOf('.');
  const ext = dot >= 0 ? path.slice(dot + 1).toLowerCase() : '';
  if (ext.length === 0 || ext.length > 5) {
    return 'upload.bin';
  }
  return 'upload.' + ext;
}

function draftIdFromUrl(draftUrl: string): string {
  const queryIndex = draftUrl.indexOf('?');
  if (queryIndex < 0) {
    return '';
  }
  const query = draftUrl.slice(queryIndex + 1);
  const parts = query.split('&');
  for (let i = 0; i < parts.length; i++) {
    const pair = parts[i].split('=');
    if (pair.length === 2 && pair[0] === 'draft_id') {
      return pair[1];
    }
  }
  return '';
}

export async function uploadFile(path: string, apiKey: string, cancel: CancelFlag | null): Promise<string> {
  const file = new MultipartFile();
  file.fieldName = 'file';
  file.filePath = path;
  file.fileName = uploadName(path);
  file.mimeType = fileMime(path);
  const fields: MultipartField[] = [new MultipartField('apiKey', apiKey)];
  const headers = new Map<string, string>();
  let response: HttpResponse | null = null;
  for (let attempt = 0; attempt < 2; attempt++) {
    if (cancel !== null) {
      cancel.throwIfCancelled();
    }
    response = await httpPostMultipart(endpoint('upload_file'), fields, file, headers,
      15 * 60 * 1000, 1024 * 1024);
    if (response.code !== 0 && response.code < 500) {
      break;
    }
    if (attempt === 0) {
      await sleep(800);
    }
  }
  if (response === null) {
    throw new CapCutError('上传失败。');
  }
  const payload = checkEnvelope(response);
  const remoteUrl = getString(payload, 'url').trim();
  if (remoteUrl.length === 0) {
    throw new CapCutError('上传成功但未返回文件 URL。');
  }
  return remoteUrl;
}

export async function createDraft(width: number, height: number, cancel: CancelFlag | null): Promise<DraftInfo> {
  const payload: CreateDraftPayload = {
    width: Math.max(1, width),
    height: Math.max(1, height)
  };
  const headers = new Map<string, string>();
  let response: HttpResponse | null = null;
  for (let attempt = 0; attempt < 2; attempt++) {
    if (cancel !== null) {
      cancel.throwIfCancelled();
    }
    response = await httpPostJson(endpoint('create_draft'), payload as Object, headers, 60000, 1024 * 1024);
    if (response.code !== 0 && response.code < 500) {
      break;
    }
    if (attempt === 0) {
      await sleep(800);
    }
  }
  if (response === null) {
    throw new CapCutError('创建草稿失败。');
  }
  const json = checkEnvelope(response);
  const draftUrl = getString(json, 'draft_url');
  const draftId = draftIdFromUrl(draftUrl);
  if (draftUrl.length === 0 || draftId.length === 0) {
    throw new CapCutError('创建草稿成功但未返回有效 draft_url。');
  }
  const info = new DraftInfo();
  info.draftUrl = draftUrl;
  info.draftId = draftId;
  return info;
}

export async function addVideos(draftUrl: string, videos: CapCutVideoInfo[],
                                cancel: CancelFlag | null): Promise<void> {
  if (videos.length === 0) {
    throw new CapCutError('没有可添加到草稿的视频片段。');
  }
  const infos: VideoInfoPayload[] = [];
  for (let i = 0; i < videos.length; i++) {
    infos.push({
      video_url: videos[i].url,
      start: videos[i].startUs,
      end: videos[i].endUs
    });
  }
  const payload: AddVideosPayload = {
    draft_url: draftUrl,
    video_infos: JSON.stringify(infos),
    scale_x: 1.0,
    scale_y: 1.0
  };
  const headers = new Map<string, string>();
  let response: HttpResponse | null = null;
  for (let attempt = 0; attempt < 2; attempt++) {
    if (cancel !== null) {
      cancel.throwIfCancelled();
    }
    response = await httpPostJson(endpoint('add_videos'), payload as Object, headers, 120000, 1024 * 1024);
    if (response.code !== 0 && response.code < 500) {
      break;
    }
    if (attempt === 0) {
      await sleep(800);
    }
  }
  if (response === null) {
    throw new CapCutError('写入主视频轨失败。');
  }
  checkEnvelope(response);
}

export async function addCaptions(draftUrl: string, captions: CapCutCaptionInfo[],
                                  style: CapCutCaptionStyle, cancel: CancelFlag | null): Promise<void> {
  const infos: CaptionInfoPayload[] = [];
  for (let i = 0; i < captions.length; i++) {
    const text = captions[i].text.trim();
    if (text.length === 0 || captions[i].endUs <= captions[i].startUs) {
      continue;
    }
    const info: CaptionInfoPayload = {
      start: captions[i].startUs,
      end: captions[i].endUs,
      text: text
    };
    if (style.inAnimation.trim().length > 0) {
      info.in_animation = style.inAnimation;
    }
    infos.push(info);
  }
  if (infos.length === 0) {
    return;
  }
  const payload: AddCaptionsPayload = {
    draft_url: draftUrl,
    captions: JSON.stringify(infos),
    text_color: style.textColor,
    font_size: style.fontSize,
    transform_x: style.transformX,
    transform_y: style.transformY
  };
  if (style.borderColor.trim().length > 0) {
    payload.border_color = style.borderColor;
  }
  if (style.font.trim().length > 0) {
    payload.font = style.font;
  }
  const headers = new Map<string, string>();
  let response: HttpResponse | null = null;
  for (let attempt = 0; attempt < 2; attempt++) {
    if (cancel !== null) {
      cancel.throwIfCancelled();
    }
    response = await httpPostJson(endpoint('add_captions'), payload as Object, headers, 120000, 1024 * 1024);
    if (response.code !== 0 && response.code < 500) {
      break;
    }
    if (attempt === 0) {
      await sleep(800);
    }
  }
  if (response === null) {
    throw new CapCutError('写入字幕失败。');
  }
  checkEnvelope(response);
}

export async function genVideo(draftUrl: string, apiKey: string, cancel: CancelFlag | null): Promise<void> {
  if (draftUrl.trim().length === 0) {
    throw new CapCutError('草稿地址为空，无法导出成片。');
  }
  if (apiKey.trim().length === 0) {
    throw new CapCutError('尚未配置 API 密钥，无法导出成片。');
  }
  const payload: GenVideoPayload = {
    apiKey: apiKey.trim(),
    draft_url: draftUrl
  };
  const headers = new Map<string, string>();
  const response = await httpPostJson(endpoint('gen_video'), payload as Object, headers, 60000, 1024 * 1024);
  checkEnvelope(response);
}

export async function genVideoStatus(draftUrl: string, cancel: CancelFlag | null): Promise<CapCutVideoStatus> {
  if (draftUrl.trim().length === 0) {
    throw new CapCutError('草稿地址为空，无法查询成片状态。');
  }
  const payload: DraftUrlPayload = { draft_url: draftUrl };
  const headers = new Map<string, string>();
  const response = await httpPostJson(endpoint('gen_video_status'), payload as Object, headers, 60000, 1024 * 1024);
  const json = checkEnvelope(response);
  const status = new CapCutVideoStatus();
  status.status = getString(json, 'status').trim().toLowerCase();
  status.progress = Math.max(0, Math.min(100, Math.round(getNumber(json, 'progress'))));
  status.videoUrl = getString(json, 'video_url').trim();
  let errorMessage = getString(json, 'error_message').trim();
  if (errorMessage.length === 0) {
    errorMessage = getString(json, 'message').trim();
  }
  status.errorMessage = errorMessage;
  return status;
}

export async function awaitVideo(draftUrl: string, cancel: CancelFlag | null,
                                 onStatus: (progress: number) => void): Promise<string> {
  for (let poll = 0; poll < 600; poll++) {
    if (cancel !== null) {
      cancel.throwIfCancelled();
    }
    await sleep(poll === 0 ? 1500 : 3000);
    if (cancel !== null) {
      cancel.throwIfCancelled();
    }
    const status = await genVideoStatus(draftUrl, cancel);
    if (status.status === 'completed') {
      if (status.videoUrl.length === 0) {
        throw new CapCutError('云端合成完成，但未返回成片地址。');
      }
      return status.videoUrl;
    }
    if (status.status === 'failed') {
      throw new CapCutError(status.errorMessage.length > 0 ? status.errorMessage : '云端合成失败');
    }
    if (status.status === 'pending' || status.status === 'processing' || status.status.length === 0) {
      onStatus(status.progress);
      continue;
    }
    throw new CapCutError('云端合成返回未知状态：' + status.status);
  }
  throw new CapCutError('云端合成超时，请稍后重试。');
}

export async function downloadVideo(url: string, destPath: string, cancel: CancelFlag | null): Promise<void> {
  try {
    await downloadToFile(url, destPath, new Map<string, string>(), cancel, () => {
    });
  } catch (error) {
    if (error instanceof CancelledError) {
      throw error;
    }
    const err = error as Error;
    throw new CapCutError('成片下载失败：' + (err.message !== undefined ? err.message : '网络错误'));
  }
}

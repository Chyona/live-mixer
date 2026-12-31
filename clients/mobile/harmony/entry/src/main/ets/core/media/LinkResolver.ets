import {
  BROWSER_UA,
  CancelFlag,
  getArray,
  getNumber,
  getObject,
  getString,
  httpGetText,
  httpPostJson,
  parseJsonObject,
  probeUrl
} from '../net/Http';
import { util } from '@kit.ArkTS';

class WechatBaseReq {
}

interface WechatLiveInfoPayload {
  baseReq: WechatBaseReq;
  needQrcodeUrl: boolean;
  exportId?: string;
  shortUri?: string;
}

export class ResolvedStream {
  url: string = '';
  kind: string = 'hls'; // direct / hls / flv
  headers: Map<string, string> = new Map<string, string>();
  title: string = '';
  fileExtension: string = 'ts';
}

export class ResolveError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'ResolveError';
  }
}

export function linkTitle(value: string): string {
  const trimmed = value.trim();
  const stripped = trimmed.replace(/^https?:\/\//i, '');
  return stripped.slice(0, 32);
}

export function normalizeInput(raw: string): string {
  const value = raw.trim();
  if (/^\d{4,20}$/.test(value)) {
    return 'https://live.douyin.com/' + value;
  }
  if (/^(https?|rtmp|rtmps|rtsp):\/\//i.test(value)) {
    return value;
  }
  if (value.indexOf('.') >= 0 && value.indexOf(' ') < 0) {
    const slash = value.indexOf('/');
    const host = (slash >= 0 ? value.slice(0, slash) : value).toLowerCase();
    const httpsHosts = ['douyin.com', 'kuaishou.com', 'bilibili.com', 'b23.tv', 'weixin.qq.com', 'jcaigc.cn'];
    for (let i = 0; i < httpsHosts.length; i++) {
      if (host.endsWith(httpsHosts[i])) {
        return 'https://' + value;
      }
    }
    return 'http://' + value;
  }
  return value;
}

export function hostOf(url: string): string {
  const match = url.match(/^[a-zA-Z][a-zA-Z0-9+.-]*:\/\/([^/?#]+)/);
  if (match === null || match.length < 2) {
    return '';
  }
  let host = match[1];
  const at = host.lastIndexOf('@');
  if (at >= 0) {
    host = host.slice(at + 1);
  }
  const colon = host.indexOf(':');
  if (colon >= 0) {
    host = host.slice(0, colon);
  }
  return host.toLowerCase();
}

export function pathOf(url: string): string {
  const match = url.match(/^[a-zA-Z][a-zA-Z0-9+.-]*:\/\/[^/?#]*([^?#]*)/);
  if (match === null || match.length < 2) {
    return '';
  }
  return match[1];
}

export function queryParam(url: string, name: string): string {
  const q = url.indexOf('?');
  if (q < 0) {
    return '';
  }
  let query = url.slice(q + 1);
  const hash = query.indexOf('#');
  if (hash >= 0) {
    query = query.slice(0, hash);
  }
  const parts = query.split('&');
  for (let i = 0; i < parts.length; i++) {
    const eq = parts[i].indexOf('=');
    if (eq < 0) {
      continue;
    }
    const key = parts[i].slice(0, eq);
    if (key === name) {
      const rawValue = parts[i].slice(eq + 1);
      try {
        return decodeURIComponent(rawValue).trim();
      } catch (e) {
        return rawValue.trim();
      }
    }
  }
  return '';
}

export function resolveRelativeUrl(baseUrl: string, reference: string): string {
  const ref = reference.trim();
  if (/^https?:\/\//i.test(ref)) {
    return ref;
  }
  const schemeMatch = baseUrl.match(/^([a-zA-Z][a-zA-Z0-9+.-]*):\/\//);
  const scheme = schemeMatch !== null && schemeMatch.length > 1 ? schemeMatch[1] : 'https';
  if (ref.startsWith('//')) {
    return scheme + ':' + ref;
  }
  const hostMatch = baseUrl.match(/^[a-zA-Z][a-zA-Z0-9+.-]*:\/\/([^/?#]+)/);
  const host = hostMatch !== null && hostMatch.length > 1 ? hostMatch[1] : '';
  if (ref.startsWith('/')) {
    return scheme + '://' + host + ref;
  }
  const noQuery = baseUrl.split('?')[0].split('#')[0];
  const slash = noQuery.lastIndexOf('/');
  const dir = slash >= 0 ? noQuery.slice(0, slash + 1) : noQuery + '/';
  return dir + ref;
}

function firstGroup(text: string, pattern: string, ignoreCase: boolean = true): string {
  const flags = ignoreCase ? 'i' : '';
  const regex = new RegExp(pattern, flags);
  const match = regex.exec(text);
  if (match === null) {
    return '';
  }
  if (match.length > 1 && match[1] !== undefined) {
    return match[1];
  }
  return match[0];
}

function jsonObjectAt(text: string, start: number): string {
  let depth = 0;
  let inString = false;
  let index = start;
  while (index < text.length) {
    const ch = text.charAt(index);
    if (inString) {
      if (ch === '\\') {
        index += 1;
      } else if (ch === '"') {
        inString = false;
      }
      index += 1;
      continue;
    }
    if (ch === '"') {
      inString = true;
    } else if (ch === '{') {
      depth += 1;
    } else if (ch === '}') {
      depth -= 1;
      if (depth === 0) {
        return text.slice(start, index + 1);
      }
    }
    index += 1;
  }
  return '';
}

class KeyObjectResult {
  text: string = '';
  keyPos: number = -1;
}

function jsonObjectAtKey(text: string, key: string, from: number = 0): KeyObjectResult {
  const result = new KeyObjectResult();
  const needle = '"' + key + '":';
  let searchFrom = Math.max(0, from);
  while (true) {
    const keyPos = text.indexOf(needle, searchFrom);
    if (keyPos < 0) {
      return result;
    }
    searchFrom = keyPos + needle.length;
    let bracePos = searchFrom;
    while (bracePos < text.length && /\s/.test(text.charAt(bracePos))) {
      bracePos += 1;
    }
    if (bracePos >= text.length || text.charAt(bracePos) !== '{') {
      continue;
    }
    const obj = jsonObjectAt(text, bracePos);
    if (obj.length > 0) {
      result.text = obj;
      result.keyPos = keyPos;
      return result;
    }
  }
}

function ensureStreamReachableText(status: number, error: string, label: string): void {
  if (status === 0) {
    throw new ResolveError(label + '直播间流无法连接：' + (error.length > 0 ? error : '网络错误'));
  }
  if (status === 403) {
    throw new ResolveError(label + '直播间流拒绝访问（HTTP 403，可能已下播或链接已失效）');
  }
  if (status >= 400) {
    throw new ResolveError(label + '直播间流不可用（HTTP ' + status + '，可能已下播）');
  }
  if (status < 200 || status >= 300) {
    throw new ResolveError(label + '直播间流无法连接（HTTP ' + status + '）');
  }
}

async function checkStreamReachable(streamUrl: string, headers: Map<string, string>, label: string,
                                    cancel: CancelFlag | null): Promise<void> {
  if (cancel !== null) {
    cancel.throwIfCancelled();
  }
  const probe = await probeUrl(streamUrl, headers, 8000, 4096, cancel);
  ensureStreamReachableText(probe.status, probe.error, label);
}

export async function resolveStream(rawInput: string, cancel: CancelFlag | null): Promise<ResolvedStream> {
  const input = normalizeInput(rawInput);
  const scheme = firstGroup(input, '^([a-zA-Z][a-zA-Z0-9+.-]*)://');
  if (scheme === 'rtmp' || scheme === 'rtmps' || scheme === 'rtsp') {
    throw new ResolveError('移动端暂不支持 RTMP/RTSP 直播录制，请使用 HLS 或 MP4 链接');
  }
  if (scheme !== 'http' && scheme !== 'https') {
    throw new ResolveError('不支持的直播地址格式');
  }
  const host = hostOf(input);
  const path = pathOf(input).toLowerCase();
  if (host === 'live.douyin.com' || host === 'v.douyin.com') {
    return await resolveDouyin(input, cancel);
  }
  if (host === 'channels.weixin.qq.com' && (path.endsWith('/pages/live') || path.indexOf('/pages/live/') >= 0)) {
    return await resolveWechatChannels(input, cancel);
  }
  if (host === 'live.kuaishou.com' || host === 'v.kuaishou.com') {
    return await resolveKuaishou(input, cancel);
  }
  if (host === 'live.bilibili.com' || host === 'b23.tv') {
    return await resolveBilibili(input, cancel);
  }
  return await resolveDirect(input, cancel);
}

async function resolveDirect(input: string, cancel: CancelFlag | null): Promise<ResolvedStream> {
  const probeHeaders = new Map<string, string>();
  probeHeaders.set('User-Agent', 'LiveMixStudio/1.0');
  probeHeaders.set('Accept', '*/*');
  probeHeaders.set('Range', 'bytes=0-8191');
  const probe = await probeUrl(input, probeHeaders, 8000, 8192, cancel);
  const baseHeaders = new Map<string, string>();
  baseHeaders.set('User-Agent', 'LiveMixStudio/1.0');
  baseHeaders.set('Accept', '*/*');
  const path = pathOf(input).toLowerCase();
  const result = new ResolvedStream();
  result.headers = baseHeaders;
  result.title = linkTitle(input);
  if (probe.status === 0) {
    if (path.endsWith('.mp4') || path.endsWith('.m4v') || path.endsWith('.mov')) {
      result.url = input;
      result.kind = 'direct';
      result.fileExtension = path.endsWith('.m4v') ? 'm4v' : (path.endsWith('.mov') ? 'mov' : 'mp4');
      return result;
    }
    if (path.endsWith('.m3u8')) {
      result.url = input;
      result.kind = 'hls';
      result.fileExtension = 'ts';
      return result;
    }
    throw new ResolveError('无法连接直播源：' + (probe.error.length > 0 ? probe.error : '网络错误'));
  }
  if (probe.status >= 400) {
    throw new ResolveError('直播源不可用（HTTP ' + probe.status + '）');
  }
  const contentType = probe.contentType();
  const prefix = decodeUtf8(probe.bytes).replace(/^\uFEFF/, '').trimLeft();
  let isDirect = contentType.startsWith('video/mp4') || contentType.startsWith('video/quicktime') ||
    contentType.startsWith('application/mp4') || contentType.startsWith('video/x-m4v');
  if (!isDirect && probe.bytes.length >= 12) {
    const ftyp = String.fromCharCode(probe.bytes[4], probe.bytes[5], probe.bytes[6], probe.bytes[7]);
    if (ftyp === 'ftyp') {
      isDirect = true;
    }
  }
  if (contentType.indexOf('mpegurl') >= 0 || contentType.indexOf('m3u8') >= 0 || prefix.startsWith('#EXTM3U')) {
    result.url = input;
    result.kind = 'hls';
    result.fileExtension = 'ts';
    return result;
  }
  if (isDirect || path.endsWith('.mp4') || path.endsWith('.m4v') || path.endsWith('.mov')) {
    result.url = input;
    result.kind = 'direct';
    result.fileExtension = path.endsWith('.m4v') ? 'm4v' : (path.endsWith('.mov') ? 'mov' : 'mp4');
    return result;
  }
  result.url = input;
  result.kind = 'flv';
  result.fileExtension = 'flv';
  return result;
}

function decodeUtf8(data: Uint8Array): string {
  try {
    const decoder = util.TextDecoder.create('utf-8');
    return decoder.decodeToString(data);
  } catch (e) {
    return '';
  }
}

function browserHeaders(extra: string[][]): Map<string, string> {
  const headers = new Map<string, string>();
  headers.set('User-Agent', BROWSER_UA);
  for (let i = 0; i < extra.length; i++) {
    headers.set(extra[i][0], extra[i][1]);
  }
  return headers;
}

async function resolveDouyin(input: string, cancel: CancelFlag | null): Promise<ResolvedStream> {
  if (cancel !== null) {
    cancel.throwIfCancelled();
  }
  const pageHeaders = browserHeaders([
    ['Accept', 'text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8'],
    ['Accept-Language', 'zh-CN,zh;q=0.9'],
    ['Referer', 'https://live.douyin.com/']
  ]);
  const response = await httpGetText(input, pageHeaders, 25000, 16 * 1024 * 1024);
  if (response.code === 0 && response.buffer.byteLength === 0) {
    throw new ResolveError('抖音直播间解析失败：' + (response.error.length > 0 ? response.error : '网络错误'));
  }
  if (response.code >= 400) {
    throw new ResolveError('抖音直播间解析失败：页面返回 HTTP ' + response.code + '（房间不存在或链接已失效）。');
  }
  const html = response.text().replace(/\\"/g, '"');
  let roomId = firstGroup(pathOf(input), '^/(\\d+)');
  if (roomId.length === 0) {
    roomId = firstGroup(html, '"roomId"\\s*:\\s*"?(\\d+)');
  }
  if (roomId.length === 0) {
    roomId = firstGroup(html, '"room_id"\\s*:\\s*"?(\\d+)');
  }
  if (roomId.length === 0) {
    throw new ResolveError('抖音直播间解析失败：无法从链接中识别直播间号。');
  }
  let streamUrl = pullUrlMap(html, 'hls_pull_url_map');
  let kind = 'hls';
  if (streamUrl.length === 0) {
    streamUrl = douyinDecodeUrl(firstGroup(html, '"hls_pull_url"\\s*:\\s*"([^"]+)"'));
  }
  if (streamUrl.length === 0) {
    streamUrl = douyinDecodeUrl(firstGroup(html, 'https?://[^"]*\\.m3u8[^"]*'));
  }
  if (streamUrl.length === 0) {
    const flv = pullUrlMap(html, 'flv_pull_url');
    if (flv.length > 0) {
      streamUrl = flv;
      kind = 'flv';
    }
  }
  if (streamUrl.length === 0) {
    throw new ResolveError('抖音直播间解析失败：未找到直播流，可能未开播、已下播，或该直播需要登录才能观看。');
  }
  const probeHeaders = browserHeaders([
    ['Accept', '*/*'],
    ['Range', 'bytes=0-4095'],
    ['Referer', 'https://live.douyin.com/']
  ]);
  await checkStreamReachable(streamUrl, probeHeaders, '抖音', cancel);
  const result = new ResolvedStream();
  result.url = streamUrl;
  result.kind = kind;
  result.headers = browserHeaders([
    ['Accept', '*/*'],
    ['Referer', 'https://live.douyin.com/']
  ]);
  result.title = '抖音直播 ' + roomId;
  result.fileExtension = kind === 'hls' ? 'ts' : 'flv';
  return result;
}

function douyinDecodeUrl(url: string): string {
  return url.replace(/\\u0026/g, '&').replace(/\\u002F/g, '/').replace(/\\u003D/g, '=').replace(/\\\//g, '/');
}

function qualityUrl(record: Record<string, Object>): string {
  const preferred = ['HD1', 'FULL_HD1', 'SD1', 'SD2'];
  for (let i = 0; i < preferred.length; i++) {
    const url = getString(record, preferred[i]);
    if (url.toLowerCase().startsWith('http')) {
      return url;
    }
  }
  const keys: string[] = Object.keys(record);
  for (let i = 0; i < keys.length; i++) {
    const url = getString(record, keys[i]);
    if (url.toLowerCase().startsWith('http')) {
      return url;
    }
  }
  return '';
}

function pullUrlMap(html: string, key: string): string {
  const needle = '"' + key + '":';
  let from = 0;
  while (true) {
    const keyPos = html.indexOf(needle, from);
    if (keyPos < 0) {
      return '';
    }
    from = keyPos + needle.length;
    let bracePos = from;
    while (bracePos < html.length && /\s/.test(html.charAt(bracePos))) {
      bracePos += 1;
    }
    if (bracePos >= html.length || html.charAt(bracePos) !== '{') {
      continue;
    }
    const objText = jsonObjectAt(html, bracePos);
    if (objText.length === 0) {
      continue;
    }
    const obj = parseJsonObject(objText);
    if (obj === null) {
      continue;
    }
    const url = qualityUrl(obj);
    if (url.length > 0) {
      return url;
    }
  }
}

function preferHttps(url: string): string {
  if (url.toLowerCase().startsWith('http://')) {
    return 'https://' + url.slice(7);
  }
  return url;
}

async function resolveWechatChannels(input: string, cancel: CancelFlag | null): Promise<ResolvedStream> {
  if (cancel !== null) {
    cancel.throwIfCancelled();
  }
  const exportId = queryParam(input, 'eid');
  const shortUri = queryParam(input, 'id');
  if (exportId.length === 0 && shortUri.length === 0) {
    throw new ResolveError('视频号直播间解析失败：链接缺少直播间参数。');
  }
  const payload: WechatLiveInfoPayload = {
    baseReq: new WechatBaseReq(),
    needQrcodeUrl: false
  };
  if (exportId.length > 0) {
    payload.exportId = exportId;
  }
  if (shortUri.length > 0) {
    payload.shortUri = shortUri;
  }
  const headers = browserHeaders([
    ['Accept', 'application/json, text/plain, */*'],
    ['Origin', 'https://channels.weixin.qq.com'],
    ['Referer', input]
  ]);
  const response = await httpPostJson('https://channels.weixin.qq.com/finder-preview/api/live/get_live_info',
    payload as Object, headers, 20000, 2 * 1024 * 1024);
  if (response.code === 0) {
    throw new ResolveError('视频号直播间解析失败：' + (response.error.length > 0 ? response.error : '网络错误'));
  }
  if (response.code >= 400) {
    throw new ResolveError('视频号直播间解析失败：接口返回 HTTP ' + response.code + '（链接可能已失效）。');
  }
  const root = parseJsonObject(response.text());
  if (root === null) {
    throw new ResolveError('视频号直播间解析失败：直播信息格式异常。');
  }
  const errCode = getNumber(root, 'errCode');
  let errMsg = getString(root, 'errMsg').trim();
  if (errMsg.length === 0) {
    errMsg = getString(getObject(root, 'error'), 'message').trim();
  }
  if (errCode !== 0) {
    throw new ResolveError('视频号直播间解析失败：' + (errMsg.length > 0 ? errMsg : '接口返回错误。'));
  }
  const liveInfo = getObject(getObject(root, 'data'), 'liveInfo');
  if (liveInfo === null || Object.keys(liveInfo).length === 0) {
    throw new ResolveError('视频号直播间解析失败：' +
      (errMsg.length === 0 ? '未获取到直播信息，可能未开播、已下播，或链接已失效。' : errMsg + '（链接可能已失效）'));
  }
  if (liveInfo['noPermission'] === true) {
    const wording = getString(liveInfo, 'noPermissionWording').trim();
    throw new ResolveError('视频号直播间解析失败：' + (wording.length > 0 ? wording : '无观看权限。'));
  }
  const liveStatus = getNumber(liveInfo, 'liveStatus');
  if (liveStatus === 2) {
    throw new ResolveError('视频号直播间解析失败：直播已结束。');
  }
  if (liveStatus !== 1) {
    throw new ResolveError('视频号直播间解析失败：当前未开播。');
  }
  let streamUrl = getString(getObject(liveInfo, 'hlsStreamInfo'), 'liveCdnUrl').trim();
  let kind = 'hls';
  if (streamUrl.length === 0) {
    streamUrl = getString(getObject(liveInfo, 'flvStreamInfo'), 'liveCdnUrl').trim();
    if (streamUrl.length > 0) {
      kind = 'flv';
    }
  }
  if (streamUrl.length === 0) {
    throw new ResolveError('视频号直播间解析失败：暂未找到可用直播流。');
  }
  streamUrl = preferHttps(streamUrl);
  const probeHeaders = browserHeaders([
    ['Accept', '*/*'],
    ['Range', 'bytes=0-4095'],
    ['Referer', 'https://channels.weixin.qq.com/']
  ]);
  await checkStreamReachable(streamUrl, probeHeaders, '视频号', cancel);
  const authorName = getString(getObject(liveInfo, 'authorInfo'), 'nickname').trim();
  const result = new ResolvedStream();
  result.url = streamUrl;
  result.kind = kind;
  result.headers = browserHeaders([
    ['Accept', '*/*'],
    ['Referer', 'https://channels.weixin.qq.com/']
  ]);
  result.title = authorName.length > 0 ? '视频号直播 ' + authorName : linkTitle(input);
  result.fileExtension = kind === 'hls' ? 'ts' : 'flv';
  return result;
}

function httpsUrl(value: string): string {
  const trimmed = value.trim();
  if (trimmed.toLowerCase().startsWith('http')) {
    return preferHttps(trimmed);
  }
  return '';
}

function kuaishouFlvUrl(quality: Record<string, Object> | null): string {
  if (quality === null) {
    return '';
  }
  const directKeys = ['flvPlayUrl', 'playUrl'];
  for (let i = 0; i < directKeys.length; i++) {
    const url = getString(quality, directKeys[i]).trim();
    if (url.toLowerCase().startsWith('http')) {
      return url;
    }
  }
  const adaptation = getObject(quality, 'adaptationSet');
  const reps = getArray(adaptation, 'representation');
  if (reps === null) {
    return '';
  }
  let bestUrl = '';
  let bestBitrate = -1;
  let bestHidden = true;
  for (let i = 0; i < reps.length; i++) {
    const rep = toRecordValue(reps[i]);
    if (rep === null) {
      continue;
    }
    const url = getString(rep, 'url').trim();
    if (!url.toLowerCase().startsWith('http')) {
      continue;
    }
    const hidden = rep['hidden'] === true;
    const bitrate = getNumber(rep, 'bitrate');
    const better = bestUrl.length === 0 || (bestHidden && !hidden) || (bestHidden === hidden && bitrate > bestBitrate);
    if (better) {
      bestUrl = url;
      bestBitrate = bitrate;
      bestHidden = hidden;
    }
  }
  return bestUrl;
}

function toRecordValue(value: Object | null | undefined): Record<string, Object> | null {
  if (value === null || value === undefined) {
    return null;
  }
  if (typeof value !== 'object') {
    return null;
  }
  return value as Record<string, Object>;
}

async function resolveKuaishou(input: string, cancel: CancelFlag | null): Promise<ResolvedStream> {
  if (cancel !== null) {
    cancel.throwIfCancelled();
  }
  const headers = browserHeaders([
    ['Accept', 'text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8'],
    ['Accept-Language', 'zh-CN,zh;q=0.9'],
    ['Referer', 'https://live.kuaishou.com/']
  ]);
  const response = await httpGetText(input, headers, 25000, 16 * 1024 * 1024);
  if (response.code === 0 && response.buffer.byteLength === 0) {
    throw new ResolveError('快手直播间解析失败：' + (response.error.length > 0 ? response.error : '网络错误'));
  }
  if (response.code >= 400) {
    throw new ResolveError('快手直播间解析失败：页面返回 HTTP ' + response.code + '（链接可能已失效）。');
  }
  const html = response.text();
  let live = false;
  let knownLiveState = false;
  const livingPos = html.indexOf('"isLiving":');
  if (livingPos >= 0) {
    let valuePos = livingPos + '"isLiving":'.length;
    while (valuePos < html.length && /\s/.test(html.charAt(valuePos))) {
      valuePos += 1;
    }
    if (html.startsWith('true', valuePos)) {
      live = true;
      knownLiveState = true;
    } else if (html.startsWith('false', valuePos)) {
      knownLiveState = true;
    }
  }
  const liveObj = jsonObjectAtKey(html, 'liveStream', 0);
  const errorObj = jsonObjectAtKey(html, 'errorType', Math.max(0, liveObj.keyPos));
  let errorType = 0;
  let errorTitle = '';
  if (errorObj.text.length > 0) {
    const parsedError = parseJsonObject(errorObj.text);
    if (parsedError !== null) {
      errorType = getNumber(parsedError, 'type');
      errorTitle = getString(parsedError, 'title').trim();
    }
  }
  if (errorType === 2 || errorTitle.indexOf('请求过快') >= 0) {
    throw new ResolveError('快手直播间解析失败：请求过快，请稍后重试。');
  }
  if (liveObj.text.length === 0) {
    if (knownLiveState && !live) {
      throw new ResolveError('快手直播间解析失败：当前未开播或直播已结束。');
    }
    throw new ResolveError('快手直播间解析失败：未找到直播流，可能未开播、已下播，或链接已失效。');
  }
  const liveStream = parseJsonObject(liveObj.text);
  if (liveStream === null) {
    throw new ResolveError('快手直播间解析失败：直播信息格式异常。');
  }
  const authorObj = jsonObjectAtKey(html, 'author', Math.max(0, liveObj.keyPos));
  let authorName = '';
  if (authorObj.text.length > 0) {
    const authorRecord = parseJsonObject(authorObj.text);
    authorName = getString(authorRecord, 'name').trim();
  }
  const playUrls = getObject(liveStream, 'playUrls');
  const h264 = getObject(playUrls, 'h264');
  let streamUrl = httpsUrl(getString(h264, 'hlsPlayUrl'));
  let kind = 'hls';
  if (streamUrl.length === 0) {
    streamUrl = httpsUrl(getString(liveStream, 'hlsPlayUrl'));
  }
  if (streamUrl.length === 0) {
    const flv = kuaishouFlvUrl(h264);
    if (flv.length > 0) {
      streamUrl = preferHttps(flv);
      kind = 'flv';
    }
  }
  if (streamUrl.length === 0) {
    const hevcFlv = kuaishouFlvUrl(getObject(playUrls, 'hevc'));
    if (hevcFlv.length > 0) {
      streamUrl = preferHttps(hevcFlv);
      kind = 'flv';
    }
  }
  if (streamUrl.length === 0) {
    throw new ResolveError('快手直播间解析失败：暂未找到可用直播流，可能主播尚未推流。');
  }
  const probeHeaders = browserHeaders([
    ['Accept', '*/*'],
    ['Range', 'bytes=0-4095'],
    ['Referer', 'https://live.kuaishou.com/']
  ]);
  await checkStreamReachable(streamUrl, probeHeaders, '快手', cancel);
  const result = new ResolvedStream();
  result.url = streamUrl;
  result.kind = kind;
  result.headers = browserHeaders([
    ['Accept', '*/*'],
    ['Referer', 'https://live.kuaishou.com/']
  ]);
  result.title = authorName.length > 0 ? '快手直播 ' + authorName : linkTitle(input);
  result.fileExtension = kind === 'hls' ? 'ts' : 'flv';
  return result;
}

function bilibiliRoomId(url: string): string {
  return firstGroup(url, '^/(?:h5/|blanc/)?(\\d+)(?:/|$)');
}

function bilibiliCodecObject(streams: Object[], protocolName: string, formatName: string,
                             codecName: string): Record<string, Object> | null {
  for (let i = 0; i < streams.length; i++) {
    const stream = toRecordValue(streams[i]);
    if (stream === null || getString(stream, 'protocol_name') !== protocolName) {
      continue;
    }
    const formats = getArray(stream, 'format');
    if (formats === null) {
      continue;
    }
    for (let j = 0; j < formats.length; j++) {
      const format = toRecordValue(formats[j]);
      if (format === null || getString(format, 'format_name') !== formatName) {
        continue;
      }
      const codecs = getArray(format, 'codec');
      if (codecs === null) {
        continue;
      }
      for (let k = 0; k < codecs.length; k++) {
        const codec = toRecordValue(codecs[k]);
        if (codec !== null && getString(codec, 'codec_name') === codecName) {
          return codec;
        }
      }
    }
  }
  return null;
}

function bilibiliStreamUrl(codec: Record<string, Object>): string {
  const baseUrl = getString(codec, 'base_url').trim();
  const urlInfos = getArray(codec, 'url_info');
  if (urlInfos === null) {
    return '';
  }
  for (let i = 0; i < urlInfos.length; i++) {
    const info = toRecordValue(urlInfos[i]);
    if (info === null) {
      continue;
    }
    let host = getString(info, 'host').trim();
    const extra = getString(info, 'extra').trim();
    if (host.length === 0) {
      continue;
    }
    if (host.startsWith('//')) {
      host = 'https:' + host;
    }
    let url = '';
    if (baseUrl.toLowerCase().startsWith('http')) {
      url = baseUrl;
    } else if (baseUrl.startsWith('/')) {
      url = host + baseUrl;
    } else if (baseUrl.length > 0) {
      url = host + '/' + baseUrl;
    } else {
      url = host;
    }
    if (extra.length > 0) {
      if (url.endsWith('?') || url.endsWith('&')) {
        url += extra;
      } else if (url.indexOf('?') >= 0) {
        url += '&' + extra;
      } else {
        url += '?' + extra;
      }
    }
    if (url.toLowerCase().startsWith('http')) {
      return url;
    }
  }
  return '';
}

class BilibiliStreamPick {
  url: string = '';
  kind: string = 'hls';
}

function bilibiliStreamFromPlayInfo(data: Record<string, Object>): BilibiliStreamPick | null {
  const playurl = getObject(getObject(data, 'playurl_info'), 'playurl');
  const streams = getArray(playurl, 'stream');
  if (streams === null) {
    return null;
  }
  const protos = ['http_hls', 'http_hls', 'http_stream', 'http_hls', 'http_stream'];
  const formats = ['ts', 'fmp4', 'flv', 'ts', 'flv'];
  const codecs = ['avc', 'avc', 'avc', 'hevc', 'hevc'];
  const kinds = ['hls', 'hls', 'flv', 'hls', 'flv'];
  for (let i = 0; i < protos.length; i++) {
    const codec = bilibiliCodecObject(streams, protos[i], formats[i], codecs[i]);
    if (codec === null) {
      continue;
    }
    const url = bilibiliStreamUrl(codec);
    if (url.length > 0) {
      const pick = new BilibiliStreamPick();
      pick.url = url;
      pick.kind = kinds[i];
      return pick;
    }
  }
  return null;
}

async function resolveBilibili(input: string, cancel: CancelFlag | null): Promise<ResolvedStream> {
  if (cancel !== null) {
    cancel.throwIfCancelled();
  }
  let roomId = bilibiliRoomId(pathOf(input));
  if (roomId.length === 0) {
    const pageHeaders = browserHeaders([
      ['Accept', 'text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8'],
      ['Accept-Language', 'zh-CN,zh;q=0.9'],
      ['Referer', 'https://live.bilibili.com/']
    ]);
    const page = await httpGetText(input, pageHeaders, 20000, 2 * 1024 * 1024);
    if (page.code === 0) {
      throw new ResolveError('B站直播间解析失败：' + (page.error.length > 0 ? page.error : '网络错误'));
    }
    if (page.code >= 400) {
      throw new ResolveError('B站直播间解析失败：页面返回 HTTP ' + page.code + '（链接可能已失效）。');
    }
    const html = page.text();
    roomId = firstGroup(html, 'live\\.bilibili\\.com/(?:h5/|blanc/)?(\\d+)');
    if (roomId.length === 0) {
      roomId = firstGroup(html, '"room_id"\\s*:\\s*"?(\\d+)');
    }
    if (roomId.length === 0) {
      throw new ResolveError('B站直播间解析失败：无法从链接中识别直播间号。');
    }
  }
  const apiHeaders = browserHeaders([
    ['Accept', 'application/json, text/plain, */*'],
    ['Accept-Language', 'zh-CN,zh;q=0.9'],
    ['Referer', 'https://live.bilibili.com/']
  ]);
  const infoResp = await httpGetText('https://api.live.bilibili.com/room/v1/Room/get_info?room_id=' + roomId,
    apiHeaders, 20000, 2 * 1024 * 1024);
  if (infoResp.code === 0) {
    throw new ResolveError('B站直播间解析失败：' + (infoResp.error.length > 0 ? infoResp.error : '网络错误'));
  }
  if (infoResp.code >= 400) {
    throw new ResolveError('B站直播间解析失败：接口返回 HTTP ' + infoResp.code + '（链接可能已失效）。');
  }
  const infoRoot = parseJsonObject(infoResp.text());
  if (infoRoot === null) {
    throw new ResolveError('B站直播间解析失败：直播间信息格式异常。');
  }
  if (getNumber(infoRoot, 'code') !== 0) {
    const message = (getString(infoRoot, 'msg').length > 0 ? getString(infoRoot, 'msg') : getString(infoRoot, 'message')).trim();
    throw new ResolveError('B站直播间解析失败：' + (message.length > 0 ? message : '接口返回错误。'));
  }
  const infoData = getObject(infoRoot, 'data');
  if (infoData === null || Object.keys(infoData).length === 0) {
    throw new ResolveError('B站直播间解析失败：未获取到直播间信息，可能房间不存在或链接已失效。');
  }
  const realRoomId = getNumber(infoData, 'room_id');
  if (realRoomId > 0) {
    roomId = Math.floor(realRoomId).toString();
  }
  const roomTitle = getString(infoData, 'title').trim();
  if (getNumber(infoData, 'live_status') !== 1) {
    throw new ResolveError('B站直播间解析失败：当前未开播或直播已结束。');
  }
  const playUrl = 'https://api.live.bilibili.com/xlive/web-room/v2/index/getRoomPlayInfo' +
    '?room_id=' + roomId + '&protocol=0,1&format=0,1,2&codec=0,1&qn=10000&platform=web&ptype=8&dolby=5&panorama=1';
  const playResp = await httpGetText(playUrl, apiHeaders, 20000, 2 * 1024 * 1024);
  if (playResp.code === 0) {
    throw new ResolveError('B站直播间解析失败：' + (playResp.error.length > 0 ? playResp.error : '网络错误'));
  }
  if (playResp.code >= 400) {
    throw new ResolveError('B站直播间解析失败：接口返回 HTTP ' + playResp.code + '（链接可能已失效）。');
  }
  const playRoot = parseJsonObject(playResp.text());
  if (playRoot === null) {
    throw new ResolveError('B站直播间解析失败：播放地址格式异常。');
  }
  if (getNumber(playRoot, 'code') !== 0) {
    const message = (getString(playRoot, 'msg').length > 0 ? getString(playRoot, 'msg') : getString(playRoot, 'message')).trim();
    throw new ResolveError('B站直播间解析失败：' + (message.length > 0 ? message : '接口返回错误。'));
  }
  const playData = getObject(playRoot, 'data');
  if (playData === null || Object.keys(playData).length === 0) {
    throw new ResolveError('B站直播间解析失败：未获取到播放地址，可能链接已失效。');
  }
  if (getNumber(playData, 'live_status') !== 1) {
    throw new ResolveError('B站直播间解析失败：当前未开播或直播已结束。');
  }
  const pick = bilibiliStreamFromPlayInfo(playData);
  if (pick === null) {
    throw new ResolveError('B站直播间解析失败：暂未找到可用直播流，可能主播尚未推流。');
  }
  const probeHeaders = browserHeaders([
    ['Accept', '*/*'],
    ['Range', 'bytes=0-4095'],
    ['Referer', 'https://live.bilibili.com/']
  ]);
  await checkStreamReachable(pick.url, probeHeaders, 'B站', cancel);
  const result = new ResolvedStream();
  result.url = pick.url;
  result.kind = pick.kind;
  result.headers = browserHeaders([
    ['Accept', '*/*'],
    ['Referer', 'https://live.bilibili.com/']
  ]);
  result.title = roomTitle.length > 0 ? roomTitle : 'B站直播 ' + roomId;
  result.fileExtension = pick.kind === 'hls' ? 'ts' : 'flv';
  return result;
}

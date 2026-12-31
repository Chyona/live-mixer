import { fileIo as fs } from '@kit.CoreFileKit';
import {
  ClipOptions,
  PromptOption,
  Source,
  Tab,
  Task,
  TaskStage,
  TaskType,
  ToastItem,
  Work,
  WorkCaption,
  copySource,
  copyTask,
  createRoute,
  Route,
  RouteName
} from '../model/Models';
import {
  TASK_DURATION_SEC,
  createWorkFromTask,
  stageTemplates,
  stageThresholds
} from '../data/MockData';
import { StateStore } from './StateStore';
import { ContextHolder } from '../platform/ContextHolder';
import {
  CancelFlag,
  CancelledError
} from '../net/Http';
import { verifyKey } from '../net/Gateway';
import { MODEL_OPTIONS, resolveModelId } from '../net/Endpoints';
import {
  ResolvedStream,
  linkTitle,
  resolveStream
} from '../media/LinkResolver';
import {
  downloadDirect,
  recordHls,
  recordStream
} from '../media/StreamRecorder';
import {
  convertToMp4File,
  deleteFileIfExists,
  detectPathContainer,
  ensureDir,
  fileSizeOf,
  probeMp4File,
  copyFileTo
} from '../media/MediaToolkit';
import {
  ClipJobRequest,
  ClipPipeline,
  GeneratedClip
} from '../pipeline/ClipPipeline';
import { formatHms } from '../ui/Theme';

const TICK_MS: number = 200;

function errorMessage(error: Object): string {
  const err = error as Error;
  if (err !== null && err !== undefined && typeof err.message === 'string' && err.message.length > 0) {
    return err.message;
  }
  return '未知错误';
}

function resolutionText(width: number, height: number): string {
  if (width <= 0 || height <= 0) {
    return '';
  }
  const minSide = Math.min(width, height);
  if (minSide >= 2160) {
    return '4K';
  }
  if (minSide >= 1440) {
    return '1440p';
  }
  if (minSide >= 1080) {
    return '1080p';
  }
  if (minSide >= 720) {
    return '720p';
  }
  return minSide + 'p';
}

function stageIndexFor(progress: number, thresholds: number[], stageCount: number): number {
  if (stageCount <= 0) {
    return 0;
  }
  if (progress >= 100) {
    return stageCount - 1;
  }
  for (let i = 0; i < thresholds.length; i++) {
    if (progress < thresholds[i]) {
      return Math.min(i, stageCount - 1);
    }
  }
  return stageCount - 1;
}

@Observed
export class AppStore {
  tab: Tab = 'home';
  stack: Route[] = [];
  apiKey: string = '';
  sources: Source[] = [];
  works: Work[] = [];
  tasks: Task[] = [];
  toast: ToastItem | null = null;
  prompts: PromptOption[] = [];

  private stateStore: StateStore | null = null;
  private initialized: boolean = false;
  private timerId: number = -1;
  private toastTimerId: number = -1;
  private seq: number = 0;
  private recordCancels: Map<string, CancelFlag> = new Map<string, CancelFlag>();
  private stopRequested: Set<string> = new Set<string>();
  private taskCancels: Map<string, CancelFlag> = new Map<string, CancelFlag>();
  private lastPersist: number = 0;
  private persistPending: boolean = false;

  private ensureInitialized(): void {
    if (this.initialized) {
      return;
    }
    const context = ContextHolder.get();
    if (context === null) {
      return;
    }
    const store = new StateStore(context);
    this.stateStore = store;
    this.prompts = store.loadPrompts();
    const persisted = store.load();
    const validSources: Source[] = [];
    for (let i = 0; i < persisted.sources.length; i++) {
      const item = persisted.sources[i];
      if (item.status === 'ready' && item.localPath.length > 0 && fileSizeOf(item.localPath) > 0) {
        validSources.push(item);
      }
    }
    const validWorks: Work[] = [];
    for (let i = 0; i < persisted.works.length; i++) {
      const item = persisted.works[i];
      if (item.localPath.length === 0 || fileSizeOf(item.localPath) > 0) {
        validWorks.push(item);
      }
    }
    const fixedTasks: Task[] = [];
    for (let i = 0; i < persisted.tasks.length; i++) {
      const item = copyTask(persisted.tasks[i]);
      if (item.status === 'running' || item.status === 'queued') {
        item.status = 'failed';
        item.failReason = '应用退出导致任务中断，请重试';
      }
      fixedTasks.push(item);
    }
    this.sources = validSources;
    this.works = validWorks;
    this.tasks = fixedTasks;
    this.apiKey = store.loadKey();
    this.initialized = true;
  }

  start(): void {
    this.ensureInitialized();
    if (this.timerId >= 0) {
      return;
    }
    this.timerId = setInterval(() => {
      this.tick();
    }, TICK_MS);
  }

  stop(): void {
    if (this.timerId >= 0) {
      clearInterval(this.timerId);
      this.timerId = -1;
    }
    if (this.toastTimerId >= 0) {
      clearTimeout(this.toastTimerId);
      this.toastTimerId = -1;
    }
    this.recordCancels.forEach((flag: CancelFlag) => {
      flag.cancel();
    });
    this.taskCancels.forEach((flag: CancelFlag) => {
      flag.cancel();
    });
  }

  private persistNow(): void {
    const store = this.stateStore;
    if (store === null) {
      return;
    }
    store.save(this.sources, this.tasks, this.works);
    this.lastPersist = Date.now();
    this.persistPending = false;
  }

  private persistThrottled(): void {
    if (Date.now() - this.lastPersist >= 1000) {
      this.persistNow();
    } else {
      this.persistPending = true;
    }
  }

  private updateSource(id: string, mutate: (item: Source) => void, persistImmediately: boolean = false): void {
    const next: Source[] = [];
    let changed = false;
    for (let i = 0; i < this.sources.length; i++) {
      const copy = copySource(this.sources[i]);
      if (copy.id === id) {
        mutate(copy);
        changed = true;
      }
      next.push(copy);
    }
    if (changed) {
      this.sources = next;
      if (persistImmediately) {
        this.persistNow();
      } else {
        this.persistThrottled();
      }
    }
  }

  private updateTasks(next: Task[], persistImmediately: boolean = false): void {
    this.tasks = next;
    if (persistImmediately) {
      this.persistNow();
    } else {
      this.persistThrottled();
    }
  }

  // ---- navigation -------------------------------------------------------

  switchTab(next: Tab): void {
    this.stack = [];
    this.tab = next;
  }

  push(route: Route): void {
    const next: Route[] = this.stack.slice();
    next.push(route);
    this.stack = next;
  }

  pushNamed(name: RouteName, id: string = ''): void {
    this.push(createRoute(name, id));
  }

  pop(): void {
    this.stack = this.stack.slice(0, Math.max(0, this.stack.length - 1));
  }

  replace(route: Route): void {
    if (this.stack.length === 0) {
      this.stack = [route];
      return;
    }
    const next: Route[] = this.stack.slice(0, this.stack.length - 1);
    next.push(route);
    this.stack = next;
  }

  resetToTab(next: Tab): void {
    this.stack = [];
    this.tab = next;
  }

  // ---- api key ----------------------------------------------------------

  verifyApiKey(key: string): Promise<string> {
    return verifyKey(key.trim());
  }

  saveApiKey(key: string): void {
    const trimmed = key.trim();
    this.apiKey = trimmed;
    const store = this.stateStore;
    if (store !== null) {
      store.saveKey(trimmed);
    }
  }

  // ---- toast ------------------------------------------------------------

  showToast(message: string, actionLabel: string = '', action: (() => void) | null = null): void {
    this.seq += 1;
    const id: number = this.seq;
    this.toast = {
      id: id,
      message: message,
      actionLabel: actionLabel,
      action: action
    };
    if (this.toastTimerId >= 0) {
      clearTimeout(this.toastTimerId);
    }
    this.toastTimerId = setTimeout(() => {
      if (this.toast !== null && this.toast.id === id) {
        this.toast = null;
      }
      this.toastTimerId = -1;
    }, 3200);
  }

  dismissToast(): void {
    this.toast = null;
  }

  runToastAction(): void {
    if (this.toast === null) {
      return;
    }
    const action = this.toast.action;
    this.toast = null;
    if (action !== null) {
      action();
    }
  }

  // ---- sources / 直播录制 -----------------------------------------------

  addLiveSource(rawInput: string): void {
    this.ensureInitialized();
    const raw = rawInput.trim();
    if (raw.length === 0) {
      return;
    }
    this.seq += 1;
    const timestamp = Date.now();
    const title = linkTitle(raw);
    const source: Source = {
      id: `s-${timestamp}-${this.seq}`,
      title: title.length > 0 ? title : '新直播源',
      kind: 'live',
      status: 'connecting',
      progress: 0,
      duration: '',
      durationSec: 0,
      resolution: '',
      createdAt: timestamp,
      coverIndex: this.sources.length % 6,
      localPath: '',
      recordedSec: 0
    };
    const next: Source[] = [source];
    for (let i = 0; i < this.sources.length; i++) {
      next.push(this.sources[i]);
    }
    this.sources = next;
    this.persistNow();
    this.showToast('已开始录制直播');
    this.startRecording(source.id, raw);
  }

  private startRecording(sourceId: string, raw: string): void {
    const cancel = new CancelFlag();
    this.recordCancels.set(sourceId, cancel);
    this.runRecording(sourceId, raw, cancel).catch(() => {
    });
  }

  private async runRecording(sourceId: string, raw: string, cancel: CancelFlag): Promise<void> {
    let outPath = '';
    let kindHint = '';
    const store = this.stateStore;
    const sourcesDir = store !== null ? store.sourcesDir : '';
    try {
      const resolved: ResolvedStream = await resolveStream(raw, cancel);
      kindHint = resolved.kind;
      if (this.sources.findIndex((item: Source) => item.id === sourceId) < 0) {
        return;
      }
      if (resolved.title.length > 0) {
        this.updateSource(sourceId, (item: Source) => {
          item.title = resolved.title;
        });
      }
      outPath = sourcesDir + '/' + sourceId + '.' + resolved.fileExtension;
      if (resolved.kind === 'direct') {
        this.updateSource(sourceId, (item: Source) => {
          item.status = 'recording';
          item.progress = 0;
          item.recordedSec = 0;
        }, true);
        await downloadDirect(resolved.url, resolved.headers, outPath, cancel, (percent: number) => {
          this.updateSource(sourceId, (item: Source) => {
            item.status = 'recording';
            item.progress = Math.min(100, Math.max(0, percent));
          });
        });
        await this.finishRecording(sourceId, outPath, 0, false);
      } else if (resolved.kind === 'hls') {
        this.updateSource(sourceId, (item: Source) => {
          item.status = 'recording';
          item.progress = -1;
          item.recordedSec = 0;
        }, true);
        const durationSec = await recordHls(resolved.url, resolved.headers, outPath, cancel, (sec: number) => {
          this.updateSource(sourceId, (item: Source) => {
            item.status = 'recording';
            item.progress = -1;
            item.recordedSec = sec;
          });
        });
        await this.finishRecording(sourceId, outPath, durationSec, false);
      } else {
        this.updateSource(sourceId, (item: Source) => {
          item.status = 'recording';
          item.progress = -1;
          item.recordedSec = 0;
        }, true);
        const durationSec = await recordStream(resolved.url, resolved.headers, outPath, cancel, (sec: number) => {
          this.updateSource(sourceId, (item: Source) => {
            item.status = 'recording';
            item.progress = -1;
            item.recordedSec = sec;
          });
        });
        await this.finishRecording(sourceId, outPath, durationSec, false);
      }
    } catch (error) {
      const stopped = this.stopRequested.delete(sourceId);
      const hasContent = outPath.length > 0 && fileSizeOf(outPath) > 0;
      const isCancel = error instanceof CancelledError || cancel.cancelled;
      if (stopped && hasContent && kindHint !== 'direct') {
        await this.finalizeStopped(sourceId, outPath);
      } else {
        if (outPath.length > 0) {
          deleteFileIfExists(outPath);
        }
        const exists = this.sources.findIndex((item: Source) => item.id === sourceId) >= 0;
        if (exists) {
          this.sources = this.sources.filter((item: Source) => item.id !== sourceId);
          this.persistNow();
        }
        if (stopped) {
          this.showToast('已停止录制');
        } else if (!isCancel && exists) {
          this.showToast('录制失败：' + errorMessage(error as Object));
        }
      }
    } finally {
      this.recordCancels.delete(sourceId);
      this.stopRequested.delete(sourceId);
    }
  }

  private async finishRecording(sourceId: string, filePath: string, fallbackDurationSec: number,
                                stopped: boolean): Promise<void> {
    let durationSec = fallbackDurationSec;
    let resolution = '';
    if (/\.(mp4|m4v|mov)$/i.test(filePath)) {
      try {
        const probe = probeMp4File(filePath);
        if (probe.durationMs > 0) {
          durationSec = Math.max(1, Math.round(probe.durationMs / 1000));
        }
        resolution = resolutionText(probe.width, probe.height);
      } catch (e) {
        // 使用录制器估算时长
      }
    }
    let exists = false;
    let title = '';
    for (let i = 0; i < this.sources.length; i++) {
      if (this.sources[i].id === sourceId) {
        exists = true;
        title = this.sources[i].title;
        break;
      }
    }
    if (!exists) {
      deleteFileIfExists(filePath);
      return;
    }
    if (durationSec <= 0 || fileSizeOf(filePath) <= 0) {
      deleteFileIfExists(filePath);
      this.sources = this.sources.filter((item: Source) => item.id !== sourceId);
      this.persistNow();
      this.showToast(stopped ? '已停止录制' : '录制失败：未获取到有效视频');
      return;
    }
    const finalDuration = durationSec;
    this.updateSource(sourceId, (item: Source) => {
      item.status = 'ready';
      item.progress = 100;
      item.duration = formatHms(finalDuration);
      item.durationSec = finalDuration;
      item.resolution = resolution;
      item.localPath = filePath;
      item.recordedSec = finalDuration;
    }, true);
    this.showToast(stopped ? '已停止录制' : '直播录制完成：' + title);
  }

  private async finalizeStopped(sourceId: string, filePath: string): Promise<void> {
    let recorded = 0;
    let found = false;
    for (let i = 0; i < this.sources.length; i++) {
      if (this.sources[i].id === sourceId) {
        recorded = this.sources[i].recordedSec;
        found = true;
        break;
      }
    }
    if (!found) {
      deleteFileIfExists(filePath);
      return;
    }
    let durationSec = recorded;
    let resolution = '';
    if (/\.(mp4|m4v|mov)$/i.test(filePath)) {
      try {
        const probe = probeMp4File(filePath);
        if (probe.durationMs > 0) {
          durationSec = Math.max(1, Math.round(probe.durationMs / 1000));
        }
        resolution = resolutionText(probe.width, probe.height);
      } catch (e) {
        // ignore
      }
    }
    if (durationSec <= 0) {
      deleteFileIfExists(filePath);
      this.sources = this.sources.filter((item: Source) => item.id !== sourceId);
      this.persistNow();
      this.showToast('已停止录制');
      return;
    }
    const finalDuration = durationSec;
    this.updateSource(sourceId, (item: Source) => {
      item.status = 'ready';
      item.progress = 100;
      item.duration = formatHms(finalDuration);
      item.durationSec = finalDuration;
      item.resolution = resolution;
      item.localPath = filePath;
      item.recordedSec = finalDuration;
    }, true);
    this.showToast('已停止录制');
  }

  stopRecording(id: string): void {
    const cancel = this.recordCancels.get(id);
    if (cancel !== undefined) {
      this.stopRequested.add(id);
      cancel.cancel();
      return;
    }
    if (this.sources.findIndex((item: Source) => item.id === id) >= 0) {
      this.sources = this.sources.filter((item: Source) => item.id !== id);
      this.persistNow();
      this.showToast('已停止录制');
    }
  }

  deleteSource(id: string): void {
    const cancel = this.recordCancels.get(id);
    if (cancel !== undefined) {
      cancel.cancel();
    }
    for (let i = 0; i < this.sources.length; i++) {
      if (this.sources[i].id === id && this.sources[i].localPath.length > 0) {
        deleteFileIfExists(this.sources[i].localPath);
      }
    }
    const store = this.stateStore;
    if (store !== null) {
      try {
        const files = fs.listFileSync(store.sourcesDir);
        for (let i = 0; i < files.length; i++) {
          if (files[i] === id || files[i].startsWith(id + '.') || files[i].startsWith(id + '_')) {
            deleteFileIfExists(store.sourcesDir + '/' + files[i]);
          }
        }
      } catch (e) {
        // ignore
      }
    }
    this.sources = this.sources.filter((item: Source) => item.id !== id);
    this.persistNow();
    this.showToast('已移除源视频');
  }

  async addLocalSources(uris: string[]): Promise<void> {
    this.ensureInitialized();
    if (uris.length === 0) {
      return;
    }
    const store = this.stateStore;
    if (store === null) {
      return;
    }
    let success = 0;
    let failed = 0;
    for (let i = 0; i < uris.length; i++) {
      const uri = uris[i];
      try {
        let displayName = uri;
        const slash = uri.lastIndexOf('/');
        if (slash >= 0) {
          displayName = uri.slice(slash + 1);
          try {
            displayName = decodeURIComponent(displayName);
          } catch (e) {
            // 保持原文件名
          }
        }
        const dot = displayName.lastIndexOf('.');
        const rawExt = dot >= 0 ? displayName.slice(dot + 1).toLowerCase() : '';
        const allowed = ['mp4', 'mov', 'm4v', 'mkv', 'flv', 'ts', 'm2ts', 'avi', 'webm', 'mpeg', 'mpg', 'wmv', '3gp'];
        const ext = allowed.indexOf(rawExt) >= 0 ? rawExt : 'mp4';
        const target = store.sourcesDir + '/import_' + Date.now() + '_' + i + '.' + ext;
        copyFileTo(uri, target);
        if (fileSizeOf(target) <= 0) {
          deleteFileIfExists(target);
          throw new Error('文件为空');
        }
        let finalPath = target;
        let container = detectPathContainer(target);
        if (container === 'ts' || container === 'flv') {
          const converted = target + '.mp4';
          convertToMp4File(target, converted);
          deleteFileIfExists(target);
          finalPath = converted;
          container = 'mp4';
        }
        if (container !== 'mp4') {
          deleteFileIfExists(finalPath);
          throw new Error('不支持的文件格式');
        }
        const probe = probeMp4File(finalPath);
        if (probe.durationMs <= 0 || !probe.hasVideo) {
          deleteFileIfExists(finalPath);
          throw new Error('没有视频轨道');
        }
        const durationSec = Math.max(1, Math.round(probe.durationMs / 1000));
        const now = Date.now();
        this.seq += 1;
        const source: Source = {
          id: `s-${now}-${this.seq}`,
          title: displayName,
          kind: 'local',
          status: 'ready',
          progress: 100,
          duration: formatHms(durationSec),
          durationSec: durationSec,
          resolution: resolutionText(probe.width, probe.height),
          createdAt: now,
          coverIndex: (this.sources.length + success) % 6,
          localPath: finalPath,
          recordedSec: durationSec
        };
        const next: Source[] = [source];
        for (let s = 0; s < this.sources.length; s++) {
          next.push(this.sources[s]);
        }
        this.sources = next;
        this.persistNow();
        success += 1;
      } catch (error) {
        failed += 1;
      }
    }
    if (success > 0) {
      this.showToast(failed === 0 ? `已导入 ${success} 个视频` : `已导入 ${success} 个视频，${failed} 个失败`);
    } else {
      this.showToast('导入失败：文件不可用或没有视频轨道');
    }
  }

  // ---- tasks ------------------------------------------------------------

  startClipTask(sourceId: string, options: ClipOptions): string {
    this.ensureInitialized();
    this.seq += 1;
    const timestamp = Date.now();
    let sourceTitle = '源视频';
    for (let i = 0; i < this.sources.length; i++) {
      if (this.sources[i].id === sourceId) {
        sourceTitle = this.sources[i].title;
        break;
      }
    }
    const templates = stageTemplates();
    const thresholds = stageThresholds();
    const emptyStages: TaskStage[] = templates.clip.map((stage: TaskStage): TaskStage => {
      return { label: stage.label, logs: [] };
    });
    const task: Task = {
      id: `t-${timestamp}-${this.seq}`,
      type: 'clip',
      title: `一键成片 · ${sourceTitle}`,
      subtitle: `${options.promptName} · ${options.count} 条成片`,
      stages: emptyStages,
      thresholds: thresholds.clip.slice(),
      progress: 0,
      status: 'queued',
      elapsed: 0,
      createdAt: timestamp,
      failReason: '',
      workId: '',
      sourceId: sourceId,
      resultCount: options.count,
      promptId: options.promptId,
      modelId: options.modelId,
      workIds: []
    };
    const next: Task[] = this.tasks.slice();
    next.push(task);
    this.tasks = next;
    this.persistNow();
    this.pumpQueue();
    return task.id;
  }

  startCreationTask(type: TaskType, title: string, subtitle: string = ''): string {
    this.ensureInitialized();
    this.seq += 1;
    const timestamp = Date.now();
    const templates = stageTemplates();
    const thresholds = stageThresholds();
    const task: Task = {
      id: `t-${timestamp}-${this.seq}`,
      type: type,
      title: title,
      subtitle: subtitle,
      stages: templates[type],
      thresholds: thresholds[type],
      progress: 0,
      status: 'queued',
      elapsed: 0,
      createdAt: timestamp,
      failReason: '',
      workId: '',
      sourceId: '',
      resultCount: 0,
      promptId: '',
      modelId: '',
      workIds: []
    };
    const next: Task[] = this.tasks.slice();
    next.push(task);
    this.tasks = next;
    this.persistNow();
    this.pumpQueue();
    return task.id;
  }

  private pumpQueue(): void {
    const hasRunning = this.tasks.some((task: Task) => task.status === 'running');
    if (hasRunning) {
      return;
    }
    let target: Task | undefined = undefined;
    for (let i = 0; i < this.tasks.length; i++) {
      if (this.tasks[i].status === 'queued') {
        if (target === undefined || this.tasks[i].createdAt < target.createdAt) {
          target = this.tasks[i];
        }
      }
    }
    if (target === undefined) {
      return;
    }
    const targetId = target.id;
    const next: Task[] = this.tasks.map((task: Task): Task => {
      const copy = copyTask(task);
      if (copy.id === targetId) {
        copy.status = 'running';
      }
      return copy;
    });
    this.tasks = next;
    this.persistNow();
    if (target.type === 'clip') {
      this.launchClip(targetId);
    }
  }

  private launchClip(taskId: string): void {
    if (this.taskCancels.has(taskId)) {
      return;
    }
    let task: Task | undefined = undefined;
    for (let i = 0; i < this.tasks.length; i++) {
      if (this.tasks[i].id === taskId) {
        task = this.tasks[i];
        break;
      }
    }
    if (task === undefined) {
      return;
    }
    let source: Source | undefined = undefined;
    for (let i = 0; i < this.sources.length; i++) {
      if (this.sources[i].id === task.sourceId) {
        source = this.sources[i];
        break;
      }
    }
    if (source === undefined || source.localPath.length === 0 || fileSizeOf(source.localPath) <= 0) {
      this.failClipTask(taskId, '源视频不可用，请重新录制或导入。');
      return;
    }
    if (this.apiKey.trim().length === 0) {
      this.failClipTask(taskId, '尚未配置 API 密钥。');
      return;
    }
    let prompt: PromptOption | undefined = undefined;
    for (let i = 0; i < this.prompts.length; i++) {
      if (this.prompts[i].id === task.promptId || this.prompts[i].name === task.promptId) {
        prompt = this.prompts[i];
        break;
      }
    }
    if (prompt === undefined && this.prompts.length > 0) {
      prompt = this.prompts[0];
    }
    if (prompt === undefined || prompt.content.trim().length === 0) {
      this.failClipTask(taskId, '未找到选片提示词。');
      return;
    }
    const store = this.stateStore;
    if (store === null) {
      this.failClipTask(taskId, '本地存储未初始化。');
      return;
    }
    let modelName = task.modelId.length > 0 ? task.modelId : '自动';
    for (let i = 0; i < MODEL_OPTIONS.length; i++) {
      if (MODEL_OPTIONS[i].id === task.modelId) {
        modelName = MODEL_OPTIONS[i].name;
        break;
      }
    }
    const request = new ClipJobRequest();
    request.taskId = taskId;
    request.sourceTitle = source.title;
    request.sourcePath = source.localPath;
    request.sourceDurationSec = source.durationSec;
    request.promptName = prompt.name;
    request.promptText = prompt.content;
    request.modelId = resolveModelId(task.modelId);
    request.targetCount = task.resultCount > 0 ? task.resultCount : 1;
    request.apiKey = this.apiKey.trim();
    request.workDir = store.tempDir + '/task_' + taskId;
    request.worksDir = store.worksDir;
    ensureDir(request.workDir);
    const cancel = new CancelFlag();
    this.taskCancels.set(taskId, cancel);
    this.runClip(taskId, request, cancel, prompt.name, modelName, source.title).catch(() => {
    });
  }

  private async runClip(taskId: string, request: ClipJobRequest, cancel: CancelFlag, promptName: string,
                        modelName: string, sourceTitle: string): Promise<void> {
    try {
      const pipeline = new ClipPipeline(request, (progress: number, log: string) => {
        this.applyTaskProgress(taskId, progress, log);
      });
      const clips: GeneratedClip[] = await pipeline.run(cancel);
      this.onClipDone(taskId, clips, promptName, modelName, sourceTitle);
    } catch (error) {
      if (error instanceof CancelledError || cancel.cancelled) {
        // cancelTask 已移除任务
      } else {
        this.failClipTask(taskId, errorMessage(error as Object));
      }
    } finally {
      this.taskCancels.delete(taskId);
    }
  }

  private applyTaskProgress(taskId: string, progress: number, log: string): void {
    const clamped = Math.min(100, Math.max(0, progress));
    let changed = false;
    const next: Task[] = this.tasks.map((task: Task): Task => {
      const copy = copyTask(task);
      if (copy.id !== taskId || copy.status !== 'running') {
        return copy;
      }
      changed = true;
      copy.progress = clamped;
      const stageIndex = stageIndexFor(clamped, copy.thresholds, copy.stages.length);
      if (stageIndex >= 0 && stageIndex < copy.stages.length) {
        const newStages: TaskStage[] = [];
        for (let i = 0; i < copy.stages.length; i++) {
          const logs: string[] = copy.stages[i].logs.slice();
          if (i === stageIndex) {
            logs.push(log);
            while (logs.length > 30) {
              logs.shift();
            }
          }
          newStages.push({ label: copy.stages[i].label, logs: logs });
        }
        copy.stages = newStages;
      }
      return copy;
    });
    if (changed) {
      this.updateTasks(next);
    }
  }

  private onClipDone(taskId: string, clips: GeneratedClip[], promptName: string, modelName: string,
                     sourceTitle: string): void {
    if (clips.length === 0) {
      this.failClipTask(taskId, '未生成任何成片');
      return;
    }
    const now = Date.now();
    const baseCount = this.works.length;
    const newWorks: Work[] = [];
    for (let i = 0; i < clips.length; i++) {
      const clip = clips[i];
      const topics: string[] = clip.topics.length > 0 ? clip.topics : ['直播切片'];
      const detail: string[] = [
        '来源：' + sourceTitle,
        '提示词：' + promptName + ' · 模型：' + modelName,
        '批次：' + clip.batchTotal + ' 条成片中的第 ' + clip.batchIndex + ' 条',
        '画幅：9:16 竖屏（1080 × 1920）',
        '输出：9:16 竖屏 MP4 成片（云端渲染）'
      ];
      const caption: WorkCaption = {
        title: clip.title,
        desc: clip.description,
        topics: topics.slice()
      };
      this.seq += 1;
      const work: Work = {
        id: `w-${now}-${i}-${this.seq}`,
        title: clip.title,
        kind: 'clip',
        durationSec: clip.durationSec,
        createdAt: now + i,
        coverIndex: (baseCount + i) % 6,
        caption: caption,
        detail: detail,
        localPath: clip.filePath,
        videoUrl: clip.videoUrl
      };
      newWorks.push(work);
    }
    const firstWork = newWorks[0];
    const workIds: string[] = newWorks.map((item: Work) => item.id);
    const nextTasks: Task[] = this.tasks.map((task: Task): Task => {
      const copy = copyTask(task);
      if (copy.id === taskId) {
        copy.status = 'done';
        copy.progress = 100;
        copy.workId = firstWork.id;
        copy.workIds = workIds;
      }
      return copy;
    });
    this.tasks = nextTasks;
    const nextWorks: Work[] = [];
    for (let i = 0; i < newWorks.length; i++) {
      nextWorks.push(newWorks[i]);
    }
    for (let i = 0; i < this.works.length; i++) {
      nextWorks.push(this.works[i]);
    }
    this.works = nextWorks;
    this.persistNow();
    this.showToast(`「${firstWork.title}」已生成`, '查看', () => {
      this.push(createRoute('work', firstWork.id));
    });
    this.pumpQueue();
  }

  private failClipTask(taskId: string, message: string): void {
    let changed = false;
    const next: Task[] = this.tasks.map((task: Task): Task => {
      const copy = copyTask(task);
      if (copy.id !== taskId || copy.status !== 'running') {
        return copy;
      }
      changed = true;
      const stageIndex = stageIndexFor(copy.progress, copy.thresholds, copy.stages.length);
      const newStages: TaskStage[] = [];
      for (let i = 0; i < copy.stages.length; i++) {
        const logs: string[] = copy.stages[i].logs.slice();
        if (i === stageIndex) {
          logs.push(message);
          while (logs.length > 30) {
            logs.shift();
          }
        }
        newStages.push({ label: copy.stages[i].label, logs: logs });
      }
      copy.stages = newStages;
      copy.status = 'failed';
      copy.failReason = message;
      return copy;
    });
    if (changed) {
      this.updateTasks(next, true);
      this.showToast('任务失败：' + message);
      this.pumpQueue();
    }
  }

  cancelTask(id: string): void {
    const cancel = this.taskCancels.get(id);
    if (cancel !== undefined) {
      cancel.cancel();
      this.taskCancels.delete(id);
    }
    this.tasks = this.tasks.filter((task: Task) => task.id !== id);
    this.persistNow();
    this.showToast('已取消任务');
    this.pumpQueue();
  }

  retryTask(id: string): void {
    const task = this.tasks.find((item: Task) => item.id === id);
    if (task === undefined || task.status !== 'failed') {
      return;
    }
    if (task.type === 'clip') {
      const templates = stageTemplates();
      const thresholds = stageThresholds();
      const next: Task[] = this.tasks.map((item: Task): Task => {
        const copy = copyTask(item);
        if (copy.id === id) {
          copy.status = 'queued';
          copy.progress = 0;
          copy.failReason = '';
          copy.workIds = [];
          copy.elapsed = 0;
          copy.stages = templates.clip.map((stage: TaskStage): TaskStage => {
            return { label: stage.label, logs: [] };
          });
          copy.thresholds = thresholds.clip.slice();
        }
        return copy;
      });
      this.updateTasks(next, true);
      this.showToast('已重新开始任务');
      this.pumpQueue();
      return;
    }
    const active: boolean = this.hasActiveTask(id);
    let found: number = task.thresholds.findIndex((threshold: number) => task.progress < threshold);
    if (found < 0) {
      found = 0;
    }
    const startProgress: number = found === 0 ? 0 : task.thresholds[found - 1];
    const next: Task[] = this.tasks.map((item: Task): Task => {
      const copy = copyTask(item);
      if (copy.id === id) {
        copy.status = active ? 'queued' : 'running';
        copy.progress = startProgress;
        copy.failReason = '';
      }
      return copy;
    });
    this.tasks = next;
    this.persistNow();
    this.showToast('已重新开始任务');
    this.pumpQueue();
  }

  queuePosition(taskId: string): number {
    const queued: Task[] = this.tasks
      .filter((task: Task) => task.status === 'queued')
      .sort((a: Task, b: Task) => a.createdAt - b.createdAt);
    const index: number = queued.findIndex((task: Task) => task.id === taskId);
    return index >= 0 ? index + 1 : 0;
  }

  // ---- simulation timer (elapsed + 非直播切片任务) -----------------------

  private tick(): void {
    let tasksChanged = false;
    let completedSimulatedId = '';
    const nextTasks: Task[] = this.tasks.map((task: Task): Task => {
      if (task.status !== 'running') {
        return task;
      }
      tasksChanged = true;
      const copy = copyTask(task);
      copy.elapsed = Math.round((copy.elapsed + TICK_MS / 1000) * 10) / 10;
      if (copy.type !== 'clip') {
        const duration = TASK_DURATION_SEC[copy.type];
        copy.progress = Math.min(100, copy.progress + 100 / (duration * (1000 / TICK_MS)));
        if (copy.progress >= 100) {
          completedSimulatedId = copy.id;
        }
      }
      return copy;
    });
    if (tasksChanged) {
      this.tasks = nextTasks;
      this.persistPending = true;
    }
    if (completedSimulatedId.length > 0) {
      this.finalizeSimulatedTask(completedSimulatedId);
    }
    if (!this.tasks.some((task: Task) => task.status === 'running')) {
      this.pumpQueue();
    }
    if (this.persistPending && Date.now() - this.lastPersist >= 1000) {
      this.persistNow();
    }
  }

  private finalizeSimulatedTask(taskId: string): void {
    const task = this.tasks.find((item: Task) => item.id === taskId);
    if (task === undefined || task.status === 'done') {
      return;
    }
    this.seq += 1;
    const work: Work = createWorkFromTask(task, this.works.length, this.seq);
    const updatedTasks: Task[] = this.tasks.map((item: Task): Task => {
      const copy = copyTask(item);
      if (copy.id === taskId) {
        copy.status = 'done';
        copy.progress = 100;
        copy.workId = work.id;
      }
      return copy;
    });
    this.tasks = updatedTasks;
    const nextWorks: Work[] = [work];
    for (let i = 0; i < this.works.length; i++) {
      nextWorks.push(this.works[i]);
    }
    this.works = nextWorks;
    this.persistNow();
    this.showToast(`「${work.title}」已生成`, '查看', () => {
      this.push(createRoute('work', work.id));
    });
    this.pumpQueue();
  }

  private hasActiveTask(excludeId: string = ''): boolean {
    return this.tasks.some((task: Task) => {
      return task.id !== excludeId && (task.status === 'running' || task.status === 'queued');
    });
  }

  activeTasksSorted(): Task[] {
    return this.tasks
      .filter((task: Task) => task.status === 'running' || task.status === 'queued')
      .sort((a: Task, b: Task) => {
        if (a.status !== b.status) {
          return a.status === 'running' ? -1 : 1;
        }
        return a.createdAt - b.createdAt;
      });
  }

  activeTaskFor(sourceId: string): Task | undefined {
    return this.tasks.find((task: Task) => task.sourceId === sourceId &&
      (task.status === 'running' || task.status === 'queued'));
  }

  workById(workId: string): Work | undefined {
    return this.works.find((item: Work) => item.id === workId);
  }

  taskById(taskId: string): Task | undefined {
    return this.tasks.find((item: Task) => item.id === taskId);
  }
}

export const appStore: AppStore = new AppStore();

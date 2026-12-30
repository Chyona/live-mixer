import {
  ClipOptions,
  copySource,
  copyTask,
  createRoute,
  Route,
  RouteName,
  Source,
  Tab,
  Task,
  TaskStage,
  TaskType,
  ToastItem,
  Work
} from '../model/Models';
import {
  COVERS,
  createWorkFromTask,
  initialSources,
  initialTasks,
  initialWorks,
  stageTemplates,
  stageThresholds,
  TASK_DURATION_SEC
} from '../data/MockData';

const TICK_MS: number = 200;

@Observed
export class AppStore {
  tab: Tab = 'home';
  stack: Route[] = [];
  apiKey: string = '';
  sources: Source[] = [];
  works: Work[] = [];
  tasks: Task[] = [];
  toast: ToastItem | null = null;

  private timerId: number = -1;
  private toastTimerId: number = -1;
  private seq: number = 0;

  constructor() {
    const now: number = Date.now();
    this.sources = initialSources(now);
    this.works = initialWorks(now);
    this.tasks = initialTasks(now);
  }

  start(): void {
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

  // ---- API key ----------------------------------------------------------

  saveApiKey(key: string): void {
    this.apiKey = key.trim();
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

  // ---- task engine ------------------------------------------------------

  private tick(): void {
    let sourcesChanged: boolean = false;
    const finishedSources: string[] = [];
    const nextSources: Source[] = this.sources.map((source: Source) => {
      const copy: Source = copySource(source);
      if (copy.status === 'connecting') {
        sourcesChanged = true;
        copy.progress = Math.min(100, copy.progress + 22);
        if (copy.progress >= 100) {
          copy.status = 'recording';
          copy.progress = 0;
        }
        return copy;
      }
      if (copy.status === 'recording') {
        sourcesChanged = true;
        copy.progress = Math.min(100, copy.progress + 3.2);
        if (copy.progress >= 100) {
          finishedSources.push(copy.title);
          copy.status = 'ready';
          copy.progress = 100;
          copy.duration = '00:42:18';
          copy.durationSec = 2538;
          copy.resolution = '1080p · 30fps';
        }
        return copy;
      }
      return copy;
    });
    if (sourcesChanged) {
      this.sources = nextSources;
    }

    const nextTasks: Task[] = this.tasks.map((task: Task) => copyTask(task));
    const running: Task | undefined = nextTasks.find((task: Task) => task.status === 'running');
    let completedId: string = '';
    let tasksChanged: boolean = false;
    if (running !== undefined) {
      tasksChanged = true;
      running.elapsed = Math.round((running.elapsed + TICK_MS / 1000) * 10) / 10;
      running.progress = Math.min(
        100,
        running.progress + 100 / (TASK_DURATION_SEC[running.type] * (1000 / TICK_MS))
      );
      if (running.progress >= 100) {
        running.progress = 100;
        completedId = running.id;
      }
    }

    const hasRunning: boolean = nextTasks.some((task: Task) => task.status === 'running');
    if (!hasRunning) {
      const queued: Task[] = nextTasks
        .filter((task: Task) => task.status === 'queued')
        .sort((a: Task, b: Task) => a.createdAt - b.createdAt);
      if (queued.length > 0) {
        queued[0].status = 'running';
        tasksChanged = true;
      }
    }
    if (tasksChanged) {
      this.tasks = nextTasks;
    }

    finishedSources.forEach((title: string) => {
      this.showToast(`直播录制完成：${title}`);
    });
    if (completedId.length > 0) {
      this.finalizeTask(completedId);
    }
  }

  private finalizeTask(taskId: string): void {
    const task: Task | undefined = this.tasks.find((item: Task) => item.id === taskId);
    if (task === undefined || task.status === 'done') {
      return;
    }
    this.seq += 1;
    const work: Work = createWorkFromTask(task, this.works.length, this.seq);
    const updatedTasks: Task[] = this.tasks.map((item: Task) => {
      const copy: Task = copyTask(item);
      if (copy.id === taskId) {
        copy.status = 'done';
        copy.progress = 100;
        copy.workId = work.id;
      }
      return copy;
    });
    this.tasks = updatedTasks;
    const nextWorks: Work[] = [work];
    this.works.forEach((item: Work) => nextWorks.push(item));
    this.works = nextWorks;
    this.showToast(`「${work.title}」已生成`, '查看', () => {
      this.push(createRoute('work', work.id));
    });
  }

  // ---- source actions ---------------------------------------------------

  addLiveSource(title: string): void {
    this.seq += 1;
    const timestamp: number = Date.now();
    const trimmed: string = title.trim();
    const source: Source = {
      id: `s-${timestamp}-${this.seq}`,
      title: trimmed.length > 0 ? trimmed : '新直播源',
      kind: 'live',
      status: 'connecting',
      progress: 0,
      duration: '',
      durationSec: 0,
      resolution: '',
      createdAt: timestamp,
      coverIndex: this.sources.length % COVERS.length
    };
    const next: Source[] = [source];
    this.sources.forEach((item: Source) => next.push(item));
    this.sources = next;
    this.showToast('已开始录制直播');
  }

  addLocalSource(): void {
    this.seq += 1;
    const timestamp: number = Date.now();
    const source: Source = {
      id: `s-${timestamp}-${this.seq}`,
      title: `本地导入 · 相册视频 ${this.sources.length + 1}.mp4`,
      kind: 'local',
      status: 'ready',
      progress: 100,
      duration: '00:58:20',
      durationSec: 3500,
      resolution: '1080p · 30fps',
      createdAt: timestamp,
      coverIndex: this.sources.length % COVERS.length
    };
    const next: Source[] = [source];
    this.sources.forEach((item: Source) => next.push(item));
    this.sources = next;
    this.showToast('已导入 1 个视频到源视频');
  }

  stopRecording(id: string): void {
    this.sources = this.sources.filter((source: Source) => source.id !== id);
    this.showToast('已停止录制');
  }

  deleteSource(id: string): void {
    this.sources = this.sources.filter((source: Source) => source.id !== id);
    this.showToast('已移除源视频');
  }

  // ---- task actions -----------------------------------------------------

  private hasActiveTask(excludeId: string = ''): boolean {
    return this.tasks.some((task: Task) => {
      return task.id !== excludeId && (task.status === 'running' || task.status === 'queued');
    });
  }

  startClipTask(sourceId: string, options: ClipOptions): string {
    this.seq += 1;
    const timestamp: number = Date.now();
    const source: Source | undefined = this.sources.find((item: Source) => item.id === sourceId);
    const stages: Record<TaskType, TaskStage[]> = stageTemplates();
    const thresholds: Record<TaskType, number[]> = stageThresholds();
    const task: Task = {
      id: `t-${timestamp}-${this.seq}`,
      type: 'clip',
      title: `一键成片 · ${source !== undefined ? source.title : '源视频'}`,
      subtitle: `${options.promptName} · ${options.count} 条成片`,
      stages: stages.clip,
      thresholds: thresholds.clip,
      progress: 0,
      status: this.hasActiveTask() ? 'queued' : 'running',
      elapsed: 0,
      createdAt: timestamp,
      failReason: '',
      workId: '',
      sourceId: sourceId,
      resultCount: options.count
    };
    const next: Task[] = this.tasks.slice();
    next.push(task);
    this.tasks = next;
    return task.id;
  }

  startCreationTask(type: TaskType, title: string, subtitle: string = ''): string {
    this.seq += 1;
    const timestamp: number = Date.now();
    const stages: Record<TaskType, TaskStage[]> = stageTemplates();
    const thresholds: Record<TaskType, number[]> = stageThresholds();
    const task: Task = {
      id: `t-${timestamp}-${this.seq}`,
      type: type,
      title: title,
      subtitle: subtitle,
      stages: stages[type],
      thresholds: thresholds[type],
      progress: 0,
      status: this.hasActiveTask() ? 'queued' : 'running',
      elapsed: 0,
      createdAt: timestamp,
      failReason: '',
      workId: '',
      sourceId: '',
      resultCount: 0
    };
    const next: Task[] = this.tasks.slice();
    next.push(task);
    this.tasks = next;
    return task.id;
  }

  cancelTask(id: string): void {
    this.tasks = this.tasks.filter((task: Task) => task.id !== id);
    this.showToast('已取消任务');
  }

  retryTask(id: string): void {
    const task: Task | undefined = this.tasks.find((item: Task) => item.id === id);
    if (task === undefined || task.status !== 'failed') {
      return;
    }
    const active: boolean = this.hasActiveTask(id);
    let found: number = task.thresholds.findIndex((threshold: number) => task.progress < threshold);
    if (found < 0) {
      found = 0;
    }
    const startProgress: number = found === 0 ? 0 : task.thresholds[found - 1];
    const next: Task[] = this.tasks.map((item: Task) => {
      const copy: Task = copyTask(item);
      if (copy.id === id) {
        copy.status = active ? 'queued' : 'running';
        copy.progress = startProgress;
        copy.failReason = '';
      }
      return copy;
    });
    this.tasks = next;
    this.showToast('已重新开始任务');
  }

  queuePosition(taskId: string): number {
    const queued: Task[] = this.tasks
      .filter((task: Task) => task.status === 'queued')
      .sort((a: Task, b: Task) => a.createdAt - b.createdAt);
    const index: number = queued.findIndex((task: Task) => task.id === taskId);
    return index >= 0 ? index + 1 : 0;
  }
}

export const appStore: AppStore = new AppStore();

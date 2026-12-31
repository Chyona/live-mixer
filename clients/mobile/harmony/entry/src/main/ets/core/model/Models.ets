export type Tab = 'home' | 'works' | 'tasks' | 'profile';

export type TaskType = 'clip' | 'oral' | 'digital' | 'mixcut';

export type TaskStatus = 'queued' | 'running' | 'done' | 'failed';

export type SourceKind = 'live' | 'local';

export type SourceStatus = 'connecting' | 'recording' | 'ready';

export type RouteName =
  | 'source-library'
  | 'create'
  | 'oral'
  | 'digital'
  | 'mixcut'
  | 'progress'
  | 'work';

export interface Source {
  id: string;
  title: string;
  kind: SourceKind;
  status: SourceStatus;
  progress: number;
  duration: string;
  durationSec: number;
  resolution: string;
  createdAt: number;
  coverIndex: number;
  localPath: string;
  recordedSec: number;
}

export interface WorkCaption {
  title: string;
  desc: string;
  topics: string[];
}

export interface Work {
  id: string;
  title: string;
  kind: TaskType;
  durationSec: number;
  createdAt: number;
  coverIndex: number;
  caption: WorkCaption;
  detail: string[];
  localPath: string;
  videoUrl: string;
}

export interface TaskStage {
  label: string;
  logs: string[];
}

export interface Task {
  id: string;
  type: TaskType;
  title: string;
  subtitle: string;
  stages: TaskStage[];
  thresholds: number[];
  progress: number;
  status: TaskStatus;
  elapsed: number;
  createdAt: number;
  failReason: string;
  workId: string;
  sourceId: string;
  resultCount: number;
  promptId: string;
  modelId: string;
  workIds: string[];
}

export interface Route {
  name: RouteName;
  id: string;
}

export interface ToastItem {
  id: number;
  message: string;
  actionLabel: string;
  action: (() => void) | null;
}

export interface ClipOptions {
  promptId: string;
  promptName: string;
  modelId: string;
  modelName: string;
  count: number;
}

export interface PromptOption {
  id: string;
  name: string;
  desc: string;
  content: string;
}

export interface OralTemplate {
  id: string;
  name: string;
  desc: string;
  available: boolean;
  accent: string;
}

export interface DigitalAvatar {
  id: string;
  name: string;
  initial: string;
  startColor: string;
  endColor: string;
}

export interface DigitalVoice {
  id: string;
  name: string;
  tag: string;
  desc: string;
}

export interface MixcutVoice {
  id: string;
  name: string;
  lang: string;
  gender: string;
  scene: string;
}

export interface MixcutMaterial {
  id: string;
  type: string;
  coverIndex: number;
}

export interface GeneratedWorkPreset {
  titles: string[];
  captions: WorkCaption[];
  durationSec: number[];
  detail: string[];
}

export interface CoverStyle {
  start: string;
  middle: string;
  end: string;
}

export function copySource(source: Source): Source {
  return {
    id: source.id,
    title: source.title,
    kind: source.kind,
    status: source.status,
    progress: source.progress,
    duration: source.duration,
    durationSec: source.durationSec,
    resolution: source.resolution,
    createdAt: source.createdAt,
    coverIndex: source.coverIndex,
    localPath: source.localPath,
    recordedSec: source.recordedSec
  };
}

export function copyTask(task: Task): Task {
  return {
    id: task.id,
    type: task.type,
    title: task.title,
    subtitle: task.subtitle,
    stages: task.stages,
    thresholds: task.thresholds,
    progress: task.progress,
    status: task.status,
    elapsed: task.elapsed,
    createdAt: task.createdAt,
    failReason: task.failReason,
    workId: task.workId,
    sourceId: task.sourceId,
    resultCount: task.resultCount,
    promptId: task.promptId,
    modelId: task.modelId,
    workIds: task.workIds.slice()
  };
}

export function copyWork(work: Work): Work {
  return {
    id: work.id,
    title: work.title,
    kind: work.kind,
    durationSec: work.durationSec,
    createdAt: work.createdAt,
    coverIndex: work.coverIndex,
    caption: {
      title: work.caption.title,
      desc: work.caption.desc,
      topics: work.caption.topics.slice()
    },
    detail: work.detail.slice(),
    localPath: work.localPath,
    videoUrl: work.videoUrl
  };
}

export function createRoute(name: RouteName, id: string = ''): Route {
  return { name: name, id: id };
}

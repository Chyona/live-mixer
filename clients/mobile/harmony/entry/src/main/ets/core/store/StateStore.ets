import { common } from '@kit.AbilityKit';
import { preferences } from '@kit.ArkData';
import { fileIo as fs } from '@kit.CoreFileKit';
import { util } from '@kit.ArkTS';
import {
  PromptOption,
  Source,
  SourceKind,
  SourceStatus,
  Task,
  TaskStage,
  TaskStatus,
  TaskType,
  Work,
  WorkCaption
} from '../model/Models';
import {
  asRecord,
  getArray,
  getNumber,
  getObject,
  getString
} from '../net/Http';

export class PersistedState {
  sources: Source[] = [];
  tasks: Task[] = [];
  works: Work[] = [];
}

interface SourceDTO {
  id: string;
  title: string;
  kind: string;
  status: string;
  progress: number;
  duration: string;
  durationSec: number;
  resolution: string;
  createdAt: number;
  coverIndex: number;
  localPath: string;
  recordedSec: number;
}

interface StageDTO {
  label: string;
  logs: string[];
}

interface TaskDTO {
  id: string;
  type: string;
  title: string;
  subtitle: string;
  stages: StageDTO[];
  thresholds: number[];
  progress: number;
  status: string;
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

interface CaptionDTO {
  title: string;
  desc: string;
  topics: string[];
}

interface WorkDTO {
  id: string;
  title: string;
  kind: string;
  durationSec: number;
  createdAt: number;
  coverIndex: number;
  caption: CaptionDTO;
  detail: string[];
  localPath: string;
  videoUrl: string;
}

interface StateDTO {
  sources: SourceDTO[];
  tasks: TaskDTO[];
  works: WorkDTO[];
}

function decodeUtf8(data: Uint8Array): string {
  try {
    const decoder = util.TextDecoder.create('utf-8');
    return decoder.decodeToString(data);
  } catch (e) {
    return '';
  }
}

export class StateStore {
  private context: common.UIAbilityContext;
  private prefs: preferences.Preferences | null = null;
  sourcesDir: string = '';
  worksDir: string = '';
  tempDir: string = '';
  private stateFile: string = '';

  constructor(context: common.UIAbilityContext) {
    this.context = context;
    this.sourcesDir = context.filesDir + '/sources';
    this.worksDir = context.filesDir + '/works';
    this.tempDir = context.cacheDir + '/livemix';
    this.stateFile = context.filesDir + '/state.json';
    this.ensureDir(this.sourcesDir);
    this.ensureDir(this.worksDir);
    this.ensureDir(this.tempDir);
  }

  ensureDir(path: string): void {
    try {
      if (!fs.accessSync(path)) {
        fs.mkdirSync(path, true);
      }
    } catch (e) {
      try {
        fs.mkdirSync(path, true);
      } catch (err) {
        // ignore
      }
    }
  }

  private getPrefs(): preferences.Preferences {
    if (this.prefs === null) {
      const options: preferences.Options = { name: 'livemix' };
      this.prefs = preferences.getPreferencesSync(this.context, options);
    }
    return this.prefs;
  }

  loadKey(): string {
    try {
      const value = this.getPrefs().getSync('api_key', '');
      if (typeof value === 'string') {
        return (value as string).trim();
      }
      return '';
    } catch (e) {
      return '';
    }
  }

  saveKey(key: string): void {
    try {
      const prefs = this.getPrefs();
      prefs.putSync('api_key', key);
      prefs.flush().catch(() => {
      });
    } catch (e) {
      // ignore
    }
  }

  loadPrompts(): PromptOption[] {
    const result: PromptOption[] = [];
    try {
      const data: Uint8Array = this.context.resourceManager.getRawFileContentSync('prompts.json');
      const text = decodeUtf8(data);
      const parsed: Object = JSON.parse(text) as Object;
      if (Array.isArray(parsed)) {
        const items = parsed as Object[];
        for (let i = 0; i < items.length; i++) {
          const item = asRecord(items[i]);
          if (item === null) {
            continue;
          }
          const name = getString(item, 'name');
          if (name.length === 0) {
            continue;
          }
          result.push({
            id: name,
            name: name,
            desc: getString(item, 'note'),
            content: getString(item, 'content')
          });
        }
      }
    } catch (e) {
      // 资源缺失时返回空列表
    }
    return result;
  }

  load(): PersistedState {
    const state = new PersistedState();
    try {
      if (!fs.accessSync(this.stateFile)) {
        return state;
      }
      const content = fs.readTextSync(this.stateFile);
      const root = asRecord(JSON.parse(content) as Object);
      if (root === null) {
        return state;
      }
      const sourceArray = getArray(root, 'sources');
      if (sourceArray !== null) {
        for (let i = 0; i < sourceArray.length; i++) {
          const item = asRecord(sourceArray[i]);
          if (item === null) {
            continue;
          }
          const id = getString(item, 'id');
          if (id.length === 0) {
            continue;
          }
          const source: Source = {
            id: id,
            title: getString(item, 'title'),
            kind: parseSourceKind(getString(item, 'kind')),
            status: parseSourceStatus(getString(item, 'status')),
            progress: getNumber(item, 'progress'),
            duration: getString(item, 'duration'),
            durationSec: getNumber(item, 'durationSec'),
            resolution: getString(item, 'resolution'),
            createdAt: getNumber(item, 'createdAt'),
            coverIndex: getNumber(item, 'coverIndex'),
            localPath: getString(item, 'localPath'),
            recordedSec: getNumber(item, 'recordedSec')
          };
          state.sources.push(source);
        }
      }
      const taskArray = getArray(root, 'tasks');
      if (taskArray !== null) {
        for (let i = 0; i < taskArray.length; i++) {
          const item = asRecord(taskArray[i]);
          if (item === null) {
            continue;
          }
          const id = getString(item, 'id');
          if (id.length === 0) {
            continue;
          }
          const stages: TaskStage[] = [];
          const stageArray = getArray(item, 'stages');
          if (stageArray !== null) {
            for (let s = 0; s < stageArray.length; s++) {
              const stageObj = asRecord(stageArray[s]);
              if (stageObj === null) {
                continue;
              }
              const logs: string[] = [];
              const logArray = getArray(stageObj, 'logs');
              if (logArray !== null) {
                for (let l = 0; l < logArray.length; l++) {
                  logs.push(typeof logArray[l] === 'string' ? logArray[l] as string : '');
                }
              }
              stages.push({ label: getString(stageObj, 'label'), logs: logs });
            }
          }
          const thresholds: number[] = [];
          const thresholdArray = getArray(item, 'thresholds');
          if (thresholdArray !== null) {
            for (let t = 0; t < thresholdArray.length; t++) {
              thresholds.push(getNumberOf(thresholdArray[t]));
            }
          }
          const workIds: string[] = [];
          const workIdArray = getArray(item, 'workIds');
          if (workIdArray !== null) {
            for (let w = 0; w < workIdArray.length; w++) {
              if (typeof workIdArray[w] === 'string') {
                workIds.push(workIdArray[w] as string);
              }
            }
          }
          const task: Task = {
            id: id,
            type: parseTaskType(getString(item, 'type')),
            title: getString(item, 'title'),
            subtitle: getString(item, 'subtitle'),
            stages: stages,
            thresholds: thresholds,
            progress: getNumber(item, 'progress'),
            status: parseTaskStatus(getString(item, 'status')),
            elapsed: getNumber(item, 'elapsed'),
            createdAt: getNumber(item, 'createdAt'),
            failReason: getString(item, 'failReason'),
            workId: getString(item, 'workId'),
            sourceId: getString(item, 'sourceId'),
            resultCount: getNumber(item, 'resultCount'),
            promptId: getString(item, 'promptId'),
            modelId: getString(item, 'modelId'),
            workIds: workIds
          };
          state.tasks.push(task);
        }
      }
      const workArray = getArray(root, 'works');
      if (workArray !== null) {
        for (let i = 0; i < workArray.length; i++) {
          const item = asRecord(workArray[i]);
          if (item === null) {
            continue;
          }
          const id = getString(item, 'id');
          if (id.length === 0) {
            continue;
          }
          const captionObj = getObject(item, 'caption');
          const topics: string[] = [];
          const topicArray = getArray(captionObj, 'topics');
          if (topicArray !== null) {
            for (let t = 0; t < topicArray.length; t++) {
              if (typeof topicArray[t] === 'string') {
                topics.push(topicArray[t] as string);
              }
            }
          }
          const detail: string[] = [];
          const detailArray = getArray(item, 'detail');
          if (detailArray !== null) {
            for (let d = 0; d < detailArray.length; d++) {
              if (typeof detailArray[d] === 'string') {
                detail.push(detailArray[d] as string);
              }
            }
          }
          const caption: WorkCaption = {
            title: getString(captionObj, 'title'),
            desc: getString(captionObj, 'desc'),
            topics: topics
          };
          const work: Work = {
            id: id,
            title: getString(item, 'title'),
            kind: parseTaskType(getString(item, 'kind')),
            durationSec: getNumber(item, 'durationSec'),
            createdAt: getNumber(item, 'createdAt'),
            coverIndex: getNumber(item, 'coverIndex'),
            caption: caption,
            detail: detail,
            localPath: getString(item, 'localPath'),
            videoUrl: getString(item, 'videoUrl')
          };
          state.works.push(work);
        }
      }
    } catch (e) {
      // 解析失败时返回空状态
    }
    return state;
  }

  save(sources: Source[], tasks: Task[], works: Work[]): void {
    try {
      const dto: StateDTO = {
        sources: sources.map((item: Source): SourceDTO => {
          return {
            id: item.id,
            title: item.title,
            kind: item.kind,
            status: item.status,
            progress: item.progress,
            duration: item.duration,
            durationSec: item.durationSec,
            resolution: item.resolution,
            createdAt: item.createdAt,
            coverIndex: item.coverIndex,
            localPath: item.localPath,
            recordedSec: item.recordedSec
          };
        }),
        tasks: tasks.map((item: Task): TaskDTO => {
          return {
            id: item.id,
            type: item.type,
            title: item.title,
            subtitle: item.subtitle,
            stages: item.stages.map((stage: TaskStage): StageDTO => {
              return { label: stage.label, logs: stage.logs.slice() };
            }),
            thresholds: item.thresholds.slice(),
            progress: item.progress,
            status: item.status,
            elapsed: item.elapsed,
            createdAt: item.createdAt,
            failReason: item.failReason,
            workId: item.workId,
            sourceId: item.sourceId,
            resultCount: item.resultCount,
            promptId: item.promptId,
            modelId: item.modelId,
            workIds: item.workIds.slice()
          };
        }),
        works: works.map((item: Work): WorkDTO => {
          return {
            id: item.id,
            title: item.title,
            kind: item.kind,
            durationSec: item.durationSec,
            createdAt: item.createdAt,
            coverIndex: item.coverIndex,
            caption: {
              title: item.caption.title,
              desc: item.caption.desc,
              topics: item.caption.topics.slice()
            },
            detail: item.detail.slice(),
            localPath: item.localPath,
            videoUrl: item.videoUrl
          };
        })
      };
      const text = JSON.stringify(dto);
      const tmp = this.stateFile + '.tmp';
      const file = fs.openSync(tmp, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
      try {
        const bytes = new Uint8Array(util.TextEncoder.create().encodeInto(text));
        fs.writeSync(file.fd, bytes.buffer as ArrayBuffer);
      } finally {
        fs.closeSync(file);
      }
      try {
        fs.unlinkSync(this.stateFile);
      } catch (e) {
        // ignore
      }
      fs.renameSync(tmp, this.stateFile);
    } catch (e) {
      // 持久化失败不影响前台使用
    }
  }
}

function getNumberOf(value: Object): number {
  if (typeof value === 'number') {
    return value as number;
  }
  if (typeof value === 'string') {
    const parsed = Number(value as string);
    return isNaN(parsed) ? 0 : parsed;
  }
  return 0;
}

function parseSourceKind(value: string): SourceKind {
  return value === 'local' ? 'local' : 'live';
}

function parseSourceStatus(value: string): SourceStatus {
  if (value === 'connecting') {
    return 'connecting';
  }
  if (value === 'recording') {
    return 'recording';
  }
  return 'ready';
}

function parseTaskType(value: string): TaskType {
  if (value === 'oral') {
    return 'oral';
  }
  if (value === 'digital') {
    return 'digital';
  }
  if (value === 'mixcut') {
    return 'mixcut';
  }
  return 'clip';
}

function parseTaskStatus(value: string): TaskStatus {
  if (value === 'running') {
    return 'running';
  }
  if (value === 'done') {
    return 'done';
  }
  if (value === 'failed') {
    return 'failed';
  }
  return 'queued';
}

import {
  OUTPUT_LABEL,
  OUTPUT_RESOLUTION
} from '../../core/data/MockData';
import { MODEL_OPTIONS, ModelOption } from '../../core/net/Endpoints';
import { pickLocalVideoUris } from '../../core/platform/MediaPlatform';
import {
  ClipOptions,
  PromptOption,
  Source,
  Task
} from '../../core/model/Models';
import { AppStore } from '../../core/store/AppStore';
import {
  ConfirmSheet,
  coverColors,
  LmButton,
  LmCard,
  LmChip,
  LmEmptyState,
  LmFilterChip,
  LmNavBar,
  LmProgressBar,
  LmSegmented,
  SheetOverlay
} from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import {
  formatHms,
  formatRelative,
  stageIndexOf,
  Theme
} from '../../core/ui/Theme';

const PLATFORM_HOSTS: RegExp =
  /(live\.douyin\.com|v\.douyin\.com|channels\.weixin\.qq\.com|live\.kuaishou\.com|v\.kuaishou\.com|live\.bilibili\.com|b23\.tv)/i;

function isSupportedLink(value: string): boolean {
  const text: string = value.trim();
  if (text.length === 0) {
    return false;
  }
  if (/^\d{4,}$/.test(text)) {
    return true;
  }
  if (/^(rtmp|rtsp):\/\//i.test(text)) {
    return true;
  }
  if (!/^https?:\/\//i.test(text)) {
    return false;
  }
  if (PLATFORM_HOSTS.test(text)) {
    return true;
  }
  return /\.(m3u8|mp4|flv|ts)(\?|#|$)/i.test(text);
}

function linkTitle(value: string): string {
  return value.trim().replace(/^https?:\/\//i, '').slice(0, 32);
}

@Component
struct AddSourceSheet {
  @ObjectLink store: AppStore;
  onClose: () => void = () => {};
  @State tab: string = 'link';
  @State link: string = '';

  private submitLink(): void {
    const value: string = this.link.trim();
    if (value.length === 0) {
      this.store.showToast('请输入直播链接');
      return;
    }
    if (!isSupportedLink(value)) {
      this.store.showToast('暂不支持该直播地址格式，请检查后重试');
      return;
    }
    const title: string = linkTitle(value);
    const duplicate: boolean = this.store.sources.some((source: Source) => {
      return source.title === title && (source.status === 'connecting' || source.status === 'recording');
    });
    if (duplicate) {
      this.store.showToast('该直播地址已在录制或下载中，无需重复添加');
      return;
    }
    this.store.addLiveSource(value);
    this.onClose();
  }

  private async pickLocal(): Promise<void> {
    const uris: string[] = await pickLocalVideoUris();
    if (uris.length > 0) {
      await this.store.addLocalSources(uris);
    }
    this.onClose();
  }

  @Builder
  helpLine(text: string) {
    Text(text)
      .fontSize(12)
      .lineHeight(18)
      .fontColor(Theme.ink3)
      .width('100%')
  }

  build() {
    SheetOverlay({
      title: '添加直播源',
      onClose: () => {
        this.onClose();
      }
    }) {
      Column() {
        Scroll() {
          Column({ space: 0 }) {
            LmSegmented({
              options: [
                { label: '直播链接', value: 'link' },
                { label: '本地文件', value: 'file' }
              ],
              value: this.tab,
              onSelect: (value: string) => {
                this.tab = value;
              }
            })

            if (this.tab === 'link') {
              Column({ space: 12 }) {
                TextInput({
                  text: this.link,
                  placeholder: '粘贴直播链接，或输入抖音 / 视频号 / 快手 / B 站直播间链接'
                })
                  .height(44)
                  .width('100%')
                  .fontSize(14)
                  .fontColor(Theme.ink1)
                  .placeholderColor(Theme.ink3)
                  .backgroundColor(Theme.surface2)
                  .borderRadius(12)
                  .border({ width: 1, color: Theme.line })
                  .padding({ left: 14, right: 14 })
                  .onChange((value: string) => {
                    this.link = value;
                  })

                Column({ space: 6 }) {
                  this.helpLine('支持 m3u8 / mp4 直链与 rtmp / rtsp 直播流。')
                  this.helpLine('抖音：live.douyin.com/<房间号>、v.douyin.com 或直接输入房间号')
                  this.helpLine('视频号：channels.weixin.qq.com')
                  this.helpLine('快手：live.kuaishou.com/u/<账号>、v.kuaishou.com')
                  this.helpLine('B 站：live.bilibili.com/<房间号>、b23.tv')
                }
                .width('100%')
              }
              .width('100%')
              .margin({ top: 16 })
            } else {
              Column({ space: 12 }) {
                Column({ space: 8 }) {
                  Row() {
                    LmIcon({ name: 'upload', pixelSize: 22, color: Theme.ink3 })
                  }
                  .width(44)
                  .height(44)
                  .borderRadius(22)
                  .backgroundColor(Theme.surface2)
                  .justifyContent(FlexAlign.Center)
                  Text('从手机相册或文件选择视频')
                    .fontSize(14)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(Theme.ink1)
                  Text('支持 mp4 / mov / mkv / flv / ts / m3u8，单文件 ≤ 10 GB，可多选')
                    .fontSize(12)
                    .lineHeight(18)
                    .fontColor(Theme.ink3)
                    .textAlign(TextAlign.Center)
                }
                .width('100%')
                .padding({ left: 16, right: 16, top: 28, bottom: 28 })
                .borderRadius(14)
                .border({ width: 1, color: Theme.lineStrong, style: BorderStyle.Dashed })
                .alignItems(HorizontalAlign.Center)

                Text('本地文件会先上传到云端，完成后即可一键成片。')
                  .fontSize(12)
                  .lineHeight(18)
                  .fontColor(Theme.ink3)
                  .width('100%')
              }
              .width('100%')
              .margin({ top: 16 })
            }
          }
          .width('100%')
          .padding({ left: 20, right: 20, top: 4, bottom: 20 })
        }
        .scrollBar(BarState.Off)
        .constraintSize({ maxHeight: 520 })

        Column() {
          if (this.tab === 'link') {
            LmButton({
              label: '开始录制',
              fullWidth: true,
              onTap: () => {
                this.submitLink();
              }
            })
          } else {
            LmButton({
              label: '选择本地视频',
              fullWidth: true,
              onTap: () => {
                this.pickLocal();
              }
            })
          }
        }
        .width('100%')
        .padding({ left: 20, right: 20, top: 12, bottom: 20 })
        .border({ width: { top: 1 }, color: Theme.line })
      }
      .width('100%')
    }
  }
}

@Component
struct StartClipSheet {
  @ObjectLink store: AppStore;
  @Prop source: Source;
  onClose: () => void = () => {};
  @State promptId: string = '';
  @State modelId: string = 'auto';
  @State count: number = 1;
  @State minCount: number = 1;
  @State maxCount: number = 1;
  private prompts: PromptOption[] = [];
  private models: ModelOption[] = MODEL_OPTIONS;

  aboutToAppear(): void {
    this.prompts = this.store.prompts;
    let defaultId = '';
    for (let i = 0; i < this.prompts.length; i++) {
      if (this.prompts[i].name === '默认提示词') {
        defaultId = this.prompts[i].id;
        break;
      }
    }
    if (defaultId.length === 0 && this.prompts.length > 0) {
      defaultId = this.prompts[0].id;
    }
    this.promptId = defaultId;
    const totalMinutes: number = Math.max(0, this.source.durationSec) / 60;
    this.minCount = Math.max(1, Math.ceil(totalMinutes / 60));
    this.maxCount = Math.max(this.minCount, Math.floor(totalMinutes / 5));
    this.count = Math.min(this.maxCount, Math.max(this.minCount, Math.round(totalMinutes / 30)));
  }

  private start(): void {
    if (this.prompts.length === 0) {
      this.store.showToast('未找到选片提示词');
      return;
    }
    const prompt: PromptOption = this.prompts.find((item: PromptOption) => item.id === this.promptId) ?? this.prompts[0];
    const model: ModelOption = this.models.find((item: ModelOption) => item.id === this.modelId) ?? this.models[0];
    const options: ClipOptions = {
      promptId: prompt.id,
      promptName: prompt.name,
      modelId: model.id,
      modelName: model.name,
      count: this.count
    };
    const taskId: string = this.store.startClipTask(this.source.id, options);
    this.onClose();
    this.store.pushNamed('progress', taskId);
  }

  @Builder
  optionCard(id: string, name: string, desc: string, selected: boolean, onSelect: () => void) {
    Row({ space: 12 }) {
      Column({ space: 2 }) {
        Text(name)
          .fontSize(14)
          .fontWeight(FontWeight.Medium)
          .fontColor(Theme.ink1)
        Text(desc)
          .fontSize(11.5)
          .lineHeight(16)
          .fontColor(Theme.ink3)
      }
      .layoutWeight(1)
      .alignItems(HorizontalAlign.Start)
      if (selected) {
        LmIcon({ name: 'check', pixelSize: 17, color: Theme.primary })
      }
    }
    .width('100%')
    .padding({ left: 14, right: 14, top: 10, bottom: 10 })
    .backgroundColor(selected ? '#1A6E8BFF' : '#4D1A1E28')
    .borderRadius(12)
    .border({ width: 1, color: selected ? '#736E8BFF' : Theme.line })
    .onClick(() => {
      onSelect();
    })
  }

  build() {
    SheetOverlay({
      title: '一键成片',
      onClose: () => {
        this.onClose();
      }
    }) {
      Column() {
        Scroll() {
          Column({ space: 20 }) {
            Column() {
              Row() {
                Column({ space: 2 }) {
                  Text('源视频')
                    .fontSize(11)
                    .fontColor(Theme.ink3)
                  Text(this.source.title)
                    .fontSize(14)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(Theme.ink1)
                    .maxLines(1)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                }
                .layoutWeight(1)
                .alignItems(HorizontalAlign.Start)
                Text(this.source.duration)
                  .fontSize(12)
                  .fontFamily('monospace')
                  .fontColor(Theme.ink2)
              }
              .width('100%')
              .alignItems(VerticalAlign.Center)

              Row() {
                Text('输出画幅')
                  .fontSize(11)
                  .fontColor(Theme.ink3)
                Blank()
                Text(`${OUTPUT_LABEL} · ${OUTPUT_RESOLUTION}`)
                  .fontSize(12)
                  .fontFamily('monospace')
                  .fontColor(Theme.ink2)
              }
              .width('100%')
              .padding({ top: 10 })
              .margin({ top: 10 })
              .border({ width: { top: 1 }, color: Theme.line })
            }
            .width('100%')
            .padding({ left: 14, right: 14, top: 12, bottom: 12 })
            .backgroundColor('#991A1E28')
            .borderRadius(12)

            Column() {
              Text('使用提示词')
                .fontSize(13)
                .fontWeight(FontWeight.Medium)
                .fontColor(Theme.ink2)
                .width('100%')
                .margin({ bottom: 8 })
              Column({ space: 8 }) {
                ForEach(this.prompts, (prompt: PromptOption) => {
                  this.optionCard(prompt.id, prompt.name, prompt.desc, this.promptId === prompt.id, () => {
                    this.promptId = prompt.id;
                  })
                }, (prompt: PromptOption) => prompt.id)
              }
              .width('100%')
            }
            .width('100%')

            Column() {
              Text('AI 模型')
                .fontSize(13)
                .fontWeight(FontWeight.Medium)
                .fontColor(Theme.ink2)
                .width('100%')
                .margin({ bottom: 8 })
              Column({ space: 8 }) {
                ForEach(this.models, (model: ModelOption) => {
                  this.optionCard(model.id, model.name, model.desc, this.modelId === model.id, () => {
                    this.modelId = model.id;
                  })
                }, (model: ModelOption) => model.id)
              }
              .width('100%')
            }
            .width('100%')

            Column() {
              Text('成片数量')
                .fontSize(13)
                .fontWeight(FontWeight.Medium)
                .fontColor(Theme.ink2)
                .width('100%')
                .margin({ bottom: 8 })
              Column() {
                Row({ space: 20 }) {
                  Row() {
                    LmIcon({ name: 'minus', pixelSize: 18, color: Theme.ink1 })
                  }
                  .width(44)
                  .height(44)
                  .borderRadius(22)
                  .backgroundColor(Theme.surface2)
                  .border({ width: 1, color: Theme.lineStrong })
                  .justifyContent(FlexAlign.Center)
                  .opacity(this.count <= this.minCount ? 0.35 : 1)
                  .onClick(() => {
                    if (this.count > this.minCount) {
                      this.count -= 1;
                    }
                  })

                  Row() {
                    Text(`${this.count}`)
                      .fontSize(26)
                      .fontWeight(FontWeight.Bold)
                      .fontFamily('monospace')
                      .fontColor(Theme.ink1)
                    Text('条')
                      .fontSize(13)
                      .fontColor(Theme.ink3)
                      .margin({ left: 4 })
                  }
                  .constraintSize({ minWidth: 70 })
                  .justifyContent(FlexAlign.Center)

                  Row() {
                    LmIcon({ name: 'plus', pixelSize: 18, color: Theme.ink1 })
                  }
                  .width(44)
                  .height(44)
                  .borderRadius(22)
                  .backgroundColor(Theme.surface2)
                  .border({ width: 1, color: Theme.lineStrong })
                  .justifyContent(FlexAlign.Center)
                  .opacity(this.count >= this.maxCount ? 0.35 : 1)
                  .onClick(() => {
                    if (this.count < this.maxCount) {
                      this.count += 1;
                    }
                  })
                }
                .width('100%')
                .justifyContent(FlexAlign.Center)

                Text(`默认每 30 分钟素材生成 1 条成片（当前为 ${this.count} 条）。`)
                  .fontSize(12)
                  .lineHeight(18)
                  .fontColor(Theme.ink3)
                  .width('100%')
                  .margin({ top: 12 })
                Text(`本场 ${this.source.duration} 可生成 ${this.minCount}–${this.maxCount} 条：每 5 分钟素材最多生成 1 条，每条最多使用 60 分钟素材。`)
                  .fontSize(12)
                  .lineHeight(18)
                  .fontColor(Theme.ink3)
                  .width('100%')
                  .margin({ top: 4 })
                if (this.count >= this.maxCount) {
                  Text('已达上限：数量过多会导致切片重复、可能被平台判违规。')
                    .fontSize(12)
                    .lineHeight(18)
                    .fontColor(Theme.warn)
                    .width('100%')
                    .margin({ top: 6 })
                }
                if (this.count <= this.minCount) {
                  Text('已达下限：再少会浪费素材。')
                    .fontSize(12)
                    .lineHeight(18)
                    .fontColor(Theme.warn)
                    .width('100%')
                    .margin({ top: 6 })
                }
              }
              .width('100%')
              .padding(14)
              .backgroundColor('#4D1A1E28')
              .borderRadius(12)
              .border({ width: 1, color: Theme.line })
            }
            .width('100%')

            Text(`完整流程：ASR 转写 → AI 选片 → 生成 ${OUTPUT_LABEL}成片。若有任务正在运行，新任务会自动排队并在有空位时开始。`)
              .fontSize(12)
              .lineHeight(18)
              .fontColor(Theme.ink3)
              .width('100%')
          }
          .width('100%')
          .padding({ left: 20, right: 20, top: 4, bottom: 20 })
        }
        .scrollBar(BarState.Off)
        .constraintSize({ maxHeight: 520 })

        Column() {
          LmButton({
            label: '开始生成',
            iconName: 'sparkle',
            variant: 'ai',
            fullWidth: true,
            onTap: () => {
              this.start();
            }
          })
        }
        .width('100%')
        .padding({ left: 20, right: 20, top: 12, bottom: 20 })
        .border({ width: { top: 1 }, color: Theme.line })
      }
      .width('100%')
    }
  }
}

@Component
export struct SourceLibraryScreen {
  @ObjectLink store: AppStore;
  @State filter: string = 'all';
  @State addOpen: boolean = false;
  @State startOpen: boolean = false;
  @State startSource: Source | null = null;
  @State deleteTarget: Source | null = null;

  private readyCount(): number {
    return this.store.sources.filter((source: Source) => source.status === 'ready').length;
  }

  private filteredSources(): Source[] {
    return this.store.sources.filter((source: Source) => {
      if (this.filter === 'ready') {
        return source.status === 'ready';
      }
      if (this.filter === 'recording') {
        return source.status !== 'ready';
      }
      return true;
    });
  }

  private activeTaskFor(sourceId: string): Task | undefined {
    return this.store.tasks.find((task: Task) => {
      return task.sourceId === sourceId && (task.status === 'running' || task.status === 'queued');
    });
  }

  private activeTask(sourceId: string): Task {
    const found: Task | undefined = this.activeTaskFor(sourceId);
    if (found !== undefined) {
      return found;
    }
    return {
      id: '',
      type: 'clip',
      title: '',
      subtitle: '',
      stages: [],
      thresholds: [],
      progress: 0,
      status: 'queued',
      elapsed: 0,
      createdAt: 0,
      failReason: '',
      workId: '',
      sourceId: sourceId,
      resultCount: 0,
      promptId: '',
      modelId: '',
      workIds: []
    };
  }

  private stageLabel(task: Task): string {
    return task.stages[stageIndexOf(task)].label;
  }

  private sourceKey(source: Source): string {
    const active: Task | undefined = this.activeTaskFor(source.id);
    const activePart: string = active !== undefined
      ? `${active.status}-${Math.round(active.progress * 10)}-${active.elapsed}`
      : 'none';
    return `${source.id}-${source.status}-${Math.round(source.progress * 10)}-${source.recordedSec}-${activePart}`;
  }

  @Builder
  sourceCard(source: Source) {
    LmCard({ contentPadding: 0, clipContent: true }) {
      Column() {
        Stack() {
          Row()
            .width('100%')
            .height('100%')
            .linearGradient({ angle: 135, colors: coverColors(source.coverIndex) })

          LmIcon({
            name: source.kind === 'live' ? 'video' : 'film',
            pixelSize: 32,
            color: '#BFE9ECF4',
            strokeWidth: 1.4
          })

          Column() {
            Row({ space: 6 }) {
              if (source.status === 'ready') {
                LmChip({ label: '已就绪', tone: 'success' })
              } else if (source.status === 'connecting') {
                LmChip({ label: '正在连接直播', tone: 'primary' })
              } else {
                LmChip({
                  label: source.progress >= 0
                    ? `直播录制中 · ${Math.round(source.progress)}%`
                    : `直播录制中 · 已录制 ${formatHms(source.recordedSec)}`,
                  tone: 'danger'
                })
              }
              Blank()
              LmChip({
                label: source.kind === 'live' ? '直播' : '本地',
                customBg: '#59000000',
                customColor: Theme.ink1
              })
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)

            Blank()

            Row() {
              Blank()
              if (source.status === 'ready') {
                Text(source.duration)
                  .fontSize(11)
                  .fontFamily('monospace')
                  .fontColor(Theme.ink1)
                  .padding({ left: 6, right: 6, top: 2, bottom: 2 })
                  .backgroundColor('#73000000')
                  .borderRadius(4)
              }
            }
            .width('100%')
          }
          .width('100%')
          .height('100%')
          .padding(10)
          .hitTestBehavior(HitTestMode.None)
        }
        .width('100%')
        .height(128)
        .clip(true)

        Column({ space: 12 }) {
          Row({ space: 8 }) {
            Column({ space: 4 }) {
              Text(source.title)
                .fontSize(15)
                .fontWeight(FontWeight.Bold)
                .fontColor(Theme.ink1)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .width('100%')
              Text(`${source.duration.length > 0 ? source.duration : '时长解析中'} · ${source.resolution.length > 0 ? source.resolution : '清晰度未知'} · ${formatRelative(source.createdAt)}`)
                .fontSize(12)
                .fontColor(Theme.ink3)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .width('100%')
            }
            .layoutWeight(1)
            .alignItems(HorizontalAlign.Start)

            Row() {
              LmIcon({ name: 'trash', pixelSize: 17, color: Theme.ink3 })
            }
            .width(36)
            .height(36)
            .borderRadius(18)
            .justifyContent(FlexAlign.Center)
            .onClick(() => {
              this.deleteTarget = source;
            })
          }
          .width('100%')
          .alignItems(VerticalAlign.Top)

          if (source.status !== 'ready') {
            Column({ space: 8 }) {
              if (source.progress >= 0) {
                LmProgressBar({
                  value: source.progress,
                  tone: source.status === 'recording' ? 'ai' : 'primary'
                })
              }
              Row() {
                Text(source.status === 'connecting'
                  ? '正在解析直播地址，随后开始录制'
                  : (source.progress >= 0
                    ? `正在下载直播源 · ${Math.round(source.progress)}%`
                    : `直播录制中 · 已录制 ${formatHms(source.recordedSec)}`))
                  .fontSize(12)
                  .fontColor(Theme.ink3)
                Blank()
                if (source.status === 'recording') {
                  Text('停止录制')
                    .fontSize(12)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(Theme.danger)
                    .onClick(() => {
                      this.store.stopRecording(source.id);
                    })
                }
              }
              .width('100%')
            }
            .width('100%')
          } else if (this.activeTaskFor(source.id) !== undefined) {
            Column({ space: 8 }) {
              Row() {
                Text(this.activeTask(source.id).status === 'queued'
                  ? '一键成片 · 排队中'
                  : this.stageLabel(this.activeTask(source.id)))
                  .fontSize(12)
                  .fontColor(Theme.ink2)
                  .maxLines(1)
                  .layoutWeight(1)
                Text(this.activeTask(source.id).status === 'queued'
                  ? `第 ${this.store.queuePosition(this.activeTask(source.id).id)} 位`
                  : `${Math.round(this.activeTask(source.id).progress)}%`)
                  .fontSize(12)
                  .fontFamily('monospace')
                  .fontColor(Theme.ink2)
              }
              .width('100%')

              if (this.activeTask(source.id).status === 'running') {
                LmProgressBar({ value: this.activeTask(source.id).progress, tone: 'primary' })
              }

              LmButton({
                label: this.activeTask(source.id).status === 'queued' ? '查看排队' : '查看进度',
                variant: 'secondary',
                buttonSize: 'md',
                fullWidth: true,
                onTap: () => {
                  this.store.pushNamed('progress', this.activeTask(source.id).id);
                }
              })
            }
            .width('100%')
          } else {
            LmButton({
              label: '一键成片',
              iconName: 'sparkle',
              variant: 'ai',
              buttonSize: 'md',
              fullWidth: true,
              onTap: () => {
                this.startSource = source;
                this.startOpen = true;
              }
            })
          }
        }
        .width('100%')
        .padding(16)
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
    }
  }

  build() {
    Stack() {
      Column() {
        LmNavBar({
          title: '直播切片',
          actionText: '添加',
          actionIcon: 'plus',
          onBack: () => {
            this.store.pop();
          },
          onAction: () => {
            this.addOpen = true;
          }
        })

        Scroll() {
          Column() {
            Text(`源视频 ${this.store.sources.length} 个 · 已就绪 ${this.readyCount()} 个`)
              .fontSize(13)
              .fontColor(Theme.ink3)
              .width('100%')
              .padding({ top: 4, bottom: 12 })

            Row({ space: 8 }) {
              LmFilterChip({
                label: '全部',
                active: this.filter === 'all',
                onTap: () => {
                  this.filter = 'all';
                }
              })
              LmFilterChip({
                label: '已就绪',
                active: this.filter === 'ready',
                onTap: () => {
                  this.filter = 'ready';
                }
              })
              LmFilterChip({
                label: '录制中',
                active: this.filter === 'recording',
                onTap: () => {
                  this.filter = 'recording';
                }
              })
            }
            .width('100%')
            .margin({ bottom: 16 })

            if (this.filteredSources().length === 0) {
              LmEmptyState({
                iconName: 'video',
                title: '还没有源视频',
                desc: '添加直播链接或导入本地视频，完成后即可一键成片。',
                actionLabel: '添加直播源',
                onAction: () => {
                  this.addOpen = true;
                }
              })
            } else {
              Column({ space: 12 }) {
                ForEach(this.filteredSources(), (source: Source) => {
                  this.sourceCard(source)
                }, (source: Source) => this.sourceKey(source))
              }
              .width('100%')
            }
          }
          .width('100%')
          .padding({ left: 16, right: 16, top: 4, bottom: 24 })
        }
        .scrollBar(BarState.Off)
        .layoutWeight(1)
        .width('100%')
      }
      .width('100%')
      .height('100%')

      if (this.addOpen) {
        AddSourceSheet({
          store: this.store,
          onClose: () => {
            this.addOpen = false;
          }
        })
      }

      if (this.startOpen && this.startSource !== null) {
        StartClipSheet({
          store: this.store,
          source: this.startSource,
          onClose: () => {
            this.startOpen = false;
            this.startSource = null;
          }
        })
      }

      ConfirmSheet({
        open: this.deleteTarget !== null,
        title: '删除源视频？',
        description: '仅移除源视频记录，本地文件不受影响。',
        confirmLabel: '删除',
        danger: true,
        onConfirm: () => {
          if (this.deleteTarget !== null) {
            this.store.deleteSource(this.deleteTarget.id);
          }
        },
        onClose: () => {
          this.deleteTarget = null;
        }
      })
    }
    .width('100%')
    .height('100%')
    .backgroundColor(Theme.window)
  }
}

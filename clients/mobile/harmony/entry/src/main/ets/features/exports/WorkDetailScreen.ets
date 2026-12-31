import {
  OUTPUT_LABEL,
  TASK_TYPE_LABEL
} from '../../core/data/MockData';
import {
  RouteName,
  Work
} from '../../core/model/Models';
import { copyTextToClipboard } from '../../core/platform/Clipboard';
import { saveVideoToAlbum } from '../../core/platform/MediaPlatform';
import { fileSizeOf } from '../../core/media/MediaToolkit';
import { AppStore } from '../../core/store/AppStore';
import {
  coverColors,
  LmButton,
  LmCard,
  LmChip,
  LmEmptyState,
  LmNavBar,
  SectionHeader,
  SheetOverlay
} from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import {
  formatClock,
  formatDateTime,
  formatRelative,
  Theme
} from '../../core/ui/Theme';

interface ShareTarget {
  icon: string;
  label: string;
}

interface RecreateAction {
  label: string;
  route: RouteName;
}

const SHARE_TARGETS: ShareTarget[] = [
  { icon: 'share', label: '微信好友' },
  { icon: 'share', label: '朋友圈' },
  { icon: 'play', label: '抖音' },
  { icon: 'image', label: '小红书' },
  { icon: 'link', label: '复制链接' },
  { icon: 'more', label: '更多' }
];

function recreateFor(work: Work): RecreateAction {
  if (work.kind === 'oral') {
    return { label: '重新包装', route: 'oral' };
  }
  if (work.kind === 'digital') {
    return { label: '再次生成', route: 'digital' };
  }
  if (work.kind === 'mixcut') {
    return { label: '重新混剪', route: 'mixcut' };
  }
  return { label: '返回直播切片', route: 'source-library' };
}

@Component
export struct WorkDetailScreen {
  @ObjectLink store: AppStore;
  @Prop workId: string = '';
  @State playing: boolean = false;
  @State current: number = 0;
  @State videoPrepared: boolean = false;
  @State shareOpen: boolean = false;
  @State copiedField: string = '';
  private videoController: VideoController = new VideoController();
  private tickTimer: number = -1;
  private copiedTimer: number = -1;

  aboutToAppear(): void {
    this.tickTimer = setInterval(() => {
      this.tick();
    }, 1000);
  }

  aboutToDisappear(): void {
    try {
      this.videoController.pause();
    } catch (e) {
      // ignore
    }
    if (this.tickTimer >= 0) {
      clearInterval(this.tickTimer);
      this.tickTimer = -1;
    }
    if (this.copiedTimer >= 0) {
      clearTimeout(this.copiedTimer);
      this.copiedTimer = -1;
    }
  }

  private tick(): void {
    if (this.hasVideo()) {
      return;
    }
    if (this.playing) {
      const duration: number = this.duration();
      if (duration > 0 && this.current < duration) {
        this.current += 1;
      }
      if (duration > 0 && this.current >= duration) {
        this.playing = false;
      }
    }
  }

  private work(): Work | undefined {
    return this.store.works.find((item: Work) => item.id === this.workId);
  }

  private currentWork(): Work {
    const found: Work | undefined = this.work();
    if (found !== undefined) {
      return found;
    }
    return {
      id: '',
      title: '',
      kind: 'clip',
      durationSec: 0,
      createdAt: 0,
      coverIndex: 0,
      caption: { title: '', desc: '', topics: [] },
      detail: [],
      localPath: '',
      videoUrl: ''
    };
  }

  private hasVideo(): boolean {
    const work: Work | undefined = this.work();
    return work !== undefined && work.localPath.length > 0 && fileSizeOf(work.localPath) > 0;
  }

  private duration(): number {
    const work: Work | undefined = this.work();
    return work !== undefined ? work.durationSec : 0;
  }

  private ended(): boolean {
    return this.current >= this.duration() && !this.playing;
  }

  private togglePlay(): void {
    if (this.hasVideo()) {
      if (this.ended()) {
        this.videoController.setCurrentTime(0);
        this.videoController.start();
        this.current = 0;
        this.playing = true;
        return;
      }
      if (this.playing) {
        this.videoController.pause();
        this.playing = false;
      } else {
        this.videoController.start();
        this.playing = true;
      }
      return;
    }
    this.store.showToast('成片文件不存在');
  }

  private copyValue(field: string, text: string, toast: string): void {
    copyTextToClipboard(text);
    this.copiedField = field;
    this.store.showToast(toast);
    if (this.copiedTimer >= 0) {
      clearTimeout(this.copiedTimer);
    }
    this.copiedTimer = setTimeout(() => {
      this.copiedField = '';
      this.copiedTimer = -1;
    }, 1400);
  }

  private allCopy(): string {
    const work: Work | undefined = this.work();
    if (work === undefined) {
      return '';
    }
    return `${work.caption.title}\n${work.caption.desc}\n${work.caption.topics.join(' ')}`;
  }

  private copyAll(): void {
    copyTextToClipboard(this.allCopy());
    this.store.showToast('发布文案已复制');
  }

  @Builder
  actionButton(icon: string, label: string, onTap: () => void) {
    Column({ space: 6 }) {
      LmIcon({ name: icon, pixelSize: 19, color: Theme.ink1 })
      Text(label)
        .fontSize(11.5)
        .fontWeight(FontWeight.Medium)
        .fontColor(Theme.ink2)
        .maxLines(1)
    }
    .layoutWeight(1)
    .padding({ left: 2, right: 2, top: 12, bottom: 12 })
    .backgroundColor(Theme.surface1)
    .borderRadius(14)
    .border({ width: 1, color: Theme.line })
    .onClick(() => {
      onTap();
    })
  }

  @Builder
  copyButton(field: string, text: string, toast: string) {
    Row() {
      LmIcon({
        name: this.copiedField === field ? 'check' : 'copy',
        pixelSize: 16,
        color: this.copiedField === field ? Theme.success : Theme.ink3
      })
    }
    .width(36)
    .height(36)
    .borderRadius(10)
    .justifyContent(FlexAlign.Center)
    .onClick(() => {
      this.copyValue(field, text, toast);
    })
  }

  @Builder
  detailLine(text: string) {
    Row({ space: 8 }) {
      LmIcon({ name: 'check', pixelSize: 14, color: Theme.success, strokeWidth: 2.2 })
      Text(text)
        .fontSize(13)
        .lineHeight(19)
        .fontColor(Theme.ink2)
        .layoutWeight(1)
    }
    .width('100%')
    .alignItems(VerticalAlign.Top)
  }

  build() {
    Stack() {
      if (this.work() === undefined) {
        Column() {
          LmNavBar({
            title: '成片详情',
            onBack: () => {
              this.store.pop();
            }
          })
          LmEmptyState({
            iconName: 'works',
            title: '成片不存在',
            desc: '该成片可能已被删除。'
          })
        }
        .width('100%')
        .height('100%')
      } else {
        Column() {
          LmNavBar({
            title: '成片详情',
            actionIcon: 'share',
            onBack: () => {
              this.store.pop();
            },
            onAction: () => {
              this.shareOpen = true;
            }
          })

          Scroll() {
            Column({ space: 0 }) {
              // Preview player
              Row() {
                Stack() {
                  if (this.hasVideo()) {
                    Video({
                      src: 'file://' + this.currentWork().localPath,
                      controller: this.videoController
                    })
                      .width('100%')
                      .height('100%')
                      .objectFit(ImageFit.Cover)
                      .controls(false)
                      .autoPlay(false)
                      .loop(false)
                      .onPrepared((event) => {
                        this.videoPrepared = true;
                      })
                      .onUpdate((event) => {
                        const seconds = Math.floor(event.time);
                        if (seconds >= 0 && this.playing) {
                          this.current = Math.min(this.duration(), seconds);
                        }
                      })
                      .onFinish(() => {
                        this.playing = false;
                        this.current = this.duration();
                      })
                      .onError(() => {
                        this.playing = false;
                        this.videoPrepared = false;
                      })
                  } else {
                    Row()
                      .width('100%')
                      .height('100%')
                      .linearGradient({ angle: 135, colors: coverColors(this.currentWork().coverIndex) })

                    Column() {
                      Text(this.currentWork().caption.title)
                        .fontSize(15)
                        .lineHeight(22)
                        .fontWeight(FontWeight.Bold)
                        .fontColor('#E6FFFFFF')
                        .textAlign(TextAlign.Center)
                        .width('100%')
                    }
                    .width('100%')
                    .height('100%')
                    .padding({ left: 16, right: 16, top: 62 })
                    .hitTestBehavior(HitTestMode.None)
                  }

                  if (this.ended()) {
                    Column() {
                      Blank()
                      Text('点击重播')
                        .fontSize(12)
                        .fontColor('#D9FFFFFF')
                      Row().height(48)
                    }
                    .width('100%')
                    .height('100%')
                    .alignItems(HorizontalAlign.Center)
                    .hitTestBehavior(HitTestMode.None)
                  }

                  Row() {
                    Row() {
                      LmIcon({
                        name: this.playing ? 'pause' : 'play',
                        pixelSize: 20,
                        color: Theme.white
                      })
                    }
                    .width(48)
                    .height(48)
                    .borderRadius(24)
                    .backgroundColor('#66000000')
                    .justifyContent(FlexAlign.Center)
                  }
                  .onClick(() => {
                    this.togglePlay();
                  })

                  Column() {
                    Blank()
                    Column({ space: 6 }) {
                      Row() {
                        Row()
                          .width(`${this.duration() > 0 ? Math.min(100, (this.current / this.duration()) * 100) : 0}%`)
                          .height(4)
                          .borderRadius(2)
                          .backgroundColor(Theme.white)
                      }
                      .width('100%')
                      .height(4)
                      .borderRadius(2)
                      .backgroundColor('#33FFFFFF')

                      Row() {
                        Text(formatClock(this.current))
                          .fontSize(10.5)
                          .fontFamily('monospace')
                          .fontColor('#D9FFFFFF')
                        Blank()
                        Text(formatClock(this.duration()))
                          .fontSize(10.5)
                          .fontFamily('monospace')
                          .fontColor('#D9FFFFFF')
                      }
                      .width('100%')
                    }
                    .width('100%')
                    .padding({ left: 10, right: 10, top: 32, bottom: 10 })
                    .linearGradient({
                      angle: 180,
                      colors: [['#00000000', 0], ['#BF000000', 1]]
                    })
                  }
                  .width('100%')
                  .height('100%')
                  .hitTestBehavior(HitTestMode.None)
                }
                .width(196)
                .aspectRatio(9 / 16)
                .borderRadius(16)
                .border({ width: 1, color: Theme.line })
                .clip(true)
              }
              .width('100%')
              .justifyContent(FlexAlign.Center)
              .padding({ top: 8, bottom: 8 })

              Column({ space: 20 }) {
                // Title block
                Column({ space: 0 }) {
                  Text(this.currentWork().title)
                    .fontSize(20)
                    .lineHeight(28)
                    .fontWeight(FontWeight.Bold)
                    .fontColor(Theme.ink1)
                    .width('100%')
                  Flex({ wrap: FlexWrap.Wrap }) {
                    LmChip({ label: TASK_TYPE_LABEL[this.currentWork().kind] })
                    LmChip({ label: OUTPUT_LABEL })
                    LmChip({ label: formatClock(this.currentWork().durationSec) })
                    LmChip({ label: '成片 · 已生成', tone: 'success' })
                  }
                  .width('100%')
                  .margin({ top: 8 })

                  Text(`生成于 ${formatRelative(this.currentWork().createdAt)} · ${formatDateTime(this.currentWork().createdAt)}`)
                    .fontSize(12)
                    .fontColor(Theme.ink3)
                    .width('100%')
                    .margin({ top: 8 })
                }
                .width('100%')
                .alignItems(HorizontalAlign.Start)

                // Action row
                Row({ space: 8 }) {
                  this.actionButton('download', '保存到相册', () => {
                    this.saveToAlbum();
                  })
                  this.actionButton('share', '分享', () => {
                    this.shareOpen = true;
                  })
                  this.actionButton('copy', '复制发布文案', () => {
                    this.copyAll();
                  })
                }
                .width('100%')

                // Publish copy
                Column() {
                  SectionHeader({ title: '发布文案' })
                  LmCard({ contentPadding: 0 }) {
                    Column() {
                      Row({ space: 8 }) {
                        Column({ space: 4 }) {
                          Text('标题')
                            .fontSize(11)
                            .fontColor(Theme.ink3)
                            .width('100%')
                          Text(this.currentWork().caption.title)
                            .fontSize(14)
                            .lineHeight(21)
                            .fontWeight(FontWeight.Medium)
                            .fontColor(Theme.ink1)
                            .width('100%')
                        }
                        .layoutWeight(1)
                        .alignItems(HorizontalAlign.Start)
                        this.copyButton('title', this.currentWork().caption.title, '已复制标题')
                      }
                      .width('100%')
                      .padding({ left: 16, right: 12, top: 10, bottom: 10 })
                      .alignItems(VerticalAlign.Top)

                      Divider().color(Theme.line).margin({ left: 16, right: 16 })

                      Row({ space: 8 }) {
                        Column({ space: 4 }) {
                          Text('描述')
                            .fontSize(11)
                            .fontColor(Theme.ink3)
                            .width('100%')
                          Text(this.currentWork().caption.desc)
                            .fontSize(13.5)
                            .lineHeight(20)
                            .fontColor(Theme.ink2)
                            .width('100%')
                        }
                        .layoutWeight(1)
                        .alignItems(HorizontalAlign.Start)
                        this.copyButton('desc', this.currentWork().caption.desc, '已复制描述')
                      }
                      .width('100%')
                      .padding({ left: 16, right: 12, top: 10, bottom: 10 })
                      .alignItems(VerticalAlign.Top)

                      Divider().color(Theme.line).margin({ left: 16, right: 16 })

                      Row({ space: 8 }) {
                        Column({ space: 4 }) {
                          Text('话题')
                            .fontSize(11)
                            .fontColor(Theme.ink3)
                            .width('100%')
                          Text(this.currentWork().caption.topics.join('  '))
                            .fontSize(13.5)
                            .lineHeight(20)
                            .fontColor(Theme.primary)
                            .width('100%')
                        }
                        .layoutWeight(1)
                        .alignItems(HorizontalAlign.Start)
                        this.copyButton('topics', this.currentWork().caption.topics.join(' '), '已复制话题')
                      }
                      .width('100%')
                      .padding({ left: 16, right: 12, top: 10, bottom: 10 })
                      .alignItems(VerticalAlign.Top)
                    }
                    .width('100%')
                  }

                  LmButton({
                    label: '一键复制发布文案',
                    iconName: 'copy',
                    iconSize: 15,
                    variant: 'secondary',
                    buttonSize: 'md',
                    fullWidth: true,
                    topMargin: 10,
                    onTap: () => {
                      this.copyAll();
                    }
                  })
                }
                .width('100%')

                // Generation detail
                Column() {
                  SectionHeader({ title: '生成明细' })
                  LmCard() {
                    Column({ space: 10 }) {
                      ForEach(this.currentWork().detail, (line: string) => {
                        this.detailLine(line)
                      }, (line: string) => line)
                    }
                    .width('100%')
                  }
                }
                .width('100%')

                LmButton({
                  label: recreateFor(this.currentWork()).label,
                  variant: 'secondary',
                  fullWidth: true,
                  onTap: () => {
                    this.store.pushNamed(recreateFor(this.currentWork()).route);
                  }
                })
              }
              .width('100%')
              .padding({ left: 16, right: 16, bottom: 24 })
              .margin({ top: 8 })
            }
            .width('100%')
          }
          .scrollBar(BarState.Off)
          .layoutWeight(1)
          .width('100%')
        }
        .width('100%')
        .height('100%')
      }

      if (this.shareOpen) {
        SheetOverlay({
          title: '分享到',
          onClose: () => {
            this.shareOpen = false;
          }
        }) {
          Column() {
            Scroll() {
              Column({ space: 0 }) {
                Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.SpaceBetween }) {
                  ForEach(SHARE_TARGETS, (target: ShareTarget) => {
                    Column({ space: 8 }) {
                      Row() {
                        LmIcon({ name: target.icon, pixelSize: 22, color: Theme.ink1 })
                      }
                      .width(48)
                      .height(48)
                      .borderRadius(24)
                      .backgroundColor(Theme.surface2)
                      .justifyContent(FlexAlign.Center)
                      Text(target.label)
                        .fontSize(12)
                        .fontColor(Theme.ink2)
                    }
                    .width('31%')
                    .padding({ top: 12, bottom: 12 })
                    .onClick(() => {
                      this.shareOpen = false;
                      if (target.label === '复制链接') {
                        const work: Work | undefined = this.work();
                        if (work === undefined || work.videoUrl.length === 0) {
                          this.store.showToast('暂无成片链接');
                        } else {
                          copyTextToClipboard(work.videoUrl);
                          this.store.showToast('链接已复制');
                        }
                      } else {
                        this.store.showToast(`已分享到「${target.label}」`);
                      }
                    })
                  }, (target: ShareTarget) => target.label)
                }
                .width('100%')

                LmButton({
                  label: '取消',
                  variant: 'secondary',
                  fullWidth: true,
                  topMargin: 12,
                  onTap: () => {
                    this.shareOpen = false;
                  }
                })
              }
              .width('100%')
              .padding({ left: 20, right: 20, top: 4, bottom: 20 })
            }
            .scrollBar(BarState.Off)
            .constraintSize({ maxHeight: 520 })
          }
          .width('100%')
        }
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(Theme.window)
  }

  private async saveToAlbum(): Promise<void> {
    const work: Work | undefined = this.work();
    if (work === undefined || !this.hasVideo()) {
      this.store.showToast('成片文件不存在');
      return;
    }
    const ok: boolean = await saveVideoToAlbum(work.localPath, work.title);
    this.store.showToast(ok ? '已保存到系统相册' : '保存失败，请重试');
  }
}

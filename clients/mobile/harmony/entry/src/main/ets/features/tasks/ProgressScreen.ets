import {
  TASK_DURATION_SEC,
  TASK_PAGE_TITLE,
  TASK_TYPE_LABEL
} from '../../core/data/MockData';
import {
  createRoute,
  Task
} from '../../core/model/Models';
import { AppStore } from '../../core/store/AppStore';
import {
  ConfirmSheet,
  LmButton,
  LmCard,
  LmChip,
  LmEmptyState,
  LmNavBar,
  LmProgressBar,
  LmStageList
} from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import {
  formatClock,
  stageIndexOf,
  Theme
} from '../../core/ui/Theme';

@Component
export struct ProgressScreen {
  @ObjectLink store: AppStore;
  @Prop taskId: string = '';
  @State cancelOpen: boolean = false;
  private checkTimer: number = -1;
  private navigateTimer: number = -1;
  private navigated: boolean = false;

  aboutToAppear(): void {
    this.checkTimer = setInterval(() => {
      this.checkDone();
    }, 200);
    this.checkDone();
  }

  aboutToDisappear(): void {
    if (this.checkTimer >= 0) {
      clearInterval(this.checkTimer);
      this.checkTimer = -1;
    }
    if (this.navigateTimer >= 0) {
      clearTimeout(this.navigateTimer);
      this.navigateTimer = -1;
    }
  }

  private checkDone(): void {
    if (this.navigated) {
      return;
    }
    const task: Task | undefined = this.store.tasks.find((item: Task) => item.id === this.taskId);
    if (task !== undefined && task.status === 'done' && task.workId.length > 0) {
      this.navigated = true;
      const workId: string = task.workId;
      this.navigateTimer = setTimeout(() => {
        this.store.replace(createRoute('work', workId));
      }, 700);
    }
  }

  private task(): Task | undefined {
    return this.store.tasks.find((item: Task) => item.id === this.taskId);
  }

  private currentTask(): Task {
    const found: Task | undefined = this.task();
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
      status: 'done',
      elapsed: 0,
      createdAt: 0,
      failReason: '',
      workId: '',
      sourceId: '',
      resultCount: 0,
      promptId: '',
      modelId: '',
      workIds: []
    };
  }

  private currentStage(task: Task): string {
    return task.stages[stageIndexOf(task)].label;
  }

  private remaining(task: Task): number {
    if (task.status !== 'running' && task.status !== 'queued') {
      return 0;
    }
    if (task.type === 'clip') {
      return -1;
    }
    return Math.max(0, TASK_DURATION_SEC[task.type] * (1 - task.progress / 100));
  }

  private statusLabel(task: Task): string {
    if (task.status === 'queued') {
      return '等待开始';
    }
    if (task.status === 'done') {
      return '已完成';
    }
    if (task.status === 'failed') {
      return '失败';
    }
    return '进行中';
  }

  private statusText(task: Task): string {
    if (task.status === 'done') {
      return '任务已完成';
    }
    if (task.status === 'failed') {
      return '任务失败';
    }
    return this.currentStage(task);
  }

  private progressColor(task: Task): string {
    if (task.status === 'done') {
      return Theme.success;
    }
    if (task.status === 'failed') {
      return Theme.danger;
    }
    return Theme.ink1;
  }

  build() {
    Stack() {
      if (this.task() === undefined) {
        Column() {
          LmNavBar({
            title: '任务',
            onBack: () => {
              this.store.pop();
            }
          })
          LmEmptyState({
            iconName: 'tasks',
            title: '任务不存在',
            desc: '任务可能已被取消或完成，请返回任务中心查看。'
          })
        }
        .width('100%')
        .height('100%')
      } else {
        Column() {
          LmNavBar({
            title: TASK_PAGE_TITLE[this.currentTask().type],
            actionText: '后台运行',
            onBack: () => {
              this.store.pop();
            },
            onAction: () => {
              this.store.resetToTab('home');
            }
          })

          Scroll() {
            Column({ space: 16 }) {
              LmCard() {
                Column({ space: 12 }) {
                  Column({ space: 8 }) {
                    Row({ space: 8 }) {
                      LmChip({ label: TASK_TYPE_LABEL[this.currentTask().type], tone: 'primary' })
                      Text(this.statusLabel(this.currentTask()))
                        .fontSize(11)
                        .fontColor(Theme.ink3)
                    }
                    .alignItems(VerticalAlign.Center)

                    Text(this.currentTask().title)
                      .fontSize(16)
                      .lineHeight(23)
                      .fontWeight(FontWeight.Bold)
                      .fontColor(Theme.ink1)
                      .width('100%')
                    if (this.currentTask().subtitle.length > 0) {
                      Text(this.currentTask().subtitle)
                        .fontSize(12.5)
                        .fontColor(Theme.ink3)
                        .width('100%')
                    }
                  }
                  .width('100%')
                  .alignItems(HorizontalAlign.Start)

                  if (this.currentTask().status === 'queued') {
                    Column({ space: 4 }) {
                      Text(`排队中 · 第 ${this.store.queuePosition(this.currentTask().id)} 位`)
                        .fontSize(15)
                        .fontWeight(FontWeight.Medium)
                        .fontColor(Theme.ink1)
                        .width('100%')
                      Text('当前有任务正在运行，空闲后自动开始。')
                        .fontSize(12.5)
                        .lineHeight(18)
                        .fontColor(Theme.ink3)
                        .width('100%')
                    }
                    .width('100%')
                    .padding({ left: 14, right: 14, top: 12, bottom: 12 })
                    .backgroundColor('#B31A1E28')
                    .borderRadius(12)
                  } else {
                    Row() {
                      Column({ space: 4 }) {
                        Row() {
                          Text(`${Math.round(this.currentTask().progress)}`)
                            .fontSize(34)
                            .lineHeight(38)
                            .fontWeight(FontWeight.Bold)
                            .fontFamily('monospace')
                            .fontColor(this.progressColor(this.currentTask()))
                          Text('%')
                            .fontSize(16)
                            .fontColor(Theme.ink3)
                            .margin({ left: 2, bottom: 4 })
                        }
                        .alignItems(VerticalAlign.Bottom)
                        Text(this.statusText(this.currentTask()))
                          .fontSize(12.5)
                          .fontColor(Theme.ink2)
                      }
                      .alignItems(HorizontalAlign.Start)
                      .layoutWeight(1)

                      Column({ space: 2 }) {
                        Text(`已用 ${formatClock(this.currentTask().elapsed)}`)
                          .fontSize(11)
                          .lineHeight(16)
                          .fontFamily('monospace')
                          .fontColor(Theme.ink3)
                        if (this.currentTask().status === 'running' && this.remaining(this.currentTask()) >= 0) {
                          Text(`预计剩余约 ${formatClock(this.remaining(this.currentTask()))}`)
                            .fontSize(11)
                            .lineHeight(16)
                            .fontFamily('monospace')
                            .fontColor(Theme.ink3)
                        }
                      }
                      .alignItems(HorizontalAlign.End)
                      .margin({ bottom: 4 })
                    }
                    .width('100%')
                    .alignItems(VerticalAlign.Bottom)

                    LmProgressBar({
                      value: this.currentTask().progress,
                      tone: this.currentTask().status === 'done' ? 'success' : (this.currentTask().status === 'failed' ? 'danger' : 'primary')
                    })

                    if (this.currentTask().status === 'running') {
                      Text('进度为估算，实际以服务返回为准；可点击右上角「后台运行」。')
                        .fontSize(11)
                        .fontColor(Theme.ink3)
                        .width('100%')
                    }
                  }

                  if (this.currentTask().status === 'failed') {
                    Row({ space: 10 }) {
                      LmIcon({ name: 'alert', pixelSize: 18, color: Theme.danger })
                      Text(this.currentTask().failReason)
                        .fontSize(12.5)
                        .lineHeight(19)
                        .fontColor(Theme.ink2)
                        .layoutWeight(1)
                    }
                    .width('100%')
                    .padding({ left: 14, right: 14, top: 12, bottom: 12 })
                    .backgroundColor(Theme.dangerSoft)
                    .borderRadius(12)
                    .border({ width: 1, color: '#4DF6465D' })
                    .alignItems(VerticalAlign.Top)
                  }
                }
                .width('100%')
              }

              LmCard() {
                LmStageList({ task: this.currentTask() })
              }

              if (this.currentTask().status === 'running' || this.currentTask().status === 'queued') {
                LmButton({
                  label: '取消任务',
                  variant: 'danger',
                  fullWidth: true,
                  onTap: () => {
                    this.cancelOpen = true;
                  }
                })
              }

              if (this.currentTask().status === 'failed') {
                LmButton({
                  label: '重试',
                  iconName: 'refresh',
                  fullWidth: true,
                  onTap: () => {
                    if (this.task() !== undefined) {
                      this.store.retryTask(this.currentTask().id);
                    }
                  }
                })
              }

              if (this.currentTask().status === 'done') {
                LmButton({
                  label: '查看成片',
                  fullWidth: true,
                  disabled: this.currentTask().workId.length === 0,
                  onTap: () => {
                    if (this.task() !== undefined && this.currentTask().workId.length > 0) {
                      this.store.replace(createRoute('work', this.currentTask().workId));
                    }
                  }
                })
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
      }

      ConfirmSheet({
        open: this.cancelOpen,
        title: '取消任务？',
        description: '已生成的部分将被丢弃，源文件不受影响。',
        confirmLabel: '取消任务',
        danger: true,
        onConfirm: () => {
          if (this.task() !== undefined) {
            this.store.cancelTask(this.currentTask().id);
            this.store.pop();
          }
        },
        onClose: () => {
          this.cancelOpen = false;
        }
      })
    }
    .width('100%')
    .height('100%')
    .backgroundColor(Theme.window)
  }
}

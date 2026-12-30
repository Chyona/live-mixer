import {
  TASK_TYPE_LABEL
} from '../../core/data/MockData';
import {
  Task,
  TaskType
} from '../../core/model/Models';
import { AppStore } from '../../core/store/AppStore';
import {
  ConfirmSheet,
  LmButton,
  LmCard,
  LmChip,
  LmEmptyState,
  LmPageTitle,
  LmProgressBar,
  LmSegmented,
  LmTabBar
} from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import {
  formatClock,
  formatRelative,
  stageIndexOf,
  Theme
} from '../../core/ui/Theme';

function typeTone(type: TaskType): string {
  if (type === 'oral') {
    return 'success';
  }
  if (type === 'digital') {
    return 'ai';
  }
  if (type === 'clip') {
    return 'primary';
  }
  return 'primary';
}

@Component
export struct TasksScreen {
  @ObjectLink store: AppStore;
  @State filter: string = 'active';
  @State cancelTarget: Task | null = null;

  private activeTasks(): Task[] {
    const running: Task[] = this.store.tasks
      .filter((task: Task) => task.status === 'running')
      .sort((a: Task, b: Task) => a.createdAt - b.createdAt);
    const queued: Task[] = this.store.tasks
      .filter((task: Task) => task.status === 'queued')
      .sort((a: Task, b: Task) => a.createdAt - b.createdAt);
    running.forEach((task: Task) => queued.push(task));
    return queued;
  }

  private historyTasks(): Task[] {
    return this.store.tasks
      .filter((task: Task) => task.status === 'done' || task.status === 'failed')
      .sort((a: Task, b: Task) => b.createdAt - a.createdAt);
  }

  private stageLabel(task: Task): string {
    return task.stages[stageIndexOf(task)].label;
  }

  @Builder
  activeCard(task: Task) {
    LmCard() {
      Column({ space: 12 }) {
        Column({ space: 6 }) {
          Row({ space: 8 }) {
            LmChip({ label: TASK_TYPE_LABEL[task.type], tone: typeTone(task.type) })
            Text(formatRelative(task.createdAt))
              .fontSize(11)
              .fontColor(Theme.ink3)
          }
          .alignItems(VerticalAlign.Center)
          Text(task.title)
            .fontSize(15)
            .lineHeight(21)
            .fontWeight(FontWeight.Medium)
            .fontColor(Theme.ink1)
            .width('100%')
          if (task.subtitle.length > 0) {
            Text(task.subtitle)
              .fontSize(12)
              .fontColor(Theme.ink3)
              .width('100%')
          }
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        if (task.status === 'running') {
          Column({ space: 8 }) {
            Row() {
              Text(this.stageLabel(task))
                .fontSize(12)
                .fontColor(Theme.ink2)
              Blank()
              Text(`${Math.round(task.progress)}%`)
                .fontSize(12)
                .fontFamily('monospace')
                .fontColor(Theme.ink1)
            }
            .width('100%')
            LmProgressBar({ value: task.progress, tone: 'primary' })
            Text(`已用 ${formatClock(task.elapsed)}`)
              .fontSize(11)
              .fontFamily('monospace')
              .fontColor(Theme.ink3)
              .width('100%')
          }
          .width('100%')
        } else {
          Column({ space: 2 }) {
            Text(`排队中 · 第 ${this.store.queuePosition(task.id)} 位`)
              .fontSize(13)
              .fontWeight(FontWeight.Medium)
              .fontColor(Theme.ink1)
              .width('100%')
            Text('当前有任务正在运行，空闲后自动开始')
              .fontSize(12)
              .fontColor(Theme.ink3)
              .width('100%')
          }
          .width('100%')
          .padding({ left: 12, right: 12, top: 10, bottom: 10 })
          .backgroundColor('#B31A1E28')
          .borderRadius(12)
        }

        Row({ space: 8 }) {
          LmButton({
            label: task.status === 'running' ? '查看进度' : '查看排队',
            buttonSize: 'md',
            grow: true,
            onTap: () => {
              this.store.pushNamed('progress', task.id);
            }
          })
          LmButton({
            label: task.status === 'running' ? '取消' : '取消排队',
            variant: 'danger',
            buttonSize: 'md',
            onTap: () => {
              this.cancelTarget = task;
            }
          })
        }
        .width('100%')
      }
      .width('100%')
    }
  }

  @Builder
  historyCard(task: Task) {
    LmCard() {
      Column({ space: 12 }) {
        Row({ space: 12 }) {
          if (task.status === 'done') {
            Row() {
              LmIcon({ name: 'check', pixelSize: 15, color: Theme.success, strokeWidth: 2.2 })
            }
            .width(28)
            .height(28)
            .borderRadius(14)
            .backgroundColor(Theme.successSoft)
            .justifyContent(FlexAlign.Center)
          } else {
            Row() {
              LmIcon({ name: 'alert', pixelSize: 15, color: Theme.danger, strokeWidth: 2.2 })
            }
            .width(28)
            .height(28)
            .borderRadius(14)
            .backgroundColor(Theme.dangerSoft)
            .justifyContent(FlexAlign.Center)
          }

          Column({ space: 4 }) {
            Row() {
              Text(`${task.status === 'done' ? '已完成' : '失败'} · ${formatRelative(task.createdAt)}`)
                .fontSize(11)
                .fontColor(Theme.ink3)
              Blank()
              LmChip({ label: TASK_TYPE_LABEL[task.type], tone: typeTone(task.type) })
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)

            Text(task.title)
              .fontSize(15)
              .lineHeight(21)
              .fontWeight(FontWeight.Medium)
              .fontColor(Theme.ink1)
              .width('100%')
            if (task.subtitle.length > 0) {
              Text(task.subtitle)
                .fontSize(12)
                .fontColor(Theme.ink3)
                .width('100%')
            }
            if (task.status === 'done') {
              Text(task.type === 'clip' ? `已生成 ${task.resultCount > 0 ? task.resultCount : 1} 条成片` : '成片已生成并保存到作品库')
                .fontSize(12)
                .fontColor(Theme.success)
                .width('100%')
                .margin({ top: 4 })
            } else {
              Text(task.failReason)
                .fontSize(12)
                .lineHeight(18)
                .fontColor(Theme.danger)
                .width('100%')
                .margin({ top: 4 })
            }
          }
          .layoutWeight(1)
          .alignItems(HorizontalAlign.Start)
        }
        .width('100%')
        .alignItems(VerticalAlign.Top)

        if (task.status === 'done' && task.workId.length > 0) {
          LmButton({
            label: '查看成片',
            variant: 'secondary',
            buttonSize: 'md',
            fullWidth: true,
            onTap: () => {
              this.store.pushNamed('work', task.workId);
            }
          })
        }
        if (task.status === 'failed') {
          LmButton({
            label: '重试',
            iconName: 'refresh',
            iconSize: 15,
            variant: 'secondary',
            buttonSize: 'md',
            fullWidth: true,
            onTap: () => {
              this.store.retryTask(task.id);
              this.store.pushNamed('progress', task.id);
            }
          })
        }
      }
      .width('100%')
    }
  }

  build() {
    Stack() {
      Column() {
        Scroll() {
          Column() {
            LmPageTitle({ eyebrow: '运行中与历史任务', title: '任务' })

            Column({ space: 16 }) {
              LmSegmented({
                options: [
                  { label: `进行中 (${this.activeTasks().length})`, value: 'active' },
                  { label: `已完成 (${this.historyTasks().length})`, value: 'history' }
                ],
                value: this.filter,
                onSelect: (value: string) => {
                  this.filter = value;
                }
              })

              if (this.filter === 'active') {
                if (this.activeTasks().length === 0) {
                  LmEmptyState({
                    iconName: 'tasks',
                    title: '没有进行中的任务',
                    desc: '去首页开始一次创作，任务进度会在这里实时显示。',
                    actionLabel: '去首页',
                    onAction: () => {
                      this.store.switchTab('home');
                    }
                  })
                } else {
                  Column({ space: 12 }) {
                    ForEach(this.activeTasks(), (task: Task) => {
                      this.activeCard(task)
                    }, (task: Task) => `${task.id}-${task.status}-${Math.round(task.progress * 10)}-${task.elapsed}`)
                  }
                  .width('100%')
                }
              } else if (this.historyTasks().length === 0) {
                LmEmptyState({
                  iconName: 'clock',
                  title: '还没有已完成的任务',
                  desc: '完成的任务会保留在这里。'
                })
              } else {
                Column({ space: 12 }) {
                  ForEach(this.historyTasks(), (task: Task) => {
                    this.historyCard(task)
                  }, (task: Task) => `${task.id}-${task.status}`)
                }
                .width('100%')
              }
            }
            .width('100%')
            .padding({ left: 16, right: 16, bottom: 104 })
          }
          .width('100%')
        }
        .width('100%')
        .height('100%')
        .scrollBar(BarState.Off)
      }
      .width('100%')
      .height('100%')

      LmTabBar({ store: this.store })

      ConfirmSheet({
        open: this.cancelTarget !== null,
        title: this.cancelTarget !== null && this.cancelTarget.status === 'queued' ? '取消排队？' : '取消任务？',
        description: this.cancelTarget !== null && this.cancelTarget.status === 'queued'
          ? '取消后将移除排队位次，之后可以重新发起任务。'
          : '已生成的部分将被丢弃，源文件不受影响。',
        confirmLabel: this.cancelTarget !== null && this.cancelTarget.status === 'queued' ? '取消排队' : '取消任务',
        danger: true,
        onConfirm: () => {
          if (this.cancelTarget !== null) {
            this.store.cancelTask(this.cancelTarget.id);
          }
        },
        onClose: () => {
          this.cancelTarget = null;
        }
      })
    }
    .width('100%')
    .height('100%')
    .backgroundColor(Theme.window)
  }
}

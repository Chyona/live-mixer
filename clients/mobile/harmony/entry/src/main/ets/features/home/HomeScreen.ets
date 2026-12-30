import { TASK_TYPE_LABEL } from '../../core/data/MockData';
import { RouteName, Task, Work } from '../../core/model/Models';
import { AppStore } from '../../core/store/AppStore';
import {
  coverColors,
  LmCard,
  LmChip,
  LmMiniStatusPill,
  LmPageTitle,
  LmProgressBar,
  LmTabBar,
  SectionHeader
} from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import {
  dateLabel,
  formatClock,
  formatRelative,
  greeting,
  stageIndexOf,
  Theme
} from '../../core/ui/Theme';

interface QuickAction {
  label: string;
  desc: string;
  icon: string;
  color: string;
  bg: string;
  route: RouteName;
}

const QUICK_ACTIONS: QuickAction[] = [
  {
    label: '直播切片',
    desc: '录制直播 · 一键成片',
    icon: 'video',
    color: Theme.primary,
    bg: Theme.primarySoft,
    route: 'source-library'
  },
  {
    label: '智能口播',
    desc: '真人口播一键包装',
    icon: 'mic',
    color: Theme.success,
    bg: Theme.successSoft,
    route: 'oral'
  },
  {
    label: '数字人口播',
    desc: '正脸视频生成口播',
    icon: 'face',
    color: Theme.ai,
    bg: Theme.aiSoft,
    route: 'digital'
  },
  {
    label: '智能混剪',
    desc: '多素材自动混剪',
    icon: 'scissors',
    color: Theme.primary,
    bg: Theme.primarySoft,
    route: 'mixcut'
  }
];

@Component
export struct HomeScreen {
  @ObjectLink store: AppStore;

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

  private queuedCount(): number {
    return this.store.tasks.filter((task: Task) => task.status === 'queued').length;
  }

  private todayWorkCount(): number {
    return this.store.works.filter((work: Work) => Date.now() - work.createdAt < 24 * 60 * 60 * 1000).length;
  }

  private recentWorks(): Work[] {
    return this.store.works.slice(0, 4);
  }

  private runningStage(task: Task): string {
    if (task.status !== 'running') {
      return '排队中';
    }
    return task.stages[stageIndexOf(task)].label;
  }

  @Builder
  quickAction(action: QuickAction) {
    Column({ space: 0 }) {
      Row() {
        LmIcon({ name: action.icon, pixelSize: 20, color: action.color })
      }
      .width(40)
      .height(40)
      .borderRadius(12)
      .backgroundColor(action.bg)
      .justifyContent(FlexAlign.Center)
      .margin({ bottom: 10 })
      .alignSelf(ItemAlign.Start)

      Text(action.label)
        .fontSize(15)
        .fontWeight(FontWeight.Bold)
        .fontColor(Theme.ink1)
      Text(action.desc)
        .fontSize(12)
        .fontColor(Theme.ink3)
        .margin({ top: 2 })
    }
    .width('48.4%')
    .padding(14)
    .margin({ bottom: 12 })
    .backgroundColor(Theme.surface1)
    .borderRadius(16)
    .border({ width: 1, color: Theme.line })
    .alignItems(HorizontalAlign.Start)
    .onClick(() => {
      this.store.pushNamed(action.route);
    })
  }

  @Builder
  recentWorkItem(work: Work) {
    Column() {
      Stack() {
        Row()
          .width('100%')
          .height('100%')
          .linearGradient({ angle: 135, colors: coverColors(work.coverIndex) })
        Row() {
          Row() {
            LmIcon({ name: 'play', pixelSize: 16, color: Theme.white })
          }
          .width(36)
          .height(36)
          .borderRadius(18)
          .backgroundColor('#59000000')
          .justifyContent(FlexAlign.Center)
        }
        Column() {
          Blank()
          Row() {
            Blank()
            Text(formatClock(work.durationSec))
              .fontSize(10)
              .fontFamily('monospace')
              .fontColor(Theme.ink1)
              .padding({ left: 4, right: 4, top: 2, bottom: 2 })
              .backgroundColor('#80000000')
              .borderRadius(4)
          }
          .width('100%')
        }
        .width('100%')
        .height('100%')
        .padding(6)
        .hitTestBehavior(HitTestMode.None)
      }
      .width('100%')
      .aspectRatio(9 / 16)
      .borderRadius(12)
      .border({ width: 1, color: Theme.line })
      .clip(true)

      Text(work.title)
        .fontSize(13)
        .fontWeight(FontWeight.Medium)
        .fontColor(Theme.ink1)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .width('100%')
        .margin({ top: 6 })

      Text(`${TASK_TYPE_LABEL[work.kind]} · ${formatRelative(work.createdAt)}`)
        .fontSize(11)
        .fontColor(Theme.ink3)
        .maxLines(1)
        .width('100%')
        .margin({ top: 2 })
    }
    .width(112)
    .alignItems(HorizontalAlign.Start)
    .margin({ right: 12 })
    .onClick(() => {
      this.store.pushNamed('work', work.id);
    })
  }

  build() {
    Stack({ alignContent: Alignment.Bottom }) {
      Column() {
        Scroll() {
          Column() {
            LmPageTitle({
              eyebrow: dateLabel(),
              title: greeting(),
              showBell: true,
              onBell: () => {
                this.store.showToast('暂无新通知');
              }
            })

            Column({ space: 20 }) {
              // Workspace status
              Column() {
                Row({ space: 8 }) {
                  Row()
                    .width(8)
                    .height(8)
                    .borderRadius(4)
                    .backgroundColor(Theme.success)
                  Text('服务已连接 · API 密钥已配置')
                    .fontSize(13)
                    .fontColor(Theme.ink2)
                    .maxLines(1)
                }
                .alignItems(VerticalAlign.Center)

                Row() {
                  Column({ space: 4 }) {
                    Text(`${this.activeTasks().length}`)
                      .fontSize(24)
                      .lineHeight(28)
                      .fontFamily('monospace')
                      .fontWeight(FontWeight.Bold)
                      .fontColor(Theme.ink1)
                    Text('运行中任务')
                      .fontSize(12)
                      .fontColor(Theme.ink3)
                  }
                  .alignItems(HorizontalAlign.Start)
                  .layoutWeight(1)

                  Column({ space: 4 }) {
                    Text(`${this.todayWorkCount()}`)
                      .fontSize(24)
                      .lineHeight(28)
                      .fontFamily('monospace')
                      .fontWeight(FontWeight.Bold)
                      .fontColor(Theme.ink1)
                    Text('今日成片')
                      .fontSize(12)
                      .fontColor(Theme.ink3)
                  }
                  .alignItems(HorizontalAlign.Start)
                  .layoutWeight(1)
                }
                .width('100%')
                .margin({ top: 14 })
              }
              .width('100%')
              .padding(16)
              .borderRadius(16)
              .linearGradient({
                angle: 135,
                colors: [['#1D2748', 0], ['#121826', 1]]
              })
              .border({ width: 1, color: Theme.line })
              .alignItems(HorizontalAlign.Start)

              // Running task card
              if (this.activeTasks().length > 0) {
                LmCard({ onTap: () => {
                  this.store.pushNamed('progress', this.activeTasks()[0].id);
                } }) {
                  Column({ space: 12 }) {
                    Row() {
                      Row({ space: 8 }) {
                        LmChip({
                          label: TASK_TYPE_LABEL[this.activeTasks()[0].type],
                          tone: 'primary'
                        })
                        Text(this.activeTasks()[0].title)
                          .fontSize(15)
                          .fontWeight(FontWeight.Bold)
                          .fontColor(Theme.ink1)
                          .maxLines(1)
                          .textOverflow({ overflow: TextOverflow.Ellipsis })
                          .layoutWeight(1)
                      }
                      .layoutWeight(1)
                      LmIcon({ name: 'chevronRight', pixelSize: 18, color: Theme.ink3 })
                    }
                    .width('100%')
                    .alignItems(VerticalAlign.Center)

                    if (this.activeTasks()[0].status === 'running') {
                      Row() {
                        Text(this.runningStage(this.activeTasks()[0]))
                          .fontSize(12)
                          .fontColor(Theme.ink2)
                        Blank()
                        Text(`${Math.round(this.activeTasks()[0].progress)}%`)
                          .fontSize(12)
                          .fontFamily('monospace')
                          .fontColor(Theme.ink1)
                      }
                      .width('100%')

                      LmProgressBar({ value: this.activeTasks()[0].progress, tone: 'primary' })

                      Row() {
                        Text(`已用 ${formatClock(this.activeTasks()[0].elapsed)}`)
                          .fontSize(11)
                          .fontFamily('monospace')
                          .fontColor(Theme.ink3)
                        Blank()
                        Text(this.queuedCount() > 0 ? `另有 ${this.queuedCount()} 个任务排队` : '点击查看详细进度')
                          .fontSize(11)
                          .fontColor(Theme.ink3)
                      }
                      .width('100%')
                    } else {
                      Text('排队中 · 第 1 位 · 当前有任务正在运行，空闲后自动开始')
                        .fontSize(13)
                        .fontColor(Theme.ink2)
                        .width('100%')
                    }
                  }
                  .width('100%')
                }
              } else {
                LmCard() {
                  Column({ space: 4 }) {
                    Text('当前没有运行中的任务')
                      .fontSize(15)
                      .fontWeight(FontWeight.Medium)
                      .fontColor(Theme.ink1)
                      .width('100%')
                    Text('上传直播回放或口播视频，开始一次创作；任务进度会在这里实时同步。')
                      .fontSize(12.5)
                      .lineHeight(18)
                      .fontColor(Theme.ink3)
                      .width('100%')
                  }
                  .width('100%')
                  .alignItems(HorizontalAlign.Start)
                }
              }

              // Quick actions
              Column() {
                SectionHeader({
                  title: '快捷开始',
                  actionText: '全部创作 ›',
                  onAction: () => {
                    this.store.pushNamed('create');
                  }
                })
                Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.SpaceBetween }) {
                  ForEach(QUICK_ACTIONS, (action: QuickAction) => {
                    this.quickAction(action)
                  }, (action: QuickAction) => action.label)
                }
                .width('100%')
              }
              .width('100%')

              // Recent works
              if (this.recentWorks().length > 0) {
                Column() {
                  SectionHeader({
                    title: '最近成片',
                    actionText: '全部 ›',
                    onAction: () => {
                      this.store.switchTab('works');
                    }
                  })
                  Scroll() {
                    Row() {
                      ForEach(this.recentWorks(), (work: Work) => {
                        this.recentWorkItem(work)
                      }, (work: Work) => work.id)
                    }
                  }
                  .scrollable(ScrollDirection.Horizontal)
                  .scrollBar(BarState.Off)
                  .width('100%')
                  .padding({ bottom: 4 })
                }
                .width('100%')
              }
            }
            .width('100%')
            .padding({ left: 16, right: 16 })
            .padding({ bottom: 104 })
          }
          .width('100%')
        }
        .scrollBar(BarState.Off)
        .width('100%')
        .height('100%')
      }
      .width('100%')
      .height('100%')

      LmTabBar({ store: this.store })

      Column() {
        LmMiniStatusPill({ store: this.store })
      }
      .width('100%')
      .justifyContent(FlexAlign.Center)
      .alignItems(HorizontalAlign.Center)
      .margin({ bottom: 70 })
      .hitTestBehavior(HitTestMode.Transparent)
    }
    .width('100%')
    .height('100%')
    .backgroundColor(Theme.window)
  }
}

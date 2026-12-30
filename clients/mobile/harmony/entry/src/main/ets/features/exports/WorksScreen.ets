import { TASK_TYPE_LABEL } from '../../core/data/MockData';
import { Work } from '../../core/model/Models';
import { AppStore } from '../../core/store/AppStore';
import {
  coverColors,
  LmEmptyState,
  LmPageTitle,
  LmTabBar
} from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import {
  formatClock,
  formatRelative,
  Theme
} from '../../core/ui/Theme';

@Component
export struct WorksScreen {
  @ObjectLink store: AppStore;

  @Builder
  workCard(work: Work) {
    Column() {
      Stack() {
        Row()
          .width('100%')
          .height('100%')
          .linearGradient({ angle: 135, colors: coverColors(work.coverIndex) })

        Column() {
          Row() {
            Text('成片')
              .fontSize(10)
              .lineHeight(14)
              .fontWeight(FontWeight.Medium)
              .fontColor(Theme.ink1)
              .padding({ left: 8, right: 8, top: 2, bottom: 2 })
              .backgroundColor('#66000000')
              .borderRadius(999)
            Blank()
          }
          .width('100%')
          Blank()
          Row() {
            Blank()
            Text(formatClock(work.durationSec))
              .fontSize(10.5)
              .fontFamily('monospace')
              .fontColor(Theme.ink1)
              .padding({ left: 6, right: 6, top: 2, bottom: 2 })
              .backgroundColor('#80000000')
              .borderRadius(4)
          }
          .width('100%')
        }
        .width('100%')
        .height('100%')
        .padding(8)
        .hitTestBehavior(HitTestMode.None)

        Row() {
          Row() {
            LmIcon({ name: 'play', pixelSize: 18, color: Theme.white })
          }
          .width(40)
          .height(40)
          .borderRadius(20)
          .backgroundColor('#59000000')
          .justifyContent(FlexAlign.Center)
        }

      }
      .width('100%')
      .aspectRatio(9 / 16)
      .borderRadius(12)
      .border({ width: 1, color: Theme.line })
      .clip(true)

      Text(work.title)
        .fontSize(13)
        .lineHeight(18)
        .fontWeight(FontWeight.Medium)
        .fontColor(Theme.ink1)
        .maxLines(2)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .width('100%')
        .margin({ top: 8 })

      Text(`${TASK_TYPE_LABEL[work.kind]} · ${formatRelative(work.createdAt)}`)
        .fontSize(11)
        .fontColor(Theme.ink3)
        .width('100%')
        .margin({ top: 4 })
    }
    .width('48.4%')
    .alignItems(HorizontalAlign.Start)
    .margin({ bottom: 12 })
    .onClick(() => {
      this.store.pushNamed('work', work.id);
    })
  }

  build() {
    Stack() {
      Column() {
        Scroll() {
          Column() {
            LmPageTitle({
              eyebrow: `${this.store.works.length} 个成片 · 自动保存`,
              title: '成片'
            })

            Column() {
              if (this.store.works.length === 0) {
                LmEmptyState({
                  iconName: 'works',
                  title: '还没有成片',
                  desc: '完成一次创作后，成片会自动出现在这里。',
                  actionLabel: '去创作',
                  onAction: () => {
                    this.store.pushNamed('create');
                  }
                })
              } else {
                Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.SpaceBetween }) {
                  ForEach(this.store.works, (work: Work) => {
                    this.workCard(work)
                  }, (work: Work) => work.id)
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
    }
    .width('100%')
    .height('100%')
    .backgroundColor(Theme.window)
  }
}

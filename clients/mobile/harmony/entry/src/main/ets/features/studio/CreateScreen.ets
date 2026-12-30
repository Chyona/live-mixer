import { RouteName } from '../../core/model/Models';
import { AppStore } from '../../core/store/AppStore';
import { LmButton, LmCard, LmNavBar } from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import { Theme } from '../../core/ui/Theme';

interface CreateModule {
  route: RouteName;
  title: string;
  desc: string;
  steps: string[];
  icon: string;
  color: string;
  bg: string;
}

const CREATE_MODULES: CreateModule[] = [
  {
    route: 'oral',
    title: '智能口播',
    desc: '上传一段真人口播，选择包装模板与声音，一键成片；相关素材可选。',
    steps: ['上传口播', '模板与声音', '一键包装'],
    icon: 'mic',
    color: Theme.primary,
    bg: Theme.primarySoft
  },
  {
    route: 'digital',
    title: '数字人口播',
    desc: '正脸视频或预置形象 + AI 口播稿 + 声音，生成会说话的数字人成片。',
    steps: ['形象与声音', 'AI 写口播稿', '生成成片'],
    icon: 'face',
    color: Theme.success,
    bg: Theme.successSoft
  },
  {
    route: 'mixcut',
    title: '智能混剪',
    desc: '多段视频与图片素材，输入文案提示词，自动配音、字幕与镜头匹配。',
    steps: ['添加素材', '生成文案', '一键成片'],
    icon: 'scissors',
    color: Theme.ai,
    bg: Theme.aiSoft
  }
];

@Component
export struct CreateScreen {
  @ObjectLink store: AppStore;

  @Builder
  stepRow(steps: string[]) {
    Flex({ wrap: FlexWrap.Wrap, alignItems: ItemAlign.Center }) {
      ForEach(steps, (step: string, index: number) => {
        Row({ space: 6 }) {
          Text(`${index + 1} · ${step}`)
            .fontSize(11.5)
            .fontColor(Theme.ink2)
            .padding({ left: 10, right: 10, top: 4, bottom: 4 })
            .backgroundColor(Theme.surface2)
            .borderRadius(999)
          if (index < steps.length - 1) {
            LmIcon({ name: 'chevronRight', pixelSize: 12, color: Theme.ink3 })
          }
        }
        .alignItems(VerticalAlign.Center)
        .margin({ bottom: 4 })
      }, (step: string) => step)
    }
    .width('100%')
  }

  build() {
    Column() {
      LmNavBar({
        title: '创作中心',
        onBack: () => {
          this.store.pop();
        }
      })

      Scroll() {
        Column() {
          Text('选择一种创作方式，手机也能随时开始；统一输出 9:16 竖屏成片（1080 × 1920），生成完成后成片自动保存并进入作品库。')
            .fontSize(13)
            .lineHeight(20)
            .fontColor(Theme.ink3)
            .width('100%')
            .padding({ top: 4, bottom: 16 })

          Column({ space: 12 }) {
            ForEach(CREATE_MODULES, (module: CreateModule) => {
              LmCard() {
                Column({ space: 14 }) {
                  Row({ space: 12 }) {
                    Row() {
                      LmIcon({ name: module.icon, pixelSize: 22, color: module.color })
                    }
                    .width(44)
                    .height(44)
                    .borderRadius(13)
                    .backgroundColor(module.bg)
                    .justifyContent(FlexAlign.Center)

                    Column({ space: 4 }) {
                      Text(module.title)
                        .fontSize(16)
                        .fontWeight(FontWeight.Bold)
                        .fontColor(Theme.ink1)
                      Text(module.desc)
                        .fontSize(12.5)
                        .lineHeight(19)
                        .fontColor(Theme.ink3)
                    }
                    .layoutWeight(1)
                    .alignItems(HorizontalAlign.Start)
                  }
                  .width('100%')
                  .alignItems(VerticalAlign.Top)

                  this.stepRow(module.steps)

                  LmButton({
                    label: '开始',
                    buttonSize: 'md',
                    fullWidth: true,
                    onTap: () => {
                      this.store.pushNamed(module.route);
                    }
                  })
                }
                .width('100%')
                .alignItems(HorizontalAlign.Start)
              }
            }, (module: CreateModule) => module.route)
          }
          .width('100%')

          Text('直播录制与一键成片在首页 · 直播切片')
            .fontSize(12)
            .fontColor(Theme.ink3)
            .textAlign(TextAlign.Center)
            .width('100%')
            .margin({ top: 16 })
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
    .backgroundColor(Theme.window)
  }
}

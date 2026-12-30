import { API_KEY_URL } from '../../core/data/MockData';
import { LmButton, SheetOverlay } from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import { Theme } from '../../core/ui/Theme';

const GET_KEY_STEPS: string[] = [
  '在浏览器打开 jcaigc.cn 并登录',
  '进入控制台查看并复制 API 密钥',
  '返回宜慧剪，粘贴密钥后保存'
];

@Component
export struct GetKeySheet {
  @Prop open: boolean = false;
  onClose: () => void = () => {};

  build() {
    if (this.open) {
      SheetOverlay({
        title: '获取密钥',
        onClose: () => {
          this.onClose();
        }
      }) {
        Column() {
          Scroll() {
            Column({ space: 16 }) {
              Row({ space: 12 }) {
                Row() {
                  LmIcon({ name: 'link', pixelSize: 19, color: Theme.primary })
                }
                .width(40)
                .height(40)
                .borderRadius(11)
                .backgroundColor(Theme.primarySoft)
                .justifyContent(FlexAlign.Center)

                Column({ space: 2 }) {
                  Text(API_KEY_URL)
                    .fontSize(14)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(Theme.ink1)
                  Text('登录后在控制台查看你的 API 密钥')
                    .fontSize(12)
                    .fontColor(Theme.ink3)
                }
                .alignItems(HorizontalAlign.Start)
                .layoutWeight(1)
              }
              .width('100%')
              .padding({ left: 14, right: 14, top: 12, bottom: 12 })
              .backgroundColor('#991A1E28')
              .borderRadius(12)
              .alignItems(VerticalAlign.Center)

              Column({ space: 10 }) {
                ForEach(GET_KEY_STEPS, (step: string, index: number) => {
                  Row({ space: 10 }) {
                    Text(`${index + 1}`)
                      .fontSize(11)
                      .fontWeight(FontWeight.Bold)
                      .fontFamily('monospace')
                      .fontColor(Theme.primary)
                      .textAlign(TextAlign.Center)
                      .width(20)
                      .height(20)
                      .borderRadius(10)
                      .backgroundColor(Theme.primarySoft)
                    Text(step)
                      .fontSize(13)
                      .lineHeight(20)
                      .fontColor(Theme.ink2)
                      .layoutWeight(1)
                  }
                  .width('100%')
                  .alignItems(VerticalAlign.Top)
                }, (step: string) => step)
              }
              .width('100%')

              Text('密钥仅保存在本机，用于鉴权调用官方网关，不会上传到其它服务。')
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
              label: '我知道了',
              fullWidth: true,
              onTap: () => {
                this.onClose();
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
}

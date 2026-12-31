import { AppStore } from '../../core/store/AppStore';
import { LmButton } from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import { Theme } from '../../core/ui/Theme';
import { GetKeySheet } from '../settings/GetKeySheet';

interface FeaturePill {
  icon: string;
  label: string;
  color: string;
}

const FEATURE_PILLS: FeaturePill[] = [
  { icon: 'bolt', label: '直播切片', color: Theme.primary },
  { icon: 'mic', label: '智能口播', color: Theme.success },
  { icon: 'face', label: '数字人口播', color: Theme.ai },
  { icon: 'scissors', label: '智能混剪', color: Theme.primary }
];

@Component
export struct ApiKeyScreen {
  @ObjectLink store: AppStore;
  @State apiKeyInput: string = '';
  @State hasError: boolean = false;
  @State saving: boolean = false;
  @State getKeyOpen: boolean = false;
  @State nudgeX: number = 0;

  private shake(): void {
    animateTo({ duration: 55 }, () => {
      this.nudgeX = -4;
    });
    setTimeout(() => {
      animateTo({ duration: 55 }, () => {
        this.nudgeX = 4;
      });
    }, 60);
    setTimeout(() => {
      animateTo({ duration: 55 }, () => {
        this.nudgeX = -3;
      });
    }, 120);
    setTimeout(() => {
      animateTo({ duration: 55 }, () => {
        this.nudgeX = 0;
      });
    }, 180);
  }

  private submit(): void {
    if (this.saving) {
      return;
    }
    const trimmed: string = this.apiKeyInput.trim();
    if (trimmed.length === 0) {
      this.hasError = true;
      this.shake();
      this.store.showToast('请输入 API 密钥');
      return;
    }
    this.hasError = false;
    this.saving = true;
    this.verifyAndSave(trimmed);
  }

  private async verifyAndSave(trimmed: string): Promise<void> {
    let message = '';
    try {
      message = await this.store.verifyApiKey(trimmed);
    } catch (error) {
      const err = error as Error;
      message = '连接失败：' + (err.message !== undefined ? err.message : '网络错误');
    }
    this.saving = false;
    if (message.length > 0) {
      this.hasError = true;
      this.shake();
      this.store.showToast(message);
    } else {
      this.store.saveApiKey(trimmed);
      this.store.showToast('API 密钥已保存，欢迎使用宜慧剪');
    }
  }

  build() {
    Stack() {
      Column() {
        Scroll() {
          Column() {
            Stack({ alignContent: Alignment.Center }) {
              Row()
                .width(100)
                .height(100)
                .borderRadius(30)
                .backgroundColor('#406E8BFF')
                .blur(32)
              Image($r('app.media.app_icon'))
                .width(76)
                .height(76)
                .borderRadius(22)
                .border({ width: 1, color: '#1AFFFFFF' })
            }

            Text('宜慧剪')
              .fontSize(28)
              .lineHeight(36)
              .fontWeight(FontWeight.Bold)
              .letterSpacing(2.2)
              .fontColor(Theme.ink1)
              .margin({ top: 20 })

            Text('直播切片工作台')
              .fontSize(14)
              .fontColor(Theme.ink2)
              .margin({ top: 6 })

            Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.Center }) {
              ForEach(FEATURE_PILLS, (feature: FeaturePill) => {
                Row({ space: 6 }) {
                  LmIcon({ name: feature.icon, pixelSize: 15, color: feature.color })
                  Text(feature.label)
                    .fontSize(12.5)
                    .fontColor(Theme.ink2)
                }
                .height(36)
                .padding({ left: 14, right: 14 })
                .margin({ left: 4, right: 4, bottom: 8 })
                .backgroundColor('#0AFFFFFF')
                .borderRadius(18)
                .border({ width: 1, color: '#12FFFFFF' })
              }, (feature: FeaturePill) => feature.label)
            }
            .width('100%')
            .constraintSize({ maxWidth: 300 })
            .margin({ top: 28 })

            Text('无需登录 · 配置 API 密钥即可开始创作\n统一导出 9:16 竖屏成片')
              .fontSize(12.5)
              .lineHeight(20)
              .fontColor(Theme.ink3)
              .textAlign(TextAlign.Center)
              .margin({ top: 24 })
          }
          .width('100%')
          .constraintSize({ minHeight: 500 })
          .justifyContent(FlexAlign.Center)
          .alignItems(HorizontalAlign.Center)
          .padding({ top: 32, bottom: 32 })
        }
        .width('100%')
        .layoutWeight(1)
        .scrollBar(BarState.Off)

        Column() {
          Row() {
            Text('API 密钥')
              .fontSize(12.5)
              .fontWeight(FontWeight.Medium)
              .fontColor(Theme.ink2)
            Blank()
            Row({ space: 4 }) {
              LmIcon({ name: 'link', pixelSize: 13, color: Theme.primary })
              Text('获取密钥')
                .fontSize(12.5)
                .fontWeight(FontWeight.Medium)
                .fontColor(Theme.primary)
            }
            .height(32)
            .onClick(() => {
              this.getKeyOpen = true;
            })
          }
          .width('100%')
          .padding({ left: 4, right: 4 })
          .margin({ bottom: 8 })

          TextInput({ text: this.apiKeyInput, placeholder: 'sk-...' })
            .type(InputType.Password)
            .height(48)
            .width('100%')
            .fontSize(14)
            .fontFamily('monospace')
            .fontColor(Theme.ink1)
            .placeholderColor(Theme.ink3)
            .backgroundColor(Theme.surface2)
            .borderRadius(12)
            .border({ width: 1, color: this.hasError ? Theme.danger : Theme.line })
            .padding({ left: 14, right: 14 })
            .translate({ x: this.nudgeX })
            .onChange((value: string) => {
              this.apiKeyInput = value;
              if (this.hasError) {
                this.hasError = false;
              }
            })
            .onSubmit(() => {
              this.submit();
            })

          LmButton({
            label: this.saving ? '验证中…' : '保存并进入',
            fullWidth: true,
            loading: this.saving,
            disabled: this.saving,
            topMargin: 12,
            onTap: () => {
              this.submit();
            }
          })

          Text('密钥仅保存在本机，用于鉴权调用云端 AI 与 ASR 能力')
            .fontSize(11.5)
            .fontColor(Theme.ink3)
            .textAlign(TextAlign.Center)
            .margin({ top: 10 })
            .width('100%')
        }
        .width('100%')
        .padding({ left: 20, right: 20, top: 8, bottom: 20 })
      }
      .width('100%')
      .height('100%')
      .backgroundColor(Theme.window)

      GetKeySheet({ open: this.getKeyOpen, onClose: () => {
        this.getKeyOpen = false;
      } })
    }
    .width('100%')
    .height('100%')
  }
}

import {
  API_ADDRESS,
  OUTPUT_RESOLUTION
} from '../../core/data/MockData';
import { AppStore } from '../../core/store/AppStore';
import {
  ConfirmSheet,
  LmButton,
  LmCard,
  LmPageTitle,
  LmSwitchRow,
  LmTabBar,
  SectionHeader,
  SheetOverlay
} from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import { Theme } from '../../core/ui/Theme';
import { GetKeySheet } from './GetKeySheet';

function maskApiKey(key: string): string {
  if (key.length <= 10) {
    return `${key.slice(0, 2)}••••`;
  }
  return `${key.slice(0, 6)}••••${key.slice(-4)}`;
}

@Component
export struct ProfileScreen {
  @ObjectLink store: AppStore;
  @State autoSave: boolean = true;
  @State notify: boolean = true;
  @State wifiOnly: boolean = false;
  @State cache: string = '86 MB';
  @State clearOpen: boolean = false;
  @State aboutOpen: boolean = false;
  @State feedbackOpen: boolean = false;
  @State feedback: string = '';
  @State keyOpen: boolean = false;
  @State keyDraft: string = '';
  @State keyError: boolean = false;
  @State getKeyOpen: boolean = false;

  private openKeySheet(): void {
    this.keyDraft = this.store.apiKey;
    this.keyError = false;
    this.keyOpen = true;
  }

  private saveKey(): void {
    const trimmed: string = this.keyDraft.trim();
    if (trimmed.length === 0) {
      this.keyError = true;
      this.store.showToast('请输入 API 密钥');
      return;
    }
    this.verifyAndSaveKey(trimmed);
  }

  private async verifyAndSaveKey(trimmed: string): Promise<void> {
    let message = '';
    try {
      message = await this.store.verifyApiKey(trimmed);
    } catch (error) {
      const err = error as Error;
      message = '连接失败：' + (err.message !== undefined ? err.message : '网络错误');
    }
    if (message.length > 0) {
      this.keyError = true;
      this.store.showToast(message);
      return;
    }
    this.store.saveApiKey(trimmed);
    this.keyOpen = false;
    this.store.showToast('API 密钥已保存');
  }

  @Builder
  chevron() {
    LmIcon({ name: 'chevronRight', pixelSize: 17, color: Theme.ink3 })
  }

  build() {
    Stack() {
      Column() {
        Scroll() {
          Column() {
            LmPageTitle({ title: '我的' })

            Column({ space: 16 }) {
              // Service connection
              Column() {
                SectionHeader({ title: '服务连接' })
                LmCard({ contentPadding: 0 }) {
                  Column() {
                    Row({ space: 12 }) {
                      Column({ space: 2 }) {
                        Text('API 密钥')
                          .fontSize(15)
                          .fontWeight(FontWeight.Medium)
                          .fontColor(Theme.ink1)
                        Text('用于鉴权调用云端 AI 与 ASR 能力')
                          .fontSize(12.5)
                          .fontColor(Theme.ink3)
                      }
                      .layoutWeight(1)
                      .alignItems(HorizontalAlign.Start)

                      Row({ space: 4 }) {
                        Text(this.store.apiKey.length > 0 ? maskApiKey(this.store.apiKey) : '未配置')
                          .fontSize(12.5)
                          .fontFamily('monospace')
                          .fontColor(Theme.ink3)
                          .maxLines(1)
                        this.chevron()
                      }
                    }
                    .width('100%')
                    .constraintSize({ minHeight: 56 })
                    .padding({ left: 16, right: 12, top: 8, bottom: 8 })
                    .alignItems(VerticalAlign.Center)
                    .onClick(() => {
                      this.openKeySheet();
                    })

                    Divider().color(Theme.line).margin({ left: 16, right: 16 })

                    Row({ space: 12 }) {
                      Column({ space: 2 }) {
                        Text('API 地址')
                          .fontSize(15)
                          .fontWeight(FontWeight.Medium)
                          .fontColor(Theme.ink1)
                        Text('由官方统一提供，暂不支持修改')
                          .fontSize(12.5)
                          .fontColor(Theme.ink3)
                      }
                      .layoutWeight(1)
                      .alignItems(HorizontalAlign.Start)

                      Text(API_ADDRESS.replace('https://', ''))
                        .fontSize(12)
                        .fontFamily('monospace')
                        .fontColor(Theme.ink3)
                        .maxLines(1)
                    }
                    .width('100%')
                    .constraintSize({ minHeight: 56 })
                    .padding({ left: 16, right: 16, top: 8, bottom: 8 })
                    .alignItems(VerticalAlign.Center)
                  }
                  .width('100%')
                }
              }
              .width('100%')

              // Creation & export
              Column() {
                SectionHeader({ title: '创作与导出' })
                LmCard({ contentPadding: 0 }) {
                  Column() {
                    LmSwitchRow({
                      title: '自动保存到相册',
                      desc: '成片生成后自动保存到系统相册',
                      checked: this.autoSave,
                      onChange: (next: boolean) => {
                        this.autoSave = next;
                      }
                    })
                  }
                  .width('100%')
                  .padding({ left: 16, right: 16 })
                }
                Text(`移动端只导出 9:16 竖屏视频（${OUTPUT_RESOLUTION}），不提供画幅设置。`)
                  .fontSize(11.5)
                  .lineHeight(17)
                  .fontColor(Theme.ink3)
                  .width('100%')
                  .padding({ left: 4, right: 4 })
                  .margin({ top: 8 })
              }
              .width('100%')

              // General
              Column() {
                SectionHeader({ title: '通用' })
                LmCard({ contentPadding: 0 }) {
                  Column() {
                    Column() {
                      LmSwitchRow({
                        title: '任务完成提醒',
                        desc: '任务完成或失败时发送通知与 Toast',
                        checked: this.notify,
                        onChange: (next: boolean) => {
                          this.notify = next;
                        }
                      })
                    }
                    .width('100%')
                    .padding({ left: 16, right: 16 })
                    Divider().color(Theme.line).margin({ left: 16, right: 16 })
                    Column() {
                      LmSwitchRow({
                        title: '仅 Wi-Fi 下下载成片',
                        desc: '开启后蜂窝网络只生成不下载',
                        checked: this.wifiOnly,
                        onChange: (next: boolean) => {
                          this.wifiOnly = next;
                        }
                      })
                    }
                    .width('100%')
                    .padding({ left: 16, right: 16 })
                    Divider().color(Theme.line).margin({ left: 16, right: 16 })

                    Row({ space: 12 }) {
                      Text('清理缓存')
                        .fontSize(15)
                        .fontWeight(FontWeight.Medium)
                        .fontColor(Theme.ink1)
                        .layoutWeight(1)
                      Row({ space: 4 }) {
                        Text(this.cache)
                          .fontSize(13)
                          .fontFamily('monospace')
                          .fontColor(Theme.ink3)
                        this.chevron()
                      }
                    }
                    .width('100%')
                    .constraintSize({ minHeight: 56 })
                    .padding({ left: 16, right: 12, top: 8, bottom: 8 })
                    .alignItems(VerticalAlign.Center)
                    .onClick(() => {
                      this.clearOpen = true;
                    })

                    Divider().color(Theme.line).margin({ left: 16, right: 16 })

                    Row({ space: 12 }) {
                      Text('关于与更新')
                        .fontSize(15)
                        .fontWeight(FontWeight.Medium)
                        .fontColor(Theme.ink1)
                        .layoutWeight(1)
                      Row({ space: 4 }) {
                        Text('v1.0.0')
                          .fontSize(13)
                          .fontFamily('monospace')
                          .fontColor(Theme.ink3)
                        this.chevron()
                      }
                    }
                    .width('100%')
                    .constraintSize({ minHeight: 56 })
                    .padding({ left: 16, right: 12, top: 8, bottom: 8 })
                    .alignItems(VerticalAlign.Center)
                    .onClick(() => {
                      this.aboutOpen = true;
                    })
                  }
                  .width('100%')
                }
              }
              .width('100%')

              Text('宜慧剪 · 移动端')
                .fontSize(11.5)
                .fontColor(Theme.ink3)
                .textAlign(TextAlign.Center)
                .width('100%')
                .margin({ top: 4 })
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
        open: this.clearOpen,
        title: '清理缓存？',
        description: `将清理临时缓存文件（${this.cache}），不会影响成片与源视频。`,
        confirmLabel: '清理',
        onConfirm: () => {
          this.cache = '0 MB';
          this.store.showToast('缓存已清理');
        },
        onClose: () => {
          this.clearOpen = false;
        }
      })

      if (this.keyOpen) {
        SheetOverlay({
          title: 'API 密钥',
          onClose: () => {
            this.keyOpen = false;
          }
        }) {
          Column() {
            Scroll() {
              Column({ space: 12 }) {
                Row() {
                  Text('密钥仅保存在本机')
                    .fontSize(12.5)
                    .fontColor(Theme.ink3)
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
                .alignItems(VerticalAlign.Center)

                TextInput({ text: this.keyDraft, placeholder: 'sk-...' })
                  .type(InputType.Password)
                  .height(46)
                  .width('100%')
                  .fontSize(14)
                  .fontFamily('monospace')
                  .fontColor(Theme.ink1)
                  .placeholderColor(Theme.ink3)
                  .backgroundColor(Theme.surface2)
                  .borderRadius(12)
                  .border({ width: 1, color: this.keyError ? Theme.danger : Theme.line })
                  .padding({ left: 14, right: 14 })
                  .onChange((value: string) => {
                    this.keyDraft = value;
                    if (this.keyError) {
                      this.keyError = false;
                    }
                  })

                Text('密钥用于鉴权调用官方网关（已聚合 ASR 语音识别与大模型能力）；未配置时无法使用创作功能。')
                  .fontSize(12)
                  .lineHeight(18)
                  .fontColor(Theme.ink3)
                  .width('100%')
              }
              .width('100%')
              .padding({ left: 20, right: 20, top: 4, bottom: 20 })
            }
            .scrollBar(BarState.Off)
            .constraintSize({ maxHeight: 480 })

            Column() {
              LmButton({
                label: '保存',
                fullWidth: true,
                onTap: () => {
                  this.saveKey();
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

      GetKeySheet({
        open: this.getKeyOpen,
        onClose: () => {
          this.getKeyOpen = false;
        }
      })

      if (this.aboutOpen) {
        SheetOverlay({
          title: '关于与更新',
          onClose: () => {
            this.aboutOpen = false;
          }
        }) {
          Column() {
            Scroll() {
              Column() {
                Image($r('app.media.app_icon'))
                  .width(64)
                  .height(64)
                  .borderRadius(18)
                  .border({ width: 1, color: Theme.line })
                Text('宜慧剪')
                  .fontSize(17)
                  .fontWeight(FontWeight.Bold)
                  .fontColor(Theme.ink1)
                  .margin({ top: 12 })
                Text('v1.0.0')
                  .fontSize(12)
                  .fontFamily('monospace')
                  .fontColor(Theme.ink3)
                  .margin({ top: 2 })
                Text('新版本会在后台自动下载，下次启动时安装')
                  .fontSize(12)
                  .lineHeight(18)
                  .fontColor(Theme.ink3)
                  .margin({ top: 8 })

                Column({ space: 8 }) {
                  Row() {
                    Text('公司')
                      .fontSize(12.5)
                      .fontColor(Theme.ink3)
                    Blank()
                    Text('深圳市逗赛科技有限公司')
                      .fontSize(12.5)
                      .fontColor(Theme.ink2)
                  }
                  .width('100%')
                  Row() {
                    Text('官网')
                      .fontSize(12.5)
                      .fontColor(Theme.ink3)
                    Blank()
                    Text('https://www.gogoshine.com/')
                      .fontSize(12.5)
                      .fontColor(Theme.primary)
                  }
                  .width('100%')
                  Row() {
                    Text('开源协议')
                      .fontSize(12.5)
                      .fontColor(Theme.ink3)
                    Blank()
                    Text('Apache-2.0')
                      .fontSize(12.5)
                      .fontColor(Theme.ink2)
                  }
                  .width('100%')
                }
                .width('100%')
                .padding(12)
                .margin({ top: 16 })
                .backgroundColor('#991A1E28')
                .borderRadius(12)
              }
              .width('100%')
              .padding({ left: 20, right: 20, top: 4, bottom: 20 })
              .alignItems(HorizontalAlign.Center)
            }
            .scrollBar(BarState.Off)
            .constraintSize({ maxHeight: 500 })

            Row({ space: 12 }) {
              LmButton({
                label: '反馈问题',
                variant: 'secondary',
                grow: true,
                onTap: () => {
                  this.aboutOpen = false;
                  this.feedbackOpen = true;
                }
              })
              LmButton({
                label: '检查更新',
                grow: true,
                onTap: () => {
                  this.store.showToast('当前已是最新版本（v1.0.0）');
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

      if (this.feedbackOpen) {
        SheetOverlay({
          title: '反馈问题',
          onClose: () => {
            this.feedbackOpen = false;
          }
        }) {
          Column() {
            Scroll() {
              Column({ space: 10 }) {
                Text('请描述遇到的问题（将附带当前版本、系统信息与近期日志）：')
                  .fontSize(12.5)
                  .lineHeight(19)
                  .fontColor(Theme.ink3)
                  .width('100%')
                TextArea({ text: this.feedback, placeholder: '请描述遇到的问题…' })
                  .width('100%')
                  .height(120)
                  .fontSize(14)
                  .fontColor(Theme.ink1)
                  .placeholderColor(Theme.ink3)
                  .backgroundColor(Theme.surface2)
                  .borderRadius(12)
                  .border({ width: 1, color: Theme.line })
                  .padding({ left: 14, right: 14, top: 12, bottom: 12 })
                  .onChange((value: string) => {
                    this.feedback = value;
                  })
              }
              .width('100%')
              .padding({ left: 20, right: 20, top: 4, bottom: 20 })
            }
            .scrollBar(BarState.Off)
            .constraintSize({ maxHeight: 480 })

            Column() {
              LmButton({
                label: '提交反馈',
                fullWidth: true,
                disabled: this.feedback.trim().length === 0,
                onTap: () => {
                  this.feedbackOpen = false;
                  this.feedback = '';
                  this.store.showToast('问题反馈已提交，感谢反馈');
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
    .width('100%')
    .height('100%')
    .backgroundColor(Theme.window)
  }
}

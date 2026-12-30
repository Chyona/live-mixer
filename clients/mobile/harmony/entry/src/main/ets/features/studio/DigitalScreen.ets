import {
  DIGITAL_TEMPLATES,
  digitalAvatars,
  digitalVoices,
  GENERATED_SCRIPT,
  initialMyAvatars,
  initialMyVoices,
  OUTPUT_LABEL,
  OUTPUT_RESOLUTION
} from '../../core/data/MockData';
import {
  DigitalAvatar,
  DigitalVoice
} from '../../core/model/Models';
import { AppStore } from '../../core/store/AppStore';
import {
  ConfirmSheet,
  LmButton,
  LmCard,
  LmNavBar,
  LmSegmented,
  SectionHeader
} from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import { formatClock, Theme } from '../../core/ui/Theme';

interface DeleteTarget {
  kind: string;
  id: string;
  name: string;
}

@Component
export struct DigitalScreen {
  @ObjectLink store: AppStore;
  @State avatarTab: string = 'preset';
  @State myAvatars: DigitalAvatar[] = initialMyAvatars();
  @State avatarId: string = 'a1';
  @State voiceTab: string = 'preset';
  @State myVoices: DigitalVoice[] = initialMyVoices();
  @State voiceId: string = 'v1';
  @State speed: number = 1;
  @State template: string = '知识付费';
  @State script: string = '';
  @State generating: boolean = false;
  @State deleteTarget: DeleteTarget | null = null;
  private presetAvatars: DigitalAvatar[] = digitalAvatars();
  private presetVoices: DigitalVoice[] = digitalVoices();

  private avatarName(): string {
    const preset: DigitalAvatar | undefined = this.presetAvatars.find((item: DigitalAvatar) => item.id === this.avatarId);
    if (preset !== undefined) {
      return preset.name;
    }
    const mine: DigitalAvatar | undefined = this.myAvatars.find((item: DigitalAvatar) => item.id === this.avatarId);
    return mine !== undefined ? mine.name : '知性主播';
  }

  private voiceName(): string {
    const preset: DigitalVoice | undefined = this.presetVoices.find((item: DigitalVoice) => item.id === this.voiceId);
    if (preset !== undefined) {
      return preset.name;
    }
    const mine: DigitalVoice | undefined = this.myVoices.find((item: DigitalVoice) => item.id === this.voiceId);
    return mine !== undefined ? mine.name : '温柔知性';
  }

  private oralSec(): number {
    return Math.round(108 / this.speed);
  }

  private totalSec(): number {
    return this.oralSec() + 12;
  }

  private uploadAvatar(): void {
    const index: number = this.myAvatars.length + 1;
    const avatar: DigitalAvatar = {
      id: `ma-${Date.now()}`,
      name: `我的形象 · 正脸 0${index}`,
      initial: '我',
      startColor: '#31456E',
      endColor: '#16203A'
    };
    const next: DigitalAvatar[] = this.myAvatars.slice();
    next.push(avatar);
    this.myAvatars = next;
    this.avatarTab = 'mine';
    this.avatarId = avatar.id;
    this.store.showToast('已上传正脸视频并保存到「我的形象」');
  }

  private generateScript(regenerate: boolean): void {
    if (this.generating) {
      return;
    }
    this.generating = true;
    setTimeout(() => {
      this.script = GENERATED_SCRIPT;
      this.generating = false;
      this.store.showToast(regenerate ? '已换一版口播稿' : '口播稿已生成');
    }, 1200);
  }

  private confirmDelete(): void {
    if (this.deleteTarget === null) {
      return;
    }
    const target: DeleteTarget = this.deleteTarget;
    if (target.kind === 'avatar') {
      this.myAvatars = this.myAvatars.filter((item: DigitalAvatar) => item.id !== target.id);
      if (this.avatarId === target.id) {
        this.avatarId = 'a1';
        this.avatarTab = 'preset';
      }
      this.store.showToast('已删除形象');
    } else {
      this.myVoices = this.myVoices.filter((item: DigitalVoice) => item.id !== target.id);
      if (this.voiceId === target.id) {
        this.voiceId = 'v1';
        this.voiceTab = 'preset';
      }
      this.store.showToast('已删除声音');
    }
    this.deleteTarget = null;
  }

  private start(): void {
    if (this.script.trim().length === 0) {
      return;
    }
    const taskId: string = this.store.startCreationTask(
      'digital',
      `数字人口播 · ${this.template}`,
      `${this.avatarName()} · ${this.voiceName()} · ${this.speed.toFixed(1)}×`
    );
    this.store.pushNamed('progress', taskId);
  }

  @Builder
  avatarCircle(avatar: DigitalAvatar, selected: boolean, mine: boolean) {
    Stack({ alignContent: Alignment.TopEnd }) {
      Column({ space: 6 }) {
        Stack({ alignContent: Alignment.Center }) {
          Row()
            .width(64)
            .height(64)
            .borderRadius(32)
            .border({ width: selected ? 2 : 0, color: Theme.primary })
          Row() {
            Text(avatar.initial)
              .fontSize(19)
              .fontWeight(FontWeight.Bold)
              .fontColor('#E6FFFFFF')
          }
          .width(56)
          .height(56)
          .borderRadius(28)
          .justifyContent(FlexAlign.Center)
          .linearGradient({
            angle: 135,
            colors: [[avatar.startColor, 0], [avatar.endColor, 1]]
          })
        }
        .width(66)
        .height(66)
        .onClick(() => {
          this.avatarId = avatar.id;
        })

        Text(avatar.name)
          .fontSize(11)
          .fontColor(Theme.ink2)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .width(70)
          .textAlign(TextAlign.Center)
      }
      .width(72)
      .alignItems(HorizontalAlign.Center)

      if (mine) {
        Row() {
          LmIcon({ name: 'close', pixelSize: 11, color: Theme.ink2 })
        }
        .width(20)
        .height(20)
        .borderRadius(10)
        .backgroundColor(Theme.surface3)
        .justifyContent(FlexAlign.Center)
        .onClick(() => {
          this.deleteTarget = { kind: 'avatar', id: avatar.id, name: avatar.name };
        })
      }
    }
    .width(72)
    .margin({ right: 8 })
  }

  @Builder
  voiceRow(voice: DigitalVoice, mine: boolean) {
    Row({ space: 8 }) {
      Row({ space: 12 }) {
        Row() {
          LmIcon({ name: 'volume', pixelSize: 17, color: Theme.ink2 })
        }
        .width(36)
        .height(36)
        .borderRadius(18)
        .backgroundColor(Theme.surface2)
        .justifyContent(FlexAlign.Center)
        .flexShrink(0)

        Column({ space: 2 }) {
          Row({ space: 6 }) {
            Text(voice.name)
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor(Theme.ink1)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
            if (this.voiceId === voice.id) {
              LmIcon({ name: 'check', pixelSize: 14, color: Theme.primary })
            }
          }
          Text(voice.tag)
            .fontSize(11.5)
            .fontColor(Theme.ink3)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)
      }
      .layoutWeight(1)
      .onClick(() => {
        this.voiceId = voice.id;
      })

      Row() {
        LmIcon({ name: 'play', pixelSize: 13, color: Theme.ink2 })
      }
      .width(32)
      .height(32)
      .borderRadius(16)
      .border({ width: 1, color: Theme.line })
      .justifyContent(FlexAlign.Center)
      .onClick(() => {
        this.store.showToast(`正在试听「${voice.name}」`);
      })

      if (mine) {
        Row() {
          LmIcon({ name: 'trash', pixelSize: 15, color: Theme.ink3 })
        }
        .width(32)
        .height(32)
        .borderRadius(16)
        .justifyContent(FlexAlign.Center)
        .onClick(() => {
          this.deleteTarget = { kind: 'voice', id: voice.id, name: voice.name };
        })
      }
    }
    .width('100%')
    .constraintSize({ minHeight: 58 })
    .padding({ left: 12, right: 10, top: 10, bottom: 10 })
    .backgroundColor(this.voiceId === voice.id ? '#1A6E8BFF' : Theme.surface1)
    .borderRadius(13)
    .border({ width: 1, color: this.voiceId === voice.id ? '#736E8BFF' : Theme.line })
  }

  build() {
    Stack() {
      Column() {
        LmNavBar({
          title: '数字人口播',
          onBack: () => {
            this.store.pop();
          }
        })

        Scroll() {
          Column({ space: 20 }) {
            Text(`选择形象与声音，由 AI 生成口播稿，一键生成会说话的${OUTPUT_LABEL}成片（${OUTPUT_RESOLUTION}）。`)
              .fontSize(13)
              .lineHeight(20)
              .fontColor(Theme.ink3)
              .width('100%')

            // Avatar
            Column() {
              Row({ space: 12 }) {
                Text('形象')
                  .fontSize(15)
                  .fontWeight(FontWeight.Bold)
                  .fontColor(Theme.ink1)
                Blank()
                Column() {
                  LmSegmented({
                    options: [
                      { label: '预置', value: 'preset' },
                      { label: '我的', value: 'mine' }
                    ],
                    value: this.avatarTab,
                    onSelect: (value: string) => {
                      this.avatarTab = value;
                    }
                  })
                }
                .width(128)
              }
              .width('100%')
              .alignItems(VerticalAlign.Center)
              .margin({ bottom: 10 })

              Scroll() {
                Row() {
                  if (this.avatarTab === 'preset') {
                    ForEach(this.presetAvatars, (avatar: DigitalAvatar) => {
                      this.avatarCircle(avatar, avatar.id === this.avatarId, false)
                    }, (avatar: DigitalAvatar) => `${avatar.id}-${avatar.id === this.avatarId}`)
                  } else {
                    ForEach(this.myAvatars, (avatar: DigitalAvatar) => {
                      this.avatarCircle(avatar, avatar.id === this.avatarId, true)
                    }, (avatar: DigitalAvatar) => `${avatar.id}-${avatar.id === this.avatarId}`)
                    Column({ space: 6 }) {
                      Row() {
                        LmIcon({ name: 'plus', pixelSize: 20, color: Theme.ink3 })
                      }
                      .width(58)
                      .height(58)
                      .borderRadius(29)
                      .border({ width: 1, color: Theme.lineStrong, style: BorderStyle.Dashed })
                      .justifyContent(FlexAlign.Center)
                      Text('上传正脸')
                        .fontSize(11)
                        .fontColor(Theme.ink3)
                    }
                    .width(72)
                    .alignItems(HorizontalAlign.Center)
                    .onClick(() => {
                      this.uploadAvatar();
                    })
                  }
                }
              }
              .scrollable(ScrollDirection.Horizontal)
              .scrollBar(BarState.Off)
              .width('100%')

              Text('上传一段正脸视频，即可生成会说话的数字人；形象保存在「我的」页签。')
                .fontSize(11.5)
                .lineHeight(17)
                .fontColor(Theme.ink3)
                .width('100%')
                .margin({ top: 8 })
            }
            .width('100%')

            // Voice & speed
            Column() {
              Row({ space: 12 }) {
                Text('声音与语速')
                  .fontSize(15)
                  .fontWeight(FontWeight.Bold)
                  .fontColor(Theme.ink1)
                Blank()
                Column() {
                  LmSegmented({
                    options: [
                      { label: '预置', value: 'preset' },
                      { label: '我的', value: 'mine' }
                    ],
                    value: this.voiceTab,
                    onSelect: (value: string) => {
                      this.voiceTab = value;
                    }
                  })
                }
                .width(128)
              }
              .width('100%')
              .alignItems(VerticalAlign.Center)
              .margin({ bottom: 10 })

              Column({ space: 8 }) {
                if (this.voiceTab === 'preset') {
                  ForEach(this.presetVoices, (voice: DigitalVoice) => {
                    this.voiceRow(voice, false)
                  }, (voice: DigitalVoice) => `${voice.id}-${voice.id === this.voiceId}`)
                } else {
                  ForEach(this.myVoices, (voice: DigitalVoice) => {
                    this.voiceRow(voice, true)
                  }, (voice: DigitalVoice) => `${voice.id}-${voice.id === this.voiceId}`)
                }
              }
              .width('100%')

              LmCard({ topMargin: 12 }) {
                Column({ space: 4 }) {
                  Row({ space: 12 }) {
                    Text('配音语速')
                      .fontSize(14)
                      .fontWeight(FontWeight.Medium)
                      .fontColor(Theme.ink1)
                    Blank()
                    Text(`${this.speed.toFixed(1)}×`)
                      .fontSize(15)
                      .fontWeight(FontWeight.Bold)
                      .fontFamily('monospace')
                      .fontColor(Theme.ink1)
                    Text('恢复默认 1.0×')
                      .fontSize(12)
                      .fontWeight(FontWeight.Medium)
                      .fontColor(Theme.primary)
                      .onClick(() => {
                        this.speed = 1;
                      })
                  }
                  .width('100%')
                  .alignItems(VerticalAlign.Center)

                  Slider({
                    value: this.speed,
                    min: 0.5,
                    max: 2,
                    step: 0.1,
                    style: SliderStyle.OutSet
                  })
                    .selectedColor(Theme.primary)
                    .trackColor(Theme.surface3)
                    .blockColor(Theme.ink1)
                    .trackThickness(4)
                    .blockSize({ width: 24, height: 24 })
                    .width('100%')
                    .onChange((value: number) => {
                      this.speed = Math.round(value * 10) / 10;
                    })

                  Text(`预计口播时长 ${formatClock(this.oralSec())} · 成片约 ${formatClock(this.totalSec())}（语速随项目保存）`)
                    .fontSize(12)
                    .lineHeight(18)
                    .fontColor(Theme.ink3)
                    .width('100%')
                }
                .width('100%')
              }

              Text('克隆音色由云端同步到「我的」；移动端可切换、试听与删除。')
                .fontSize(11.5)
                .lineHeight(17)
                .fontColor(Theme.ink3)
                .width('100%')
                .margin({ top: 8 })
            }
            .width('100%')

            // Template
            Column() {
              SectionHeader({ title: '包装模板' })
              Row({ space: 8 }) {
                ForEach(DIGITAL_TEMPLATES, (item: string) => {
                  Text(item)
                    .fontSize(13)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(this.template === item ? Theme.primary : Theme.ink3)
                    .textAlign(TextAlign.Center)
                    .height(40)
                    .layoutWeight(1)
                    .backgroundColor(this.template === item ? Theme.primarySoft : Theme.surface1)
                    .borderRadius(20)
                    .border({ width: 1, color: this.template === item ? '#736E8BFF' : Theme.line })
                    .onClick(() => {
                      this.template = item;
                    })
                }, (item: string) => `${item}-${item === this.template}`)
              }
              .width('100%')
              Text(`成片固定 ${OUTPUT_LABEL}（${OUTPUT_RESOLUTION}），不提供画幅选择。`)
                .fontSize(11.5)
                .lineHeight(17)
                .fontColor(Theme.ink3)
                .width('100%')
                .margin({ top: 8 })
            }
            .width('100%')

            // Script
            Column() {
              SectionHeader({ title: '口播稿', actionText: 'deepseek-flash' })
              LmCard() {
                Column({ space: 12 }) {
                  if (this.generating) {
                    Column({ space: 8 }) {
                      Row().width('92%').height(14).borderRadius(7).backgroundColor(Theme.surface2)
                      Row().width('100%').height(14).borderRadius(7).backgroundColor(Theme.surface2)
                      Row().width('86%').height(14).borderRadius(7).backgroundColor(Theme.surface2)
                      Row().width('60%').height(14).borderRadius(7).backgroundColor(Theme.surface2)
                      Row({ space: 6 }) {
                        LmIcon({ name: 'sparkle', pixelSize: 13, color: Theme.ai })
                        Text('AI 正在撰写口播稿…')
                          .fontSize(12)
                          .fontColor(Theme.ai)
                      }
                      .margin({ top: 4 })
                    }
                    .width('100%')
                    .alignItems(HorizontalAlign.Start)
                    .padding({ top: 4, bottom: 4 })
                  } else if (this.script.length > 0) {
                    TextArea({ text: this.script })
                      .width('100%')
                      .height(150)
                      .fontSize(13.5)
                      .lineHeight(21)
                      .fontColor(Theme.ink1)
                      .backgroundColor(Theme.surface2)
                      .borderRadius(12)
                      .border({ width: 1, color: Theme.line })
                      .padding({ left: 14, right: 14, top: 12, bottom: 12 })
                      .onChange((value: string) => {
                        this.script = value;
                      })
                  } else {
                    Text('点击下方按钮，由 AI 根据所选模板生成口播稿；生成后可手动微调。')
                      .fontSize(13)
                      .lineHeight(20)
                      .fontColor(Theme.ink3)
                      .width('100%')
                      .padding({ left: 14, right: 14, top: 16, bottom: 16 })
                      .backgroundColor('#991A1E28')
                      .borderRadius(12)
                  }

                  if (this.script.length > 0) {
                    Row({ space: 12 }) {
                      Text('仅支持 AI 生成 · 可手动微调')
                        .fontSize(11.5)
                        .fontColor(Theme.ink3)
                        .layoutWeight(1)
                      LmButton({
                        label: '换一版',
                        iconName: 'refresh',
                        iconSize: 13,
                        variant: 'secondary',
                        buttonSize: 'sm',
                        disabled: this.generating,
                        onTap: () => {
                          this.generateScript(true);
                        }
                      })
                    }
                    .width('100%')
                    .alignItems(VerticalAlign.Center)
                  } else {
                    LmButton({
                      label: this.generating ? '生成中…' : 'AI 生成口播稿',
                      iconName: 'sparkle',
                      iconSize: 15,
                      variant: 'ai',
                      buttonSize: 'md',
                      fullWidth: true,
                      disabled: this.generating,
                      onTap: () => {
                        this.generateScript(false);
                      }
                    })
                  }
                }
                .width('100%')
              }
            }
            .width('100%')
          }
          .width('100%')
          .padding({ left: 16, right: 16, top: 4, bottom: 20 })
        }
        .scrollBar(BarState.Off)
        .layoutWeight(1)
        .width('100%')

        Column() {
          Text(this.script.trim().length > 0 ? '准备就绪，可以开始生成' : '还差一步：生成口播稿')
            .fontSize(12.5)
            .fontWeight(this.script.trim().length > 0 ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.script.trim().length > 0 ? Theme.success : Theme.ink3)
            .width('100%')
            .margin({ bottom: 8 })
          LmButton({
            label: '生成数字人口播',
            iconName: 'sparkle',
            variant: 'ai',
            fullWidth: true,
            disabled: this.script.trim().length === 0,
            onTap: () => {
              this.start();
            }
          })
        }
        .width('100%')
        .padding({ left: 16, right: 16, top: 12, bottom: 16 })
        .backgroundColor(Theme.window)
        .border({ width: { top: 1 }, color: Theme.line })
      }
      .width('100%')
      .height('100%')

      ConfirmSheet({
        open: this.deleteTarget !== null,
        title: this.deleteTarget !== null && this.deleteTarget.kind === 'avatar' ? '删除这个形象？' : '删除这个声音？',
        description: `将删除「${this.deleteTarget !== null ? this.deleteTarget.name : ''}」。删除后不影响已生成的成片；正在使用时将切回默认选项。`,
        confirmLabel: '删除',
        danger: true,
        onConfirm: () => {
          this.confirmDelete();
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

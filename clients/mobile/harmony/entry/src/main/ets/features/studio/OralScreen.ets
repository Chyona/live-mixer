import {
  oralTemplates,
  OUTPUT_LABEL,
  OUTPUT_RESOLUTION
} from '../../core/data/MockData';
import { OralTemplate } from '../../core/model/Models';
import { AppStore } from '../../core/store/AppStore';
import {
  coverColors,
  LmButton,
  LmCard,
  LmNavBar,
  LmSegmented,
  LmSwitchRow,
  SectionHeader,
  SegOption
} from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import { Theme, toArgb } from '../../core/ui/Theme';

const DENOISE_OPTIONS: SegOption[] = [
  { label: '轻度', value: '轻度' },
  { label: '标准', value: '标准' },
  { label: '强力', value: '强力' }
];

@Component
export struct OralScreen {
  @ObjectLink store: AppStore;
  @State videoName: string = '';
  @State videoDuration: string = '';
  @State templateId: string = 'qingtou';
  @State materials: string[] = [];
  @State bgm: boolean = true;
  @State sfx: boolean = true;
  @State cutBreath: boolean = true;
  @State extraInstruction: string = '';
  @State denoise: boolean = false;
  @State denoiseLevel: string = '标准';
  private templates: OralTemplate[] = oralTemplates();

  private uploadVideo(): void {
    this.videoName = '口播原片_1228.mp4';
    this.videoDuration = '01:48';
    this.store.showToast('已上传口播视频');
  }

  private selectTemplate(template: OralTemplate): void {
    if (!template.available) {
      this.store.showToast('当前版本仅开放『清透讲解』『升学规划』模板，其它模板即将上线');
      return;
    }
    this.templateId = template.id;
  }

  private addMaterial(): void {
    if (this.materials.length >= 24) {
      return;
    }
    const next: string[] = this.materials.slice();
    next.push(`m-${Date.now()}-${next.length}`);
    this.materials = next;
  }

  private removeMaterial(id: string): void {
    this.materials = this.materials.filter((item: string) => item !== id);
  }

  private start(): void {
    if (this.videoName.length === 0) {
      return;
    }
    const template: OralTemplate | undefined = this.templates.find((item: OralTemplate) => item.id === this.templateId);
    const templateName: string = template !== undefined ? template.name : '清透讲解';
    const taskId: string = this.store.startCreationTask(
      'oral',
      '智能口播 · 真人口播包装',
      `${templateName} · ${this.materials.length} 个相关素材`
    );
    this.store.pushNamed('progress', taskId);
  }

  @Builder
  templateCard(template: OralTemplate) {
    Column({ space: 0 }) {
      Column() {
        Row() {
          if (template.available) {
            Text('模板')
              .fontSize(9.5)
              .fontColor('#D9FFFFFF')
              .padding({ left: 6, right: 6, top: 2, bottom: 2 })
              .backgroundColor('#4D000000')
              .borderRadius(999)
          } else {
            Row({ space: 3 }) {
              LmIcon({ name: 'lock', pixelSize: 10, color: '#BFFFFFFF' })
              Text('即将上线')
                .fontSize(9.5)
                .fontColor('#BFFFFFFF')
            }
            .padding({ left: 6, right: 6, top: 2, bottom: 2 })
            .backgroundColor('#59000000')
            .borderRadius(999)
          }
          Blank()
          if (template.id === this.templateId) {
            Row() {
              LmIcon({ name: 'check', pixelSize: 12, color: Theme.primaryForeground, strokeWidth: 2.6 })
            }
            .width(20)
            .height(20)
            .borderRadius(10)
            .backgroundColor(Theme.primary)
            .justifyContent(FlexAlign.Center)
          }
        }
        .width('100%')

        Text(template.name.slice(0, 2))
          .fontSize(26)
          .fontWeight(FontWeight.Bold)
          .fontColor('#1AFFFFFF')

        Column({ space: 2 }) {
          Text(template.name)
            .fontSize(13)
            .lineHeight(17)
            .fontWeight(FontWeight.Bold)
            .fontColor('#F2FFFFFF')
            .width('100%')
          Text(template.desc)
            .fontSize(10.5)
            .lineHeight(14)
            .fontColor('#99FFFFFF')
            .width('100%')
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)
      }
      .width('100%')
      .aspectRatio(9 / 16)
      .justifyContent(FlexAlign.SpaceBetween)
      .padding(10)
      .borderRadius(12)
      .border({ width: 2, color: template.id === this.templateId ? Theme.primary : Theme.line })
      .linearGradient({
        angle: 160,
        colors: [[toArgb(template.accent, 0.2), 0], ['#12151F', 0.72]]
      })
      .opacity(template.available ? 1 : 0.6)
    }
    .width(118)
    .margin({ right: 12 })
    .onClick(() => {
      this.selectTemplate(template);
    })
  }

  build() {
    Column() {
      LmNavBar({
        title: '智能口播',
        onBack: () => {
          this.store.pop();
        }
      })

      Scroll() {
        Column({ space: 20 }) {
          Text(`上传口播视频，选择包装模板并调整声音，生成 ${OUTPUT_LABEL}成片。`)
            .fontSize(13)
            .lineHeight(20)
            .fontColor(Theme.ink3)
            .width('100%')

          // 1. Talk video
          Column() {
            SectionHeader({ title: '口播视频' })
            if (this.videoName.length > 0) {
              LmCard({ contentPadding: 12 }) {
                Row({ space: 12 }) {
                  Stack() {
                    Row()
                      .width('100%')
                      .height('100%')
                      .linearGradient({
                        angle: 135,
                        colors: [['#2A3766', 0], ['#0F1324', 1]]
                      })
                    Row() {
                      Row() {
                        LmIcon({ name: 'play', pixelSize: 13, color: Theme.white })
                      }
                      .width(28)
                      .height(28)
                      .borderRadius(14)
                      .backgroundColor('#66000000')
                      .justifyContent(FlexAlign.Center)
                    }
                  }
                  .width(66)
                  .aspectRatio(9 / 16)
                  .borderRadius(10)
                  .clip(true)
                  .onClick(() => {
                    this.store.showToast('正在预览口播原片（原型模拟）');
                  })

                  Column({ space: 0 }) {
                    Text(this.videoName)
                      .fontSize(14)
                      .fontWeight(FontWeight.Medium)
                      .fontColor(Theme.ink1)
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                      .width('100%')
                    Text(this.videoDuration)
                      .fontSize(12)
                      .fontFamily('monospace')
                      .fontColor(Theme.ink3)
                      .margin({ top: 4 })
                    Text(`成片固定 ${OUTPUT_LABEL}（${OUTPUT_RESOLUTION}），不提供画幅选择`)
                      .fontSize(11.5)
                      .lineHeight(17)
                      .fontColor(Theme.ink3)
                      .margin({ top: 4 })
                    Row({ space: 8 }) {
                      LmButton({
                        label: '替换',
                        variant: 'secondary',
                        buttonSize: 'sm',
                        onTap: () => {
                          this.uploadVideo();
                        }
                      })
                      LmButton({
                        label: '移除',
                        variant: 'ghost',
                        buttonSize: 'sm',
                        onTap: () => {
                          this.videoName = '';
                          this.videoDuration = '';
                        }
                      })
                    }
                    .margin({ top: 10 })
                  }
                  .layoutWeight(1)
                  .alignItems(HorizontalAlign.Start)
                }
                .width('100%')
                .alignItems(VerticalAlign.Top)
              }
            } else {
              Column({ space: 8 }) {
                Row() {
                  LmIcon({ name: 'upload', pixelSize: 22, color: Theme.ink2 })
                }
                .width(44)
                .height(44)
                .borderRadius(22)
                .backgroundColor(Theme.surface2)
                .justifyContent(FlexAlign.Center)
                Text('上传口播视频')
                  .fontSize(15)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(Theme.ink1)
                Text('一段真人口播即可开始；相关素材可按需添加')
                  .fontSize(12)
                  .fontColor(Theme.ink3)
              }
              .width('100%')
              .padding({ left: 16, right: 16, top: 28, bottom: 28 })
              .borderRadius(16)
              .border({ width: 1, color: Theme.lineStrong, style: BorderStyle.Dashed })
              .alignItems(HorizontalAlign.Center)
              .onClick(() => {
                this.uploadVideo();
              })
            }
          }
          .width('100%')

          // 2. Templates
          Column() {
            SectionHeader({ title: '包装模板', actionText: '仅开放 2 套' })
            Scroll() {
              Row() {
                ForEach(this.templates, (template: OralTemplate) => {
                  this.templateCard(template)
                }, (template: OralTemplate) => `${template.id}-${template.id === this.templateId}`)
              }
            }
            .scrollable(ScrollDirection.Horizontal)
            .scrollBar(BarState.Off)
            .width('100%')
          }
          .width('100%')

          // 3. Related materials
          Column() {
            SectionHeader({ title: '相关素材（可选）', actionText: `${this.materials.length} / 24` })
            if (this.materials.length === 0) {
              Column({ space: 8 }) {
                Row() {
                  LmIcon({ name: 'image', pixelSize: 22, color: Theme.ink3 })
                }
                .width(44)
                .height(44)
                .borderRadius(22)
                .backgroundColor(Theme.surface2)
                .justifyContent(FlexAlign.Center)
                Text('添加素材')
                  .fontSize(14)
                  .fontWeight(FontWeight.Medium)
                  .fontColor(Theme.ink1)
                Text('可选：上传产品、场景或细节画面，AI 会按口播语义自动插入 B-Roll；不添加也能直接按纯口播成片。')
                  .fontSize(12)
                  .lineHeight(18)
                  .fontColor(Theme.ink3)
                  .textAlign(TextAlign.Center)
              }
              .width('100%')
              .padding({ left: 16, right: 16, top: 24, bottom: 24 })
              .borderRadius(14)
              .border({ width: 1, color: Theme.lineStrong, style: BorderStyle.Dashed })
              .alignItems(HorizontalAlign.Center)
              .onClick(() => {
                this.addMaterial();
              })
            } else {
              Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.SpaceBetween }) {
                ForEach(this.materials, (id: string, index: number) => {
                  Stack() {
                    Row()
                      .width('100%')
                      .height('100%')
                      .linearGradient({ angle: 135, colors: coverColors(index) })
                    LmIcon({ name: 'image', pixelSize: 20, color: '#99FFFFFF' })
                    Column() {
                      Row() {
                        Blank()
                        Row() {
                          LmIcon({ name: 'close', pixelSize: 12, color: Theme.white })
                        }
                        .width(24)
                        .height(24)
                        .borderRadius(12)
                        .backgroundColor('#8C000000')
                        .justifyContent(FlexAlign.Center)
                        .onClick(() => {
                          this.removeMaterial(id);
                        })
                      }
                      .width('100%')
                    }
                    .width('100%')
                    .height('100%')
                    .padding(4)
                  }
                  .width('31.5%')
                  .aspectRatio(1)
                  .constraintSize({ maxWidth: 120 })
                  .borderRadius(10)
                  .border({ width: 1, color: Theme.line })
                  .clip(true)
                  .margin({ bottom: 10 })
                }, (id: string) => id)

                if (this.materials.length < 24) {
                  Column({ space: 4 }) {
                    LmIcon({ name: 'image', pixelSize: 20, color: Theme.ink3 })
                    Text('添加素材')
                      .fontSize(11)
                      .fontColor(Theme.ink3)
                  }
                  .width('31.5%')
                  .aspectRatio(1)
                  .constraintSize({ maxWidth: 120 })
                  .borderRadius(10)
                  .border({ width: 1, color: Theme.lineStrong, style: BorderStyle.Dashed })
                  .justifyContent(FlexAlign.Center)
                  .alignItems(HorizontalAlign.Center)
                  .margin({ bottom: 10 })
                  .onClick(() => {
                    this.addMaterial();
                  })
                }
              }
              .width('100%')
            }
          }
          .width('100%')

          // 4. Sound
          Column() {
            SectionHeader({ title: '声音包装' })
            LmCard({ contentPadding: 0 }) {
              Column() {
                LmSwitchRow({
                  title: 'BGM',
                  desc: '自动匹配口播节奏的背景音乐',
                  checked: this.bgm,
                  onChange: (next: boolean) => {
                    this.bgm = next;
                  }
                })
                Divider().color(Theme.line)
                LmSwitchRow({
                  title: '音效',
                  desc: '转场与关键词提示音效',
                  checked: this.sfx,
                  onChange: (next: boolean) => {
                    this.sfx = next;
                  }
                })
                Divider().color(Theme.line)
                LmSwitchRow({
                  title: '剪气口',
                  desc: '删除呼吸声与长停顿，保留 0.4 秒自然换气',
                  checked: this.cutBreath,
                  showExtra: this.cutBreath,
                  onChange: (next: boolean) => {
                    this.cutBreath = next;
                  }
                }) {
                  TextArea({
                    text: this.extraInstruction,
                    placeholder: '额外删除指令（选填）：例如删除语气词、重复的句子或 00:12–00:18'
                  })
                    .width('100%')
                    .height(72)
                    .fontSize(13)
                    .fontColor(Theme.ink1)
                    .placeholderColor(Theme.ink3)
                    .backgroundColor(Theme.surface2)
                    .borderRadius(12)
                    .border({ width: 1, color: Theme.line })
                    .padding({ left: 14, right: 14, top: 12, bottom: 12 })
                    .onChange((value: string) => {
                      this.extraInstruction = value;
                    })
                }
                Divider().color(Theme.line)
                LmSwitchRow({
                  title: '降噪',
                  desc: '抑制环境噪声，人声更清晰',
                  checked: this.denoise,
                  showExtra: true,
                  onChange: (next: boolean) => {
                    this.denoise = next;
                  }
                }) {
                  LmSegmented({
                    options: DENOISE_OPTIONS,
                    value: this.denoiseLevel,
                    onSelect: (value: string) => {
                      this.denoiseLevel = value;
                    }
                  })
                }
              }
              .width('100%')
              .padding({ left: 16, right: 16 })
            }
            Text('配置阶段不预测删除数量、片段位置或成片时长，所有处理在点击「一键包装」后执行。')
              .fontSize(11.5)
              .lineHeight(17)
              .fontColor(Theme.ink3)
              .width('100%')
              .margin({ top: 8 })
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
        Text(this.videoName.length > 0 ? '准备就绪，可以开始一键包装' : '还差一步：上传口播视频')
          .fontSize(12.5)
          .fontWeight(this.videoName.length > 0 ? FontWeight.Medium : FontWeight.Normal)
          .fontColor(this.videoName.length > 0 ? Theme.success : Theme.ink3)
          .width('100%')
          .margin({ bottom: 8 })
        LmButton({
          label: '一键包装',
          iconName: 'sparkle',
          variant: 'ai',
          fullWidth: true,
          disabled: this.videoName.length === 0,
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
    .backgroundColor(Theme.window)
  }
}

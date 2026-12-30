import {
  COVERS,
  MIXCUT_REVIEW_COPY,
  MIXCUT_SAMPLE_COPY,
  MIXCUT_STORY_COPY,
  mixcutVoices,
  OUTPUT_LABEL,
  OUTPUT_RESOLUTION
} from '../../core/data/MockData';
import {
  MixcutMaterial,
  MixcutVoice
} from '../../core/model/Models';
import { AppStore } from '../../core/store/AppStore';
import {
  ConfirmSheet,
  coverColors,
  LmButton,
  LmCard,
  LmFilterChip,
  LmNavBar,
  LmSegmented,
  SectionHeader,
  SheetOverlay,
  SegOption
} from '../../core/ui/Components';
import { LmIcon } from '../../core/ui/Icons';
import { Theme } from '../../core/ui/Theme';

const STYLE_OPTIONS: SegOption[] = [
  { label: '种草', value: '种草' },
  { label: '评测', value: '评测' },
  { label: '故事', value: '故事' }
];

@Component
export struct MixcutScreen {
  @ObjectLink store: AppStore;
  @State materials: MixcutMaterial[] = [];
  @State prompt: string = '';
  @State style: string = '种草';
  @State copy: string = '';
  @State copyEdited: boolean = false;
  @State generatingCopy: boolean = false;
  @State voiceId: string = 'mc1';
  @State voiceOpen: boolean = false;
  @State voiceSearch: string = '';
  @State voiceLang: string = '全部';
  @State overwriteOpen: boolean = false;
  @State clearOpen: boolean = false;
  private voices: MixcutVoice[] = mixcutVoices();

  private voice(): MixcutVoice {
    const found: MixcutVoice | undefined = this.voices.find((item: MixcutVoice) => item.id === this.voiceId);
    return found !== undefined ? found : this.voices[0];
  }

  private ready(): boolean {
    return this.materials.length > 0 && this.copy.trim().length > 0;
  }

  private statusText(): string {
    if (this.materials.length === 0) {
      return '还差一步：添加素材';
    }
    if (this.copy.trim().length === 0) {
      return '还差一步：生成文案';
    }
    return '准备就绪，可以开始一键成片';
  }

  private filteredVoices(): MixcutVoice[] {
    return this.voices.filter((item: MixcutVoice) => {
      if (this.voiceLang !== '全部' && item.lang !== this.voiceLang) {
        return false;
      }
      const query: string = this.voiceSearch.trim().toLowerCase();
      if (query.length === 0) {
        return true;
      }
      return item.name.toLowerCase().includes(query) ||
        item.scene.toLowerCase().includes(query) ||
        item.id.toLowerCase().includes(query);
    });
  }

  private copyByStyle(): string {
    if (this.style === '评测') {
      return MIXCUT_REVIEW_COPY;
    }
    if (this.style === '故事') {
      return MIXCUT_STORY_COPY;
    }
    return MIXCUT_SAMPLE_COPY;
  }

  private addMaterial(): void {
    if (this.materials.length >= 24) {
      return;
    }
    const index: number = this.materials.length;
    const item: MixcutMaterial = {
      id: `mm-${Date.now()}-${index}`,
      type: index % 2 === 0 ? 'video' : 'image',
      coverIndex: index % COVERS.length
    };
    const next: MixcutMaterial[] = this.materials.slice();
    next.push(item);
    this.materials = next;
  }

  private addSampleMaterials(): void {
    const created: MixcutMaterial[] = [];
    for (let index: number = 0; index < 13; index++) {
      created.push({
        id: `sample-${index}-${Date.now()}`,
        type: index < 4 ? 'video' : 'image',
        coverIndex: index % COVERS.length
      });
    }
    this.materials = created;
    this.store.showToast('已添加 13 个示例素材（4 视频 + 9 图片）');
  }

  private removeMaterial(id: string): void {
    if (this.materials.length <= 1) {
      this.clearOpen = true;
      return;
    }
    this.materials = this.materials.filter((item: MixcutMaterial) => item.id !== id);
  }

  private runGenerate(): void {
    if (this.generatingCopy) {
      return;
    }
    this.generatingCopy = true;
    setTimeout(() => {
      this.copy = this.copyByStyle();
      this.copyEdited = false;
      this.generatingCopy = false;
      this.store.showToast('文案已生成');
    }, 1100);
  }

  private requestGenerate(): void {
    if (this.prompt.trim().length === 0) {
      this.store.showToast('请先输入文案提示词');
      return;
    }
    if (this.copy.trim().length > 0 && this.copyEdited) {
      this.overwriteOpen = true;
      return;
    }
    this.runGenerate();
  }

  private requestRegenerate(): void {
    if (this.copyEdited) {
      this.overwriteOpen = true;
      return;
    }
    this.runGenerate();
  }

  private start(): void {
    if (!this.ready()) {
      return;
    }
    const taskId: string = this.store.startCreationTask(
      'mixcut',
      '智能混剪 · 口播文案',
      `${this.materials.length} 个素材 · ${this.voice().name}`
    );
    this.store.pushNamed('progress', taskId);
  }

  @Builder
  outputLine(text: string) {
    Row({ space: 8 }) {
      LmIcon({ name: 'check', pixelSize: 14, color: Theme.success, strokeWidth: 2.2 })
      Text(text)
        .fontSize(13)
        .lineHeight(19)
        .fontColor(Theme.ink2)
        .layoutWeight(1)
    }
    .width('100%')
    .alignItems(VerticalAlign.Top)
  }

  @Builder
  voiceCard(item: MixcutVoice, inSheet: boolean) {
    Row({ space: 10 }) {
      Row({ space: 12 }) {
        Row() {
          LmIcon({ name: 'volume', pixelSize: 17, color: Theme.ink2 })
        }
        .width(36)
        .height(36)
        .borderRadius(18)
        .backgroundColor(Theme.surface2)
        .justifyContent(FlexAlign.Center)

        Column({ space: 2 }) {
          Row({ space: 6 }) {
            Text(item.name)
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor(Theme.ink1)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
            if (item.id === this.voiceId) {
              LmIcon({ name: 'check', pixelSize: 14, color: Theme.primary })
            }
          }
          Text(`${item.lang} · ${item.gender} · ${item.scene}`)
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
        if (inSheet) {
          this.voiceId = item.id;
          this.voiceOpen = false;
          this.store.showToast(`已选择「${item.name}」`);
        }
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
        this.store.showToast(`正在试听「${item.name}」`);
      })
    }
    .width('100%')
    .padding({ left: 12, right: 10, top: 10, bottom: 10 })
    .backgroundColor(item.id === this.voiceId ? '#1A6E8BFF' : Theme.surface1)
    .borderRadius(13)
    .border({ width: 1, color: item.id === this.voiceId ? '#736E8BFF' : Theme.line })
  }

  build() {
    Stack() {
      Column() {
        LmNavBar({
          title: '智能混剪',
          onBack: () => {
            this.store.pop();
          }
        })

        Scroll() {
          Column({ space: 20 }) {
            Text(`添加视频或图片素材，输入文案提示词生成口播文案，选择音色后一键生成${OUTPUT_LABEL}成片。`)
              .fontSize(13)
              .lineHeight(20)
              .fontColor(Theme.ink3)
              .width('100%')

            // Materials
            Column() {
              SectionHeader({
                title: '素材',
                actionText: this.materials.length > 0 ? `${this.materials.length} 个 · 最多 24 个` : ''
              })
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
                  Text('添加视频或图片素材')
                    .fontSize(14)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(Theme.ink1)
                  Text('支持一次多选并混合上传 MP4 / MOV / JPG / PNG，至少添加 1 个素材。')
                    .fontSize(12)
                    .lineHeight(18)
                    .fontColor(Theme.ink3)
                    .textAlign(TextAlign.Center)
                  Row({ space: 8 }) {
                    LmButton({
                      label: '添加素材',
                      iconName: 'plus',
                      iconSize: 15,
                      variant: 'secondary',
                      buttonSize: 'md',
                      onTap: () => {
                        this.addMaterial();
                      }
                    })
                    LmButton({
                      label: '用示例素材试剪',
                      variant: 'ghost',
                      buttonSize: 'md',
                      onTap: () => {
                        this.addSampleMaterials();
                      }
                    })
                  }
                  .margin({ top: 4 })
                }
                .width('100%')
                .padding({ left: 16, right: 16, top: 24, bottom: 24 })
                .borderRadius(14)
                .border({ width: 1, color: Theme.lineStrong, style: BorderStyle.Dashed })
                .alignItems(HorizontalAlign.Center)
              } else {
                Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.SpaceBetween }) {
                  ForEach(this.materials, (item: MixcutMaterial) => {
                    Stack() {
                      Row()
                        .width('100%')
                        .height('100%')
                        .linearGradient({ angle: 135, colors: coverColors(item.coverIndex) })
                      LmIcon({ name: item.type === 'video' ? 'video' : 'image', pixelSize: 20, color: '#99FFFFFF' })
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
                            this.removeMaterial(item.id);
                          })
                        }
                        .width('100%')
                        Blank()
                        Row() {
                          Text(item.type === 'video' ? '视频' : '图片')
                            .fontSize(9.5)
                            .fontColor('#D9FFFFFF')
                            .padding({ left: 4, right: 4, top: 2, bottom: 2 })
                            .backgroundColor('#73000000')
                            .borderRadius(4)
                          Blank()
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
                  }, (item: MixcutMaterial) => item.id)

                  if (this.materials.length < 24) {
                    Column({ space: 4 }) {
                      LmIcon({ name: 'plus', pixelSize: 20, color: Theme.ink3 })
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

            // Copy
            Column() {
              SectionHeader({ title: '文案' })
              LmCard() {
                Column({ space: 12 }) {
                  Column({ space: 6 }) {
                    Text('文案提示词')
                      .fontSize(12)
                      .fontColor(Theme.ink3)
                      .width('100%')
                    TextArea({
                      text: this.prompt,
                      placeholder: '输入主题或粘贴原始文案，例如：双十二数码好物推荐'
                    })
                      .width('100%')
                      .height(76)
                      .fontSize(14)
                      .lineHeight(20)
                      .fontColor(Theme.ink1)
                      .placeholderColor(Theme.ink3)
                      .backgroundColor(Theme.surface2)
                      .borderRadius(12)
                      .border({ width: 1, color: Theme.line })
                      .padding({ left: 14, right: 14, top: 12, bottom: 12 })
                      .onChange((value: string) => {
                        this.prompt = value;
                      })
                  }
                  .width('100%')

                  Row({ space: 8 }) {
                    Column() {
                      LmSegmented({
                        options: STYLE_OPTIONS,
                        value: this.style,
                        onSelect: (value: string) => {
                          this.style = value;
                        }
                      })
                    }
                    .layoutWeight(1)
                    LmButton({
                      label: this.generatingCopy ? '生成中' : '生成文案',
                      iconName: 'sparkle',
                      iconSize: 15,
                      variant: 'ai',
                      buttonSize: 'md',
                      disabled: this.generatingCopy,
                      onTap: () => {
                        this.requestGenerate();
                      }
                    })
                  }
                  .width('100%')

                  Divider().color(Theme.line)

                  Column({ space: 6 }) {
                    Row() {
                      Text(`口播文案${this.copyEdited ? ' · 已手动修改' : ''}`)
                        .fontSize(12)
                        .fontColor(Theme.ink3)
                      Blank()
                      if (this.copy.length > 0) {
                        Text('换一版')
                          .fontSize(12)
                          .fontWeight(FontWeight.Medium)
                          .fontColor(Theme.primary)
                          .onClick(() => {
                            this.requestRegenerate();
                          })
                      }
                    }
                    .width('100%')

                    if (this.generatingCopy) {
                      Column({ space: 8 }) {
                        Row().width('100%').height(14).borderRadius(7).backgroundColor(Theme.surface2)
                        Row().width('92%').height(14).borderRadius(7).backgroundColor(Theme.surface2)
                        Row().width('86%').height(14).borderRadius(7).backgroundColor(Theme.surface2)
                        Row().width('60%').height(14).borderRadius(7).backgroundColor(Theme.surface2)
                      }
                      .width('100%')
                      .padding({ left: 14, right: 14, top: 16, bottom: 16 })
                      .backgroundColor('#991A1E28')
                      .borderRadius(12)
                      .alignItems(HorizontalAlign.Start)
                    } else if (this.copy.length > 0) {
                      TextArea({ text: this.copy })
                        .width('100%')
                        .height(132)
                        .fontSize(13.5)
                        .lineHeight(21)
                        .fontColor(Theme.ink1)
                        .backgroundColor(Theme.surface2)
                        .borderRadius(12)
                        .border({ width: 1, color: Theme.line })
                        .padding({ left: 14, right: 14, top: 12, bottom: 12 })
                        .onChange((value: string) => {
                          this.copy = value;
                          this.copyEdited = true;
                        })
                      Text(`点击「一键成片」时再自动生成配音并渲染成片 · ${this.copy.length} 字`)
                        .fontSize(11)
                        .lineHeight(16)
                        .fontColor(Theme.ink3)
                        .width('100%')
                    } else {
                      Text('点击「生成文案」后按提示词与风格撰写口播文案，生成后可继续编辑。')
                        .fontSize(12.5)
                        .lineHeight(19)
                        .fontColor(Theme.ink3)
                        .width('100%')
                    }
                  }
                  .width('100%')
                }
                .width('100%')
              }
            }
            .width('100%')

            // Voice
            Column() {
              SectionHeader({ title: '音色' })
              LmCard({ contentPadding: 0 }) {
                Row({ space: 12 }) {
                  Row() {
                    LmIcon({ name: 'volume', pixelSize: 19, color: Theme.ink2 })
                  }
                  .width(40)
                  .height(40)
                  .borderRadius(20)
                  .backgroundColor(Theme.surface2)
                  .justifyContent(FlexAlign.Center)

                  Column({ space: 2 }) {
                    Text(this.voice().name)
                      .fontSize(14)
                      .fontWeight(FontWeight.Medium)
                      .fontColor(Theme.ink1)
                    Text(`${this.voice().lang} · ${this.voice().gender} · ${this.voice().scene}`)
                      .fontSize(11.5)
                      .fontColor(Theme.ink3)
                  }
                  .layoutWeight(1)
                  .alignItems(HorizontalAlign.Start)

                  Text('更换')
                    .fontSize(13)
                    .fontWeight(FontWeight.Medium)
                    .fontColor(Theme.primary)
                }
                .width('100%')
                .padding(16)
                .alignItems(VerticalAlign.Center)
                .onClick(() => {
                  this.voiceOpen = true;
                })
              }
            }
            .width('100%')

            // Output
            Column() {
              SectionHeader({ title: '成片输出' })
              LmCard() {
                Column({ space: 10 }) {
                  this.outputLine(`成片画幅：${OUTPUT_LABEL}（${OUTPUT_RESOLUTION}），素材自动裁切与构图`)
                  this.outputLine('导出格式：MP4 成片（保存到相册 / 分享）')
                  this.outputLine('智能字幕 · 关键词高亮')
                  this.outputLine('卡点音效 · 情绪 BGM（人声闪避）')
                  this.outputLine('按文案语义自动挑选素材镜头')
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
          Text(this.statusText())
            .fontSize(12.5)
            .fontWeight(this.ready() ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.ready() ? Theme.success : Theme.ink3)
            .width('100%')
            .margin({ bottom: 8 })
          LmButton({
            label: '一键成片',
            iconName: 'sparkle',
            variant: 'ai',
            fullWidth: true,
            disabled: !this.ready(),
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

      if (this.voiceOpen) {
        SheetOverlay({
          title: '音色库',
          onClose: () => {
            this.voiceOpen = false;
          }
        }) {
          Column() {
            Scroll() {
              Column({ space: 12 }) {
                Stack({ alignContent: Alignment.Start }) {
                  TextInput({
                    text: this.voiceSearch,
                    placeholder: '按名称 / 场景 / 音色 ID 搜索'
                  })
                    .height(44)
                    .width('100%')
                    .fontSize(14)
                    .fontColor(Theme.ink1)
                    .placeholderColor(Theme.ink3)
                    .backgroundColor(Theme.surface2)
                    .borderRadius(12)
                    .border({ width: 1, color: Theme.line })
                    .padding({ left: 40, right: 14 })
                    .onChange((value: string) => {
                      this.voiceSearch = value;
                    })
                  Row() {
                    LmIcon({ name: 'search', pixelSize: 17, color: Theme.ink3 })
                  }
                  .margin({ left: 14 })
                }
                .width('100%')

                Row({ space: 8 }) {
                  LmFilterChip({
                    label: '全部',
                    active: this.voiceLang === '全部',
                    onTap: () => {
                      this.voiceLang = '全部';
                    }
                  })
                  LmFilterChip({
                    label: '中文',
                    active: this.voiceLang === '中文',
                    onTap: () => {
                      this.voiceLang = '中文';
                    }
                  })
                  LmFilterChip({
                    label: '外语',
                    active: this.voiceLang === '外语',
                    onTap: () => {
                      this.voiceLang = '外语';
                    }
                  })
                }
                .width('100%')

                if (this.filteredVoices().length === 0) {
                  Text('没有匹配的音色')
                    .fontSize(13)
                    .fontColor(Theme.ink3)
                    .textAlign(TextAlign.Center)
                    .width('100%')
                    .padding({ top: 24, bottom: 24 })
                } else {
                  Column({ space: 8 }) {
                    ForEach(this.filteredVoices(), (item: MixcutVoice) => {
                      this.voiceCard(item, true)
                    }, (item: MixcutVoice) => `${item.id}-${item.id === this.voiceId}`)
                  }
                  .width('100%')
                }
              }
              .width('100%')
              .padding({ left: 20, right: 20, top: 4, bottom: 20 })
            }
            .scrollBar(BarState.Off)
            .constraintSize({ maxHeight: 540 })
          }
          .width('100%')
        }
      }

      ConfirmSheet({
        open: this.overwriteOpen,
        title: '覆盖当前文案？',
        description: '你手动修改过口播文案，重新生成会覆盖当前内容。',
        confirmLabel: '重新生成',
        onConfirm: () => {
          this.runGenerate();
        },
        onClose: () => {
          this.overwriteOpen = false;
        }
      })

      ConfirmSheet({
        open: this.clearOpen,
        title: '移除全部素材？',
        description: '移除后已生成的文案也会一并重置。',
        confirmLabel: '移除全部',
        danger: true,
        onConfirm: () => {
          this.materials = [];
          this.copy = '';
          this.copyEdited = false;
          this.store.showToast('已移除全部素材');
        },
        onClose: () => {
          this.clearOpen = false;
        }
      })
    }
    .width('100%')
    .height('100%')
    .backgroundColor(Theme.window)
  }
}

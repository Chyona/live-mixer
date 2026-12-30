import { COVERS } from '../data/MockData';
import { Task, TaskStage, Tab } from '../model/Models';
import { AppStore } from '../store/AppStore';
import {
  formatClock,
  stageIndexOf,
  Theme
} from './Theme';
import { LmIcon } from './Icons';

export interface SegOption {
  label: string;
  value: string;
}

export interface ChipOption {
  label: string;
  value: string;
}

function buttonBg(variant: string): string {
  if (variant === 'primary') {
    return Theme.primary;
  }
  if (variant === 'ai') {
    return Theme.ai;
  }
  if (variant === 'secondary') {
    return Theme.surface2;
  }
  if (variant === 'danger') {
    return Theme.dangerSoft;
  }
  if (variant === 'dangerSolid') {
    return Theme.danger;
  }
  return '#00000000';
}

function buttonFg(variant: string): string {
  if (variant === 'primary') {
    return Theme.primaryForeground;
  }
  if (variant === 'ai') {
    return Theme.aiForeground;
  }
  if (variant === 'danger' || variant === 'dangerSolid') {
    return Theme.danger;
  }
  if (variant === 'ghost') {
    return Theme.ink2;
  }
  return Theme.ink1;
}

function buttonBorder(variant: string): string {
  if (variant === 'secondary') {
    return Theme.lineStrong;
  }
  if (variant === 'danger') {
    return '#59F6465D';
  }
  return '#00000000';
}

@Component
export struct LmButton {
  @Prop label: string = '';
  @Prop variant: string = 'primary';
  @Prop buttonSize: string = 'lg';
  @Prop iconName: string = '';
  @Prop iconSize: number = 16;
  @Prop disabled: boolean = false;
  @Prop loading: boolean = false;
  @Prop fullWidth: boolean = false;
  @Prop grow: boolean = false;
  @Prop topMargin: number = 0;
  onTap: () => void = () => {};

  private heightValue(): number {
    if (this.buttonSize === 'sm') {
      return 32;
    }
    if (this.buttonSize === 'md') {
      return 40;
    }
    return 48;
  }

  private radiusValue(): number {
    if (this.buttonSize === 'sm') {
      return 9;
    }
    if (this.buttonSize === 'md') {
      return 11;
    }
    return 12;
  }

  private fontSizeValue(): number {
    if (this.buttonSize === 'sm') {
      return 13;
    }
    if (this.buttonSize === 'md') {
      return 14;
    }
    return 15;
  }

  build() {
    Button({ type: ButtonType.Normal, stateEffect: true }) {
      Row({ space: 6 }) {
        if (this.loading) {
          LoadingProgress()
            .width(16)
            .height(16)
            .color(buttonFg(this.variant))
        } else if (this.iconName.length > 0) {
          LmIcon({
            name: this.iconName,
            pixelSize: this.iconSize,
            color: buttonFg(this.variant),
            strokeWidth: 2
          })
        }
        Text(this.label)
          .fontSize(this.fontSizeValue())
          .fontWeight(FontWeight.Medium)
          .fontColor(buttonFg(this.variant))
          .maxLines(1)
      }
      .justifyContent(FlexAlign.Center)
      .alignItems(VerticalAlign.Center)
    }
    .height(this.heightValue())
    .padding({ left: this.buttonSize === 'sm' ? 12 : 14, right: this.buttonSize === 'sm' ? 12 : 14 })
    .backgroundColor(buttonBg(this.variant))
    .borderRadius(this.radiusValue())
    .border({ width: buttonBorder(this.variant) === '#00000000' ? 0 : 1, color: buttonBorder(this.variant) })
    .enabled(!this.disabled && !this.loading)
    .opacity(this.disabled ? 0.45 : 1)
    .width(this.fullWidth ? '100%' : 'auto')
    .layoutWeight(this.grow ? 1 : 0)
    .margin({ top: this.topMargin })
    .onClick(() => {
      if (!this.disabled && !this.loading) {
        this.onTap();
      }
    })
  }
}

@Component
export struct LmIconButton {
  @Prop iconName: string = 'close';
  @Prop iconSize: number = 20;
  @Prop color: string = Theme.ink2;
  onTap: () => void = () => {};

  build() {
    Row() {
      LmIcon({ name: this.iconName, pixelSize: this.iconSize, color: this.color })
    }
    .width(44)
    .height(44)
    .justifyContent(FlexAlign.Center)
    .alignItems(VerticalAlign.Center)
    .borderRadius(22)
    .onClick(() => {
      this.onTap();
    })
  }
}

@Component
export struct LmChip {
  @Prop label: string = '';
  @Prop tone: string = 'neutral';
  @Prop customBg: string = '';
  @Prop customColor: string = '';

  private bgColor(): string {
    if (this.customBg.length > 0) {
      return this.customBg;
    }
    if (this.tone === 'primary') {
      return Theme.primarySoft;
    }
    if (this.tone === 'ai') {
      return Theme.aiSoft;
    }
    if (this.tone === 'success') {
      return Theme.successSoft;
    }
    if (this.tone === 'danger') {
      return Theme.dangerSoft;
    }
    return Theme.surface2;
  }

  private textColor(): string {
    if (this.customColor.length > 0) {
      return this.customColor;
    }
    if (this.tone === 'primary') {
      return Theme.primary;
    }
    if (this.tone === 'ai') {
      return Theme.ai;
    }
    if (this.tone === 'success') {
      return Theme.success;
    }
    if (this.tone === 'danger') {
      return Theme.danger;
    }
    return Theme.ink2;
  }

  build() {
    Text(this.label)
      .fontSize(11)
      .fontWeight(FontWeight.Medium)
      .lineHeight(16)
      .fontColor(this.textColor())
      .padding({ left: 8, right: 8, top: 2, bottom: 2 })
      .backgroundColor(this.bgColor())
      .borderRadius(999)
      .maxLines(1)
  }
}

@Component
export struct LmCard {
  @Prop contentPadding: number = 16;
  @Prop clipContent: boolean = false;
  @Prop topMargin: number = 0;
  onTap: () => void = () => {};
  @BuilderParam content: () => void;

  build() {
    Column() {
      this.content()
    }
    .width('100%')
    .padding(this.contentPadding)
    .backgroundColor(Theme.surface1)
    .borderRadius(Theme.radiusCard)
    .border({ width: 1, color: Theme.line })
    .clip(this.clipContent)
    .margin({ top: this.topMargin })
    .onClick(() => {
      this.onTap();
    })
  }
}

@Component
export struct SectionHeader {
  @Prop title: string = '';
  @Prop actionText: string = '';
  @Prop actionColor: string = Theme.ink3;
  onAction: () => void = () => {};

  build() {
    Row() {
      Text(this.title)
        .fontSize(15)
        .fontWeight(FontWeight.Bold)
        .fontColor(Theme.ink1)
      Blank()
      if (this.actionText.length > 0) {
        Text(this.actionText)
          .fontSize(13)
          .fontColor(this.actionColor)
          .onClick(() => {
            if (this.actionText.length > 0) {
              this.onAction();
            }
          })
      }
    }
    .width('100%')
    .alignItems(VerticalAlign.Center)
    .margin({ bottom: 10 })
  }
}

@Component
export struct LmSegmented {
  @Prop options: SegOption[] = [];
  @Prop value: string = '';
  onSelect: (value: string) => void = () => {};

  build() {
    Row({ space: 0 }) {
      ForEach(this.options, (option: SegOption) => {
        Text(option.label)
          .fontSize(13)
          .fontWeight(FontWeight.Medium)
          .fontColor(option.value === this.value ? Theme.ink1 : Theme.ink3)
          .textAlign(TextAlign.Center)
          .height(36)
          .layoutWeight(1)
          .borderRadius(9)
          .backgroundColor(option.value === this.value ? Theme.surface3 : '#00000000')
          .onClick(() => {
            this.onSelect(option.value);
          })
      }, (option: SegOption) => option.value)
    }
    .width('100%')
    .padding(4)
    .backgroundColor(Theme.surface2)
    .borderRadius(12)
    .border({ width: 1, color: Theme.line })
  }
}

@Component
export struct LmFilterChip {
  @Prop label: string = '';
  @Prop active: boolean = false;
  onTap: () => void = () => {};

  build() {
    Text(this.label)
      .fontSize(13)
      .fontWeight(FontWeight.Medium)
      .fontColor(this.active ? Theme.primary : Theme.ink3)
      .height(32)
      .padding({ left: 12, right: 12 })
      .backgroundColor(this.active ? Theme.primarySoft : Theme.surface1)
      .borderRadius(999)
      .border({ width: 1, color: this.active ? '#666E8BFF' : Theme.line })
      .onClick(() => {
        this.onTap();
      })
  }
}

@Component
export struct LmSwitchRow {
  @Prop title: string = '';
  @Prop desc: string = '';
  @Prop checked: boolean = false;
  @Prop showExtra: boolean = false;
  onChange: (next: boolean) => void = () => {};
  @Builder emptyExtra() {
    Row().width(0).height(0)
  }
  @BuilderParam extra: () => void = this.emptyExtra;

  build() {
    Column() {
      Row({ space: 12 }) {
        Column({ space: 2 }) {
          Text(this.title)
            .fontSize(15)
            .fontWeight(FontWeight.Medium)
            .fontColor(Theme.ink1)
          if (this.desc.length > 0) {
            Text(this.desc)
              .fontSize(12.5)
              .lineHeight(18)
              .fontColor(Theme.ink3)
          }
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)
        .onClick(() => {
          this.onChange(!this.checked);
        })
        Toggle({ type: ToggleType.Switch, isOn: this.checked })
          .selectedColor(Theme.primary)
          .switchPointColor(Theme.white)
          .onChange((isOn: boolean) => {
            this.onChange(isOn);
          })
      }
      .width('100%')
      .constraintSize({ minHeight: 56 })
      .padding({ top: 8, bottom: 8 })
      .alignItems(VerticalAlign.Center)
      if (this.showExtra) {
        Column() {
          this.extra()
        }
        .width('100%')
        .padding({ bottom: 8 })
      }
    }
    .width('100%')
  }
}

@Component
export struct LmProgressBar {
  @Prop value: number = 0;
  @Prop tone: string = 'primary';

  private colorValue(): string {
    if (this.tone === 'ai') {
      return Theme.ai;
    }
    if (this.tone === 'success') {
      return Theme.success;
    }
    if (this.tone === 'danger') {
      return Theme.danger;
    }
    return Theme.primary;
  }

  build() {
    Stack({ alignContent: Alignment.Start }) {
      Row()
        .width('100%')
        .height(6)
        .backgroundColor(Theme.surface3)
        .borderRadius(999)
      Row()
        .width(`${Math.min(100, Math.max(0, this.value))}%`)
        .height(6)
        .backgroundColor(this.colorValue())
        .borderRadius(999)
    }
    .width('100%')
    .height(6)
  }
}

@Component
export struct LmNavBar {
  @Prop title: string = '';
  @Prop showBack: boolean = true;
  @Prop actionText: string = '';
  @Prop actionIcon: string = '';
  onBack: () => void = () => {};
  onAction: () => void = () => {};

  build() {
    Stack({ alignContent: Alignment.Center }) {
      Row() {
        if (this.showBack) {
          Row() {
            LmIcon({ name: 'chevronLeft', pixelSize: 24, color: Theme.ink1 })
          }
          .width(44)
          .height(44)
          .justifyContent(FlexAlign.Center)
          .borderRadius(22)
          .onClick(() => {
            this.onBack();
          })
        } else {
          Row().width(44).height(44)
        }
        Blank()
        if (this.actionText.length > 0 || this.actionIcon.length > 0) {
          Row({ space: 2 }) {
            if (this.actionIcon.length > 0) {
              LmIcon({ name: this.actionIcon, pixelSize: 18, color: Theme.primary })
            }
            if (this.actionText.length > 0) {
              Text(this.actionText)
                .fontSize(15)
                .fontWeight(FontWeight.Medium)
                .fontColor(Theme.primary)
            }
          }
          .height(40)
          .padding({ left: 8, right: 8 })
          .alignItems(VerticalAlign.Center)
          .onClick(() => {
            this.onAction();
          })
        } else {
          Row().width(44).height(44)
        }
      }
      .width('100%')
      .height(48)
      .padding({ left: 4, right: 4 })

      Text(this.title)
        .fontSize(17)
        .fontWeight(FontWeight.Bold)
        .fontColor(Theme.ink1)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .width('68%')
        .textAlign(TextAlign.Center)
    }
    .width('100%')
    .height(48)
  }
}

@Component
export struct LmPageTitle {
  @Prop eyebrow: string = '';
  @Prop title: string = '';
  @Prop showBell: boolean = false;
  onBell: () => void = () => {};

  build() {
    Row() {
      Column({ space: 4 }) {
        if (this.eyebrow.length > 0) {
          Text(this.eyebrow)
            .fontSize(13)
            .fontColor(Theme.ink3)
        }
        Text(this.title)
          .fontSize(26)
          .fontWeight(FontWeight.Bold)
          .lineHeight(32)
          .fontColor(Theme.ink1)
      }
      .alignItems(HorizontalAlign.Start)
      .layoutWeight(1)

      if (this.showBell) {
        Stack({ alignContent: Alignment.TopEnd }) {
          Row() {
            LmIcon({ name: 'bell', pixelSize: 20, color: Theme.ink2 })
          }
          .width(44)
          .height(44)
          .justifyContent(FlexAlign.Center)
          .onClick(() => {
            this.onBell();
          })
          Row()
            .width(6)
            .height(6)
            .borderRadius(3)
            .backgroundColor(Theme.danger)
            .margin({ top: 10, right: 12 })
        }
      }
    }
    .width('100%')
    .padding({ left: 16, right: 16, top: 4, bottom: 12 })
    .alignItems(VerticalAlign.Bottom)
  }
}

@Component
export struct LmEmptyState {
  @Prop iconName: string = 'video';
  @Prop title: string = '';
  @Prop desc: string = '';
  @Prop actionLabel: string = '';
  onAction: () => void = () => {};

  build() {
    Column({ space: 0 }) {
      Row() {
        LmIcon({ name: this.iconName, pixelSize: 26, color: Theme.ink3 })
      }
      .width(56)
      .height(56)
      .borderRadius(28)
      .backgroundColor(Theme.surface2)
      .justifyContent(FlexAlign.Center)
      .margin({ bottom: 12 })
      Text(this.title)
        .fontSize(15)
        .fontWeight(FontWeight.Bold)
        .fontColor(Theme.ink1)
      if (this.desc.length > 0) {
        Text(this.desc)
          .fontSize(13)
          .lineHeight(19)
          .fontColor(Theme.ink3)
          .textAlign(TextAlign.Center)
          .margin({ top: 4 })
      }
      if (this.actionLabel.length > 0) {
        Button(this.actionLabel)
          .height(40)
          .fontSize(14)
          .fontWeight(FontWeight.Medium)
          .fontColor(Theme.primaryForeground)
          .backgroundColor(Theme.primary)
          .borderRadius(11)
          .padding({ left: 14, right: 14 })
          .margin({ top: 16 })
          .onClick(() => {
            this.onAction();
          })
      }
    }
    .width('100%')
    .padding({ left: 24, right: 24, top: 40, bottom: 40 })
    .alignItems(HorizontalAlign.Center)
  }
}

@Component
export struct SheetOverlay {
  @Prop title: string = '';
  @Prop dismissible: boolean = true;
  onClose: () => void = () => {};
  @BuilderParam content: () => void;

  build() {
    Stack({ alignContent: Alignment.Bottom }) {
      Column()
        .width('100%')
        .height('100%')
        .backgroundColor('#9E040509')
        .onClick(() => {
          if (this.dismissible) {
            this.onClose();
          }
        })

      Column() {
        Row()
          .width(36)
          .height(4)
          .borderRadius(2)
          .backgroundColor(Theme.lineStrong)
          .margin({ top: 10 })

        Row() {
          Text(this.title)
            .fontSize(17)
            .fontWeight(FontWeight.Bold)
            .fontColor(Theme.ink1)
          Blank()
          Row() {
            LmIcon({ name: 'close', pixelSize: 20, color: Theme.ink3 })
          }
          .width(44)
          .height(44)
          .justifyContent(FlexAlign.Center)
          .borderRadius(22)
          .onClick(() => {
            this.onClose();
          })
        }
        .width('100%')
        .padding({ left: 20, right: 12, top: 4, bottom: 4 })
        .alignItems(VerticalAlign.Center)

        this.content()
      }
      .width('100%')
      .constraintSize({ maxHeight: '88%' })
      .alignItems(HorizontalAlign.Center)
      .backgroundColor(Theme.surface1)
      .borderRadius({ topLeft: Theme.sheetRadius, topRight: Theme.sheetRadius })
      .border({ width: { top: 1 }, color: Theme.lineStrong })
      .clip(true)
    }
    .width('100%')
    .height('100%')
    .zIndex(50)
  }
}

@Component
export struct ConfirmSheet {
  @Prop open: boolean = false;
  @Prop title: string = '';
  @Prop description: string = '';
  @Prop confirmLabel: string = '确认';
  @Prop danger: boolean = false;
  onConfirm: () => void = () => {};
  onClose: () => void = () => {};

  build() {
    if (this.open) {
      SheetOverlay({
        title: this.title,
        dismissible: false,
        onClose: () => {
          this.onClose();
        }
      }) {
        Column() {
          Text(this.description)
            .fontSize(14)
            .lineHeight(22)
            .fontColor(Theme.ink2)
            .width('100%')
            .padding({ left: 20, right: 20, top: 4, bottom: 20 })

          Row({ space: 12 }) {
            LmButton({
              label: '取消',
              variant: 'secondary',
              grow: true,
              onTap: () => {
                this.onClose();
              }
            })
            LmButton({
              label: this.confirmLabel,
              variant: this.danger ? 'dangerSolid' : 'primary',
              grow: true,
              onTap: () => {
                this.onConfirm();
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

@Component
export struct ToastOverlay {
  @ObjectLink store: AppStore;

  build() {
    Stack({ alignContent: Alignment.Bottom }) {
      if (this.store.toast !== null) {
        Row({ space: 12 }) {
          Text(this.store.toast.message)
            .fontSize(13)
            .lineHeight(18)
            .fontColor(Theme.ink1)
            .maxLines(2)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .constraintSize({ maxWidth: 280 })
          if (this.store.toast.actionLabel.length > 0) {
            Text(this.store.toast.actionLabel)
              .fontSize(13)
              .fontWeight(FontWeight.Bold)
              .fontColor(Theme.primary)
              .onClick(() => {
                this.store.runToastAction();
              })
          }
        }
        .constraintSize({ maxWidth: '92%' })
        .padding({ left: 14, right: 14, top: 12, bottom: 12 })
        .backgroundColor(Theme.surface2)
        .borderRadius(14)
        .border({ width: 1, color: Theme.lineStrong })
        .margin({ bottom: 92 })
      }
    }
    .width('100%')
    .height('100%')
    .zIndex(60)
    .hitTestBehavior(HitTestMode.Transparent)
  }
}

@Component
export struct LmStageList {
  @Prop task: Task;

  private isDone(index: number): boolean {
    return this.task.status === 'done' || index < this.currentIndex();
  }

  private isFailed(index: number): boolean {
    return this.task.status === 'failed' && index === this.currentIndex();
  }

  private isRunning(index: number): boolean {
    return this.task.status === 'running' && index === this.currentIndex();
  }

  private currentIndex(): number {
    if (this.task.status === 'done') {
      return this.task.stages.length;
    }
    const found: number = this.task.thresholds.findIndex((threshold: number) => this.task.progress < threshold);
    return found < 0 ? Math.max(0, this.task.stages.length - 1) : found;
  }

  private stateLabel(index: number): string {
    if (this.isDone(index)) {
      return '已完成';
    }
    if (this.isFailed(index)) {
      return '失败';
    }
    if (this.isRunning(index)) {
      return `${Math.round(this.task.progress)}%`;
    }
    if (this.task.status === 'queued') {
      return '排队中';
    }
    return '未开始';
  }

  build() {
    Column() {
      ForEach(this.task.stages, (stage: TaskStage, index: number) => {
        Row({ space: 12 }) {
          Column() {
            if (this.isDone(index)) {
              Row() {
                LmIcon({ name: 'check', pixelSize: 14, color: Theme.success, strokeWidth: 2.4 })
              }
              .width(24)
              .height(24)
              .borderRadius(12)
              .backgroundColor(Theme.successSoft)
              .justifyContent(FlexAlign.Center)
            } else if (this.isFailed(index)) {
              Row() {
                LmIcon({ name: 'alert', pixelSize: 13, color: Theme.danger })
              }
              .width(24)
              .height(24)
              .borderRadius(12)
              .backgroundColor(Theme.dangerSoft)
              .justifyContent(FlexAlign.Center)
            } else if (this.isRunning(index)) {
              Row() {
                Row()
                  .width(8)
                  .height(8)
                  .borderRadius(4)
                  .backgroundColor(Theme.primary)
              }
              .width(24)
              .height(24)
              .borderRadius(12)
              .border({ width: 2, color: Theme.primary })
              .justifyContent(FlexAlign.Center)
            } else {
              Text(`${index + 1}`)
                .fontSize(12)
                .fontWeight(FontWeight.Bold)
                .fontColor(Theme.ink3)
                .textAlign(TextAlign.Center)
                .width(24)
                .height(24)
                .borderRadius(12)
                .border({ width: 1, color: Theme.lineStrong })
            }
            if (index < this.task.stages.length - 1) {
              Row()
                .width(1)
                .layoutWeight(1)
                .backgroundColor(this.isDone(index) ? '#663ECF8E' : Theme.line)
                .margin({ top: 4, bottom: 4 })
            }
          }
          .width(24)
          .alignItems(HorizontalAlign.Center)

          Column({ space: 0 }) {
            Row() {
              Text(stage.label)
                .fontSize(15)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.isDone(index) ? Theme.ink2 : (this.isFailed(index) || this.isRunning(index) ? Theme.ink1 : Theme.ink3))
              Blank()
              Text(this.stateLabel(index))
                .fontSize(12)
                .fontFamily('monospace')
                .fontColor(Theme.ink3)
            }
            .width('100%')
            .height(24)
            .alignItems(VerticalAlign.Center)

            if ((this.isRunning(index) || this.isFailed(index)) && stage.logs.length > 0) {
              Column({ space: 6 }) {
                ForEach(stage.logs, (line: string) => {
                  Row({ space: 8 }) {
                    Row()
                      .width(4)
                      .height(4)
                      .borderRadius(2)
                      .backgroundColor('#B36E8BFF')
                      .margin({ top: 7 })
                    Text(line)
                      .fontSize(12)
                      .lineHeight(18)
                      .fontColor(Theme.ink3)
                      .layoutWeight(1)
                  }
                  .width('100%')
                  .alignItems(VerticalAlign.Top)
                }, (line: string) => line)
                if (this.isFailed(index) && this.task.failReason.length > 0) {
                  Text(this.task.failReason)
                    .fontSize(12)
                    .lineHeight(18)
                    .fontColor(Theme.danger)
                    .width('100%')
                    .padding({ top: 4 })
                }
              }
              .width('100%')
              .padding({ left: 12, right: 12, top: 10, bottom: 10 })
              .margin({ top: 8 })
              .backgroundColor('#B31A1E28')
              .borderRadius(12)
            }
          }
          .layoutWeight(1)
          .alignItems(HorizontalAlign.Start)
          .padding({ bottom: index < this.task.stages.length - 1 ? 20 : 4 })
        }
        .width('100%')
        .alignItems(VerticalAlign.Top)
      }, (stage: TaskStage, index: number) => `${stage.label}-${index}-${this.task.status}-${Math.round(this.task.progress)}`)
    }
    .width('100%')
  }
}

@Component
export struct LmTabBar {
  @ObjectLink store: AppStore;

  private activeCount(): number {
    return this.store.tasks.filter((task: Task) => task.status === 'running' || task.status === 'queued').length;
  }

  @Builder
  tabItem(key: Tab, label: string, icon: string) {
    Column({ space: 2 }) {
      Stack({ alignContent: Alignment.TopEnd }) {
        LmIcon({
          name: icon,
          pixelSize: 24,
          color: this.store.tab === key ? Theme.primary : Theme.ink3,
          strokeWidth: this.store.tab === key ? 2.1 : 1.8
        })
        if (key === 'tasks' && this.activeCount() > 0) {
          Text(`${this.activeCount()}`)
            .fontSize(10)
            .fontFamily('monospace')
            .fontColor(Theme.white)
            .constraintSize({ minWidth: 16 })
            .height(16)
            .textAlign(TextAlign.Center)
            .backgroundColor(Theme.danger)
            .borderRadius(8)
            .padding({ left: 3, right: 3 })
            .margin({ top: -4, right: -8 })
        }
      }
      Text(label)
        .fontSize(10.5)
        .lineHeight(14)
        .fontWeight(this.store.tab === key ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(this.store.tab === key ? Theme.primary : Theme.ink3)
    }
    .layoutWeight(1)
    .height(54)
    .justifyContent(FlexAlign.Center)
    .onClick(() => {
      this.store.switchTab(key);
    })
  }

  build() {
    Row() {
      this.tabItem('home', '首页', 'home')
      this.tabItem('works', '成片', 'works')
      this.tabItem('tasks', '任务', 'tasks')
      this.tabItem('profile', '我的', 'user')
    }
    .width('100%')
    .padding({ bottom: 6 })
    .backgroundColor(Theme.window)
    .border({ width: { top: 1 }, color: Theme.line })
  }
}

@Component
export struct LmMiniStatusPill {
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

  private label(task: Task): string {
    if (task.status === 'queued') {
      return '排队中 · 第 1 位';
    }
    const index: number = stageIndexOf(task);
    return `${task.stages[index].label} ${Math.round(task.progress)}% · ${formatClock(task.elapsed)}`;
  }

  build() {
    if (this.activeTasks().length > 0) {
      Row({ space: 8 }) {
        Row()
          .width(6)
          .height(6)
          .borderRadius(3)
          .backgroundColor(Theme.primary)
        Text(this.label(this.activeTasks()[0]))
          .fontSize(12)
          .fontFamily('monospace')
          .fontColor(Theme.ink1)
        if (this.activeTasks().length > 1) {
          Text(`+${this.activeTasks().length - 1}`)
            .fontSize(12)
            .fontColor(Theme.ink3)
        }
      }
      .height(36)
      .padding({ left: 14, right: 14 })
      .backgroundColor(Theme.surface2)
      .borderRadius(18)
      .border({ width: 1, color: '#4D6E8BFF' })
      .onClick(() => {
        const active: Task[] = this.activeTasks();
        if (active.length > 0) {
          this.store.pushNamed('progress', active[0].id);
        }
      })
    }
  }
}

export function coverColors(index: number): Array<[ResourceColor, number]> {
  const item = COVERS[index % COVERS.length];
  return [[item.start, 0], [item.middle, 0.5], [item.end, 1]];
}

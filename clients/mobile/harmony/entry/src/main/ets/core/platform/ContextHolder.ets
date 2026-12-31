import { common } from '@kit.AbilityKit';

export class ContextHolder {
  private static context: common.UIAbilityContext | null = null;

  static set(context: common.UIAbilityContext): void {
    ContextHolder.context = context;
  }

  static get(): common.UIAbilityContext | null {
    return ContextHolder.context;
  }

  static require(): common.UIAbilityContext {
    if (ContextHolder.context === null) {
      throw new Error('应用上下文未初始化');
    }
    return ContextHolder.context;
  }
}

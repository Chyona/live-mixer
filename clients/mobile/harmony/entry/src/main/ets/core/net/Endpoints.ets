export const API_ADDRESS: string = 'https://api.jcaigc.cn/v1';
export const API_KEY_URL: string = 'https://jcaigc.cn';
export const CAPCUT_BASE: string = 'https://capcut-mate.jcaigc.cn/openapi/capcut-mate/v1';
export const VIDEO_WIDTH: number = 1080;
export const VIDEO_HEIGHT: number = 1920;
export const OUTPUT_LABEL_HINT: string = '9:16 竖屏';

export class ModelOption {
  id: string = '';
  name: string = '';
  desc: string = '';

  constructor(id: string, name: string, desc: string) {
    this.id = id;
    this.name = name;
    this.desc = desc;
  }
}

export const AUTO_MODEL: string = 'qwen3.8-flash';

export const MODEL_OPTIONS: ModelOption[] = [
  new ModelOption('auto', '自动', '默认 qwen3.8-flash · 阿里百炼'),
  new ModelOption('qwen3.8-flash', 'qwen3.8-flash', '阿里百炼 · 输入 ¥0.8 / 输出 ¥2.7（元/百万 token）'),
  new ModelOption('qwen3.8-max', 'qwen3.8-max', '阿里百炼 · 输入 ¥12 / 输出 ¥36（元/百万 token）'),
  new ModelOption('deepseek-flash', 'deepseek-flash', '深度求索 · 输入 ¥0.04 / 输出 ¥8（元/百万 token）'),
  new ModelOption('doubao-seed-2.1-pro', 'doubao-seed-2.1-pro', '火山方舟 · 输入 ¥3 / 输出 ¥15（元/百万 token）')
];

export function resolveModelId(optionId: string): string {
  if (optionId.length === 0 || optionId === 'auto') {
    return AUTO_MODEL;
  }
  return optionId;
}

import { Task } from '../model/Models';

export class Theme {
  static readonly bg0: string = '#08090D';
  static readonly window: string = '#101218';
  static readonly surface1: string = '#14171F';
  static readonly surface2: string = '#1A1E28';
  static readonly surface3: string = '#222734';
  static readonly line: string = '#242938';
  static readonly lineStrong: string = '#343B4E';
  static readonly ink1: string = '#E9ECF4';
  static readonly ink2: string = '#9BA2B5';
  static readonly ink3: string = '#62697E';
  static readonly primary: string = '#6E8BFF';
  static readonly primaryHover: string = '#849CFF';
  static readonly primarySoft: string = '#246E8BFF';
  static readonly ai: string = '#FFB224';
  static readonly aiSoft: string = '#21FFB224';
  static readonly success: string = '#3ECF8E';
  static readonly successSoft: string = '#213ECF8E';
  static readonly danger: string = '#F6465D';
  static readonly dangerSoft: string = '#21F6465D';
  static readonly warn: string = '#F5A623';
  static readonly primaryForeground: string = '#0B0C10';
  static readonly aiForeground: string = '#1A1204';
  static readonly white: string = '#FFFFFF';

  static readonly sheetRadius: number = 24;
  static readonly radiusCard: number = 16;
  static readonly pagePadding: number = 16;
}

export function toArgb(hex: string, alpha: number): string {
  const a: number = Math.round(Math.min(1, Math.max(0, alpha)) * 255);
  const hexAlpha: string = a < 16 ? `0${a.toString(16).toUpperCase()}` : a.toString(16).toUpperCase();
  const body: string = hex.length === 7 ? hex.substring(1) : hex;
  return `#${hexAlpha}${body}`;
}

export function pad2(value: number): string {
  const n: number = Math.floor(value);
  return n < 10 ? `0${n}` : `${n}`;
}

export function formatClock(totalSec: number): string {
  const safe: number = Math.max(0, Math.floor(totalSec));
  const m: number = Math.floor(safe / 60);
  const s: number = safe % 60;
  return `${pad2(m)}:${pad2(s)}`;
}

export function formatHms(totalSec: number): string {
  const safe: number = Math.max(0, Math.floor(totalSec));
  const h: number = Math.floor(safe / 3600);
  const m: number = Math.floor((safe % 3600) / 60);
  const sec: number = safe % 60;
  return `${pad2(h)}:${pad2(m)}:${pad2(sec)}`;
}

export function formatRelative(ts: number): string {
  const diff: number = Math.max(0, Date.now() - ts);
  const minutes: number = Math.floor(diff / 60000);
  if (minutes < 1) {
    return '刚刚';
  }
  if (minutes < 60) {
    return `${minutes} 分钟前`;
  }
  const hours: number = Math.floor(minutes / 60);
  if (hours < 24) {
    return `${hours} 小时前`;
  }
  if (hours < 48) {
    return '昨天';
  }
  return `${Math.floor(hours / 24)} 天前`;
}

export function formatDateTime(ts: number): string {
  const d: Date = new Date(ts);
  return `${d.getMonth() + 1}月${d.getDate()}日 ${pad2(d.getHours())}:${pad2(d.getMinutes())}:${pad2(d.getSeconds())}`;
}

export function dateLabel(): string {
  const weekdays: string[] = ['周日', '周一', '周二', '周三', '周四', '周五', '周六'];
  const d: Date = new Date();
  return `${d.getMonth() + 1}月${d.getDate()}日 ${weekdays[d.getDay()]}`;
}

export function greeting(): string {
  const hour: number = new Date().getHours();
  if (hour < 12) {
    return '早上好';
  }
  if (hour < 18) {
    return '下午好';
  }
  return '晚上好';
}

export function stageIndexOf(task: Task): number {
  const index: number = task.thresholds.findIndex((threshold: number) => task.progress < threshold);
  if (index < 0 || task.stages.length === 0) {
    return 0;
  }
  return Math.min(index, task.stages.length - 1);
}

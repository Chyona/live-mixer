import { pasteboard } from '@kit.BasicServicesKit';

export function copyTextToClipboard(text: string): void {
  try {
    const data = pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, text);
    const systemPasteboard = pasteboard.getSystemPasteboard();
    systemPasteboard.setData(data).catch(() => {
      // Clipboard failures stay silent, matching the prototype.
    });
  } catch (error) {
    // Clipboard failures stay silent, matching the prototype.
  }
}

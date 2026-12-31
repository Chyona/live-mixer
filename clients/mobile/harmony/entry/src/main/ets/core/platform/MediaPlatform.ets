import { fileIo as fs, fileUri, picker } from '@kit.CoreFileKit';
import { photoAccessHelper } from '@kit.MediaLibraryKit';
import { ContextHolder } from './ContextHolder';

export async function pickLocalVideoUris(): Promise<string[]> {
  try {
    const context = ContextHolder.require();
    const documentPicker = new picker.DocumentViewPicker(context);
    const options = new picker.DocumentSelectOptions();
    options.maxSelectNumber = 10;
    options.fileSuffixFilters = [
      '视频|.mp4,.mov,.m4v,.mkv,.flv,.ts,.m2ts,.avi,.webm,.mpeg,.mpg,.wmv,.3gp',
      '播放列表|.m3u8'
    ];
    const result: string[] = await documentPicker.select(options);
    return result === undefined || result === null ? [] : result;
  } catch (error) {
    return [];
  }
}

export async function saveVideoToAlbum(filePath: string, title: string): Promise<boolean> {
  let srcFile: fs.File | null = null;
  let dstFile: fs.File | null = null;
  try {
    const context = ContextHolder.require();
    const helper = photoAccessHelper.getPhotoAccessHelper(context);
    const srcUri = fileUri.getUriFromPath(filePath);
    const config: photoAccessHelper.PhotoCreationConfig = {
      title: title,
      fileNameExtension: 'mp4',
      photoType: photoAccessHelper.PhotoType.VIDEO
    };
    const destUris: string[] = await helper.showAssetsCreationDialog([srcUri], [config]);
    if (destUris.length === 0) {
      return false;
    }
    srcFile = fs.openSync(srcUri, fs.OpenMode.READ_ONLY);
    dstFile = fs.openSync(destUris[0], fs.OpenMode.WRITE_ONLY);
    const buffer = new ArrayBuffer(256 * 1024);
    let position = 0;
    while (true) {
      fs.lseek(srcFile.fd, position, fs.WhenceType.SEEK_SET);
      const read = fs.readSync(srcFile.fd, buffer);
      if (read <= 0) {
        break;
      }
      fs.lseek(dstFile.fd, position, fs.WhenceType.SEEK_SET);
      fs.writeSync(dstFile.fd, buffer.slice(0, read));
      position += read;
    }
    fs.closeSync(srcFile);
    srcFile = null;
    fs.closeSync(dstFile);
    dstFile = null;
    return true;
  } catch (error) {
    if (srcFile !== null) {
      try {
        fs.closeSync(srcFile);
      } catch (e) {
        // ignore
      }
    }
    if (dstFile !== null) {
      try {
        fs.closeSync(dstFile);
      } catch (e) {
        // ignore
      }
    }
    return false;
  }
}

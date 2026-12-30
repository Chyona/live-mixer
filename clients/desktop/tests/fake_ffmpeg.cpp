// 测试专用 ffmpeg/ffprobe 替身：Windows 上替代 POSIX shell 脚本，行为等价于
// `#!/bin/sh\nexit 0\n`（立即成功退出），仅用于录制去重等不依赖真实转码的用例。

int main()
{
    return 0;
}

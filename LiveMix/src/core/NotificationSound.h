#pragma once

// 文件作用：任务完成提示音。提示音作为 Qt 资源打入安装包，首次播放时释放到
// 缓存目录再交给 QMediaPlayer（QMediaPlayer 无法直接读取 qrc 内的 MP3）。

class ConfigStore;

namespace NotificationSound {

// 播放内置提示音；重复触发时从头重播，不会叠音。
void play();

// 按设置中的「任务完成时播放提示音」开关决定是否播放；
// config 为空时按默认设置（开启）处理。
void playIfEnabled(const ConfigStore *config);

} // namespace NotificationSound

#pragma once

// 文件作用：智能口播「升学规划」模板的本地成片测试入口。
// 只在命令行显式传入 --oral-admissions 时执行，不影响正常 GUI 启动。

#include <QString>

namespace Oral {

// 返回进程退出码：0 成功，1 失败。
int runAdmissionsCli(const QString &videoPath, const QString &outputDir,
                     const QString &draftRoot,
                     const QString &templateId = QStringLiteral("admissions"),
                     bool draftOnly = false);

} // namespace Oral

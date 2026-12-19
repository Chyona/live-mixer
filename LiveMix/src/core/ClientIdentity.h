#pragma once

#include <QString>

// 文件作用：客户端设备指纹与系统信息采集。
// 指纹是首次启动生成的随机 UUID，保存在本机应用配置目录，不采集硬件序列号等隐私信息。
namespace ClientIdentity {

// 返回持久化的客户端指纹；首次调用时生成并写入 device_id 文件。
QString fingerprint();

} // namespace ClientIdentity

namespace ClientInfo {

struct OsInfo
{
    QString platform; // windows / macos / other
    QString osName;
    QString osVersion;
    QString osArch;
};

OsInfo collect();

} // namespace ClientInfo

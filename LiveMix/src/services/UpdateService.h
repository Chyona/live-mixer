#pragma once

#include <QCryptographicHash>
#include <QObject>
#include <QPointer>
#include <QString>

class ConfigStore;
class QJsonObject;
class QNetworkAccessManager;
class QNetworkReply;
class QProgressDialog;
class QWidget;

// 文件作用：客户端自动升级服务。
// 启动后或手动检查最新版本，用户确认后下载安装包、校验 SHA256，
// 随后退出应用并调用平台安装器完成覆盖安装与重启。
class UpdateService : public QObject
{
public:
    struct UpdateInfo
    {
        QString version;
        QString releaseNotes;
        QString url;
        QString sha256;
    };

    static UpdateService &instance();

    void setConfigStore(ConfigStore *configStore);

    // userInitiated=true 时无论是否最新都会给出弹窗反馈。
    void check(bool userInitiated, QWidget *parent = nullptr);

private:
    explicit UpdateService(QObject *parent = nullptr);

    void handleCheckReply(QNetworkReply *reply, bool userInitiated, QWidget *parent);
    bool isNewerVersion(const QString &remote, const QString &current) const;
    bool selectPlatformAsset(const QJsonObject &data, UpdateInfo *info) const;
    void promptUpdate(const UpdateInfo &info, QWidget *parent);
    void promptManualDownload(const QString &version, QWidget *parent);
    void promptCheckFailure(const QString &reason, QWidget *parent);
    void startDownload(const UpdateInfo &info, QWidget *parent);
    void beginInstall(const UpdateInfo &info, const QString &filePath, QWidget *parent);
    void reportFailure(const QString &message, const QString &detail = QString());
    void failUpdate(QWidget *parent, const QString &reportMessage, const QString &detail,
                    const QString &displayMessage);

    ConfigStore *m_config = nullptr;
    QNetworkAccessManager *m_network = nullptr;
    bool m_checking = false;
    bool m_downloadCancelled = false;
    // 断网时自动检查被推迟，待网络恢复后补做。
    bool m_pendingAutoCheck = false;
    QPointer<QObject> m_pendingAutoCheckParent;
    QPointer<QNetworkReply> m_downloadReply;
    QPointer<QProgressDialog> m_progress;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
};

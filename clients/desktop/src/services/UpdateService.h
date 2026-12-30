#pragma once

#include <QCryptographicHash>
#include <QObject>
#include <QPointer>
#include <QString>

class ConfigStore;
class QFile;
class QJsonObject;
class QNetworkAccessManager;
class QNetworkReply;
class QProgressDialog;
class QTimer;
class QWidget;

// 文件作用：客户端自动升级服务。
// 启动后自动检查最新版本：发现新版本时静默下载并校验 SHA256，保存待安装包，
// 下次启动前静默调用平台安装器完成覆盖安装并启动新版本。
// 用户手动检查时仍沿用原有交互：确认后显示进度下载并立即安装。
class UpdateService : public QObject
{
    Q_OBJECT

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

    // 是否存在已下载完成、等待下次启动安装的更新包。
    bool hasPendingUpdate() const;
    // 已下载完成、等待下次启动安装的更新版本号；无有效待安装更新时返回空串。
    QString pendingUpdateVersion() const;
    // 启动时静默安装本地待安装更新包。返回 true 表示安装程序/升级脚本已启动，
    // 调用方应立即退出当前进程，由安装器替换应用并启动新版本；
    // 返回 false 表示无需安装或本次安装未能启动，调用方继续正常启动当前版本。
    bool installPendingUpdate();
    // 清理升级过程可能遗留的孤儿安装包、解压目录、半成品下载与临时状态文件，
    // 保留当前待安装元数据指向的安装包；有其它实例运行或正在安装时不做处理。
    void cleanupOrphanedUpdateFiles();

    // userInitiated=true 时无论是否最新都会给出弹窗反馈，并保持手动确认升级流程。
    void check(bool userInitiated, QWidget *parent = nullptr);

signals:
    // 待安装更新状态变化（后台下载完成、清除或跳过版本）时发出。
    void pendingUpdateChanged();

private:
    enum class InstallOutcome
    {
        Failed,    // 更新包无效或当前环境无法安装，应丢弃待安装状态
        Started,   // 安装程序/升级脚本已启动
        Deferred,  // 本次未能启动（如取消授权），保留待安装状态稍后重试
    };

    explicit UpdateService(QObject *parent = nullptr);

    void handleCheckReply(QNetworkReply *reply, bool userInitiated, QWidget *parent);
    bool isNewerVersion(const QString &remote, const QString &current) const;
    bool selectPlatformAsset(const QJsonObject &data, UpdateInfo *info) const;
    void promptUpdate(const UpdateInfo &info, QWidget *parent);
    void promptManualDownload(const QString &version, QWidget *parent);
    void promptCheckFailure(const QString &reason, QWidget *parent);
    void startDownload(const UpdateInfo &info, QWidget *parent);
    void startAutoDownload(const UpdateInfo &info);
    void cancelAutoDownload();
    void scheduleAutoDownloadRetry(const UpdateInfo &info);
    InstallOutcome beginInstall(const UpdateInfo &info, const QString &filePath, QWidget *parent,
                                bool silent, qint64 *startedPid = nullptr);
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

    // 自动更新静默下载状态（与手动下载相互独立，手动下载优先）。
    QPointer<QNetworkReply> m_autoDownloadReply;
    QFile *m_autoDownloadFile = nullptr;
    UpdateInfo m_autoDownloadInfo;
    QString m_autoDownloadPartPath;
    QString m_autoDownloadFinalPath;
    QCryptographicHash m_autoHash{QCryptographicHash::Sha256};
    int m_autoDownloadId = 0;
    QTimer *m_autoRetryTimer = nullptr;
    UpdateInfo m_autoRetryInfo;
    int m_autoRetryCount = 0;
};

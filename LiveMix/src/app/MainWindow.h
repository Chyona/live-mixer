#pragma once

#include "../data/PromptTypes.h"

#include <QHash>
#include <QPointer>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <memory>

class BatchExportDialog;
class Button;
class ConfigStore;
class DashboardPage;
class DigitalPage;
class DraftDownloadDialog;
class DraftDownloadManager;
class FullscreenEditor;
class ClipTaskManager;
class MaterialPage;
class OralPage;
class MixcutPage;
class MediaRepository;
class MergeService;
class ModalOverlay;
class Page;
class PipelinePage;
class PromptPage;
class QCloseEvent;
class QMenu;
class QStackedWidget;
class QSystemTrayIcon;
class RecordingService;
class ResultsPage;
class SettingsPage;
class Sidebar;
class SpecPage;
class TasksPage;
class Toast;
class VideoExportDialog;
class VideoExportManager;
class WindowShell;
struct ClipTask;

class MainWindow : public QWidget
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void navigateTo(const QString &pageId);
    void showPageForPreview(const QString &pageId);
    void showModalForPreview(const QString &modalId);
    void showFullscreenForPreview(bool readOnly);
    void showPipelineStepForPreview(int step);
    // 开发预览：在「添加源视频 → 本地文件」中预选一个文件，便于截图验证预览。
    void setPreviewLocalFile(const QString &path);
    // 启动后台网络服务：客户端心跳/错误上报，以及可选的启动后自动检查更新。
    void initializeBackgroundServices(bool enableUpdateCheck);
    // 用户重复启动应用时，把已有窗口从托盘/最小化状态恢复到前台。
    void bringToFront();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void buildUi();
    void buildPages();
    void wireSignals();
    void buildOverlays();
    // preserveScroll：保留目标页面当前浏览位置（例如返回视频库），
    // 普通导航仍回到页面顶部。
    void navigateToPage(const QString &pageId, bool preserveScroll);
    void createResizeHandles();
    void updateResizeHandles();
    void applyWindowState();
    void toggleMaximize();
    void showToast(const QString &message);

    void openAddSource(const QString &initialTab = QStringLiteral("link"),
                       const QString &localFilePath = QString());
    bool startOnlineRecording(const QString &uri, const QString &title);
    bool importLocalVideo(const QString &filePath, const QString &note);
    // 批量导入本地视频（页面拖放与弹窗多选）：异步探测并逐个入库，结束后统一刷新。
    void importLocalVideos(const QStringList &filePaths,
                           const QString &note = QString());
    // preserveScroll：刷新后按锚点卡片恢复视频库浏览位置；需要回到顶部时传 false。
    void refreshMaterialLibrary(bool preserveScroll = true);
    void openResultsForSource(qint64 sourceId);
    void refreshResults();
    // 导出结果页对应视频的直播全文 SRT 字幕。
    void exportResultsSrt();
    void refreshTasks();
    void scheduleTasksRefresh();
    void refreshDashboard();
    void scheduleDashboardRefresh();
    void updateServiceStatus();
    void openTask(qint64 taskId);
    // 查询源视频当前的活跃任务（运行中优先，其次最早排队）；没有时返回 id < 0。
    ClipTask activeTaskForSource(qint64 sourceId) const;
    // 若该源视频已有活跃任务，直接打开已有任务并提示用户，返回 true。
    bool focusActiveTaskForSource(qint64 sourceId);
    void retryTask(qint64 taskId);
    void cancelTask(qint64 taskId);
    void deleteSource(qint64 sourceId);
    // 合并素材：确认弹窗 -> 后台合并任务；重试失败合并；查看合并素材的原素材。
    void openMergeDialog(const QVector<qint64> &sourceIds);
    void startMerge(const QVector<qint64> &sourceIds, const QString &title);
    void retryMerge(qint64 sourceId);
    void openMergeSourcesDialog(qint64 sourceId);
    void applySettings();
    void enforceCacheLimit();
    void ensureTray();
    void showFromTray();
    void quitFromTray();
    void openStartPipeline(qint64 sourceId = -1);
    void startClipPipeline(qint64 sourceId, const QString &promptText,
                           const QString &promptLabel,
                           int targetClipCount = -1,
                           const QString &llmModel = QString());
    void openVideoPreview(qint64 sourceId);
    // 本地视频预览统一入口：先做只读访问探测（触发 macOS 原生授权确认），
    // 被拒绝时展示权限引导弹窗。
    void openVideoPreviewPath(const QString &title, const QString &filePath);
    void showMediaAccessDialog(const QString &title, const QString &filePath);
    bool openFullDiskAccessSettings();
    // 草稿导出前解析草稿输出目录：未配置时重新自动探测，
    // 仍找不到则引导用户到「设置 → 存储与输出」配置。
    QString resolveDraftDirectoryForExport();
    void showDraftDirectorySettings();
    void requestDraftDownload(qint64 draftRowId);
    void showDraftDownloadDialog(qint64 draftRowId);
    void requestDraftBatch(const QVector<qint64> &draftRowIds);
    void showDraftBatchDialog();
    void requestVideoExport(qint64 draftRowId);
    void showVideoExportDialog(qint64 draftRowId);
    // 点击已导出成片的封面：播放本地 MP4 成片。
    void previewExportedVideo(qint64 draftRowId);
    // 点击未导出成片的封面：先提示确认，再开始导出。
    void confirmVideoExport(qint64 draftRowId);
    void requestVideoBatch(const QVector<qint64> &draftRowIds);
    void showVideoBatchDialog();
    void openDraftFolder(const QString &path);
    void openExportFolder(const QString &path);
    void revealExportedFile(const QString &path, const QString &title);
    void updateDraftStatusBar();
    // 开发预览：用示例数据展示下载弹窗的各状态。
    void showDraftDownloadPreview(const QString &state);
    // 开发预览：用示例数据展示成片导出与批量导出弹窗。
    void showVideoExportPreview(const QString &state);
    void showBatchExportPreview(const QString &state);
    void refreshPrompts();
    void openPromptEditor(int index);
    void openPromptViewer(int index);
    void openFullscreenPrompt(const QString &name, const QString &note, const QString &content,
                              bool readOnly, bool creating = false);

    WindowShell *m_shell = nullptr;
    QStackedWidget *m_stack = nullptr;
    Sidebar *m_sideBar = nullptr;
    Toast *m_toast = nullptr;
    ModalOverlay *m_modalOverlay = nullptr;
    FullscreenEditor *m_fullEditor = nullptr;

    DashboardPage *m_dashboard = nullptr;
    MaterialPage *m_material = nullptr;
    OralPage *m_oral = nullptr;
    DigitalPage *m_digital = nullptr;
    MixcutPage *m_mixcut = nullptr;
    ResultsPage *m_results = nullptr;
    PipelinePage *m_pipeline = nullptr;
    PromptPage *m_prompt = nullptr;
    TasksPage *m_tasks = nullptr;
    SettingsPage *m_settings = nullptr;
    SpecPage *m_spec = nullptr;

    QHash<QString, int> m_pageIndexes;
    QVector<QWidget *> m_resizeHandles;
    int m_shadowMargin = 16;
    bool m_maximized = false;
    bool m_forceQuit = false;
    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_trayMenu = nullptr;

    // 一键成片任务队列与调度器；草稿下载任务各自运行在独立线程，避免阻塞界面。
    // 草稿下载任务注册表；下载弹窗关闭后任务继续运行。
    DraftDownloadManager *m_downloads = nullptr;
    // 成片导出任务注册表；导出弹窗关闭后任务继续运行。
    VideoExportManager *m_videos = nullptr;
    QPointer<DraftDownloadDialog> m_downloadDialog;
    QPointer<VideoExportDialog> m_videoDialog;
    QPointer<BatchExportDialog> m_batchDialog;
    // 本地视频批量导入队列；非空表示正在导入。
    QPointer<QObject> m_localImportQueue;
    qint64 m_downloadDialogDraftId = -1;
    qint64 m_videoDialogDraftId = -1;
    qint64 m_lastSourceId = -1;
    // 结果页当前展示的源视频；-1 表示展示全部草稿（如从首页进入）。
    qint64 m_resultsSourceId = -1;
    // 结果页按任务筛选；-1 表示按源视频/全部草稿展示（旧任务兼容）。
    qint64 m_resultsTaskId = -1;
    // 结果页导出的 SRT 字幕对应的源视频；-1 表示当前无法确定唯一视频。
    qint64 m_resultsSrtSourceId = -1;
    // 过程页当前绑定的任务；用于路由细粒度事件与从过程页进入结果页。
    qint64 m_pipelineTaskId = -1;
    bool m_tasksRefreshPending = false;
    // 最近一次一键成片的源视频与提示词，用于过程页的「再跑一次」。
    QString m_lastPromptText;
    QString m_lastPromptLabel;
    // 最近一次一键成片的成片数量设置；-1 表示自动。
    int m_lastClipTarget = -1;
    // 最近一次一键成片选择的 AI 模型；空字符串表示自动（默认模型）。
    QString m_lastLlmModel;
    // 当前提示词列表（内置 + 用户），以及全屏编辑器正在编辑的数据库记录。
    QVector<PromptEntry> m_prompts;
    qint64 m_editingPromptId = -1;
    bool m_dashboardRefreshPending = false;
    QString m_databaseError;
    QString m_previewLocalFile;

    // Declared last so the recording service is destroyed before the
    // repository and config store it depends on.
    std::unique_ptr<ConfigStore> m_configStore;
    std::unique_ptr<MediaRepository> m_repository;
    std::unique_ptr<RecordingService> m_recording;
    std::unique_ptr<MergeService> m_merge;
    // 必须在 repository / configStore 之后销毁，析构时先 run shutdown 落库。
    std::unique_ptr<ClipTaskManager> m_clipTasks;
};

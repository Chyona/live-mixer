#pragma once

// 数字人口播工作区：首页、形象与声音/文案/模板工作台、生成过程与成片结果。
// AI 写稿、配音合成、视频对口型与成片渲染均由 Digital::PipelineService /
// Digital::ScriptTask 在独立线程执行；页面负责交互、进度与结果展示。

#include "../data/DigitalData.h"

#include <QHash>
#include <QPointer>
#include <QVector>
#include <QWidget>

class Button;
class ConfigStore;
class ElidedLabel;
class GlyphButton;
class LinkLabel;
class QGraphicsVideoItem;
class QHideEvent;
class QLabel;
class QMediaPlayer;
class QAudioOutput;
class QScrollArea;
class QSlider;
class QStackedWidget;
class QTextEdit;
class QThread;
class QTimer;
class QToolButton;
class QVBoxLayout;
class QHBoxLayout;
class ProgressBar;
class SeekBar;

namespace Digital {
class AvatarDownloadTask;
class PipelineService;
class ScriptTask;
}

namespace Studio {
class DigitalPosterWidget;
class StageSummaryCard;
class StepRail;
class Waveform;
}

namespace DigitalUi {
class VoiceOptionTile;
}

class DigitalPage : public QWidget
{
    Q_OBJECT

public:
    explicit DigitalPage(ConfigStore *config = nullptr,
                         QWidget *parent = nullptr);
    ~DigitalPage() override;

signals:
    void toastRequested(const QString &message);
    void navigateRequested(const QString &pageId);
    // 请求主窗口用应用内播放器预览本地素材（video=true 为视频）。
    void previewRequested(const QString &title, const QString &filePath,
                          bool video);
    // 导出到剪映时未找到剪映草稿目录，请主窗口引导用户到设置页配置。
    void draftDirectoryConfigureRequested();
    void taskStatusChanged(const QString &text, bool running);
    // 音色试听状态变化，音色库卡片同步刷新播放状态。
    void voiceSampleChanged();

protected:
    void hideEvent(QHideEvent *event) override;

private:
    enum class Screen { Hub, Studio, Processing, Result };

    void buildUi();
    void showHub();
    void showStudio();
    void showProcessing();
    void showResult();

    void rebuildHub();
    void rebuildStudio();
    void buildProcessingScreen();
    void rebuildResult();

    QWidget *buildHubHero();
    QWidget *buildHubProcessPanel();
    QWidget *createRecentCard(const DigitalData::DigitalResult &result,
                              QWidget *parent);
    QWidget *buildStudioHeader();
    QWidget *buildPreviewStage();
    QWidget *buildAvatarCard();
    QWidget *buildVoiceCard();
    QWidget *buildScriptCard();
    QWidget *buildTemplateCard();
    QWidget *buildStudioFooter();
    void refreshStudioState();
    void refreshScriptState();
    void refreshScriptProgress();
    void refreshFooter();
    void refreshVoiceSampleButton();

    int activeStep() const;
    bool hasAvatar() const;
    bool avatarReady() const;
    bool avatarDownloading() const;
    QString avatarMetaText() const;
    bool scriptReady() const;
    bool scriptJobRunning() const;
    bool canStart() const;
    QString headerDescription() const;
    QString footerSummary() const;
    QString footerHint() const;

    bool startProject();
    bool startSampleProject();
    bool beginProject(bool sample);
    void chooseAvatar(const DigitalData::DigitalAvatar &avatar);
    void removeAvatar();
    void removeMyAvatar(const DigitalData::DigitalAvatar &avatar);
    void promptRenameMyAvatar(const DigitalData::DigitalAvatar &avatar);
    void renameMyAvatar(const DigitalData::DigitalAvatar &avatar,
                        const QString &name);
    void uploadAvatar();
    void previewAvatar();
    void startAvatarDownload(const DigitalData::DigitalAvatar &avatar,
                             bool previewAfter);
    void stopAvatarDownload();
    void onAvatarDownloadProgress(qint64 received, qint64 total);
    void onAvatarDownloadFinished(bool success, const QString &avatarId,
                                  const QString &error);
    void chooseVoice(const QString &voiceId);
    void removeClonedVoice(const DigitalData::DigitalVoice &voice);
    void setVoiceSpeed(double speed);
    void updateVoiceSpeedUi();
    void addClonedVoice(const DigitalData::DigitalVoice &voice);
    void chooseTemplate(const QString &templateId);
    void openCloneVoiceDialog();
    void toggleVoiceSample(const QString &voiceId);
    void stopVoiceSample();

    void updatePromptFromEditor();
    void openPromptEditor();
    void generateScript();
    void regenerateScript();
    void startScriptJob(const QString &announce);
    void launchScriptRequest();
    void stopScriptTask();
    void onScriptFinished(bool success, const QString &script,
                          const QString &title, const QString &description,
                          const QStringList &topics, const QString &error);
    void tickScript();

    void startGeneration();
    void updateProcessing();
    void updateRunStatusBar();
    void onPipelineRunUpdated(const DigitalData::DigitalRun &run);
    void onPipelineFinished(bool success, const QString &message,
                            const DigitalData::DigitalResult &result);
    void stopPipeline();

    void openRecent(const DigitalData::DigitalResult &result);
    void restartFromResult();

    void loadHistory();
    void saveHistory();
    void loadClonedVoices();
    void saveClonedVoices();
    // 我的形象：上传后自动保存到本地资产库，跨项目与重启复用。
    void loadMyAvatars();
    void saveMyAvatars();
    QString historyFilePath() const;
    QString voicesFilePath() const;
    QString avatarsFilePath() const;
    QString draftRootDir() const;

    void togglePlayback();
    void updatePlayback();
    void updatePlaybackControls();
    void resetPlayback();
    void updateGenerationClock();

    void copyText(const QString &text, const QString &label);
    bool isRunning() const;
    void rememberHubScroll();

    Screen m_screen = Screen::Hub;
    ConfigStore *m_config = nullptr;
    QStackedWidget *m_stack = nullptr;

    QWidget *m_hubScreen = nullptr;
    QWidget *m_studioScreen = nullptr;
    QWidget *m_processingScreen = nullptr;
    QWidget *m_resultScreen = nullptr;
    QScrollArea *m_hubScroll = nullptr;
    QWidget *m_hubContent = nullptr;
    QVBoxLayout *m_hubLayout = nullptr;
    int m_hubScrollTop = 0;

    QScrollArea *m_studioScroll = nullptr;
    DigitalData::DigitalProject m_project;

    // 我的形象资产库：上传的正脸视频保存为可复用形象。
    QVector<DigitalData::DigitalAvatar> m_myAvatars;
    // 形象 / 音色卡片当前页签：0 预置，1 我的；两处默认展示预置。
    int m_avatarTab = 0;
    int m_voiceTab = 0;
    QString m_voiceQuery;
    int m_voiceGender = 0; // 0 全部 / 1 女声 / 2 男声

    // 预置数字人下载：首次选择时在后台下载到本地缓存，完成后可本地预览。
    QPointer<Digital::AvatarDownloadTask> m_avatarTask;
    QPointer<QThread> m_avatarThread;
    QString m_avatarDownloadingId;
    int m_avatarDownloadProgress = -1;
    QString m_avatarDownloadError;
    bool m_previewAfterAvatarDownload = false;
    QLabel *m_avatarDownloadMeta = nullptr;

    // 历史记录：本次会话生成的记录在前，持久化记录从本地 JSON 读取。
    QVector<DigitalData::DigitalResult> m_history;
    QVector<DigitalData::DigitalResult> m_persistedHistory;

    // 工作台动态控件
    QLabel *m_studioDescription = nullptr;
    QLabel *m_studioStepLabel = nullptr;
    // 竖屏预览：海报、配音行与语速联动。
    Studio::DigitalPosterWidget *m_studioPreviewPoster = nullptr;
    ElidedLabel *m_studioPreviewVoice = nullptr;
    Studio::StepRail *m_stepRail = nullptr;
    QLabel *m_promptCount = nullptr;
    QTextEdit *m_promptEdit = nullptr;
    Button *m_generateButton = nullptr;
    Button *m_regenerateButton = nullptr;
    LinkLabel *m_expandPromptButton = nullptr;
    QStackedWidget *m_scriptStack = nullptr;
    QWidget *m_scriptEmpty = nullptr;
    QWidget *m_scriptSkeleton = nullptr;
    QWidget *m_scriptPage = nullptr;
    QLabel *m_scriptSkeletonProgress = nullptr;
    ProgressBar *m_scriptSkeletonBar = nullptr;
    QLabel *m_scriptMeta = nullptr;
    QLabel *m_scriptPageStats = nullptr;
    QWidget *m_scriptLinesHost = nullptr;
    QVBoxLayout *m_scriptLinesLayout = nullptr;
    QWidget *m_scriptStaleBanner = nullptr;
    QWidget *m_scriptHint = nullptr;
    QLabel *m_scriptStats = nullptr;
    QLabel *m_scriptSave = nullptr;
    ElidedLabel *m_footerSummary = nullptr;
    QLabel *m_footerHint = nullptr;
    Button *m_startButton = nullptr;
    Button *m_voiceSampleButton = nullptr;
    // 配音语速：滑杆、倍率与节奏提示；拖动时就地刷新，不重建工作台。
    QSlider *m_voiceSpeedSlider = nullptr;
    QLabel *m_voiceSpeedValue = nullptr;
    ElidedLabel *m_voiceSpeedHint = nullptr;
    QWidget *m_voiceSpeedReset = nullptr;
    // 我的声音卡上的播放/暂停按钮，试听状态变化时同步图标。
    QHash<QString, GlyphButton *> m_clonePlayButtons;
    // 预置音色选项：试听状态变化时就地更新播放角标。
    QHash<QString, DigitalUi::VoiceOptionTile *> m_voiceOptionTiles;
    bool m_settingText = false;

    // AI 写稿：进度条动画 + 独立工作线程。
    QTimer *m_scriptTimer = nullptr;
    qint64 m_scriptStartedAt = 0;
    qint64 m_scriptDurationMs = 12000;
    int m_scriptVariant = 0;
    int m_analysisProgress = 0;
    QPointer<Digital::ScriptTask> m_scriptTask;
    QPointer<QThread> m_scriptThread;

    // 音色试听
    QMediaPlayer *m_samplePlayer = nullptr;
    QAudioOutput *m_sampleAudio = nullptr;
    QString m_sampleVoiceId;

    // 生成过程：Digital::PipelineService 工作线程。
    bool m_hasRun = false;
    DigitalData::DigitalRun m_run;
    int m_runId = 0;
    QPointer<Digital::PipelineService> m_pipelineService;
    QPointer<QThread> m_pipelineThread;
    bool m_pipelineRunning = false;

    QLabel *m_progressLabel = nullptr;
    QLabel *m_processingMeta = nullptr;
    QLabel *m_processingProjectLabel = nullptr;
    QLabel *m_etaLabel = nullptr;
    Studio::DigitalPosterWidget *m_processingPoster = nullptr;
    QVector<Studio::StageSummaryCard *> m_stageCards;
    QLabel *m_voiceProgressLabel = nullptr;
    Studio::Waveform *m_voiceWave = nullptr;
    QLabel *m_mouthProgressLabel = nullptr;
    Studio::Waveform *m_mouthWave = nullptr;
    QLabel *m_processingSourceMeta = nullptr;
    QLabel *m_logStageTitle = nullptr;
    ElidedLabel *m_logStageDetail = nullptr;
    QLabel *m_logStageName = nullptr;
    QLabel *m_logStageProgress = nullptr;
    Button *m_backgroundButton = nullptr;
    ProgressBar *m_logStageBar = nullptr;
    QScrollArea *m_logScroll = nullptr;
    QWidget *m_logContent = nullptr;
    QVBoxLayout *m_logLayout = nullptr;
    QLabel *m_logFooter = nullptr;
    QLabel *m_logStepsLabel = nullptr;
    QLabel *m_logElapsedLabel = nullptr;
    int m_logCount = -1;
    QString m_lastLogId;

    // 成片结果
    bool m_hasResult = false;
    DigitalData::DigitalResult m_result;
    Studio::DigitalPosterWidget *m_resultPoster = nullptr;
    QLabel *m_resultGenerationLabel = nullptr;
    QLabel *m_resultPlayClock = nullptr;
    Button *m_resultPlayButton = nullptr;
    GlyphButton *m_resultPlayToggle = nullptr;
    QToolButton *m_resultCenterPlay = nullptr;
    SeekBar *m_resultPlayBar = nullptr;
    QTimer *m_playTimer = nullptr;
    QTimer *m_clockTimer = nullptr;
    bool m_playing = false;
    double m_playProgress = 0.0;
    // 真实成片播放器：未播放时展示海报，播放/拖动后切到视频画面。
    QMediaPlayer *m_resultPlayer = nullptr;
    QAudioOutput *m_resultAudio = nullptr;
    QGraphicsVideoItem *m_resultVideoItem = nullptr;
    QStackedWidget *m_resultMediaStack = nullptr;
    bool m_resultHasVideo = false;
    bool m_resultSeeking = false;
    bool m_resultResumeAfterSeek = false;
};

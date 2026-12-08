#pragma once

// 数字人口播工作区：首页、形象与声音/文案/模板工作台、生成过程与成片结果。
// 数字人生成过程按设计稿模拟，形象与声音、AI 文案、包装模板与成片展示
// 均与设计稿保持一致。

#include "../data/DigitalData.h"

#include <QHash>
#include <QVector>
#include <QWidget>

class Button;
class ConfigStore;
class ElidedLabel;
class GlyphButton;
class LinkLabel;
class QLabel;
class QMediaPlayer;
class QAudioOutput;
class QScrollArea;
class QStackedWidget;
class QTextEdit;
class QTimer;
class QToolButton;
class QVBoxLayout;
class QHBoxLayout;
class ProgressBar;
class SeekBar;

namespace Studio {
class DigitalPosterWidget;
class StageSummaryCard;
class StepRail;
class Waveform;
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
    // 导出到剪映时未找到剪映草稿目录，请主窗口引导用户到设置页配置。
    void draftDirectoryConfigureRequested();
    void taskStatusChanged(const QString &text, bool running);
    // 音色试听状态变化，音色库卡片同步刷新播放状态。
    void voiceSampleChanged();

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
    void uploadAvatar();
    void useDemoAvatar();
    void chooseVoice(const QString &voiceId);
    void addClonedVoice(const DigitalData::DigitalVoice &voice);
    void chooseTemplate(const QString &templateId);
    void openVoicePicker();
    void openCloneVoiceDialog();
    void toggleVoiceSample(const QString &voiceId);
    void stopVoiceSample();

    void updatePromptFromEditor();
    void openPromptEditor();
    void generateScript();
    void regenerateScript();
    void startScriptJob(const QString &announce);
    void tickScript();

    void startGeneration();
    void updateProcessing();
    void updateRunStatusBar();
    void finishRun();

    void openRecent(const DigitalData::DigitalResult &result);
    void restartFromResult();

    void loadHistory();
    void saveHistory();
    QString historyFilePath() const;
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

    // 历史记录：本次会话生成的记录在前，原型示例记录在后。
    QVector<DigitalData::DigitalResult> m_history;
    QVector<DigitalData::DigitalResult> m_persistedHistory;

    // 工作台动态控件
    QLabel *m_studioDescription = nullptr;
    QLabel *m_studioStepLabel = nullptr;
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
    Button *m_sampleButton = nullptr;
    Button *m_startButton = nullptr;
    Button *m_voiceSampleButton = nullptr;
    // 我的克隆音色卡上的播放/暂停按钮，试听状态变化时同步图标。
    QHash<QString, GlyphButton *> m_clonePlayButtons;
    bool m_settingText = false;

    // AI 写稿模拟
    QTimer *m_scriptTimer = nullptr;
    qint64 m_scriptStartedAt = 0;
    qint64 m_scriptDurationMs = 1900;
    int m_scriptVariant = 0;
    int m_analysisProgress = 0;

    // 音色试听
    QMediaPlayer *m_samplePlayer = nullptr;
    QAudioOutput *m_sampleAudio = nullptr;
    QString m_sampleVoiceId;

    // 生成过程模拟
    bool m_hasRun = false;
    DigitalData::DigitalRun m_run;
    int m_runId = 0;
    qint64 m_runStartedAt = 0;
    QTimer *m_runTimer = nullptr;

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
};

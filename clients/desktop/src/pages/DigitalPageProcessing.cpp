#include "DigitalPage.h"

#include "DigitalPageHelpers.h"

#include "../core/AppConfig.h"
#include "../core/NotificationSound.h"
#include "../digital/DigitalPipelineService.h"
#include "../services/TelemetryService.h"
#include "../ui/Controls.h"
#include "../ui/DigitalPosters.h"
#include "../ui/Icons.h"
#include "../ui/StudioPosters.h"
#include "../ui/StudioWidgets.h"
#include "../ui/WindowChrome.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

using namespace DigitalData;

namespace {

QString digitalStageKey(DigitalData::Stage stage)
{
    switch (stage) {
    case DigitalData::Stage::Parse:
        return QStringLiteral("Parse");
    case DigitalData::Stage::Voice:
        return QStringLiteral("Voice");
    case DigitalData::Stage::Drive:
        return QStringLiteral("Drive");
    case DigitalData::Stage::Render:
        return QStringLiteral("Render");
    }
    return QStringLiteral("Unknown");
}

} // namespace

namespace {

class ProcessingStagePanel : public QWidget
{
public:
    explicit ProcessingStagePanel(QWidget *parent = nullptr)
        : QWidget(parent)
    {
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath clip;
        clip.addRoundedRect(rect, 10, 10);
        painter.setClipPath(clip);
        painter.fillRect(rect, QColor(QStringLiteral("#0C0E14")));
        QRadialGradient glow(rect.center().x(), rect.top() + rect.height() * 0.1,
                             rect.width() * 0.8);
        glow.setColorAt(0, QColor(QStringLiteral("#1B2130")));
        glow.setColorAt(1, QColor(QStringLiteral("#0C0E14")));
        painter.fillRect(rect, glow);
        painter.setClipping(false);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::Border, 1.0));
        painter.drawRoundedRect(rect, 10, 10);
    }
};

QScrollArea *makeLogScroll(QWidget *content, QWidget *parent)
{
    auto *area = new QScrollArea(parent);
    area->setFrameShape(QFrame::NoFrame);
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    area->setStyleSheet(QStringLiteral(
        "QScrollArea { background: transparent; border: none; }"
        "QScrollArea > QWidget > QWidget { background: transparent; }"));
    area->viewport()->setAutoFillBackground(false);
    area->setWidget(content);
    return area;
}

} // namespace

void DigitalPage::startGeneration()
{
    if (!canStart() || isRunning()) {
        return;
    }
    const AppConfig config =
        m_config ? m_config->config() : AppConfig();
    const QString apiKey = config.service.apiKey.trimmed();
    if (apiKey.isEmpty()) {
        emit toastRequested(
            QStringLiteral("请先在设置中填写 API Key，再开始生成数字人口播"));
        emit navigateRequested(QStringLiteral("settings"));
        return;
    }
    if (!m_project.hasAvatar) {
        emit toastRequested(QStringLiteral("请先选择预置数字人或上传数字人形象"));
        return;
    }
    if (m_project.avatar.sample) {
        emit toastRequested(QStringLiteral(
            "示例形象仅用于界面预览，请选择预置数字人或上传本地正脸视频"));
        return;
    }
    if (!avatarReady()) {
        if (m_project.avatar.preset) {
            emit toastRequested(
                avatarDownloading()
                    ? QStringLiteral("预置数字人视频正在下载，请稍候")
                    : QStringLiteral("预置数字人视频尚未下载完成，请重试下载"));
        } else {
            emit toastRequested(
                QStringLiteral("人像视频文件不存在，请重新上传"));
        }
        return;
    }
    const StudioData::MixcutScriptStats scriptStats =
        DigitalData::scriptStats(m_project.script, m_project.voiceSpeed);
    if (scriptStats.seconds > 115) {
        emit toastRequested(QStringLiteral(
            "口播稿预计超过 2 分钟，视频对口型最多支持 120 秒，请精简文案"));
        return;
    }

    m_scriptTimer->stop();
    stopScriptTask();
    m_playTimer->stop();
    resetPlayback();
    stopVoiceSample();
    m_project.analysis = Analysis::Ready;

    const QString movies =
        QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    const QString baseDir = movies.isEmpty() ? QDir::homePath() : movies;
    QString cacheDir = QStandardPaths::writableLocation(
        QStandardPaths::CacheLocation);
    if (cacheDir.isEmpty()) {
        cacheDir = QDir::tempPath();
    }
    cacheDir = QDir(cacheDir).filePath(QStringLiteral("digital"));
    const QString draftRoot =
        m_config ? m_config->ensureDraftDirectory() : QString();

    stopPipeline();
    ++m_runId;
    Digital::PipelineRequest request;
    request.runId = m_runId;
    request.apiKey = apiKey;
    request.gatewayBaseUrl = config.service.apiUrl;
    request.project = m_project;
    request.cacheDir = cacheDir;
    request.outputDir =
        QDir(baseDir).filePath(QStringLiteral("LiveMix/数字人口播"));
    request.draftRoot = draftRoot;
    request.includeBgm = config.finish.bgm;

    m_run = initialRun(m_project, m_runId);
    m_hasRun = true;
    m_hasResult = false;
    m_pipelineRunning = true;
    m_logCount = -1;
    m_lastLogId.clear();

    buildProcessingScreen();
    updateProcessing();
    showProcessing();
    emit taskStatusChanged(QStringLiteral("数字人口播中 0% · 00:00"), true);

    auto *service = new Digital::PipelineService(request);
    auto *thread = new QThread;
    service->moveToThread(thread);
    connect(thread, &QThread::started, service, &Digital::PipelineService::run);
    // 捕获 service：取消旧项目后，旧线程晚到的信号必须被丢弃。
    connect(service, &Digital::PipelineService::runUpdated, this,
            [this, service, runId = m_runId](
                const DigitalData::DigitalRun &run) {
                if (service == m_pipelineService && runId == m_runId) {
                    onPipelineRunUpdated(run);
                }
            });
    connect(service, &Digital::PipelineService::finished, this,
            [this, service, runId = m_runId](
                bool success, const QString &message,
                const DigitalData::DigitalResult &result) {
                if (service == m_pipelineService && runId == m_runId) {
                    onPipelineFinished(success, message, result);
                }
            });
    connect(thread, &QThread::finished, service, &QObject::deleteLater);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    m_pipelineService = service;
    m_pipelineThread = thread;
    thread->start();
}

void DigitalPage::onPipelineRunUpdated(const DigitalData::DigitalRun &run)
{
    if (!m_hasRun || run.runId != m_runId) {
        return;
    }
    m_run = run;
    updateProcessing();
    updateRunStatusBar();
}

void DigitalPage::onPipelineFinished(
    bool success, const QString &message,
    const DigitalData::DigitalResult &result)
{
    if (!m_pipelineRunning) {
        return;
    }
    if (sender() && m_pipelineService && sender() != m_pipelineService) {
        return;
    }
    m_pipelineRunning = false;
    m_pipelineService = nullptr;
    if (m_pipelineThread) {
        m_pipelineThread->quit();
        m_pipelineThread = nullptr;
    }
    emit taskStatusChanged(QString(), false);
    NotificationSound::playIfEnabled(m_config);

    if (!success) {
        m_hasRun = false;
        const QString failureMessage = message.trimmed().isEmpty()
            ? QStringLiteral("数字人口播生成失败（未返回错误原因）")
            : message;
        const QString stageKey = digitalStageKey(m_run.stage);
        QString stageLabel;
        QString stageDetail;
        double stageProgress = 0.0;
        for (const StageState &stage : m_run.stages) {
            if (stage.key == m_run.stage) {
                stageLabel = stage.label;
                stageDetail = stage.detail;
                stageProgress = stage.progress;
                break;
            }
        }
        const QString detail = QStringLiteral(
            "runId=%1; stage=%2; stageLabel=%3; stageProgress=%4; overallProgress=%5; "
            "elapsedMs=%6; avatar=%7; voiceId=%8; templateId=%9; ratio=%10; stageDetail=%11")
            .arg(m_runId)
            .arg(stageKey)
            .arg(stageLabel)
            .arg(stageProgress, 0, 'f', 1)
            .arg(m_run.progress, 0, 'f', 1)
            .arg(m_run.elapsedMs)
            .arg(m_project.avatar.name)
            .arg(m_project.voiceId)
            .arg(m_project.templateId)
            .arg(m_project.ratio)
            .arg(stageDetail);
        Telemetry::reportTaskFailure(
            QStringLiteral("digital"), failureMessage, QString::number(m_runId),
            stageKey, detail, failureMessage.contains(QStringLiteral("已取消")));
        QMessageBox::warning(this, QStringLiteral("数字人口播生成失败"),
                             failureMessage);
        emit toastRequested(
            QStringLiteral("数字人口播生成失败：%1").arg(failureMessage));
        showStudio();
        return;
    }

    m_hasRun = false;
    m_run.done = true;
    m_run.progress = 100.0;
    updateProcessing();
    m_result = result;
    m_hasResult = true;
    m_history.prepend(m_result);
    m_persistedHistory.prepend(m_result);
    saveHistory();
    m_hubScrollTop = 0;
    showResult();
    if (!isVisible()) {
        emit toastRequested(
            QStringLiteral("数字人口播成片已生成并自动下载，可预览查看"));
    }
}

void DigitalPage::stopPipeline()
{
    if (m_pipelineService) {
        m_pipelineService->cancel();
        disconnect(m_pipelineService, nullptr, this, nullptr);
        m_pipelineService = nullptr;
    }
    if (m_pipelineThread) {
        m_pipelineThread->quit();
        m_pipelineThread->wait(3000);
        m_pipelineThread = nullptr;
    }
    const bool wasRunning = m_pipelineRunning;
    m_pipelineRunning = false;
    m_hasRun = false;
    if (wasRunning) {
        emit taskStatusChanged(QString(), false);
    }
}

void DigitalPage::buildProcessingScreen()
{
    auto *root = qobject_cast<QVBoxLayout *>(m_processingScreen->layout());
    if (!root) {
        root = new QVBoxLayout(m_processingScreen);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);
    }
    Studio::clearLayout(root);
    m_stageCards.clear();
    m_processingPoster = nullptr;
    m_voiceProgressLabel = nullptr;
    m_voiceWave = nullptr;
    m_mouthProgressLabel = nullptr;
    m_mouthWave = nullptr;
    m_processingSourceMeta = nullptr;
    m_logStageTitle = nullptr;
    m_logStageDetail = nullptr;
    m_logStageName = nullptr;
    m_logStageProgress = nullptr;
    m_logStageBar = nullptr;
    m_logScroll = nullptr;
    m_logContent = nullptr;
    m_logLayout = nullptr;
    m_logFooter = nullptr;
    m_logStepsLabel = nullptr;
    m_logElapsedLabel = nullptr;
    m_backgroundButton = nullptr;
    m_logCount = -1;
    m_lastLogId.clear();

    const DigitalTemplate tmpl = getTemplate(m_project.templateId);
    const DigitalVoice voice = getVoice(m_project.voiceId,
                                        m_project.clonedVoices);
    const StudioData::MixcutScriptStats stats =
        DigitalData::scriptStats(m_project.script, m_project.voiceSpeed);
    const QString projectLabel =
        shortCaption(m_project.script, 16).isEmpty()
        ? tmpl.name
        : shortCaption(m_project.script, 16);

    auto *top = new QWidget(m_processingScreen);
    auto *topLayout = new QVBoxLayout(top);
    topLayout->setContentsMargins(22, 14, 22, 12);
    topLayout->setSpacing(0);
    auto *titleRow = new QWidget(top);
    auto *titleLayout = new QHBoxLayout(titleRow);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(8);
    auto *titleTexts = new QVBoxLayout;
    titleTexts->setContentsMargins(0, 0, 0, 0);
    titleTexts->setSpacing(2);
    auto *titleLine = new QHBoxLayout;
    titleLine->setContentsMargins(0, 0, 0, 0);
    titleLine->setSpacing(8);
    titleLine->addWidget(Ui::label(
        QStringLiteral("AI 正在生成你的数字人口播"), 16, QFont::DemiBold,
        Theme::Text1, top));
    titleLine->addWidget(new Chip(QStringLiteral("数字人生成中"), Chip::Run,
                                  top));
    titleLine->addWidget(DigitalUi::monoLabel(
        draftRootDir().trimmed().isEmpty()
            ? QStringLiteral("%1 · 成片").arg(m_project.ratio)
            : QStringLiteral("%1 · 成片 + 剪映草稿").arg(m_project.ratio),
        10, Theme::Text3, top));
    titleLine->addStretch(1);
    titleTexts->addLayout(titleLine);
    auto *metaLine = new QHBoxLayout;
    metaLine->setContentsMargins(0, 0, 0, 0);
    metaLine->setSpacing(8);
    m_processingProjectLabel = Ui::label(
        QStringLiteral("%1 · 数字人口播").arg(projectLabel), 10, QFont::Normal,
        Theme::Text2, top);
    metaLine->addWidget(m_processingProjectLabel);
    auto addMeta = [&](const QString &text) {
        metaLine->addWidget(Ui::label(QStringLiteral("·"), 10, QFont::Normal,
                                       Theme::BorderStrong, top));
        metaLine->addWidget(Ui::label(text, 10, QFont::Normal, Theme::Text3,
                                       top));
    };
    addMeta(QStringLiteral("形象：%1").arg(m_project.avatar.name));
    addMeta(QStringLiteral("音色：%1%2")
                .arg(voice.name,
                     qFuzzyCompare(
                         DigitalData::clampVoiceSpeed(m_project.voiceSpeed), 1.0)
                         ? QString()
                         : QStringLiteral(" · %1 语速")
                               .arg(DigitalData::voiceSpeedLabel(
                                   m_project.voiceSpeed))));
    addMeta(QStringLiteral("模板：%1").arg(tmpl.name));
    m_processingMeta = Ui::label(QStringLiteral("已用时 00:00"), 10,
                                  QFont::Normal, Theme::Text3, top);
    metaLine->addWidget(Ui::label(QStringLiteral("·"), 10, QFont::Normal,
                                   Theme::BorderStrong, top));
    metaLine->addWidget(m_processingMeta);
    m_etaLabel = Ui::label(QStringLiteral("预计还需 18 秒"), 10, QFont::Normal,
                           Theme::Text3, top);
    metaLine->addWidget(Ui::label(QStringLiteral("·"), 10, QFont::Normal,
                                   Theme::BorderStrong, top));
    metaLine->addWidget(m_etaLabel);
    metaLine->addStretch(1);
    titleTexts->addLayout(metaLine);
    titleLayout->addLayout(titleTexts, 1);

    auto *progressHost = new QWidget(top);
    auto *progressLayout = new QHBoxLayout(progressHost);
    progressLayout->setContentsMargins(0, 0, 0, 0);
    progressLayout->setSpacing(12);
    auto *percentBox = new QVBoxLayout;
    percentBox->setContentsMargins(0, 0, 0, 0);
    percentBox->setSpacing(2);
    m_progressLabel = Ui::richLabel(QString(), 23, Theme::Primary, progressHost);
    m_progressLabel->setAlignment(Qt::AlignRight);
    percentBox->addWidget(m_progressLabel);
    auto *percentLabel = Ui::label(QStringLiteral("总进度"), 9, QFont::Normal,
                                    Theme::Text3, progressHost);
    percentLabel->setAlignment(Qt::AlignRight);
    percentBox->addWidget(percentLabel);
    progressLayout->addLayout(percentBox);
    m_backgroundButton = new Button(QStringLiteral("后台运行"), Button::Default,
                                    progressHost);
    connect(m_backgroundButton, &QAbstractButton::clicked, this, [this] {
        emit toastRequested(
            QStringLiteral("已转后台运行，完成后自动下载并通知你"));
        emit navigateRequested(QStringLiteral("dash"));
    });
    progressLayout->addWidget(m_backgroundButton, 0, Qt::AlignVCenter);
    titleLayout->addWidget(progressHost, 0, Qt::AlignTop);
    topLayout->addWidget(titleRow);
    topLayout->addSpacing(12);

    auto *stages = new QWidget(top);
    auto *stagesLayout = new QHBoxLayout(stages);
    stagesLayout->setContentsMargins(0, 0, 0, 0);
    stagesLayout->setSpacing(8);
    for (int index = 0; index < 4; ++index) {
        auto *card = new Studio::StageSummaryCard(stages);
        m_stageCards.append(card);
        stagesLayout->addWidget(card, 1);
    }
    topLayout->addWidget(stages);
    root->addWidget(top);
    root->addWidget(Ui::separator(false, m_processingScreen));

    auto *body = new QWidget(m_processingScreen);
    auto *bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(22, 12, 22, 12);
    bodyLayout->setSpacing(14);

    auto *left = new QWidget(body);
    left->setFixedWidth(360);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(8);
    auto *stageHost = new ProcessingStagePanel(left);
    auto *stageLayout = new QHBoxLayout(stageHost);
    stageLayout->setContentsMargins(12, 12, 12, 12);
    stageLayout->setAlignment(Qt::AlignCenter);
    const bool portrait = m_project.ratio == QLatin1String("9:16");
    const int previewHeight = portrait ? 388 : 212;
    const int previewWidth = portrait ? qRound(previewHeight * 9.0 / 16.0)
                                      : qRound(previewHeight * 16.0 / 9.0);
    m_processingPoster = new Studio::DigitalPosterWidget(stageHost);
    m_processingPoster->setFixedSize(previewWidth, previewHeight);
    Studio::DigitalPosterSpec spec;
    spec.templateId = m_project.templateId;
    spec.look = m_project.avatar.look;
    spec.title = tmpl.headline;
    spec.caption = QStringLiteral("AI 正在拆解文案与语音节奏…");
    spec.avatarName = m_project.avatar.name;
    spec.voiceName = QStringLiteral("%1 · %2").arg(voice.name, voice.label);
    spec.ratio = m_project.ratio;
    spec.timecode = QStringLiteral("00:00");
    spec.progress = 0;
    m_processingPoster->setSpec(spec);
    stageLayout->addWidget(m_processingPoster, 0, Qt::AlignCenter);
    stageHost->setMinimumHeight(previewHeight + 24);
    leftLayout->addWidget(stageHost, 1);

    auto *infoRow = new QWidget(left);
    auto *infoLayout = new QHBoxLayout(infoRow);
    infoLayout->setContentsMargins(0, 0, 0, 0);
    infoLayout->setSpacing(8);

    auto *voiceContent = new QWidget;
    auto *voiceContentLayout = new QVBoxLayout(voiceContent);
    voiceContentLayout->setContentsMargins(0, 0, 0, 0);
    voiceContentLayout->setSpacing(3);
    auto *voiceTop = new QHBoxLayout;
    voiceTop->setContentsMargins(0, 0, 0, 0);
    voiceTop->addStretch(1);
    m_voiceProgressLabel = DigitalUi::monoLabel(QStringLiteral("0%"), 8,
                                                 Theme::Text2, voiceContent);
    voiceTop->addWidget(m_voiceProgressLabel);
    voiceContentLayout->addLayout(voiceTop);
    auto *voiceWaveRow = new QHBoxLayout;
    voiceWaveRow->setContentsMargins(0, 0, 0, 0);
    voiceWaveRow->setSpacing(5);
    m_voiceWave = new Studio::Waveform(voiceContent);
    m_voiceWave->setBars(14);
    m_voiceWave->setFixedHeight(14);
    m_voiceWave->setColor(voice.accent);
    voiceWaveRow->addWidget(m_voiceWave, 1);
    voiceWaveRow->addWidget(Ui::label(
        QStringLiteral("%1%2").arg(
            voice.label,
            qFuzzyCompare(DigitalData::clampVoiceSpeed(m_project.voiceSpeed),
                          1.0)
                ? QString()
                : QStringLiteral(" · %1")
                      .arg(DigitalData::voiceSpeedLabel(
                          m_project.voiceSpeed))),
        8, QFont::Normal, Theme::Text3, voiceContent));
    voiceContentLayout->addLayout(voiceWaveRow);
    infoLayout->addWidget(DigitalUi::infoPanel(
                              QStringLiteral("合成语音"), Icons::Glyph::Mic,
                              voiceContent, infoRow),
                          1);

    auto *mouthContent = new QWidget;
    auto *mouthContentLayout = new QVBoxLayout(mouthContent);
    mouthContentLayout->setContentsMargins(0, 0, 0, 0);
    mouthContentLayout->setSpacing(3);
    auto *mouthTop = new QHBoxLayout;
    mouthTop->setContentsMargins(0, 0, 0, 0);
    mouthTop->addStretch(1);
    m_mouthProgressLabel = DigitalUi::monoLabel(QStringLiteral("0%"), 8,
                                                 Theme::Text2, mouthContent);
    mouthTop->addWidget(m_mouthProgressLabel);
    mouthContentLayout->addLayout(mouthTop);
    auto *mouthRow = new QHBoxLayout;
    mouthRow->setContentsMargins(0, 0, 0, 0);
    mouthRow->setSpacing(5);
    m_mouthWave = new Studio::Waveform(mouthContent);
    m_mouthWave->setBars(5);
    m_mouthWave->setFixedSize(42, 20);
    m_mouthWave->setColor(Theme::alpha(Theme::Ai, 0.7));
    mouthRow->addWidget(m_mouthWave, 0, Qt::AlignVCenter);
    auto *mouthHint = new ElidedLabel(
        QStringLiteral("逐帧对齐口型与语音"), mouthContent);
    mouthHint->setPixelSize(8);
    mouthHint->setTextColor(Theme::Text3);
    mouthRow->addWidget(mouthHint, 1);
    mouthContentLayout->addLayout(mouthRow);
    infoLayout->addWidget(DigitalUi::infoPanel(
                              QStringLiteral("口型同步"), Icons::Glyph::FaceScan,
                              mouthContent, infoRow),
                          1);
    leftLayout->addWidget(infoRow);

    auto *sourceRow = new QWidget(left);
    sourceRow->setObjectName(QStringLiteral("digitalProcessingSource"));
    sourceRow->setStyleSheet(
        QStringLiteral("#digitalProcessingSource { background:%1;"
                       " border:1px solid %2; border-radius:7px; }")
            .arg(Theme::Surface1.name(), Theme::Border.name()));
    auto *sourceLayout = new QHBoxLayout(sourceRow);
    sourceLayout->setContentsMargins(10, 7, 10, 7);
    sourceLayout->setSpacing(8);
    auto *wave = new Studio::Waveform(sourceRow);
    wave->setBars(18);
    wave->setColor(voice.accent);
    wave->setAnimated(true);
    wave->setFixedWidth(64);
    sourceLayout->addWidget(wave, 0, Qt::AlignVCenter);
    auto *sourceLabel = new ElidedLabel(
        QStringLiteral("%1 · 视频形象").arg(m_project.avatar.name), sourceRow);
    sourceLabel->setPixelSize(9);
    sourceLabel->setTextColor(Theme::Text3);
    sourceLayout->addWidget(sourceLabel, 1);
    m_processingSourceMeta = DigitalUi::monoLabel(QString(), 8, Theme::Text3,
                                                   sourceRow);
    sourceLayout->addWidget(m_processingSourceMeta, 0);
    leftLayout->addWidget(sourceRow);
    bodyLayout->addWidget(left);

    auto *logPanel = new QWidget(body);
    logPanel->setObjectName(QStringLiteral("digitalLogPanel"));
    logPanel->setStyleSheet(
        QStringLiteral("#digitalLogPanel { background:%1; border:1px solid %2;"
                       " border-radius:10px; }")
            .arg(Theme::Surface1.name(), Theme::Border.name()));
    auto *logLayout = new QVBoxLayout(logPanel);
    logLayout->setContentsMargins(0, 0, 0, 0);
    logLayout->setSpacing(0);
    auto *logHeader = new QWidget(logPanel);
    auto *logHeaderLayout = new QHBoxLayout(logHeader);
    logHeaderLayout->setContentsMargins(14, 10, 14, 10);
    logHeaderLayout->setSpacing(8);
    logHeaderLayout->addWidget(
        DigitalUi::iconCircle(Icons::Glyph::Sparkle, 20, Theme::Primary,
                              Theme::alpha(Theme::Primary, 0.14),
                              Theme::alpha(Theme::Primary, 0.35), logHeader),
        0, Qt::AlignVCenter);
    auto *logTitles = new QVBoxLayout;
    logTitles->setContentsMargins(0, 0, 0, 0);
    logTitles->setSpacing(1);
    m_logStageTitle = Ui::label(QStringLiteral("实时过程 · 解析文案"), 11,
                                QFont::Medium, Theme::Text1, logHeader);
    m_logStageDetail = new ElidedLabel(QStringLiteral("正在准备…"), logHeader);
    m_logStageDetail->setPixelSize(9);
    m_logStageDetail->setTextColor(Theme::Text3);
    logTitles->addWidget(m_logStageTitle);
    logTitles->addWidget(m_logStageDetail);
    logHeaderLayout->addLayout(logTitles, 1);
    auto *logCounts = new QHBoxLayout;
    logCounts->setContentsMargins(0, 0, 0, 0);
    logCounts->setSpacing(10);
    m_logElapsedLabel = DigitalUi::monoLabel(QStringLiteral("00:00"), 9,
                                              Theme::Text3, logHeader);
    logCounts->addWidget(m_logElapsedLabel);
    m_logStepsLabel = DigitalUi::monoLabel(QStringLiteral("0/4 步"), 9,
                                            Theme::Text3, logHeader);
    logCounts->addWidget(m_logStepsLabel);
    logHeaderLayout->addLayout(logCounts);
    logLayout->addWidget(logHeader);
    logLayout->addWidget(Ui::separator(false, logPanel));

    auto *logProgressHost = new QWidget(logPanel);
    auto *logProgressLayout = new QVBoxLayout(logProgressHost);
    logProgressLayout->setContentsMargins(14, 8, 14, 8);
    logProgressLayout->setSpacing(4);
    auto *logProgressTop = new QHBoxLayout;
    logProgressTop->setContentsMargins(0, 0, 0, 0);
    m_logStageName = Ui::label(QStringLiteral("解析文案"), 10, QFont::Normal,
                               Theme::Text2, logProgressHost);
    logProgressTop->addWidget(m_logStageName);
    logProgressTop->addStretch(1);
    m_logStageProgress = DigitalUi::monoLabel(QStringLiteral("0%"), 9,
                                               Theme::Primary,
                                               logProgressHost);
    logProgressTop->addWidget(m_logStageProgress);
    logProgressLayout->addLayout(logProgressTop);
    m_logStageBar = new ProgressBar(logProgressHost);
    m_logStageBar->setBarColor(Theme::Primary);
    m_logStageBar->setValue(0);
    m_logStageBar->setFixedHeight(4);
    logProgressLayout->addWidget(m_logStageBar);
    logLayout->addWidget(logProgressHost);
    logLayout->addWidget(Ui::separator(false, logPanel));

    m_logContent = new QWidget;
    m_logLayout = new QVBoxLayout(m_logContent);
    m_logLayout->setContentsMargins(14, 8, 14, 8);
    m_logLayout->setSpacing(2);
    m_logLayout->setAlignment(Qt::AlignTop);
    m_logScroll = makeLogScroll(m_logContent, logPanel);
    logLayout->addWidget(m_logScroll, 1);
    logLayout->addWidget(Ui::separator(false, logPanel));
    auto *logFooter = new QWidget(logPanel);
    auto *logFooterLayout = new QHBoxLayout(logFooter);
    logFooterLayout->setContentsMargins(14, 5, 14, 5);
    logFooterLayout->setSpacing(8);
    auto *statusRow = new QHBoxLayout;
    statusRow->setContentsMargins(0, 0, 0, 0);
    statusRow->setSpacing(5);
    statusRow->addWidget(Studio::iconLabel(Icons::Glyph::Clock, 9,
                                            Theme::Text3, logFooter));
    statusRow->addWidget(Ui::label(
        QStringLiteral("可切到其他页面，完成后自动下载"), 8, QFont::Normal,
        Theme::Text3, logFooter));
    logFooterLayout->addLayout(statusRow);
    logFooterLayout->addStretch(1);
    m_logFooter = DigitalUi::monoLabel(QStringLiteral("字幕 0 · 口型 0%"), 8,
                                        Theme::Text3, logFooter);
    logFooterLayout->addWidget(m_logFooter);
    logLayout->addWidget(logFooter);
    bodyLayout->addWidget(logPanel, 1);
    root->addWidget(body, 1);
}

void DigitalPage::updateProcessing()
{
    if (!m_hasRun && m_run.runId == 0) {
        return;
    }
    const DigitalTemplate tmpl = getTemplate(m_project.templateId);
    const DigitalVoice voice = getVoice(m_project.voiceId,
                                        m_project.clonedVoices);
    const int percent = m_run.done
        ? 100
        : qMin(99, static_cast<int>(std::floor(m_run.progress)));
    if (m_progressLabel) {
        m_progressLabel->setText(
            QStringLiteral("<span style=\"font-size:23px;font-weight:650;"
                           "color:%1;\">%2</span><span style=\"font-size:10px;"
                           "font-weight:400;color:%3;\">%</span>")
                .arg(Theme::Primary.name())
                .arg(percent)
                .arg(Theme::Text3.name()));
    }
    if (m_processingMeta) {
        m_processingMeta->setText(
            QStringLiteral("已用时 %1")
                .arg(StudioData::formatElapsed(m_run.elapsedMs)));
    }
    if (m_etaLabel) {
        m_etaLabel->setText(
            m_run.done
                ? QStringLiteral("全部步骤已完成")
                : QStringLiteral("预计还需 %1")
                      .arg(StudioData::formatEta(m_run.etaSeconds)));
        m_etaLabel->setStyleSheet(
            QStringLiteral("color:%1;background:transparent;")
                .arg((m_run.done ? Theme::Success : Theme::Text3).name()));
    }
    if (m_backgroundButton) {
        m_backgroundButton->setEnabled(!m_run.done);
    }

    const QVector<Icons::Glyph> glyphs = {
        Icons::Glyph::Doc, Icons::Glyph::Mic, Icons::Glyph::FaceScan,
        Icons::Glyph::Film};
    const QStringList statusTexts = {QStringLiteral("等待"),
                                     QStringLiteral("进行中"),
                                     QStringLiteral("完成")};
    for (int index = 0;
         index < m_stageCards.size() && index < m_run.stages.size(); ++index) {
        const StageState &stage = m_run.stages.at(index);
        const int status = stage.status == StudioData::StageStatus::Done
            ? 2
            : (stage.status == StudioData::StageStatus::Running ? 1 : 0);
        m_stageCards.at(index)->setData(
            index + 1, glyphs.value(index, Icons::Glyph::Sparkle), stage.label,
            status, statusTexts.value(status), stage.detail,
            qRound(stage.progress),
            stage.status == StudioData::StageStatus::Running);
    }

    if (m_processingPoster) {
        Studio::DigitalPosterSpec spec = m_processingPoster->spec();
        spec.caption = m_run.previewCaption;
        spec.highlight.clear();
        for (const QString &keyword : m_run.previewKeywords) {
            if (m_run.previewCaption.contains(keyword)) {
                spec.highlight = keyword;
                break;
            }
        }
        spec.voiceName =
            QStringLiteral("%1 · %2").arg(voice.name, voice.label);
        spec.timecode = StudioData::formatElapsed(m_run.elapsedMs);
        spec.progress = qRound(m_run.progress);
        m_processingPoster->setSpec(spec);
    }
    double voiceProgress = m_run.voiceProgress;
    if (voiceProgress <= 0.0) {
        for (const StageState &stage : m_run.stages) {
            if (stage.key == Stage::Voice) {
                voiceProgress = stage.status == StudioData::StageStatus::Done
                    ? 100.0
                    : stage.progress;
                break;
            }
        }
    }
    if (m_voiceProgressLabel) {
        m_voiceProgressLabel->setText(
            QStringLiteral("%1%").arg(qRound(voiceProgress)));
    }
    if (m_voiceWave) {
        m_voiceWave->setProgress(qRound(voiceProgress));
        m_voiceWave->setAnimated(m_run.stage == Stage::Voice);
    }
    if (m_mouthProgressLabel) {
        m_mouthProgressLabel->setText(
            QStringLiteral("%1%").arg(qRound(m_run.mouthSyncProgress)));
    }
    if (m_mouthWave) {
        m_mouthWave->setProgress(qRound(m_run.mouthSyncProgress));
        m_mouthWave->setAnimated(m_run.stage == Stage::Drive);
    }
    if (m_processingSourceMeta) {
        const StudioData::MixcutScriptStats stats =
            StudioData::mixcutScriptStats(m_project.script);
        if (m_run.stage == Stage::Render) {
            m_processingSourceMeta->setText(
                QStringLiteral("%1/%2 帧")
                    .arg(StudioData::formatNumber(m_run.renderedFrames),
                         StudioData::formatNumber(m_run.totalFrames)));
        } else if (m_run.stage == Stage::Drive) {
            m_processingSourceMeta->setText(QStringLiteral("口型驱动中"));
        } else if (m_run.stage == Stage::Voice) {
            m_processingSourceMeta->setText(
                QStringLiteral("%1 句配音").arg(stats.sentences));
        } else {
            m_processingSourceMeta->setText(
                QStringLiteral("%1 字文案").arg(stats.chars));
        }
    }

    const StageState *current = nullptr;
    for (const StageState &stage : m_run.stages) {
        if (stage.key == m_run.stage) {
            current = &stage;
            break;
        }
    }
    if (!current && !m_run.stages.isEmpty()) {
        current = &m_run.stages.first();
    }
    if (current) {
        if (m_logStageTitle) {
            m_logStageTitle->setText(
                QStringLiteral("实时过程 · %1").arg(current->label));
        }
        if (m_logStageDetail) {
            m_logStageDetail->setText(current->detail);
        }
        if (m_logStageName) {
            m_logStageName->setText(current->label);
        }
        if (m_logStageProgress) {
            m_logStageProgress->setText(
                QStringLiteral("%1%").arg(qFloor(current->progress)));
        }
        if (m_logStageBar) {
            m_logStageBar->setValue(qRound(current->progress));
        }
    }
    if (m_logElapsedLabel) {
        m_logElapsedLabel->setText(StudioData::formatElapsed(m_run.elapsedMs));
    }
    if (m_logStepsLabel) {
        int doneCount = 0;
        for (const StageState &stage : m_run.stages) {
            if (stage.status == StudioData::StageStatus::Done) {
                ++doneCount;
            }
        }
        m_logStepsLabel->setText(QStringLiteral("%1/%2 步")
                                     .arg(doneCount)
                                     .arg(m_run.stages.size()));
    }
    if (m_logFooter) {
        m_logFooter->setText(
            QStringLiteral("字幕 %1 · 口型 %2%")
                .arg(m_run.subtitleCount)
                .arg(qFloor(m_run.mouthSyncProgress)));
    }

    const QString lastLogId =
        m_run.logs.isEmpty() ? QString() : m_run.logs.last().id;
    if (m_logLayout
        && (m_run.logs.size() != m_logCount || lastLogId != m_lastLogId)) {
        m_logCount = m_run.logs.size();
        m_lastLogId = lastLogId;
        Studio::clearLayout(m_logLayout);
        if (m_run.logs.isEmpty()) {
            auto *row = new QWidget;
            auto *rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(0, 6, 0, 6);
            rowLayout->setSpacing(6);
            rowLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 9,
                                                    Theme::Ai, row));
            rowLayout->addWidget(Ui::label(
                QStringLiteral("正在连接 AI 服务，准备开始…"), 10, QFont::Normal,
                Theme::Text3, row));
            rowLayout->addStretch(1);
            m_logLayout->addWidget(row);
        } else {
            QString lastStage;
            for (const LogEntry &log : m_run.logs) {
                const QString stageLabel = [&] {
                    for (const StageState &stage : m_run.stages) {
                        if (stage.key == log.stage) {
                            return stage.label;
                        }
                    }
                    return QString();
                }();
                if (stageLabel != lastStage) {
                    lastStage = stageLabel;
                    auto *sep = new QWidget;
                    auto *sepLayout = new QHBoxLayout(sep);
                    sepLayout->setContentsMargins(0, 6, 0, 2);
                    sepLayout->setSpacing(6);
                    auto *line1 = new QWidget(sep);
                    line1->setFixedHeight(1);
                    line1->setStyleSheet(QStringLiteral("background:%1;")
                                             .arg(Theme::Border.name()));
                    line1->setSizePolicy(QSizePolicy::Expanding,
                                         QSizePolicy::Fixed);
                    sepLayout->addWidget(line1, 1);
                    sepLayout->addWidget(Ui::label(stageLabel, 8, QFont::Normal,
                                                    Theme::Text3, sep));
                    auto *line2 = new QWidget(sep);
                    line2->setFixedHeight(1);
                    line2->setStyleSheet(QStringLiteral("background:%1;")
                                             .arg(Theme::Border.name()));
                    line2->setSizePolicy(QSizePolicy::Expanding,
                                         QSizePolicy::Fixed);
                    sepLayout->addWidget(line2, 1);
                    m_logLayout->addWidget(sep);
                }
                auto *row = new QWidget;
                auto *rowLayout = new QHBoxLayout(row);
                rowLayout->setContentsMargins(6, 2, 6, 2);
                rowLayout->setSpacing(7);
                auto *dot = new QWidget(row);
                dot->setFixedSize(4, 4);
                QColor dotColor = Theme::BorderStrong;
                QColor textColor = Theme::Text3;
                if (log.tone == StudioData::Tone::Ai) {
                    dotColor = Theme::Ai;
                    textColor = Theme::Ai;
                } else if (log.tone == StudioData::Tone::Ok) {
                    dotColor = Theme::Success;
                    textColor = Theme::Success;
                } else if (log.tone == StudioData::Tone::Info) {
                    dotColor = Theme::Primary;
                    textColor = Theme::Text2;
                }
                dot->setStyleSheet(
                    QStringLiteral("background:%1;border-radius:2px;")
                        .arg(dotColor.name()));
                rowLayout->addWidget(dot, 0, Qt::AlignTop);
                auto *text = Ui::label(log.text, 9, QFont::Normal, textColor,
                                        row);
                text->setWordWrap(true);
                rowLayout->addWidget(text, 1);
                rowLayout->addWidget(
                    DigitalUi::monoLabel(
                        StudioData::formatElapsed(log.atMs), 8, Theme::Text3,
                        row),
                    0, Qt::AlignTop);
                m_logLayout->addWidget(row);
            }
        }
        m_logLayout->addStretch(1);
        QTimer::singleShot(0, this, [this] {
            if (m_logScroll && m_logScroll->verticalScrollBar()) {
                m_logScroll->verticalScrollBar()->setValue(
                    m_logScroll->verticalScrollBar()->maximum());
            }
        });
    }
}

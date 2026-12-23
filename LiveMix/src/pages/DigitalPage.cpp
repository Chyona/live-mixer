#include "DigitalPage.h"

#include "../services/TelemetryService.h"

#include "DigitalPageHelpers.h"

#include "../core/AppConfig.h"
#include "../digital/DigitalAvatarCache.h"
#include "../digital/DigitalAvatarDownloadTask.h"
#include "../ui/Controls.h"
#include "../ui/DigitalPosters.h"
#include "../ui/Icons.h"
#include "../ui/StudioWidgets.h"
#include "../ui/WindowChrome.h"

#include <QAudioOutput>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMediaPlayer>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

using namespace DigitalData;

DigitalPage::DigitalPage(ConfigStore *config, QWidget *parent)
    : QWidget(parent)
    , m_config(config)
{
    m_project = defaultProject();
    loadHistory();
    loadClonedVoices();
    loadMyAvatars();

    m_scriptTimer = new QTimer(this);
    m_scriptTimer->setInterval(60);
    connect(m_scriptTimer, &QTimer::timeout, this, &DigitalPage::tickScript);

    m_playTimer = new QTimer(this);
    m_playTimer->setInterval(100);
    connect(m_playTimer, &QTimer::timeout, this, &DigitalPage::updatePlayback);

    m_clockTimer = new QTimer(this);
    m_clockTimer->setInterval(10 * 1000);
    connect(m_clockTimer, &QTimer::timeout, this,
            &DigitalPage::updateGenerationClock);
    m_clockTimer->start();

    m_samplePlayer = new QMediaPlayer(this);
    m_sampleAudio = new QAudioOutput(this);
    m_sampleAudio->setVolume(0.78);
    m_samplePlayer->setAudioOutput(m_sampleAudio);
    connect(m_samplePlayer, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus status) {
                if (status == QMediaPlayer::EndOfMedia
                    || status == QMediaPlayer::InvalidMedia) {
                    stopVoiceSample();
                }
            });
    connect(m_samplePlayer, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error error, const QString &errorText) {
                Telemetry::reportRuntimeError(
                    QStringLiteral("playback"), QStringLiteral("音色示例播放失败"),
                    QStringLiteral("voiceId=%1; errorCode=%2; error=%3")
                        .arg(m_sampleVoiceId)
                        .arg(static_cast<int>(error))
                        .arg(errorText),
                    m_sampleVoiceId, QStringLiteral("sample"));
                stopVoiceSample();
            });

    buildUi();
}

DigitalPage::~DigitalPage()
{
    stopPipeline();
    stopScriptTask();
    stopAvatarDownload();
    if (m_scriptTimer) {
        m_scriptTimer->stop();
    }
    if (m_playTimer) {
        m_playTimer->stop();
    }
    if (m_samplePlayer) {
        m_samplePlayer->stop();
    }
}

void DigitalPage::hideEvent(QHideEvent *event)
{
    // 切到其他页面时停止成片播放与音色试听，避免后台继续出声。
    stopVoiceSample();
    if (m_playing || m_resultPlayer) {
        resetPlayback();
    }
    QWidget::hideEvent(event);
}

void DigitalPage::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_stack = new QStackedWidget(this);
    m_stack->setStyleSheet(
        QStringLiteral("QStackedWidget { background: transparent; }"));
    root->addWidget(m_stack);

    // 首页：固定页头 + 可滚动的入口与最近记录。
    m_hubScreen = new QWidget(m_stack);
    auto *hubRoot = new QVBoxLayout(m_hubScreen);
    hubRoot->setContentsMargins(0, 0, 0, 0);
    hubRoot->setSpacing(0);
    auto *hubHeaderHost = new QWidget(m_hubScreen);
    auto *hubHeaderLayout = new QVBoxLayout(hubHeaderHost);
    hubHeaderLayout->setContentsMargins(22, 18, 22, 0);
    hubHeaderLayout->setSpacing(0);
    auto *hubHeader = new PageHeader(
        QStringLiteral("数字人口播"),
        QStringLiteral("上传正脸视频生成并保存为「我的形象」，选择或克隆声音存为"
                       "「我的声音」；AI 写好口播稿后一键生成口型同步的成片。"),
        hubHeaderHost);
    hubHeader->setTitleMeta(new Chip(QStringLiteral("新功能"), Chip::Ai,
                                     hubHeader));
    auto *hubStart = new Button(QStringLiteral("开始创作"), Button::Primary,
                                hubHeader);
    hubStart->setLeadingGlyph(Icons::Glyph::Sparkle);
    connect(hubStart, &QAbstractButton::clicked, this, [this] { startProject(); });
    hubHeader->addAction(hubStart);
    hubHeaderLayout->addWidget(hubHeader);
    hubRoot->addWidget(hubHeaderHost);

    m_hubContent = new QWidget;
    m_hubLayout = new QVBoxLayout(m_hubContent);
    m_hubLayout->setContentsMargins(22, 0, 22, 24);
    m_hubLayout->setSpacing(0);
    m_hubLayout->setAlignment(Qt::AlignTop);
    m_hubScroll = new QScrollArea(m_hubScreen);
    m_hubScroll->setFrameShape(QFrame::NoFrame);
    m_hubScroll->setWidgetResizable(true);
    m_hubScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_hubScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_hubScroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background: transparent; border: none; }"
        "QScrollArea > QWidget > QWidget { background: transparent; }"));
    m_hubScroll->viewport()->setAutoFillBackground(false);
    m_hubScroll->setWidget(m_hubContent);
    hubRoot->addWidget(m_hubScroll, 1);
    m_stack->addWidget(m_hubScreen);

    m_studioScreen = new QWidget(m_stack);
    m_stack->addWidget(m_studioScreen);
    m_processingScreen = new QWidget(m_stack);
    m_stack->addWidget(m_processingScreen);
    m_resultScreen = new QWidget(m_stack);
    m_stack->addWidget(m_resultScreen);

    rebuildHub();
}

void DigitalPage::rememberHubScroll()
{
    if (m_hubScroll && m_hubScroll->verticalScrollBar()
        && m_screen == Screen::Hub) {
        m_hubScrollTop = m_hubScroll->verticalScrollBar()->value();
    }
}

void DigitalPage::showHub()
{
    if (m_screen == Screen::Result) {
        resetPlayback();
    }
    rememberHubScroll();
    m_screen = Screen::Hub;
    rebuildHub();
    m_stack->setCurrentWidget(m_hubScreen);
    QTimer::singleShot(0, this, [this] {
        if (m_hubScroll && m_hubScroll->verticalScrollBar()) {
            m_hubScroll->verticalScrollBar()->setValue(m_hubScrollTop);
        }
    });
}

void DigitalPage::showStudio()
{
    if (m_screen == Screen::Hub) {
        rememberHubScroll();
    }
    if (m_screen == Screen::Result) {
        resetPlayback();
    }
    m_screen = Screen::Studio;
    rebuildStudio();
    m_stack->setCurrentWidget(m_studioScreen);
}

void DigitalPage::showProcessing()
{
    if (m_screen == Screen::Result) {
        resetPlayback();
    }
    m_screen = Screen::Processing;
    m_stack->setCurrentWidget(m_processingScreen);
}

void DigitalPage::showResult()
{
    if (m_screen == Screen::Hub) {
        rememberHubScroll();
    }
    m_screen = Screen::Result;
    rebuildResult();
    m_stack->setCurrentWidget(m_resultScreen);
}

bool DigitalPage::isRunning() const
{
    return m_pipelineRunning;
}

QString DigitalPage::historyFilePath() const
{
    QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.livemix");
    }
    return QDir(dir).filePath(QStringLiteral("digital_history.json"));
}

void DigitalPage::loadHistory()
{
    m_persistedHistory.clear();
    QFile file(historyFilePath());
    if (file.exists() && file.open(QIODevice::ReadOnly)) {
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        QJsonArray results;
        if (document.isArray()) {
            results = document.array();
        } else if (document.isObject()) {
            results =
                document.object().value(QStringLiteral("results")).toArray();
        }
        for (const QJsonValue &value : results) {
            DigitalResult result = resultFromJson(value.toObject());
            // 旧版本按设计稿模拟生成的历史没有本地成片，回看时无法播放，
            // 不再混入真实记录列表。
            if (!result.id.isEmpty()
                && !result.filePath.trimmed().isEmpty()) {
                m_persistedHistory.append(result);
            }
        }
    }
    m_history = m_persistedHistory;
}

void DigitalPage::saveHistory()
{
    while (m_persistedHistory.size() > 30) {
        m_persistedHistory.removeLast();
    }
    const QString path = historyFilePath();
    const QString dir = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(dir)) {
        qWarning() << "Failed to create digital history directory:" << dir;
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("创建数字人历史目录失败"),
            QStringLiteral("path=%1").arg(dir),
            QString(), QStringLiteral("save_history"));
        return;
    }
    QJsonArray results;
    for (const DigitalResult &result : m_persistedHistory) {
        results.append(resultToJson(result));
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("results"), results);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "Failed to open digital history file:" << path << file.errorString();
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("保存数字人历史失败"),
            QStringLiteral("path=%1; error=%2").arg(path, file.errorString()),
            QString(), QStringLiteral("save_history"));
        return;
    }
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(data) != data.size() || !file.commit()) {
        qWarning() << "Failed to commit digital history file:" << path << file.errorString();
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("保存数字人历史失败"),
            QStringLiteral("path=%1; error=%2").arg(path, file.errorString()),
            QString(), QStringLiteral("save_history"));
    }
}

QString DigitalPage::draftRootDir() const
{
    const AppConfig config =
        m_config ? m_config->config() : ConfigStore::defaults();
    return config.storage.draftDir.trimmed();
}

QString DigitalPage::voicesFilePath() const
{
    QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.livemix");
    }
    return QDir(dir).filePath(QStringLiteral("digital_voices.json"));
}

QString DigitalPage::avatarsFilePath() const
{
    QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.livemix");
    }
    return QDir(dir).filePath(QStringLiteral("digital_avatars.json"));
}

void DigitalPage::loadMyAvatars()
{
    m_myAvatars.clear();
    QFile file(avatarsFilePath());
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    QJsonArray array;
    if (document.isArray()) {
        array = document.array();
    } else if (document.isObject()) {
        array = document.object().value(QStringLiteral("avatars")).toArray();
    }
    for (const QJsonValue &value : array) {
        const QJsonObject object = value.toObject();
        DigitalAvatar avatar;
        avatar.id = object.value(QStringLiteral("id")).toString();
        avatar.name = object.value(QStringLiteral("name")).toString();
        avatar.gender = object.value(QStringLiteral("gender")).toString();
        avatar.preset = false;
        avatar.look = avatarLookFromKey(
            object.value(QStringLiteral("look")).toString());
        const QString accent = object.value(QStringLiteral("accent")).toString();
        if (!accent.isEmpty()) {
            avatar.accent = QColor(accent);
        }
        avatar.resolution = object.value(QStringLiteral("resolution")).toString();
        avatar.size = object.value(QStringLiteral("size")).toString();
        avatar.duration = object.value(QStringLiteral("duration")).toString();
        avatar.sample = false;
        avatar.filePath = object.value(QStringLiteral("filePath")).toString();
        avatar.thumbnailPath =
            object.value(QStringLiteral("thumbnailPath")).toString();
        if (avatar.id.isEmpty() || avatar.name.isEmpty()
            || avatar.filePath.isEmpty()) {
            continue;
        }
        m_myAvatars.append(avatar);
    }
}

void DigitalPage::saveMyAvatars()
{
    const QString path = avatarsFilePath();
    const QString dir = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(dir)) {
        qWarning() << "Failed to create digital avatar directory:" << dir;
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("创建数字人形象目录失败"),
            QStringLiteral("path=%1").arg(dir), QString(),
            QStringLiteral("save_avatars"));
        return;
    }
    QJsonArray array;
    for (const DigitalAvatar &avatar : m_myAvatars) {
        QJsonObject object;
        object.insert(QStringLiteral("id"), avatar.id);
        object.insert(QStringLiteral("name"), avatar.name);
        object.insert(QStringLiteral("gender"), avatar.gender);
        object.insert(QStringLiteral("look"), avatarLookKey(avatar.look));
        object.insert(QStringLiteral("accent"),
                      avatar.accent.name(QColor::HexArgb));
        object.insert(QStringLiteral("resolution"), avatar.resolution);
        object.insert(QStringLiteral("size"), avatar.size);
        object.insert(QStringLiteral("duration"), avatar.duration);
        object.insert(QStringLiteral("filePath"), avatar.filePath);
        object.insert(QStringLiteral("thumbnailPath"), avatar.thumbnailPath);
        array.append(object);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("avatars"), array);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "Failed to open digital avatars file:" << path << file.errorString();
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("保存数字人形象失败"),
            QStringLiteral("path=%1; error=%2").arg(path, file.errorString()),
            QString(), QStringLiteral("save_avatars"));
        return;
    }
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(data) != data.size() || !file.commit()) {
        qWarning() << "Failed to commit digital avatars file:" << path << file.errorString();
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("保存数字人形象失败"),
            QStringLiteral("path=%1; error=%2").arg(path, file.errorString()),
            QString(), QStringLiteral("save_avatars"));
    }
}

void DigitalPage::loadClonedVoices()
{
    QVector<DigitalVoice> voices;
    QString selectedVoiceId;
    QFile file(voicesFilePath());
    if (file.exists() && file.open(QIODevice::ReadOnly)) {
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        QJsonArray array;
        if (document.isArray()) {
            array = document.array();
        } else if (document.isObject()) {
            array = document.object().value(QStringLiteral("voices")).toArray();
            selectedVoiceId = document.object()
                                  .value(QStringLiteral("selectedVoiceId"))
                                  .toString();
        }
        for (const QJsonValue &value : array) {
            DigitalVoice voice = voiceFromJson(value.toObject());
            if (!voice.id.isEmpty() && !voice.cloneModel.isEmpty()) {
                voices.append(voice);
            }
        }
    }
    m_project.clonedVoices = voices;
    if (selectedVoiceId.isEmpty()) {
        return;
    }
    bool valid = false;
    for (const DigitalVoice &voice : voices) {
        if (voice.id == selectedVoiceId) {
            valid = true;
            break;
        }
    }
    if (!valid) {
        for (const DigitalVoice &voice : presetVoices()) {
            if (voice.id == selectedVoiceId) {
                valid = true;
                break;
            }
        }
    }
    if (valid) {
        m_project.voiceId = selectedVoiceId;
    }
}

void DigitalPage::saveClonedVoices()
{
    const QString path = voicesFilePath();
    const QString dir = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(dir)) {
        qWarning() << "Failed to create digital voices directory:" << dir;
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("创建克隆音色目录失败"),
            QStringLiteral("path=%1").arg(dir), QString(),
            QStringLiteral("save_voices"));
        return;
    }
    QJsonArray array;
    for (const DigitalVoice &voice : m_project.clonedVoices) {
        array.append(voiceToJson(voice));
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("selectedVoiceId"), m_project.voiceId);
    root.insert(QStringLiteral("voices"), array);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "Failed to open cloned voices file:" << path << file.errorString();
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("保存克隆音色失败"),
            QStringLiteral("path=%1; error=%2").arg(path, file.errorString()),
            QString(), QStringLiteral("save_voices"));
        return;
    }
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(data) != data.size() || !file.commit()) {
        qWarning() << "Failed to commit cloned voices file:" << path << file.errorString();
        Telemetry::reportRuntimeError(
            QStringLiteral("persistence"), QStringLiteral("保存克隆音色失败"),
            QStringLiteral("path=%1; error=%2").arg(path, file.errorString()),
            QString(), QStringLiteral("save_voices"));
    }
}

void DigitalPage::copyText(const QString &text, const QString &label)
{
    QGuiApplication::clipboard()->setText(text);
    emit toastRequested(QStringLiteral("已复制%1").arg(label));
}

void DigitalPage::updateGenerationClock()
{
    if (!m_resultGenerationLabel) {
        return;
    }
    const QString label = StudioData::formatGenerationTime(m_result.generatedAt);
    m_resultGenerationLabel->setText(label);
    m_resultGenerationLabel->setStyleSheet(
        QStringLiteral("color:%1; background:transparent;")
            .arg((label.startsWith(QStringLiteral("刚刚")) ? Theme::Success
                                                           : Theme::Text1)
                     .name()));
}

void DigitalPage::updateRunStatusBar()
{
    const int percent = m_run.done
        ? 100
        : qMin(99, static_cast<int>(std::floor(m_run.progress)));
    emit taskStatusChanged(
        QStringLiteral("数字人口播中 %1% · %2")
            .arg(percent)
            .arg(StudioData::formatElapsed(m_run.elapsedMs)),
        true);
}

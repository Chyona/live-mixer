#include "DigitalPage.h"

#include "DigitalPageHelpers.h"
#include "../services/TelemetryService.h"

#include "../digital/DigitalAvatarCache.h"
#include "../ui/Controls.h"
#include "../ui/DigitalPosters.h"
#include "../ui/Icons.h"
#include "../ui/StudioWidgets.h"
#include "../ui/WindowChrome.h"

#include <QApplication>
#include <QAudioOutput>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QGraphicsVideoItem>
#include <QGraphicsView>
#include <QGridLayout>
#include <QImage>
#include <QMediaPlayer>
#include <QRegularExpression>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

using namespace DigitalData;

namespace {

class ResultPreviewPanel : public QWidget
{
public:
    explicit ResultPreviewPanel(QWidget *parent = nullptr)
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
        QRadialGradient glow(rect.center().x(),
                             rect.top() + rect.height() * 0.08,
                             rect.width() * 0.85);
        glow.setColorAt(0, QColor(QStringLiteral("#1B2130")));
        glow.setColorAt(1, QColor(QStringLiteral("#0C0E14")));
        painter.fillRect(rect, glow);
        painter.setClipping(false);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::Border, 1.0));
        painter.drawRoundedRect(rect, 10, 10);
    }
};

QScrollArea *makeResultScroll(QWidget *content, QWidget *parent)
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

QToolButton *makeCenterPlay(QWidget *parent)
{
    auto *button = new QToolButton(parent);
    button->setFixedSize(48, 48);
    button->setCursor(Qt::PointingHandCursor);
    button->setIconSize(QSize(18, 18));
    button->setStyleSheet(
        QStringLiteral(
            "QToolButton { background:rgba(0,0,0,118);"
            " border:1px solid rgba(255,255,255,76); border-radius:24px; }"
            "QToolButton:hover { background:rgba(0,0,0,163); }"));
    button->setIcon(Icons::glyphIcon(Icons::Glyph::Play, Qt::white, 18, 2.2));
    return button;
}

QWidget *makeFileRow(Icons::Glyph glyph, const QString &name,
                     const QString &tag, const QString &description,
                     QWidget *right, QWidget *parent)
{
    auto *row = new QWidget(parent);
    row->setObjectName(QStringLiteral("digitalFileRow"));
    row->setStyleSheet(
        QStringLiteral("#digitalFileRow { background:%1; border:1px solid %2;"
                       " border-radius:8px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.45).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(10);
    layout->addWidget(DigitalUi::iconCircle(glyph, 32, Theme::Text2,
                                             Theme::Surface1, Theme::Border,
                                             row),
                      0, Qt::AlignVCenter);
    auto *texts = new QVBoxLayout;
    texts->setContentsMargins(0, 0, 0, 0);
    texts->setSpacing(2);
    auto *nameRow = new QHBoxLayout;
    nameRow->setContentsMargins(0, 0, 0, 0);
    nameRow->setSpacing(6);
    auto *nameLabel = new ElidedLabel(name, row);
    nameLabel->setPixelSize(11);
    nameLabel->setFontWeight(QFont::Medium);
    nameLabel->setTextColor(Theme::Text1);
    nameRow->addWidget(nameLabel, 1);
    nameRow->addWidget(Studio::tagLabel(tag, Theme::Text2, Theme::Surface3, 8,
                                         row));
    texts->addLayout(nameRow);
    auto *descriptionLabel = Ui::label(description, 9, QFont::Normal,
                                        Theme::Text3, row);
    texts->addWidget(descriptionLabel);
    layout->addLayout(texts, 1);
    if (right) {
        layout->addWidget(right, 0, Qt::AlignVCenter);
    }
    return row;
}

} // namespace

void DigitalPage::rebuildResult()
{
    resetPlayback();
    if (m_resultPlayer) {
        m_resultPlayer->stop();
        delete m_resultPlayer;
        m_resultPlayer = nullptr;
    }
    if (m_resultAudio) {
        delete m_resultAudio;
        m_resultAudio = nullptr;
    }
    m_resultVideoItem = nullptr;
    m_resultMediaStack = nullptr;
    m_resultHasVideo = false;
    m_resultSeeking = false;
    m_resultResumeAfterSeek = false;
    auto *root = qobject_cast<QVBoxLayout *>(m_resultScreen->layout());
    if (!root) {
        root = new QVBoxLayout(m_resultScreen);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);
    }
    Studio::clearLayout(root);
    m_resultPoster = nullptr;
    m_resultGenerationLabel = nullptr;
    m_resultPlayClock = nullptr;
    m_resultPlayButton = nullptr;
    m_resultPlayToggle = nullptr;
    m_resultCenterPlay = nullptr;
    m_resultPlayBar = nullptr;

    if (!m_hasResult) {
        auto *empty = new QWidget(m_resultScreen);
        auto *emptyLayout = new QVBoxLayout(empty);
        emptyLayout->setContentsMargins(40, 40, 40, 40);
        emptyLayout->setSpacing(10);
        emptyLayout->setAlignment(Qt::AlignCenter);
        emptyLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 20,
                                                  Theme::Ai, empty),
                               0, Qt::AlignHCenter);
        emptyLayout->addWidget(Ui::label(
            QStringLiteral("还没有可查看的数字人成片"), 15, QFont::Medium,
            Theme::Text1, empty), 0, Qt::AlignHCenter);
        auto *hint = Ui::label(
            QStringLiteral("从数字人口播首页开始一个项目，成片会自动下载，"
                           "并在这里预览、复制发布文案或打开剪映草稿。"),
            11, QFont::Normal, Theme::Text3, empty);
        hint->setWordWrap(true);
        hint->setAlignment(Qt::AlignCenter);
        hint->setMaximumWidth(380);
        emptyLayout->addWidget(hint, 0, Qt::AlignHCenter);
        auto *back = new Button(QStringLiteral("返回数字人口播"), Button::Primary,
                                empty);
        connect(back, &QAbstractButton::clicked, this, &DigitalPage::showHub);
        emptyLayout->addWidget(back, 0, Qt::AlignHCenter);
        root->addWidget(empty, 1);
        return;
    }

    m_playing = false;
    m_playProgress = 0.0;
    if (m_playTimer) {
        m_playTimer->stop();
    }

    const DigitalTemplate tmpl = getTemplate(m_result.templateId);
    const QString speedNote =
        qFuzzyCompare(clampVoiceSpeed(m_result.voiceSpeed), 1.0)
            ? QString()
            : QStringLiteral(" · 语速 %1")
                  .arg(voiceSpeedLabel(m_result.voiceSpeed));
    const QString voiceDisplay =
        (m_result.voiceCloned
             ? QStringLiteral("%1 · 我的声音").arg(m_result.voiceName)
             : QStringLiteral("%1 · %2").arg(m_result.voiceName,
                                              m_result.voiceLabel))
        + speedNote;
    QString fileName = m_result.projectName;
    fileName.replace(QStringLiteral(" · "), QStringLiteral("_"));
    const QString movies =
        QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    const QString baseDir = movies.isEmpty() ? QDir::homePath() : movies;
    // 真实生成记录直接使用成片路径；旧记录没有路径时回退到默认输出目录。
    const QString exportPath = m_result.filePath.trimmed().isEmpty()
        ? QDir(baseDir).filePath(
              QStringLiteral("LiveMix/数字人口播/%1.mp4").arg(fileName))
        : m_result.filePath;
    QString draftPath = m_result.draftPath.trimmed();
    if (draftPath.isEmpty() && m_result.draftGenerated) {
        const QString draftRoot = draftRootDir();
        if (!draftRoot.isEmpty()) {
            draftPath = QDir(draftRoot).filePath(
                QStringLiteral("%1_%2").arg(fileName, m_result.id));
        }
    }
    QString compactScript = m_result.script;
    compactScript.remove(QRegularExpression(QStringLiteral("\\s")));

    auto *header = new QWidget(m_resultScreen);
    auto *headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(22, 10, 22, 10);
    headerLayout->setSpacing(0);
    auto *breadcrumb = new QWidget(header);
    auto *breadcrumbLayout = new QHBoxLayout(breadcrumb);
    breadcrumbLayout->setContentsMargins(0, 0, 0, 0);
    breadcrumbLayout->setSpacing(6);
    auto *back = new LinkLabel(QStringLiteral("数字人口播"), breadcrumb);
    back->setPixelSize(10);
    back->setTextColor(Theme::Text3);
    back->setHoverColor(Theme::Text1);
    back->setLeadingGlyph(Icons::Glyph::ChevronLeft, 10);
    back->setUnderlineOnHover(false);
    connect(back, &QAbstractButton::clicked, this, &DigitalPage::showHub);
    breadcrumbLayout->addWidget(back);
    breadcrumbLayout->addWidget(Ui::label(QStringLiteral("/"), 10, QFont::Normal,
                                          Theme::BorderStrong, breadcrumb));
    breadcrumbLayout->addWidget(Ui::label(QStringLiteral("成片结果"), 10,
                                          QFont::Normal, Theme::Text2,
                                          breadcrumb));
    breadcrumbLayout->addSpacing(4);
    breadcrumbLayout->addWidget(new StatusDot(6, Theme::Success, breadcrumb));
    breadcrumbLayout->addWidget(Ui::label(QStringLiteral("已自动保存"), 9,
                                          QFont::Normal, Theme::Success,
                                          breadcrumb));
    breadcrumbLayout->addStretch(1);
    headerLayout->addWidget(breadcrumb);
    headerLayout->addSpacing(4);

    auto *titleRow = new QWidget(header);
    auto *titleLayout = new QHBoxLayout(titleRow);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(10);
    auto *titles = new QVBoxLayout;
    titles->setContentsMargins(0, 0, 0, 0);
    titles->setSpacing(2);
    auto *titleLine = new QHBoxLayout;
    titleLine->setContentsMargins(0, 0, 0, 0);
    titleLine->setSpacing(8);
    auto *projectName = new ElidedLabel(m_result.projectName, header);
    projectName->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    projectName->setPixelSize(17);
    projectName->setFontWeight(QFont::DemiBold);
    projectName->setTextColor(Theme::Text1);
    titleLine->addWidget(projectName, 0);
    titleLine->addWidget(new Chip(
        m_result.draftGenerated ? QStringLiteral("已生成并自动下载")
                                : QStringLiteral("成片已生成"),
        Chip::Ok, header));
    auto *generationPill =
        DigitalUi::generationPill(&m_resultGenerationLabel, header);
    generationPill->setToolTip(
        QStringLiteral("生成时间：%1")
            .arg(StudioData::formatGenerationFullTime(m_result.generatedAt)));
    titleLine->addWidget(generationPill);
    titleLine->addStretch(1);
    titles->addLayout(titleLine);
    auto *metaLine = new QHBoxLayout;
    metaLine->setContentsMargins(0, 0, 0, 0);
    metaLine->setSpacing(8);
    metaLine->addWidget(Ui::label(m_result.sourceLabel, 10, QFont::Normal,
                                    Theme::Text3, header));
    metaLine->addWidget(Ui::label(QStringLiteral("·"), 10, QFont::Normal,
                                    Theme::BorderStrong, header));
    metaLine->addWidget(Ui::label(
        QStringLiteral("音色：%1").arg(voiceDisplay), 10, QFont::Normal,
        Theme::Text3, header));
    metaLine->addWidget(Ui::label(QStringLiteral("·"), 10, QFont::Normal,
                                    Theme::BorderStrong, header));
    metaLine->addWidget(Ui::label(
        QStringLiteral("模板：%1").arg(tmpl.name), 10, QFont::Normal,
        Theme::Text3, header));
    metaLine->addWidget(Ui::label(QStringLiteral("·"), 10, QFont::Normal,
                                    Theme::BorderStrong, header));
    metaLine->addWidget(Ui::label(
        QStringLiteral("%1 · %2").arg(m_result.ratio,
                                       ratioDimensions(m_result.ratio)),
        10, QFont::Normal, Theme::Text3, header));
    metaLine->addWidget(Ui::label(QStringLiteral("·"), 10, QFont::Normal,
                                    Theme::BorderStrong, header));
    metaLine->addWidget(DigitalUi::monoLabel(m_result.durationLabel, 10,
                                              Theme::Text3, header));
    metaLine->addStretch(1);
    titles->addLayout(metaLine);
    titleLayout->addLayout(titles, 1);

    auto *backToHub = new Button(QStringLiteral("返回"), Button::Ghost, header);
    backToHub->setLeadingGlyph(Icons::Glyph::ChevronLeft);
    backToHub->setToolTip(QStringLiteral("返回数字人口播"));
    connect(backToHub, &QAbstractButton::clicked, this, &DigitalPage::showHub);
    titleLayout->addWidget(backToHub);
    auto *restart = new Button(QStringLiteral("重新生成"), Button::Default,
                               header);
    restart->setLeadingGlyph(Icons::Glyph::Reset);
    connect(restart, &QAbstractButton::clicked, this,
            &DigitalPage::restartFromResult);
    titleLayout->addWidget(restart);
    m_resultPlayButton = new Button(QStringLiteral("播放成片"), Button::Primary,
                                    header);
    m_resultPlayButton->setLeadingGlyph(Icons::Glyph::Play);
    connect(m_resultPlayButton, &QAbstractButton::clicked, this,
            &DigitalPage::togglePlayback);
    titleLayout->addWidget(m_resultPlayButton);
    headerLayout->addWidget(titleRow);
    root->addWidget(header);
    root->addWidget(Ui::separator(false, m_resultScreen));

    auto *scrollContent = new QWidget;
    auto *scrollLayout = new QVBoxLayout(scrollContent);
    scrollLayout->setContentsMargins(22, 14, 22, 16);
    scrollLayout->setSpacing(0);
    auto *columns = new QWidget(scrollContent);
    auto *columnsLayout = new QHBoxLayout(columns);
    columnsLayout->setContentsMargins(0, 0, 0, 0);
    columnsLayout->setSpacing(16);

    auto *left = new QWidget(columns);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(12);
    auto *previewPanel = new ResultPreviewPanel(left);
    auto *previewLayout = new QVBoxLayout(previewPanel);
    previewLayout->setContentsMargins(16, 16, 16, 16);
    previewLayout->setSpacing(0);
    previewLayout->setAlignment(Qt::AlignHCenter);
    const bool portrait = m_result.ratio == QLatin1String("9:16");
    const int posterHeight = portrait ? 494 : 242;
    const int posterWidth = portrait ? qRound(posterHeight * 9.0 / 16.0)
                                     : qRound(posterHeight * 16.0 / 9.0);
    auto *posterHost = new QWidget;
    posterHost->setFixedSize(posterWidth, posterHeight);
    auto *posterGrid = new QGridLayout(posterHost);
    posterGrid->setContentsMargins(0, 0, 0, 0);
    m_resultPoster = new Studio::DigitalPosterWidget(posterHost);
    m_resultPoster->setFixedSize(posterWidth, posterHeight);
    Studio::DigitalPosterSpec spec;
    spec.templateId = m_result.templateId;
    spec.look = m_result.avatarLook;
    spec.title = m_result.projectName.split(QStringLiteral(" · ")).value(0);
    spec.caption = scriptLines(m_result.script).value(0);
    spec.avatarName = m_result.avatarName;
    spec.voiceName = voiceDisplay;
    spec.ratio = m_result.ratio;
    spec.timecode = m_result.durationLabel;
    spec.progress = 0;
    if (!m_result.previewPath.trimmed().isEmpty()) {
        spec.frameImage = QImage(m_result.previewPath);
    }
    if (!spec.frameImage.isNull()) {
        // 真实成片已经烧录了标题与字幕，海报不再叠加一层设计稿文字。
        spec.title.clear();
        spec.caption.clear();
        spec.highlight.clear();
    }
    m_resultPoster->setSpec(spec);
    posterGrid->addWidget(m_resultPoster, 0, 0);
    m_resultCenterPlay = makeCenterPlay(posterHost);
    connect(m_resultCenterPlay, &QToolButton::clicked, this,
            &DigitalPage::togglePlayback);
    posterGrid->addWidget(m_resultCenterPlay, 0, 0, Qt::AlignCenter);

    // 海报与真实成片放在同一个堆叠控件：未播放时展示海报，点击播放或拖动
    // 进度后切换到 QMediaPlayer 画面。
    m_resultMediaStack = new QStackedWidget(previewPanel);
    m_resultMediaStack->setFixedSize(posterWidth, posterHeight);
    m_resultMediaStack->setStyleSheet(
        QStringLiteral("QStackedWidget { background:transparent; }"));
    m_resultMediaStack->addWidget(posterHost);
    m_resultHasVideo = QFileInfo::exists(exportPath);
    if (m_resultHasVideo) {
        auto *videoHost = new QWidget(m_resultMediaStack);
        videoHost->setStyleSheet(QStringLiteral("background:#000;"));
        auto *videoLayout = new QVBoxLayout(videoHost);
        videoLayout->setContentsMargins(0, 0, 0, 0);
        videoLayout->setSpacing(0);
        auto *videoView = new QGraphicsView(videoHost);
        videoView->setFrameShape(QFrame::NoFrame);
        videoView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        videoView->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        videoView->setAlignment(Qt::AlignCenter);
        videoView->setStyleSheet(
            QStringLiteral("background:#000;border:none;"));
        auto *scene = new QGraphicsScene(videoView);
        scene->setBackgroundBrush(Qt::black);
        m_resultVideoItem = new QGraphicsVideoItem;
        m_resultVideoItem->setAspectRatioMode(Qt::KeepAspectRatio);
        m_resultVideoItem->setSize(QSizeF(posterWidth, posterHeight));
        scene->addItem(m_resultVideoItem);
        scene->setSceneRect(0, 0, posterWidth, posterHeight);
        videoView->setScene(scene);
        videoLayout->addWidget(videoView);
        m_resultPlayer = new QMediaPlayer(this);
        m_resultAudio = new QAudioOutput(this);
        m_resultAudio->setVolume(0.9);
        m_resultPlayer->setAudioOutput(m_resultAudio);
        m_resultPlayer->setVideoOutput(m_resultVideoItem);
        m_resultPlayer->setSource(QUrl::fromLocalFile(exportPath));
        connect(m_resultPlayer, &QMediaPlayer::errorOccurred, this,
                [this, exportPath](QMediaPlayer::Error error, const QString &errorText) {
                    m_playing = false;
                    if (m_playTimer) {
                        m_playTimer->stop();
                    }
                    if (m_resultMediaStack
                        && m_resultMediaStack->count() > 0) {
                        m_resultMediaStack->setCurrentIndex(0);
                    }
                    updatePlaybackControls();
                    Telemetry::reportRuntimeError(
                        QStringLiteral("playback"), QStringLiteral("成片播放失败"),
                        QStringLiteral("path=%1; errorCode=%2; error=%3")
                            .arg(exportPath)
                            .arg(static_cast<int>(error))
                            .arg(errorText),
                        m_result.id, QStringLiteral("result_playback"));
                    if (!errorText.isEmpty()) {
                        emit toastRequested(
                            QStringLiteral("成片播放失败：%1").arg(errorText));
                    }
                });
        connect(m_resultPlayer, &QMediaPlayer::mediaStatusChanged, this,
                [this](QMediaPlayer::MediaStatus status) {
                    if (status == QMediaPlayer::EndOfMedia) {
                        resetPlayback();
                    }
                });
        m_resultMediaStack->addWidget(videoHost);
    }
    previewLayout->addWidget(m_resultMediaStack, 0, Qt::AlignHCenter);
    previewLayout->addSpacing(12);

    auto *playRow = new QWidget(previewPanel);
    auto *playLayout = new QHBoxLayout(playRow);
    playLayout->setContentsMargins(0, 0, 0, 0);
    playLayout->setSpacing(8);
    m_resultPlayToggle = new GlyphButton(Icons::Glyph::Play, 28, playRow);
    m_resultPlayToggle->setGlyphSize(11);
    m_resultPlayToggle->setColors(Theme::Text1, Theme::Primary);
    m_resultPlayToggle->setBackgroundColors(Theme::Surface2, Theme::Surface3);
    m_resultPlayToggle->setToolTipText(QStringLiteral("播放或暂停"));
    connect(m_resultPlayToggle, &QAbstractButton::clicked, this,
            &DigitalPage::togglePlayback);
    playLayout->addWidget(m_resultPlayToggle);
    auto *barHost = new QWidget(playRow);
    auto *barLayout = new QVBoxLayout(barHost);
    barLayout->setContentsMargins(0, 0, 0, 0);
    barLayout->setSpacing(0);
    m_resultPlayBar = new SeekBar(barHost);
    m_resultPlayBar->setBarColor(Theme::Primary);
    m_resultPlayBar->setPosition(0);
    m_resultPlayBar->setFixedHeight(12);
    connect(m_resultPlayBar, &SeekBar::scrubStarted, this, [this](int permille) {
        m_resultSeeking = m_resultPlayer != nullptr;
        m_resultResumeAfterSeek = m_playing;
        m_playing = false;
        if (m_playTimer) {
            m_playTimer->stop();
        }
        if (m_resultPlayer) {
            m_resultPlayer->pause();
            if (m_resultMediaStack && m_resultMediaStack->count() > 1) {
                m_resultMediaStack->setCurrentIndex(1);
            }
            const qint64 duration = m_resultPlayer->duration();
            if (duration > 0) {
                m_resultPlayer->setPosition(duration * permille / 1000);
            }
        }
        m_playProgress = permille / 10.0;
        updatePlayback();
    });
    connect(m_resultPlayBar, &SeekBar::scrubbed, this, [this](int permille) {
        if (m_resultPlayer) {
            const qint64 duration = m_resultPlayer->duration();
            if (duration > 0) {
                m_resultPlayer->setPosition(duration * permille / 1000);
            }
        }
        m_playProgress = permille / 10.0;
        updatePlayback();
    });
    connect(m_resultPlayBar, &SeekBar::scrubFinished, this,
            [this](int permille) {
                if (m_resultPlayer) {
                    const qint64 duration = m_resultPlayer->duration();
                    if (duration > 0) {
                        m_resultPlayer->setPosition(duration * permille / 1000);
                    }
                    m_resultSeeking = false;
                    m_playing = m_resultResumeAfterSeek;
                    m_resultResumeAfterSeek = false;
                    if (m_playing) {
                        if (m_resultMediaStack
                            && m_resultMediaStack->count() > 1) {
                            m_resultMediaStack->setCurrentIndex(1);
                        }
                        m_resultPlayer->play();
                        if (m_playTimer) {
                            m_playTimer->start();
                        }
                    }
                } else {
                    m_playProgress = permille / 10.0;
                }
                updatePlayback();
            });
    barLayout->addWidget(m_resultPlayBar);
    auto *clockRow = new QHBoxLayout;
    clockRow->setContentsMargins(0, 0, 0, 0);
    m_resultPlayClock = DigitalUi::monoLabel(QStringLiteral("00:00"), 8,
                                              Theme::Text3, barHost);
    clockRow->addWidget(m_resultPlayClock);
    clockRow->addStretch(1);
    clockRow->addWidget(DigitalUi::monoLabel(m_result.durationLabel, 8,
                                              Theme::Text3, barHost));
    barLayout->addLayout(clockRow);
    playLayout->addWidget(barHost, 1);
    playLayout->addWidget(Studio::tagLabel(
                              m_result.ratio, QColor(255, 255, 255, 191),
                              QColor(0, 0, 0, 128), 8, playRow),
                          0, Qt::AlignVCenter);
    previewLayout->addWidget(playRow);
    previewLayout->addSpacing(12);

    auto *statsHost = new QWidget(previewPanel);
    auto *stats = new QGridLayout(statsHost);
    stats->setContentsMargins(0, 0, 0, 0);
    stats->setHorizontalSpacing(6);
    stats->setVerticalSpacing(6);
    stats->addWidget(new Studio::StatTile(QStringLiteral("文件大小"),
                                           m_result.fileSize, statsHost),
                     0, 0);
    stats->addWidget(new Studio::StatTile(
                         QStringLiteral("成片画幅"),
                         ratioDimensions(m_result.ratio), statsHost),
                     0, 1);
    stats->addWidget(new Studio::StatTile(QStringLiteral("配音音色"),
                                           voiceDisplay, statsHost),
                     1, 0);
    stats->addWidget(new Studio::StatTile(QStringLiteral("口型同步"),
                                           m_result.mouthSync, statsHost),
                     1, 1);
    previewLayout->addWidget(statsHost);
    leftLayout->addWidget(previewPanel);
    leftLayout->addWidget(new Studio::Note(
        QStringLiteral("成片已保存到本地输出目录：<br>"
                       "<span style=\"font-family:monospace;color:%1;\">%2</span>")
            .arg(Theme::Text2.name(),
                 Studio::formatClipPath(exportPath, 64))));
    leftLayout->addStretch(1);
    columnsLayout->addWidget(left, 84);

    auto *right = new QWidget(columns);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(12);
    auto *publish = new Studio::SectionCard(
        Icons::Glyph::Sparkle, QStringLiteral("发布文案"),
        QStringLiteral("AI 生成，可直接复制"), right);
    auto *copyAll = new LinkLabel(QStringLiteral("复制全部"), publish);
    copyAll->setPixelSize(9);
    copyAll->setTextColor(Theme::Primary);
    copyAll->setHoverColor(Theme::PrimaryHover);
    copyAll->setUnderlineOnHover(false);
    connect(copyAll, &QAbstractButton::clicked, this, [this] {
        copyText(QStringLiteral("%1\n%2\n%3")
                     .arg(m_result.title, m_result.description,
                          m_result.tags.join(QLatin1Char(' '))),
                 QStringLiteral("标题、描述与话题"));
    });
    publish->headerLayout()->addWidget(copyAll);
    publish->setBodyMargins(QMargins(12, 12, 12, 12));
    auto *publishBody = publish->bodyLayout();
    auto addPublishRow = [&](const QString &label, QWidget *content,
                             const QString &copy, const QString &copyLabel,
                             int gap) {
        auto *row = new QWidget(publish);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);
        auto *labelWidget = Ui::label(label, 9, QFont::Normal, Theme::Text3,
                                       row);
        labelWidget->setFixedWidth(38);
        rowLayout->addWidget(labelWidget, 0, Qt::AlignTop);
        rowLayout->addWidget(content, 1, Qt::AlignVCenter);
        rowLayout->addWidget(
            DigitalUi::copyButton(
                copyLabel,
                [this, copy, copyLabel] { copyText(copy, copyLabel); }, row),
            0, Qt::AlignTop);
        publishBody->addWidget(row);
        if (gap > 0) {
            publishBody->addSpacing(gap);
        }
    };
    auto *titleLabel = Ui::label(m_result.title, 11, QFont::Medium,
                                  Theme::Text1, publish);
    titleLabel->setWordWrap(true);
    addPublishRow(QStringLiteral("标题"), titleLabel, m_result.title,
                  QStringLiteral("标题"), 8);
    auto *descriptionLabel = Ui::label(m_result.description, 10, QFont::Normal,
                                        Theme::Text2, publish);
    descriptionLabel->setWordWrap(true);
    addPublishRow(QStringLiteral("描述"), descriptionLabel,
                  m_result.description, QStringLiteral("描述"), 8);
    auto *tagsHost = new QWidget(publish);
    auto *tagsLayout = new QHBoxLayout(tagsHost);
    tagsLayout->setContentsMargins(0, 0, 0, 0);
    tagsLayout->setSpacing(4);
    for (const QString &tag : m_result.tags) {
        tagsLayout->addWidget(Studio::tagLabel(
            tag, Theme::Primary, Theme::alpha(Theme::Primary, 0.14), 9,
            tagsHost));
    }
    tagsLayout->addStretch(1);
    addPublishRow(QStringLiteral("话题"), tagsHost,
                  m_result.tags.join(QLatin1Char(' ')), QStringLiteral("话题"),
                  0);
    rightLayout->addWidget(publish);

    auto *details = new Studio::SectionCard(
        Icons::Glyph::FaceScan, QStringLiteral("生成明细"),
        QStringLiteral("%1 项自动处理").arg(m_result.highlights.size()),
        right);
    details->setBodyMargins(QMargins(12, 12, 12, 12));
    auto *detailGrid = new QGridLayout;
    detailGrid->setContentsMargins(0, 0, 0, 0);
    detailGrid->setHorizontalSpacing(6);
    detailGrid->setVerticalSpacing(6);
    for (int index = 0; index < m_result.highlights.size(); ++index) {
        detailGrid->addWidget(
            new Studio::StatTile(m_result.highlights.at(index).first,
                                 m_result.highlights.at(index).second,
                                 details),
            index / 3, index % 3);
    }
    details->bodyLayout()->addLayout(detailGrid);
    details->bodyLayout()->addSpacing(8);
    auto *detailChips = new QWidget(details);
    auto *detailChipsLayout = new QHBoxLayout(detailChips);
    detailChipsLayout->setContentsMargins(0, 0, 0, 0);
    detailChipsLayout->setSpacing(6);
    detailChipsLayout->addWidget(new Chip(
        QStringLiteral("形象 · %1").arg(m_result.avatarName), Chip::Neutral,
        detailChips));
    detailChipsLayout->addWidget(new Chip(
        QStringLiteral("模板 · %1").arg(tmpl.name), Chip::Neutral,
        detailChips));
    detailChipsLayout->addWidget(new Chip(
        QStringLiteral("字幕 · %1 条").arg(m_result.subtitleCount),
        Chip::Neutral, detailChips));
    detailChipsLayout->addStretch(1);
    detailChipsLayout->addWidget(Ui::label(
        QStringLiteral("口型、语音与字幕已自动对齐"), 8, QFont::Normal,
        Theme::Text3, detailChips));
    details->bodyLayout()->addWidget(detailChips);
    rightLayout->addWidget(details);

    auto *output = new Studio::SectionCard(
        Icons::Glyph::Download, QStringLiteral("输出文件"),
        QStringLiteral("已自动保存到本地"), right);
    output->setBodyMargins(QMargins(12, 12, 12, 12));
    auto *outputBody = output->bodyLayout();
    outputBody->setSpacing(8);
    auto *openFile = new Button(QStringLiteral("打开成片目录"), Button::Ghost,
                                output);
    openFile->setCompact(true);
    openFile->setLeadingGlyph(Icons::Glyph::Folder);
    openFile->setTextColor(Theme::Success);
    connect(openFile, &QAbstractButton::clicked, this, [this, exportPath] {
        const QString dir = QFileInfo(exportPath).absolutePath();
        QDir().mkpath(dir);
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir))) {
            Telemetry::reportRuntimeError(
                QStringLiteral("filesystem"), QStringLiteral("无法打开成片目录"),
                QStringLiteral("dir=%1; exists=%2").arg(dir).arg(QDir(dir).exists()),
                m_result.id, QStringLiteral("open_dir"));
            emit toastRequested(
                QStringLiteral("无法打开成片目录：%1").arg(dir));
        }
    });
    outputBody->addWidget(makeFileRow(
        Icons::Glyph::Film, QFileInfo(exportPath).fileName(),
        QStringLiteral("MP4"),
        QStringLiteral("%1 · %2 · H.264 · 30fps")
            .arg(ratioDimensions(m_result.ratio), m_result.fileSize),
        openFile, output));
    auto *openDraft = new Button(QStringLiteral("打开草稿"), Button::Default,
                                 output);
    openDraft->setCompact(true);
    openDraft->setLeadingGlyph(Icons::Glyph::Folder);
    openDraft->setTextColor(Theme::Success);
    connect(openDraft, &QAbstractButton::clicked, this, [this, draftPath] {
        if (draftPath.trimmed().isEmpty()) {
            emit draftDirectoryConfigureRequested();
            emit toastRequested(QStringLiteral(
                "请先在设置中配置剪映草稿输出目录，重新生成时会自动下载草稿"));
            return;
        }
        if (!QDir(draftPath).exists()) {
            Telemetry::reportDegraded(
                QStringLiteral("filesystem"), QStringLiteral("剪映草稿目录不存在"),
                QStringLiteral("path=%1").arg(draftPath), m_result.id,
                QStringLiteral("open_draft"));
            emit toastRequested(
                QStringLiteral("剪映草稿目录不存在：%1").arg(draftPath));
            return;
        }
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(draftPath))) {
            Telemetry::reportRuntimeError(
                QStringLiteral("filesystem"), QStringLiteral("无法打开剪映草稿目录"),
                QStringLiteral("path=%1").arg(draftPath), m_result.id,
                QStringLiteral("open_draft"));
            emit toastRequested(
                QStringLiteral("无法打开剪映草稿目录：%1").arg(draftPath));
        }
    });
    if (draftPath.trimmed().isEmpty()) {
        openDraft->setText(QStringLiteral("配置目录"));
    }
    outputBody->addWidget(makeFileRow(
        Icons::Glyph::Scissors,
        QStringLiteral("%1_剪映草稿").arg(fileName), QStringLiteral("草稿"),
        draftPath.trimmed().isEmpty()
            ? QStringLiteral("草稿保留在云端，配置草稿目录后重新生成可下载")
            : QStringLiteral("已写入剪映草稿目录，可继续调整文案、配音与字幕"),
        openDraft, output));
    auto *pathRow = new QWidget(output);
    auto *pathLayout = new QHBoxLayout(pathRow);
    pathLayout->setContentsMargins(0, 2, 0, 0);
    pathLayout->setSpacing(5);
    pathLayout->addWidget(Studio::iconLabel(Icons::Glyph::Folder, 9,
                                             Theme::Text3, pathRow));
    auto *pathLabel = DigitalUi::monoLabel(
        draftPath.trimmed().isEmpty()
            ? QStringLiteral("未下载本地草稿")
            : Studio::formatClipPath(draftPath, 52),
        8, Theme::Text3, pathRow);
    pathLabel->setToolTip(draftPath);
    pathLayout->addWidget(pathLabel, 1);
    pathLayout->addWidget(
        DigitalUi::copyButton(
            QStringLiteral("草稿路径"),
            [this, draftPath] {
                copyText(draftPath, QStringLiteral("草稿路径"));
            },
            pathRow),
        0);
    outputBody->addWidget(pathRow);
    rightLayout->addWidget(output);

    auto *script = new Studio::SectionCard(
        Icons::Glyph::Doc, QStringLiteral("AI 口播文案"),
        QStringLiteral("%1 字 · AI 生成").arg(compactScript.size()), right);
    auto *scriptActions = new QWidget(script);
    auto *scriptActionsLayout = new QHBoxLayout(scriptActions);
    scriptActionsLayout->setContentsMargins(0, 0, 0, 0);
    scriptActionsLayout->setSpacing(6);
    auto *lock = new QWidget(scriptActions);
    auto *lockLayout = new QHBoxLayout(lock);
    lockLayout->setContentsMargins(0, 0, 0, 0);
    lockLayout->setSpacing(3);
    lockLayout->addWidget(Studio::iconLabel(Icons::Glyph::Lock, 9,
                                             Theme::Text3, lock));
    lockLayout->addWidget(Ui::label(QStringLiteral("只读"), 8, QFont::Normal,
                                     Theme::Text3, lock));
    scriptActionsLayout->addWidget(lock);
    scriptActionsLayout->addWidget(DigitalUi::copyButton(
        QStringLiteral("口播文案"),
        [this] { copyText(m_result.script, QStringLiteral("口播文案")); },
        scriptActions));
    script->headerLayout()->addWidget(scriptActions);
    script->setBodyMargins(QMargins(12, 12, 12, 12));
    auto *scriptEdit = new QTextEdit(script);
    scriptEdit->setReadOnly(true);
    Studio::applyTextAreaStyle(scriptEdit, false, 10);
    scriptEdit->setFixedHeight(128);
    scriptEdit->setPlainText(m_result.script);
    script->bodyLayout()->addWidget(scriptEdit);
    rightLayout->addWidget(script);

    auto *adjust = new QWidget(right);
    adjust->setObjectName(QStringLiteral("digitalAdjustTip"));
    adjust->setStyleSheet(
        QStringLiteral("#digitalAdjustTip { background:%1; border:1px solid %2;"
                       " border-radius:8px; }")
            .arg(Theme::alpha(Theme::Surface1, 0.6).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *adjustLayout = new QHBoxLayout(adjust);
    adjustLayout->setContentsMargins(12, 9, 12, 9);
    adjustLayout->setSpacing(8);
    adjustLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 10,
                                               Theme::Ai, adjust));
    auto *adjustLabel = Ui::label(
        QStringLiteral("想换个表达？修改提示词，让 AI 重新写一版再生成，"
                       "数字人形象与声音无需重选。"),
        9, QFont::Normal, Theme::Text3, adjust);
    adjustLabel->setWordWrap(true);
    adjustLayout->addWidget(adjustLabel, 1);
    auto *adjustLink = new LinkLabel(
        QStringLiteral("调整文案与声音并重新生成 →"), adjust);
    adjustLink->setPixelSize(9);
    adjustLink->setTextColor(Theme::Primary);
    adjustLink->setHoverColor(Theme::PrimaryHover);
    adjustLink->setUnderlineOnHover(true);
    connect(adjustLink, &QAbstractButton::clicked, this,
            &DigitalPage::restartFromResult);
    adjustLayout->addWidget(adjustLink, 0, Qt::AlignVCenter);
    rightLayout->addWidget(adjust);
    rightLayout->addStretch(1);
    columnsLayout->addWidget(right, 116);

    scrollLayout->addWidget(columns);
    auto *scroll = makeResultScroll(scrollContent, m_resultScreen);
    root->addWidget(scroll, 1);
    updateGenerationClock();
    updatePlaybackControls();
    updatePlayback();
}

void DigitalPage::openRecent(const DigitalResult &result)
{
    if (isRunning()) {
        showProcessing();
        emit toastRequested(
            QStringLiteral("当前有数字人口播正在生成，完成后即可查看"));
        return;
    }
    if (m_scriptTimer) {
        m_scriptTimer->stop();
    }
    stopScriptTask();
    m_result = result;
    m_hasResult = true;
    showResult();
}

void DigitalPage::restartFromResult()
{
    if (!m_hasResult) {
        return;
    }
    if (m_playTimer) {
        m_playTimer->stop();
    }
    if (m_scriptTimer) {
        m_scriptTimer->stop();
    }
    stopScriptTask();
    m_playing = false;
    m_playProgress = 0.0;
    stopVoiceSample();

    DigitalAvatar avatar;
    bool savedUploadFound = false;
    if (!m_result.avatarPreset) {
        // 我的形象优先取本机资产库中的最新名称与标识色。
        for (const DigitalAvatar &item : m_myAvatars) {
            if (item.id == m_result.avatarId) {
                avatar = item;
                savedUploadFound = true;
                break;
            }
        }
    }
    if (m_result.avatarPreset) {
        avatar = getAvatar(m_result.avatarId);
        Digital::AvatarCache::applyLocalState(&avatar);
    } else if (!savedUploadFound) {
        avatar.id = m_result.avatarId;
        avatar.name = m_result.avatarName;
        avatar.preset = false;
        avatar.look = m_result.avatarLook;
        avatar.accent = m_result.avatarAccent;
        avatar.resolution = m_result.avatarResolution.isEmpty()
            ? QStringLiteral("1920×1080")
            : m_result.avatarResolution;
        avatar.duration = m_result.avatarDuration.isEmpty()
            ? QStringLiteral("00:15")
            : m_result.avatarDuration;
        avatar.size = m_result.avatarSize;
        avatar.sample = false;
        avatar.filePath = m_result.avatarFilePath;
    }
    m_project.hasAvatar = true;
    m_project.avatar = avatar;
    m_project.voiceId = m_result.voiceId;
    m_project.voiceSpeed = clampVoiceSpeed(m_result.voiceSpeed);
    if (m_result.voiceCloned) {
        bool available = false;
        for (const DigitalVoice &voice : m_project.clonedVoices) {
            if (voice.id == m_result.voiceId) {
                available = true;
                break;
            }
        }
        // 已删除或未同步到本机的克隆音色回退到默认预置音色。
        if (!available) {
            m_project.voiceId = defaultVoiceId();
        }
    }
    m_project.prompt = m_result.scriptPrompt;
    m_project.templateId = m_result.templateId;
    m_project.analysis = Analysis::Ready;
    m_project.script = m_result.script;
    m_project.scriptTitle = m_result.title;
    m_project.scriptDescription = m_result.description;
    m_project.scriptTags = m_result.tags;
    for (QString &tag : m_project.scriptTags) {
        tag.remove(QLatin1Char('#'));
    }
    m_project.scriptStale = false;
    m_project.ratio = m_result.ratio;
    m_analysisProgress = 100;
    showStudio();
}

/* ------------------------------------------------------------------ */
/* 成片播放                                                             */
/* ------------------------------------------------------------------ */

void DigitalPage::togglePlayback()
{
    if (!m_hasResult) {
        return;
    }
    if (!m_result.filePath.trimmed().isEmpty() && !m_resultHasVideo) {
        emit toastRequested(QStringLiteral("本地成片文件不存在，无法播放"));
        return;
    }
    if (m_resultPlayer) {
        if (m_playing) {
            m_resultPlayer->pause();
            m_playing = false;
            if (m_playTimer) {
                m_playTimer->stop();
            }
        } else {
            const qint64 duration = m_resultPlayer->duration();
            if (duration > 0
                && m_resultPlayer->position() >= duration - 120) {
                m_resultPlayer->setPosition(0);
            }
            if (m_resultMediaStack && m_resultMediaStack->count() > 1) {
                m_resultMediaStack->setCurrentIndex(1);
            }
            m_resultPlayer->play();
            m_playing = true;
            if (m_playTimer) {
                m_playTimer->start();
            }
        }
        updatePlaybackControls();
        updatePlayback();
        return;
    }

    // 旧记录没有本地成片时保留设计稿的模拟播放。
    if (m_playProgress >= 100.0) {
        m_playProgress = 0.0;
    }
    m_playing = !m_playing;
    if (m_playing) {
        if (m_playTimer) {
            m_playTimer->start();
        }
    } else if (m_playTimer) {
        m_playTimer->stop();
    }
    updatePlaybackControls();
    updatePlayback();
}

void DigitalPage::updatePlaybackControls()
{
    if (m_resultPlayButton) {
        m_resultPlayButton->setText(m_playing
                                        ? QStringLiteral("暂停播放")
                                        : QStringLiteral("播放成片"));
        m_resultPlayButton->setLeadingGlyph(
            m_playing ? Icons::Glyph::Pause : Icons::Glyph::Play);
    }
    if (m_resultPlayToggle) {
        m_resultPlayToggle->setGlyph(m_playing ? Icons::Glyph::Pause
                                               : Icons::Glyph::Play);
    }
    if (m_resultCenterPlay) {
        m_resultCenterPlay->setIcon(
            Icons::glyphIcon(m_playing ? Icons::Glyph::Pause
                                       : Icons::Glyph::Play,
                             Qt::white, 18, 2.2));
    }
}

void DigitalPage::updatePlayback()
{
    if (!m_hasResult) {
        return;
    }
    if (m_resultPlayer) {
        const qint64 duration = m_resultPlayer->duration();
        const qint64 position = m_resultPlayer->position();
        if (!m_resultSeeking && duration > 0) {
            m_playProgress =
                qBound(0.0, position * 100.0 / double(duration), 100.0);
        }
        const qint64 displayMs = m_resultSeeking && duration > 0
            ? qint64(duration * m_playProgress / 100.0)
            : position;
        if (m_resultPlayBar && !m_resultSeeking) {
            m_resultPlayBar->setPosition(qRound(m_playProgress * 10.0));
        }
        if (m_resultPlayClock) {
            m_resultPlayClock->setText(
                StudioData::formatElapsed(displayMs));
        }
        updatePlaybackControls();
        return;
    }
    if (m_playing) {
        m_playProgress = qMin(100.0, m_playProgress + 1.2);
        if (m_playProgress >= 100.0) {
            m_playing = false;
            if (m_playTimer) {
                m_playTimer->stop();
            }
            updatePlaybackControls();
        }
    }
    const QStringList lines = scriptLines(m_result.script);
    const int activeIndex = lines.isEmpty()
        ? 0
        : qMin(lines.size() - 1,
               int(std::floor(m_playProgress / 100.0 * lines.size())));
    const QString activeLine = lines.isEmpty()
        ? shortCaption(m_result.script)
        : lines.value(activeIndex);
    const QStringList keywordList =
        keywords(m_result.script, getTemplate(m_result.templateId));
    QString highlight;
    for (const QString &keyword : keywordList) {
        if (activeLine.contains(keyword)) {
            highlight = keyword;
            break;
        }
    }
    const int totalSeconds = qMax(1, StudioData::parseElapsed(
                                        m_result.durationLabel));
    const int currentSeconds =
        qRound(totalSeconds * m_playProgress / 100.0);
    const QString currentClock =
        StudioData::formatElapsed(static_cast<qint64>(currentSeconds) * 1000);
    if (m_resultPoster) {
        Studio::DigitalPosterSpec spec = m_resultPoster->spec();
        spec.caption = activeLine;
        spec.highlight = highlight;
        spec.timecode = (m_playing || m_playProgress > 0)
            ? currentClock
            : m_result.durationLabel;
        spec.progress = qRound(m_playProgress);
        m_resultPoster->setSpec(spec);
    }
    if (m_resultPlayBar) {
        m_resultPlayBar->setPosition(qRound(m_playProgress * 10));
    }
    if (m_resultPlayClock) {
        m_resultPlayClock->setText(currentClock);
    }
    updatePlaybackControls();
}

void DigitalPage::resetPlayback()
{
    m_playing = false;
    m_playProgress = 0.0;
    m_resultSeeking = false;
    m_resultResumeAfterSeek = false;
    if (m_playTimer) {
        m_playTimer->stop();
    }
    if (m_resultPlayer) {
        m_resultPlayer->stop();
    }
    if (m_resultMediaStack && m_resultMediaStack->count() > 0) {
        m_resultMediaStack->setCurrentIndex(0);
    }
    if (m_resultPlayBar) {
        m_resultPlayBar->setPosition(0);
    }
    if (m_resultPlayClock) {
        m_resultPlayClock->setText(QStringLiteral("00:00"));
    }
    updatePlaybackControls();
}

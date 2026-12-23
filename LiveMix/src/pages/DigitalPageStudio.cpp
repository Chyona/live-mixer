#include "DigitalPage.h"

#include "DigitalPageHelpers.h"
#include "../services/TelemetryService.h"
#include "DigitalPageWidgets.h"

#include "../core/AppConfig.h"
#include "../core/NotificationSound.h"
#include "../digital/DigitalAvatarCache.h"
#include "../digital/DigitalAvatarDownloadTask.h"
#include "../digital/DigitalScriptTask.h"
#include "../ui/Controls.h"
#include "../ui/DigitalPosters.h"
#include "../ui/Icons.h"
#include "../ui/Overlays.h"
#include "../ui/StudioPosters.h"
#include "../ui/StudioWidgets.h"
#include "../ui/WindowChrome.h"

#include <QDateTime>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMediaPlayer>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QTextEdit>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

using namespace DigitalData;

namespace {

QScrollArea *makeStudioScroll(QWidget *content, QWidget *parent)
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

// 数字人预览区：支持把正脸视频直接拖进画布替换当前形象。
class DigitalAvatarDropArea : public QWidget
{
public:
    DigitalAvatarDropArea(std::function<void(const QStringList &)> onFiles,
                          QWidget *parent = nullptr)
        : QWidget(parent)
        , m_onFiles(std::move(onFiles))
    {
        setAcceptDrops(true);
    }

protected:
    void dragEnterEvent(QDragEnterEvent *event) override
    {
        if (hasLocalFiles(event->mimeData())) {
            m_dragging = true;
            update();
            event->acceptProposedAction();
        } else {
            event->ignore();
        }
    }

    void dragMoveEvent(QDragMoveEvent *event) override
    {
        if (hasLocalFiles(event->mimeData())) {
            event->acceptProposedAction();
        } else {
            event->ignore();
        }
    }

    void dragLeaveEvent(QDragLeaveEvent *event) override
    {
        m_dragging = false;
        update();
        QWidget::dragLeaveEvent(event);
    }

    void dropEvent(QDropEvent *event) override
    {
        m_dragging = false;
        update();
        QStringList paths;
        if (event->mimeData()) {
            for (const QUrl &url : event->mimeData()->urls()) {
                if (url.isLocalFile()) {
                    paths.append(url.toLocalFile());
                }
            }
        }
        if (!paths.isEmpty() && m_onFiles) {
            m_onFiles(paths);
            event->acceptProposedAction();
        } else {
            event->ignore();
        }
    }

    void paintEvent(QPaintEvent *event) override
    {
        QWidget::paintEvent(event);
        if (!m_dragging) {
            return;
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF rect = QRectF(this->rect()).adjusted(1.5, 1.5, -1.5, -1.5);
        QPen pen(Theme::alpha(Theme::Primary, 0.85), 1.5, Qt::DashLine);
        pen.setDashPattern({5, 4});
        painter.setPen(pen);
        painter.setBrush(Theme::alpha(Theme::Primary, 0.07));
        painter.drawRoundedRect(rect, 12, 12);
    }

private:
    static bool hasLocalFiles(const QMimeData *mimeData)
    {
        if (!mimeData) {
            return false;
        }
        for (const QUrl &url : mimeData->urls()) {
            if (url.isLocalFile()) {
                return true;
            }
        }
        return false;
    }

    std::function<void(const QStringList &)> m_onFiles;
    bool m_dragging = false;
};

} // namespace

int DigitalPage::activeStep() const
{
    if (!hasAvatar()) {
        return 1;
    }
    if (!scriptReady()) {
        return 2;
    }
    return 3;
}

bool DigitalPage::hasAvatar() const
{
    return m_project.hasAvatar;
}

bool DigitalPage::avatarReady() const
{
    if (!m_project.hasAvatar || m_project.avatar.sample) {
        return false;
    }
    const QString path = m_project.avatar.filePath.trimmed();
    return !path.isEmpty() && QFileInfo::exists(path);
}

bool DigitalPage::avatarDownloading() const
{
    return !m_avatarDownloadingId.isEmpty();
}

QString DigitalPage::avatarMetaText() const
{
    const DigitalAvatar &avatar = m_project.avatar;
    if (avatar.sample) {
        return QStringLiteral("示例形象 · 仅用于界面预览");
    }
    if (avatar.preset && !avatarReady()) {
        if (avatarDownloading()) {
            return m_avatarDownloadProgress >= 0
                ? QStringLiteral("正在下载预置数字人视频 %1%")
                      .arg(m_avatarDownloadProgress)
                : QStringLiteral("正在下载预置数字人视频…");
        }
        if (!m_avatarDownloadError.isEmpty()) {
            return QStringLiteral("预置数字人视频下载失败 · 点击「重试下载」");
        }
        return QStringLiteral("预置数字人视频尚未下载 · 点击「下载形象」");
    }
    QStringList parts;
    if (!avatar.duration.isEmpty()) {
        parts.append(avatar.duration);
    }
    if (!avatar.resolution.isEmpty()) {
        parts.append(avatar.resolution);
    }
    if (!avatar.size.isEmpty()) {
        parts.append(avatar.size);
    }
    if (avatar.preset) {
        parts.append(QStringLiteral("预置数字人"));
    }
    return parts.isEmpty() ? QStringLiteral("原片")
                           : QStringLiteral("原片 %1")
                                 .arg(parts.join(QStringLiteral(" · ")));
}

bool DigitalPage::scriptReady() const
{
    return m_project.analysis == Analysis::Ready
        && !m_project.script.trimmed().isEmpty() && !m_project.scriptStale;
}

bool DigitalPage::scriptJobRunning() const
{
    return m_scriptTask != nullptr
        || (m_scriptTimer && m_scriptTimer->isActive());
}

bool DigitalPage::canStart() const
{
    return avatarReady() && scriptReady() && !scriptJobRunning();
}

QString DigitalPage::headerDescription() const
{
    if (!hasAvatar()) {
        return QStringLiteral("选择或上传数字人形象，再选择音色或克隆专属声音。");
    }
    if (!m_project.avatar.sample && m_project.avatar.preset
        && !avatarReady()) {
        return avatarDownloading()
            ? QStringLiteral("正在把预置数字人视频下载到本地，完成后即可预览"
                             "与生成。")
            : QStringLiteral("预置数字人视频尚未下载，点击「%1」后即可预览"
                             "与生成。")
                  .arg(m_avatarDownloadError.isEmpty()
                           ? QStringLiteral("下载形象")
                           : QStringLiteral("重试下载"));
    }
    if (m_project.analysis == Analysis::Generating) {
        return QStringLiteral("AI 正在按你的输入撰写口播稿，完成后即可生成成片。");
    }
    if (m_project.scriptStale) {
        return QStringLiteral("输入已更新，请重新生成 AI 文案后再生成成片。");
    }
    if (scriptReady()) {
        return QStringLiteral("文案已就绪，当前模板「%1」，点击「一键生成」自动"
                              "配音、对口型并渲染成片。")
            .arg(getTemplate(m_project.templateId).name);
    }
    return QStringLiteral("形象与声音已就绪，输入提示词，让 AI 写成口播终稿。");
}

QString DigitalPage::footerSummary() const
{
    const StudioData::MixcutScriptStats stats =
        scriptStats(m_project.script, m_project.voiceSpeed);
    const DigitalVoice voice = getVoice(m_project.voiceId,
                                        m_project.clonedVoices);
    const QString speedNote =
        qFuzzyCompare(clampVoiceSpeed(m_project.voiceSpeed), 1.0)
            ? QString()
            : QStringLiteral(" · %1 语速")
                  .arg(voiceSpeedLabel(m_project.voiceSpeed));
    if (!hasAvatar()) {
        return QStringLiteral("请先选择或上传数字人形象");
    }
    if (m_project.analysis == Analysis::Generating) {
        return QStringLiteral("AI 正在撰写口播文案…");
    }
    if (m_project.scriptStale) {
        return QStringLiteral("输入已更新 · 请重新生成 AI 文案");
    }
    if (m_project.avatar.sample) {
        return QStringLiteral("示例形象仅用于界面预览 · 请选择预置数字人"
                              "或上传本地正脸视频");
    }
    if (m_project.avatar.preset && !avatarReady()) {
        if (avatarDownloading()) {
            return m_avatarDownloadProgress >= 0
                ? QStringLiteral("正在下载预置数字人「%1」%2%")
                      .arg(m_project.avatar.name)
                      .arg(m_avatarDownloadProgress)
                : QStringLiteral("正在下载预置数字人「%1」…")
                      .arg(m_project.avatar.name);
        }
        return QStringLiteral("预置数字人「%1」尚未下载 · 点击「%2」")
            .arg(m_project.avatar.name,
                 m_avatarDownloadError.isEmpty() ? QStringLiteral("下载形象")
                                                 : QStringLiteral("重试下载"));
    }
    if (!avatarReady()) {
        return QStringLiteral("人像视频文件不存在 · 请重新上传");
    }
    if (stats.chars == 0) {
        return QStringLiteral("文案待生成 · 填写提示词后点击「生成文案」");
    }
    return QStringLiteral("预计成片 %1 · %2 · %3%4 · %5")
        .arg(stats.durationLabel, m_project.avatar.name, voice.name,
             speedNote, getTemplate(m_project.templateId).name);
}

QString DigitalPage::footerHint() const
{
    if (!hasAvatar()) {
        return QStringLiteral("上传 5–15 秒正脸视频即可生成数字人");
    }
    if (m_project.avatar.sample) {
        return QStringLiteral("示例形象仅用于界面预览；真实生成请选择预置数字人"
                              "或上传本地正脸视频");
    }
    if (m_project.avatar.preset && !avatarReady()) {
        return avatarDownloading()
            ? QStringLiteral("预置数字人首次使用需下载视频，之后直接复用本地缓存")
            : QStringLiteral("预置数字人视频尚未下载，点击「%1」后即可本地预览"
                             "与生成")
                  .arg(m_avatarDownloadError.isEmpty()
                           ? QStringLiteral("下载形象")
                           : QStringLiteral("重试下载"));
    }
    if (!avatarReady()) {
        return QStringLiteral("人像视频文件不存在，请重新上传");
    }
    if (m_project.analysis == Analysis::Generating) {
        return QStringLiteral("生成后可直接一键成片，也可点「换一版」反复调整");
    }
    if (m_project.scriptStale) {
        return QStringLiteral("旧稿件不会用于成片，重新生成后按钮才可用");
    }
    if (m_project.script.trimmed().isEmpty()) {
        return QStringLiteral("口播稿由 AI 生成，不能手动撰写或修改");
    }
    const QString speedNote =
        qFuzzyCompare(clampVoiceSpeed(m_project.voiceSpeed), 1.0)
            ? QString()
            : QStringLiteral(" · %1 语速")
                  .arg(voiceSpeedLabel(m_project.voiceSpeed));
    return QStringLiteral("将套用「%1」模板并生成「%2」配音%3 · "
                          "口型、字幕与 BGM 自动完成")
        .arg(getTemplate(m_project.templateId).name,
             getVoice(m_project.voiceId, m_project.clonedVoices).name,
             speedNote);
}

void DigitalPage::rebuildStudio()
{
    auto *root = qobject_cast<QVBoxLayout *>(m_studioScreen->layout());
    if (!root) {
        root = new QVBoxLayout(m_studioScreen);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);
    }
    int scrollValue = 0;
    if (m_studioScroll && m_studioScroll->verticalScrollBar()) {
        scrollValue = m_studioScroll->verticalScrollBar()->value();
    }
    Studio::clearLayout(root);
    m_studioScroll = nullptr;
    m_studioDescription = nullptr;
    m_studioStepLabel = nullptr;
    m_stepRail = nullptr;
    m_promptCount = nullptr;
    m_promptEdit = nullptr;
    m_generateButton = nullptr;
    m_regenerateButton = nullptr;
    m_expandPromptButton = nullptr;
    m_scriptStack = nullptr;
    m_scriptEmpty = nullptr;
    m_scriptSkeleton = nullptr;
    m_scriptPage = nullptr;
    m_scriptSkeletonProgress = nullptr;
    m_scriptSkeletonBar = nullptr;
    m_scriptMeta = nullptr;
    m_scriptPageStats = nullptr;
    m_scriptLinesHost = nullptr;
    m_scriptLinesLayout = nullptr;
    m_scriptStaleBanner = nullptr;
    m_scriptHint = nullptr;
    m_scriptStats = nullptr;
    m_scriptSave = nullptr;
    m_footerSummary = nullptr;
    m_footerHint = nullptr;
    m_startButton = nullptr;
    m_voiceSampleButton = nullptr;
    m_avatarDownloadMeta = nullptr;
    m_studioPreviewPoster = nullptr;
    m_studioPreviewVoice = nullptr;
    m_clonePlayButtons.clear();

    root->addWidget(buildStudioHeader());
    root->addWidget(Ui::separator(false, m_studioScreen));

    auto *scrollContent = new QWidget;
    auto *outer = new QVBoxLayout(scrollContent);
    outer->setContentsMargins(22, 8, 22, 8);
    outer->setSpacing(0);
    auto *columns = new QWidget(scrollContent);
    auto *body = new QHBoxLayout(columns);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(12);
    body->setAlignment(Qt::AlignTop);
    body->addWidget(buildPreviewStage(), 0, Qt::AlignTop);

    auto *cards = new QWidget(columns);
    auto *cardsLayout = new QHBoxLayout(cards);
    cardsLayout->setContentsMargins(0, 0, 0, 0);
    cardsLayout->setSpacing(10);
    cardsLayout->setAlignment(Qt::AlignTop);

    auto *left = new QWidget(cards);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(10);
    leftLayout->addWidget(buildAvatarCard());
    leftLayout->addWidget(buildVoiceCard());
    leftLayout->addStretch(1);

    auto *right = new QWidget(cards);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(10);
    rightLayout->addWidget(buildScriptCard());
    rightLayout->addWidget(buildTemplateCard());
    rightLayout->addStretch(1);

    cardsLayout->addWidget(left, 1);
    cardsLayout->addWidget(right, 1);
    body->addWidget(cards, 1);
    outer->addWidget(columns);
    outer->addStretch(1);

    m_studioScroll = makeStudioScroll(scrollContent, m_studioScreen);
    root->addWidget(m_studioScroll, 1);
    root->addWidget(Ui::separator(false, m_studioScreen));
    root->addWidget(buildStudioFooter());

    refreshStudioState();
    QTimer::singleShot(0, this, [this, scrollValue] {
        if (m_studioScroll && m_studioScroll->verticalScrollBar()) {
            m_studioScroll->verticalScrollBar()->setValue(scrollValue);
        }
    });
}

QWidget *DigitalPage::buildStudioHeader()
{
    auto *header = new QWidget(m_studioScreen);
    auto *layout = new QVBoxLayout(header);
    layout->setContentsMargins(22, 10, 22, 10);
    layout->setSpacing(0);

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
    breadcrumbLayout->addWidget(Ui::label(QStringLiteral("新建数字人"), 10,
                                          QFont::Normal, Theme::Text2,
                                          breadcrumb));
    breadcrumbLayout->addWidget(Ui::label(QStringLiteral("/"), 10, QFont::Normal,
                                          Theme::BorderStrong, breadcrumb));
    const QStringList stepLabels = {QStringLiteral("形象与声音"),
                                    QStringLiteral("AI 口播文案"),
                                    QStringLiteral("包装成片")};
    m_studioStepLabel = Ui::label(
        stepLabels.value(activeStep() - 1), 10, QFont::Normal, Theme::Text2,
        breadcrumb);
    breadcrumbLayout->addWidget(m_studioStepLabel);
    breadcrumbLayout->addSpacing(4);
    breadcrumbLayout->addWidget(new StatusDot(6, Theme::Success, breadcrumb));
    breadcrumbLayout->addWidget(Ui::label(QStringLiteral("草稿已自动保存"), 9,
                                          QFont::Normal, Theme::Text3,
                                          breadcrumb));
    breadcrumbLayout->addStretch(1);
    auto *exit = new Button(QStringLiteral("退出编辑"), Button::Ghost,
                            breadcrumb);
    exit->setCompact(true);
    connect(exit, &QAbstractButton::clicked, this, &DigitalPage::showHub);
    breadcrumbLayout->addWidget(exit);
    layout->addWidget(breadcrumb);
    layout->addSpacing(6);

    auto *titleRow = new QWidget(header);
    auto *titleLayout = new QHBoxLayout(titleRow);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(10);
    auto *titles = new QVBoxLayout;
    titles->setContentsMargins(0, 0, 0, 0);
    titles->setSpacing(1);
    auto *titleLine = new QHBoxLayout;
    titleLine->setContentsMargins(0, 0, 0, 0);
    titleLine->setSpacing(8);
    titleLine->addWidget(Ui::label(QStringLiteral("数字人口播工作台"), 16,
                                    QFont::DemiBold, Theme::Text1, header));
    if (hasAvatar() && m_project.avatar.sample) {
        titleLine->addWidget(new Chip(QStringLiteral("示例项目"), Chip::Ai,
                                      header));
    }
    titleLine->addStretch(1);
    titles->addLayout(titleLine);
    m_studioDescription = Ui::label(headerDescription(), 11, QFont::Normal,
                                    Theme::Text2, header);
    m_studioDescription->setWordWrap(true);
    titles->addWidget(m_studioDescription);
    titleLayout->addLayout(titles, 1);

    auto *chain = new QWidget(header);
    auto *chainLayout = new QHBoxLayout(chain);
    chainLayout->setContentsMargins(0, 4, 0, 0);
    chainLayout->setSpacing(6);
    auto addChain = [&](const QString &text) {
        auto *pill = new QWidget(chain);
        pill->setObjectName(QStringLiteral("digitalChainPill"));
        pill->setStyleSheet(
            QStringLiteral("#digitalChainPill { background:%1; border:1px solid %2;"
                           " border-radius:4px; }")
                .arg(Theme::Surface2.name(), Theme::Border.name()));
        auto *pillLayout = new QHBoxLayout(pill);
        pillLayout->setContentsMargins(6, 1, 6, 1);
        pillLayout->addWidget(Ui::label(text, 9, QFont::Normal, Theme::Text3,
                                        pill));
        chainLayout->addWidget(pill, 0, Qt::AlignVCenter);
        return pill;
    };
    addChain(QStringLiteral("数字人形象"));
    chainLayout->addWidget(Ui::label(QStringLiteral("→"), 9, QFont::Normal,
                                      Theme::BorderStrong, chain));
    addChain(QStringLiteral("AI 文案 · 配音"));
    chainLayout->addWidget(Ui::label(QStringLiteral("→"), 9, QFont::Normal,
                                      Theme::BorderStrong, chain));
    addChain(QStringLiteral("模板成片"));
    titleLayout->addWidget(chain, 0, Qt::AlignTop);
    layout->addWidget(titleRow);
    layout->addSpacing(8);

    m_stepRail = new Studio::StepRail(header);
    m_stepRail->setSteps({QStringLiteral("形象与声音"),
                          QStringLiteral("AI 口播文案"),
                          QStringLiteral("包装成片")},
                         {QStringLiteral("视频 · 音色"),
                          QStringLiteral("提示词 · AI 写稿"),
                          QStringLiteral("模板 · 口型 · 字幕")});
    m_stepRail->setActiveStep(activeStep());
    layout->addWidget(m_stepRail);
    return header;
}

QWidget *DigitalPage::buildPreviewStage()
{
    auto *card = new DigitalAvatarDropArea(
        [this](const QStringList &paths) {
            if (paths.isEmpty()) {
                return;
            }
            if (!isDigitalVideoFile(paths.first())) {
                emit toastRequested(QStringLiteral("请上传正脸视频（MP4 / MOV）"));
                return;
            }
            const QFileInfo info(paths.first());
            chooseAvatar(avatarFromFile(paths.first(), info.size(),
                                        m_myAvatars.size()));
        },
        m_studioScreen);
    card->setObjectName(QStringLiteral("digitalPreviewStage"));
    card->setStyleSheet(
        QStringLiteral("#digitalPreviewStage { background:%1; border:1px solid %2;"
                       " border-radius:12px; }")
            .arg(Theme::Surface1.name(), Theme::Border.name()));
    card->setMinimumWidth(260);
    card->setMaximumWidth(292);
    card->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    auto *root = new QVBoxLayout(card);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *header = new QWidget(card);
    header->setFixedHeight(38);
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(12, 0, 12, 0);
    headerLayout->setSpacing(7);
    auto *iconHost = new QWidget(header);
    iconHost->setFixedSize(20, 20);
    iconHost->setObjectName(QStringLiteral("digitalPreviewIcon"));
    iconHost->setStyleSheet(
        QStringLiteral("#digitalPreviewIcon { background:%1;"
                       " border:1px solid %2; border-radius:5px; }")
            .arg(Studio::aiSoft().name(QColor::HexArgb),
                 Theme::alpha(Theme::Ai, 0.30).name(QColor::HexArgb)));
    auto *iconLayout = new QHBoxLayout(iconHost);
    iconLayout->setContentsMargins(0, 0, 0, 0);
    iconLayout->addWidget(Studio::iconLabel(Icons::Glyph::DigitalHuman, 12,
                                             Theme::Ai, iconHost),
                          0, Qt::AlignCenter);
    auto *liveDot = new QWidget(iconHost);
    liveDot->setFixedSize(6, 6);
    liveDot->move(15, -1);
    liveDot->setStyleSheet(QStringLiteral("background:%1;border-radius:3px;")
                               .arg(Theme::Ai.name()));
    liveDot->show();
    liveDot->raise();
    headerLayout->addWidget(iconHost, 0, Qt::AlignVCenter);
    headerLayout->addWidget(Ui::label(QStringLiteral("数字人预览"), 11,
                                       QFont::DemiBold, Theme::Text1, header),
                            0, Qt::AlignVCenter);
    headerLayout->addStretch(1);
    auto *ratioPill = new QLabel(
        QStringLiteral("%1 · %2")
            .arg(m_project.ratio, ratioDimensions(m_project.ratio)),
        header);
    ratioPill->setFont(Theme::monoFont(8));
    ratioPill->setStyleSheet(
        QStringLiteral("color:%1; background:%2; border:1px solid %3;"
                       " border-radius:4px; padding:1px 5px;")
            .arg(Theme::Primary.name(),
                 Theme::alpha(Theme::Primary, 0.14).name(QColor::HexArgb),
                 Theme::alpha(Theme::Primary, 0.30).name(QColor::HexArgb)));
    ratioPill->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    headerLayout->addWidget(ratioPill, 0, Qt::AlignVCenter);
    root->addWidget(header);
    root->addWidget(Ui::separator(false, card));

    auto *bodyWidget = new QWidget(card);
    auto *body = new QVBoxLayout(bodyWidget);
    body->setContentsMargins(10, 10, 10, 8);
    body->setSpacing(0);
    root->addWidget(bodyWidget);

    const int posterWidth = 272;
    const int posterHeight = m_project.ratio == QLatin1String("9:16")
        ? qRound(posterWidth * 16.0 / 9.0)
        : qRound(posterWidth * 9.0 / 16.0);
    m_studioPreviewPoster = nullptr;
    m_studioPreviewVoice = nullptr;
    const DigitalVoice currentVoice =
        getVoice(m_project.voiceId, m_project.clonedVoices);

    if (!hasAvatar()) {
        auto *empty = new QWidget(card);
        empty->setFixedSize(posterWidth, qMax(220, posterHeight));
        empty->setObjectName(QStringLiteral("digitalPreviewEmpty"));
        empty->setStyleSheet(
            QStringLiteral("#digitalPreviewEmpty { background:%1;"
                           " border:1px dashed %2; border-radius:16px; }")
                .arg(QColor(QStringLiteral("#0B0C10")).name(),
                     Theme::alpha(Theme::BorderStrong, 0.65)
                         .name(QColor::HexArgb)));
        auto *emptyLayout = new QVBoxLayout(empty);
        emptyLayout->setContentsMargins(18, 18, 18, 18);
        emptyLayout->setSpacing(0);
        emptyLayout->setAlignment(Qt::AlignCenter);
        auto *iconHost2 = new QWidget(empty);
        iconHost2->setFixedSize(48, 48);
        auto *iconCircle = DigitalUi::iconCircle(
            Icons::Glyph::Film, 48, Theme::Text2, Theme::Surface2,
            Theme::BorderStrong, iconHost2);
        iconCircle->move(0, 0);
        auto *sparkle = new QWidget(iconHost2);
        sparkle->setFixedSize(19, 19);
        sparkle->move(32, 32);
        sparkle->setObjectName(QStringLiteral("digitalPreviewSparkle"));
        sparkle->setStyleSheet(
            QStringLiteral("#digitalPreviewSparkle { background:#1B1509;"
                           " border:1px solid %1; border-radius:9px; }")
                .arg(Theme::alpha(Theme::Ai, 0.35).name(QColor::HexArgb)));
        auto *sparkleLayout = new QHBoxLayout(sparkle);
        sparkleLayout->setContentsMargins(0, 0, 0, 0);
        sparkleLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 9,
                                                    Theme::Ai, sparkle),
                                 0, Qt::AlignCenter);
        sparkle->raise();
        emptyLayout->addWidget(iconHost2, 0, Qt::AlignHCenter);
        emptyLayout->addSpacing(12);
        emptyLayout->addWidget(Ui::label(QStringLiteral("上传正脸视频"), 12,
                                          QFont::DemiBold, Theme::Text1,
                                          empty),
                               0, Qt::AlignHCenter);
        auto *hint = Ui::label(
            QStringLiteral("支持 MP4 / MOV · 建议 5–15 秒\n"
                           "1080×1920 竖屏 · 正脸清晰、光线均匀"),
            9, QFont::Normal, Theme::Text3, empty);
        hint->setAlignment(Qt::AlignCenter);
        emptyLayout->addSpacing(4);
        emptyLayout->addWidget(hint, 0, Qt::AlignHCenter);
        emptyLayout->addSpacing(12);
        auto *upload = new Button(QStringLiteral("上传视频"), Button::Primary,
                                  empty);
        upload->setCompact(true);
        upload->setLeadingGlyph(Icons::Glyph::Upload);
        upload->setFixedWidth(178);
        connect(upload, &QAbstractButton::clicked, this,
                &DigitalPage::uploadAvatar);
        emptyLayout->addWidget(upload, 0, Qt::AlignHCenter);
        emptyLayout->addSpacing(6);
        auto *sample = new Button(QStringLiteral("使用示例形象"),
                                  Button::Default, empty);
        sample->setCompact(true);
        sample->setLeadingGlyph(Icons::Glyph::Play);
        sample->setFixedWidth(178);
        connect(sample, &QAbstractButton::clicked, this, [this] {
            chooseAvatar(demoAvatar());
        });
        emptyLayout->addWidget(sample, 0, Qt::AlignHCenter);
        emptyLayout->addSpacing(12);
        auto *features = new QWidget(empty);
        auto *featuresLayout = new QHBoxLayout(features);
        featuresLayout->setContentsMargins(0, 0, 0, 0);
        featuresLayout->setSpacing(10);
        featuresLayout->addStretch(1);
        for (const QString &item :
             {QStringLiteral("视频驱动"), QStringLiteral("口型自动同步"),
              QStringLiteral("表情自然驱动")}) {
            auto *feature = new QWidget(features);
            auto *featureLayout = new QHBoxLayout(feature);
            featureLayout->setContentsMargins(0, 0, 0, 0);
            featureLayout->setSpacing(3);
            featureLayout->addWidget(Studio::iconLabel(
                                         Icons::Glyph::Check, 8,
                                         Theme::Success, feature),
                                     0, Qt::AlignVCenter);
            featureLayout->addWidget(Ui::label(item, 8, QFont::Normal,
                                                Theme::Text3, feature));
            featuresLayout->addWidget(feature);
        }
        featuresLayout->addStretch(1);
        emptyLayout->addWidget(features);
        body->addWidget(empty, 0, Qt::AlignHCenter);
    } else {
        const DigitalAvatar avatar = m_project.avatar;
        auto *posterHost = new QWidget(card);
        posterHost->setFixedSize(posterWidth, posterHeight);
        auto *posterGrid = new QGridLayout(posterHost);
        posterGrid->setContentsMargins(0, 0, 0, 0);
        auto *poster = new Studio::DigitalPosterWidget(posterHost);
        poster->setFixedSize(posterWidth, posterHeight);
        const DigitalTemplate tmpl = getTemplate(m_project.templateId);
        const QStringList lines = scriptLines(m_project.script);
        QString topic = lines.value(0);
        topic = topic.split(QRegularExpression(QStringLiteral("[，,：:；;]"))).value(0).trimmed();
        Studio::DigitalPosterSpec spec;
        spec.templateId = tmpl.id;
        spec.look = avatar.look;
        spec.title = topic.isEmpty() ? tmpl.headline
                                     : shortCaption(topic, 16);
        spec.caption = lines.size() > 1
            ? shortCaption(lines.at(1), 20)
            : tmpl.caption;
        const QStringList keywordPool = keywords(m_project.script, tmpl);
        for (const QString &keyword : keywordPool) {
            if (spec.caption.contains(keyword)) {
                spec.highlight = keyword;
                break;
            }
        }
        spec.avatarName = avatar.name;
        const QString speedNote =
            qFuzzyCompare(clampVoiceSpeed(m_project.voiceSpeed), 1.0)
                ? QString()
                : QStringLiteral(" · %1 语速")
                      .arg(voiceSpeedLabel(m_project.voiceSpeed));
        spec.voiceName = currentVoice.name + speedNote;
        spec.ratio = m_project.ratio;
        spec.timecode = scriptStats(m_project.script, m_project.voiceSpeed).chars > 0
            ? scriptStats(m_project.script, m_project.voiceSpeed).durationLabel
            : QStringLiteral("00:00");
        spec.size = m_project.ratio == QLatin1String("9:16") ? 1 : 0;
        spec.progress = -1;
        poster->setSpec(spec);
        posterGrid->addWidget(poster, 0, 0);
        auto *preview = new QToolButton(posterHost);
        preview->setFixedSize(44, 44);
        preview->setCursor(Qt::PointingHandCursor);
        preview->setIconSize(QSize(16, 16));
        preview->setStyleSheet(
            QStringLiteral("QToolButton { background:rgba(0,0,0,130);"
                           " border:1px solid rgba(255,255,255,80);"
                           " border-radius:22px; }"
                           "QToolButton:hover { background:rgba(0,0,0,180); }"));
        preview->setIcon(Icons::glyphIcon(Icons::Glyph::Play, Qt::white, 16, 2.2));
        preview->setToolTip(QStringLiteral("预览数字人形象"));
        connect(preview, &QToolButton::clicked, this,
                &DigitalPage::previewAvatar);
        posterGrid->addWidget(preview, 0, 0, Qt::AlignCenter);
        m_studioPreviewPoster = poster;
        body->addWidget(posterHost, 0, Qt::AlignHCenter);
    }

    body->addSpacing(10);
    auto *specGridHost = new QWidget(card);
    auto *specGrid = new QGridLayout(specGridHost);
    specGrid->setContentsMargins(0, 8, 0, 0);
    specGrid->setHorizontalSpacing(10);
    specGrid->setVerticalSpacing(4);
    auto addSpec = [specGridHost](QGridLayout *grid, int row, int col,
                                  const QString &label, QWidget *value) {
        auto *cell = new QWidget(specGridHost);
        auto *cellLayout = new QHBoxLayout(cell);
        cellLayout->setContentsMargins(0, 0, 0, 0);
        cellLayout->setSpacing(4);
        cellLayout->addWidget(Ui::label(label, 8, QFont::Normal,
                                         Theme::Text3, cell));
        cellLayout->addStretch(1);
        cellLayout->addWidget(value, 0, Qt::AlignVCenter);
        grid->addWidget(cell, row, col);
    };
    addSpec(specGrid, 0, 0, QStringLiteral("画幅"),
            DigitalUi::monoLabel(QStringLiteral("%1 · %2")
                                     .arg(m_project.ratio,
                                          ratioDimensions(m_project.ratio)),
                                 8, Theme::Text2, specGridHost));
    addSpec(specGrid, 0, 1, QStringLiteral("模板"),
            Ui::label(getTemplate(m_project.templateId).name, 8,
                      QFont::Normal, Theme::Text2, specGridHost));
    auto *avatarValue = new QWidget(specGridHost);
    auto *avatarValueLayout = new QHBoxLayout(avatarValue);
    avatarValueLayout->setContentsMargins(0, 0, 0, 0);
    avatarValueLayout->setSpacing(4);
    if (hasAvatar()) {
        auto *dot = new QWidget(avatarValue);
        dot->setFixedSize(6, 6);
        dot->setStyleSheet(QStringLiteral("background:%1;border-radius:3px;")
                               .arg(m_project.avatar.accent.name()));
        avatarValueLayout->addWidget(dot, 0, Qt::AlignVCenter);
        avatarValueLayout->addWidget(Ui::label(
            QStringLiteral("%1 · %2")
                .arg(m_project.avatar.name,
                     m_project.avatar.preset ? QStringLiteral("视频驱动")
                                             : QStringLiteral("我的形象")),
            8, QFont::Normal, Theme::Text2, avatarValue));
    } else {
        avatarValueLayout->addWidget(Ui::label(QStringLiteral("未选择"), 8,
                                                QFont::Normal, Theme::Text3,
                                                avatarValue));
    }
    addSpec(specGrid, 1, 0, QStringLiteral("形象"), avatarValue);
    m_studioPreviewVoice = new ElidedLabel(
        currentVoice.name
            + (qFuzzyCompare(clampVoiceSpeed(m_project.voiceSpeed), 1.0)
                   ? QString()
                   : QStringLiteral(" · %1× 语速")
                         .arg(clampVoiceSpeed(m_project.voiceSpeed), 0, 'f',
                              1)),
        specGridHost);
    m_studioPreviewVoice->setPixelSize(8);
    m_studioPreviewVoice->setTextColor(Theme::Text2);
    m_studioPreviewVoice->setToolTip(m_studioPreviewVoice->text());
    addSpec(specGrid, 1, 1, QStringLiteral("配音"), m_studioPreviewVoice);
    body->addWidget(specGridHost);

    auto *footerRow = new QWidget(card);
    auto *footerLayout = new QHBoxLayout(footerRow);
    footerLayout->setContentsMargins(0, 8, 0, 0);
    footerLayout->setSpacing(5);
    footerLayout->addWidget(new StatusDot(4, Theme::Success, footerRow), 0,
                            Qt::AlignVCenter);
    auto *status = new ElidedLabel(
        QStringLiteral("%1 成片按 %2 输出 · %3")
            .arg(m_project.ratio, ratioDimensions(m_project.ratio),
                 m_project.ratio == QLatin1String("9:16")
                     ? QStringLiteral("适合抖音 / 视频号")
                     : QStringLiteral("适合 B 站 / 横屏")),
        footerRow);
    status->setPixelSize(8);
    status->setTextColor(Theme::Text3);
    footerLayout->addWidget(status, 1);
    if (hasAvatar()) {
        auto *previewLink = new LinkLabel(QStringLiteral("预览形象"), footerRow);
        previewLink->setPixelSize(8);
        previewLink->setLeadingGlyph(Icons::Glyph::Play, 8);
        previewLink->setTextColor(Theme::Text3);
        previewLink->setHoverColor(Theme::Primary);
        previewLink->setUnderlineOnHover(false);
        connect(previewLink, &QAbstractButton::clicked, this,
                &DigitalPage::previewAvatar);
        footerLayout->addWidget(previewLink, 0, Qt::AlignVCenter);
    }
    body->addWidget(footerRow);
    return card;
}

QWidget *DigitalPage::buildAvatarCard()
{
    auto *card = new Studio::SectionCard(Icons::Glyph::DigitalHuman,
                                          QStringLiteral("数字人形象"),
                                          m_studioScreen);
    QString avatarMeta = QStringLiteral("必填 · 上传正脸视频");
    if (hasAvatar()) {
        avatarMeta = QStringLiteral("%1 · %2")
                         .arg(m_project.avatar.name,
                              m_project.avatar.preset ? QStringLiteral("视频驱动")
                                                      : QStringLiteral("我的形象"));
    }
    card->setMeta(avatarMeta);
    auto *upload = new Button(QStringLiteral("上传视频"), Button::Ghost, card);
    upload->setCompact(true);
    upload->setLeadingGlyph(Icons::Glyph::Upload);
    upload->setToolTip(QStringLiteral("上传正脸视频，自动保存到我的形象"));
    connect(upload, &QAbstractButton::clicked, this,
            &DigitalPage::uploadAvatar);
    card->headerLayout()->addWidget(upload);
    card->setBodyMargins(QMargins(12, 12, 12, 12));
    auto *body = card->bodyLayout();

    // 形象库页签：预置形象 / 我的形象，两页共用同一套滚动与选中规则。
    auto makeAssetTabs = [this, card]() -> QWidget * {
        auto *host = new QWidget(card);
        auto *layout = new QVBoxLayout(host);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto *tabs = new DigitalUi::TabBar(
            {QStringLiteral("预置形象"), QStringLiteral("我的形象")},
            {int(presetAvatars().size()), int(m_myAvatars.size())}, host);
        tabs->setCurrentIndex(m_avatarTab == 1 ? 1 : 0);
        connect(tabs, &DigitalUi::TabBar::currentChanged, this,
                [this](int index) {
                    if (m_avatarTab == index) {
                        return;
                    }
                    m_avatarTab = index;
                    rebuildStudio();
                });
        layout->addWidget(tabs);
        layout->addSpacing(8);

        auto makeScroll = [host](QWidget *content, int rows) {
            auto *scroll = new QScrollArea(host);
            scroll->setFrameShape(QFrame::NoFrame);
            scroll->setWidgetResizable(true);
            scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
            scroll->setStyleSheet(QStringLiteral(
                "QScrollArea { background: transparent; border: none; }"
                "QScrollArea > QWidget > QWidget { background: transparent; }"));
            scroll->viewport()->setAutoFillBackground(false);
            const int rowHeight = 34;
            const int gap = 6;
            const int height =
                qMin(120, qMax(1, rows) * rowHeight
                              + qMax(0, rows - 1) * gap);
            scroll->setFixedHeight(height);
            scroll->setWidget(content);
            return scroll;
        };

        if (m_avatarTab == 0) {
            auto *content = new QWidget;
            auto *grid = new QGridLayout(content);
            grid->setContentsMargins(0, 0, 0, 0);
            grid->setHorizontalSpacing(6);
            grid->setVerticalSpacing(6);
            grid->setAlignment(Qt::AlignTop);
            const QVector<DigitalAvatar> &presets = presetAvatars();
            for (int index = 0; index < presets.size(); ++index) {
                const DigitalAvatar avatar = presets.at(index);
                auto *tile = new DigitalUi::AvatarPresetTile(
                    avatar, avatar.id == m_project.avatar.id, content);
                connect(tile, &QAbstractButton::clicked, this,
                        [this, avatar] { chooseAvatar(avatar); });
                grid->addWidget(tile, index / 3, index % 3);
            }
            for (int column = 0; column < 3; ++column) {
                grid->setColumnStretch(column, 1);
            }
            layout->addWidget(
                makeScroll(content, (presets.size() + 2) / 3));
        } else if (m_myAvatars.isEmpty()) {
            auto *empty = new QWidget(host);
            empty->setObjectName(QStringLiteral("digitalMyAvatarEmpty"));
            empty->setStyleSheet(
                QStringLiteral("#digitalMyAvatarEmpty { background:%1;"
                               " border:1px dashed %2; border-radius:7px; }")
                    .arg(Theme::alpha(Theme::Surface2, 0.20)
                             .name(QColor::HexArgb),
                         Theme::alpha(Theme::BorderStrong, 0.6)
                             .name(QColor::HexArgb)));
            auto *emptyLayout = new QHBoxLayout(empty);
            emptyLayout->setContentsMargins(10, 8, 10, 8);
            emptyLayout->setSpacing(8);
            auto *iconHost = new QWidget(empty);
            iconHost->setFixedSize(24, 24);
            auto *icon = DigitalUi::iconCircle(
                Icons::Glyph::DigitalHuman, 24, Theme::Text3, Theme::Surface1,
                Theme::Border, iconHost);
            icon->move(0, 0);
            emptyLayout->addWidget(iconHost, 0, Qt::AlignVCenter);
            auto *text = Ui::label(
                QStringLiteral("还没有我的形象 · 上传后会自动保存，可直接选择"),
                9, QFont::Normal, Theme::Text3, empty);
            text->setWordWrap(true);
            emptyLayout->addWidget(text, 1);
            layout->addWidget(empty);
        } else {
            auto *content = new QWidget;
            auto *grid = new QGridLayout(content);
            grid->setContentsMargins(0, 0, 0, 0);
            grid->setHorizontalSpacing(6);
            grid->setVerticalSpacing(6);
            grid->setAlignment(Qt::AlignTop);
            for (int index = 0; index < m_myAvatars.size(); ++index) {
                const DigitalAvatar avatar = m_myAvatars.at(index);
                auto *tile = new DigitalUi::MyAvatarTile(
                    avatar, avatar.id == m_project.avatar.id, content);
                connect(tile, &DigitalUi::MyAvatarTile::selectRequested, this,
                        [this, avatar] { chooseAvatar(avatar); });
                connect(tile, &DigitalUi::MyAvatarTile::renameRequested, this,
                        [this, avatar] { promptRenameMyAvatar(avatar); });
                connect(tile, &DigitalUi::MyAvatarTile::removeRequested, this,
                        [this, avatar] { removeMyAvatar(avatar); });
                grid->addWidget(tile, index / 2, index % 2);
            }
            for (int column = 0; column < 2; ++column) {
                grid->setColumnStretch(column, 1);
            }
            layout->addWidget(
                makeScroll(content, (m_myAvatars.size() + 1) / 2));
        }
        return host;
    };

    body->addWidget(makeAssetTabs());
    return card;
}

QWidget *DigitalPage::buildVoiceCard()
{
    auto *card = new Studio::SectionCard(Icons::Glyph::Mic,
                                          QStringLiteral("配音声音"),
                                          m_studioScreen);
    const DigitalVoice voice = getVoice(m_project.voiceId,
                                        m_project.clonedVoices);
    card->setMeta(voice.cloned
                      ? QStringLiteral("%1 · 我的声音").arg(voice.name)
                      : QStringLiteral("%1 · %2").arg(voice.name, voice.label));
    card->setBodyMargins(QMargins(12, 12, 12, 12));
    auto *body = card->bodyLayout();
    m_clonePlayButtons.clear();
    m_voiceOptionTiles.clear();

    auto *tabs = new DigitalUi::TabBar(
        {QStringLiteral("预置音色"), QStringLiteral("我的声音")},
        {int(presetVoices().size()), int(m_project.clonedVoices.size())},
        card);
    tabs->setCurrentIndex(m_voiceTab == 1 ? 1 : 0);
    connect(tabs, &DigitalUi::TabBar::currentChanged, this,
            [this](int index) {
                if (m_voiceTab == index) {
                    return;
                }
                m_voiceTab = index;
                rebuildStudio();
            });
    body->addWidget(tabs);
    body->addSpacing(8);

    if (m_voiceTab == 0) {
        // 搜索 + 性别筛选 + 命中数量：预设页默认展示全部可试听音色。
        auto *filterRow = new QWidget(card);
        auto *filterLayout = new QHBoxLayout(filterRow);
        filterLayout->setContentsMargins(0, 0, 0, 0);
        filterLayout->setSpacing(6);
        auto *searchHost = new QWidget(filterRow);
        searchHost->setFixedHeight(28);
        searchHost->setObjectName(QStringLiteral("digitalVoiceSearchInline"));
        searchHost->setStyleSheet(
            QStringLiteral("#digitalVoiceSearchInline { background:%1;"
                           " border:1px solid %2; border-radius:6px; }")
                .arg(Theme::alpha(Theme::Surface2, 0.60)
                         .name(QColor::HexArgb),
                     Theme::Border.name()));
        auto *searchLayout = new QHBoxLayout(searchHost);
        searchLayout->setContentsMargins(8, 0, 4, 0);
        searchLayout->setSpacing(5);
        searchLayout->addWidget(Studio::iconLabel(Icons::Glyph::Search, 10,
                                                   Theme::Text3, searchHost));
        auto *searchEdit = new QLineEdit(searchHost);
        searchEdit->setPlaceholderText(QStringLiteral("搜索音色名称或场景"));
        searchEdit->setText(m_voiceQuery);
        searchEdit->setStyleSheet(
            QStringLiteral("QLineEdit { background:transparent; border:none;"
                           " color:%1; selection-background-color:#4A63BC; }")
                .arg(Theme::Text1.name()));
        searchEdit->setFont(Theme::font(9));
        searchLayout->addWidget(searchEdit, 1);
        auto *clearSearch = new GlyphButton(Icons::Glyph::Close, 16, searchHost);
        clearSearch->setGlyphSize(9);
        clearSearch->setColors(Theme::Text3, Theme::Text1);
        clearSearch->setBackgroundColors(Qt::transparent, Theme::Surface3);
        clearSearch->setToolTipText(QStringLiteral("清空搜索"));
        clearSearch->setVisible(!m_voiceQuery.isEmpty());
        searchLayout->addWidget(clearSearch);
        filterLayout->addWidget(searchHost, 1);

        auto *genderControl = new Studio::SegmentedControl(filterRow);
        genderControl->setOptions({QStringLiteral("全部"),
                                   QStringLiteral("女声"),
                                   QStringLiteral("男声")});
        genderControl->setCompact(true);
        genderControl->setPixelSize(9);
        genderControl->setFixedWidth(126);
        genderControl->setCurrentIndex(qBound(0, m_voiceGender, 2));
        filterLayout->addWidget(genderControl, 0, Qt::AlignVCenter);
        auto *countLabel = DigitalUi::monoLabel(QString(), 8, Theme::Text3,
                                                 filterRow);
        filterLayout->addWidget(countLabel, 0, Qt::AlignVCenter);
        body->addWidget(filterRow);
        body->addSpacing(8);

        auto *gridHost = new QWidget(card);
        auto *grid = new QGridLayout(gridHost);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(6);
        grid->setVerticalSpacing(6);
        grid->setAlignment(Qt::AlignTop);

        auto *scroll = new QScrollArea(card);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        scroll->setStyleSheet(QStringLiteral(
            "QScrollArea { background: transparent; border: none; }"
            "QScrollArea > QWidget > QWidget { background: transparent; }"));
        scroll->viewport()->setAutoFillBackground(false);
        scroll->setFixedHeight(160);
        scroll->setWidget(gridHost);
        body->addWidget(scroll);

        auto rebuildList = [this, grid, gridHost, countLabel]() {
            while (QLayoutItem *item = grid->takeAt(0)) {
                if (QWidget *widget = item->widget()) {
                    widget->deleteLater();
                }
                delete item;
            }
            m_voiceOptionTiles.clear();
            const QString keyword = m_voiceQuery.trimmed().toLower();
            QVector<DigitalVoice> filtered;
            for (const DigitalVoice &item : presetVoices()) {
                if (m_voiceGender == 1
                    && item.gender != QStringLiteral("女")) {
                    continue;
                }
                if (m_voiceGender == 2
                    && item.gender != QStringLiteral("男")) {
                    continue;
                }
                if (!keyword.isEmpty()) {
                    const QString haystack =
                        QStringLiteral("%1 %2 %3 %4 %5 %6")
                            .arg(item.name, item.id, item.label,
                                 item.language, item.scene, item.gender)
                            .toLower();
                    if (!haystack.contains(keyword)) {
                        continue;
                    }
                }
                filtered.append(item);
            }
            countLabel->setText(QStringLiteral("%1/%2")
                                    .arg(filtered.size())
                                    .arg(presetVoices().size()));
            if (filtered.isEmpty()) {
                auto *empty = Ui::label(
                    QStringLiteral("没有找到匹配的预置音色，试试其他关键词或筛选条件"),
                    9, QFont::Normal, Theme::Text3, gridHost);
                empty->setAlignment(Qt::AlignCenter);
                empty->setMinimumHeight(112);
                grid->addWidget(empty, 0, 0, 1, 2);
                return;
            }
            for (int index = 0; index < filtered.size(); ++index) {
                const DigitalVoice item = filtered.at(index);
                auto *option = new DigitalUi::VoiceOptionTile(
                    item, item.id == m_project.voiceId,
                    item.id == m_project.voiceId, gridHost);
                option->setPlaying(item.id == m_sampleVoiceId);
                m_voiceOptionTiles.insert(item.id, option);
                connect(option, &QAbstractButton::clicked, this,
                        [this, id = item.id] {
                            chooseVoice(id);
                            toggleVoiceSample(id);
                        });
                grid->addWidget(option, index / 2, index % 2);
            }
        };
        connect(searchEdit, &QLineEdit::textChanged, this,
                [this, clearSearch, rebuildList](const QString &text) {
                    m_voiceQuery = text;
                    clearSearch->setVisible(!text.isEmpty());
                    rebuildList();
                });
        connect(clearSearch, &QAbstractButton::clicked, searchEdit,
                &QLineEdit::clear);
        connect(genderControl, &Studio::SegmentedControl::currentChanged, this,
                [this, rebuildList](int index) {
                    m_voiceGender = index;
                    rebuildList();
                });
        rebuildList();
    } else {
        auto *head = new QWidget(card);
        auto *headLayout = new QHBoxLayout(head);
        headLayout->setContentsMargins(0, 0, 0, 0);
        headLayout->setSpacing(6);
        headLayout->addWidget(Studio::iconLabel(
                                   Icons::Glyph::Sparkle, 10,
                                   Theme::alpha(Theme::Ai, 0.8), head),
                               0, Qt::AlignVCenter);
        auto *hint = new ElidedLabel(
            QStringLiteral("克隆后保存在这里，可直接选择"), head);
        hint->setPixelSize(9);
        hint->setTextColor(Theme::Text3);
        headLayout->addWidget(hint, 1);
        auto *cloneButton = new Button(QStringLiteral("克隆声音"),
                                       Button::Ghost, head);
        cloneButton->setCompact(true);
        cloneButton->setFixedHeight(24);
        cloneButton->setLeadingGlyph(Icons::Glyph::Mic);
        connect(cloneButton, &QAbstractButton::clicked, this,
                &DigitalPage::openCloneVoiceDialog);
        headLayout->addWidget(cloneButton, 0, Qt::AlignVCenter);
        body->addWidget(head);
        body->addSpacing(8);

        if (m_project.clonedVoices.isEmpty()) {
            auto *empty = new QWidget(card);
            empty->setObjectName(QStringLiteral("digitalMyVoiceEmpty"));
            empty->setStyleSheet(
                QStringLiteral("#digitalMyVoiceEmpty { background:%1;"
                               " border:1px dashed %2; border-radius:7px; }")
                    .arg(Theme::alpha(Theme::Surface2, 0.20)
                             .name(QColor::HexArgb),
                         Theme::alpha(Theme::BorderStrong, 0.6)
                             .name(QColor::HexArgb)));
            auto *emptyLayout = new QHBoxLayout(empty);
            emptyLayout->setContentsMargins(10, 8, 10, 8);
            emptyLayout->setSpacing(8);
            auto *iconHost = new QWidget(empty);
            iconHost->setFixedSize(24, 24);
            auto *icon = DigitalUi::iconCircle(
                Icons::Glyph::Mic, 24, Theme::Text3, Theme::Surface1,
                Theme::Border, iconHost);
            icon->move(0, 0);
            emptyLayout->addWidget(iconHost, 0, Qt::AlignVCenter);
            auto *text = Ui::label(
                QStringLiteral("还没有我的声音 · 点击「克隆声音」上传样本，创建后可直接选择"),
                9, QFont::Normal, Theme::Text3, empty);
            text->setWordWrap(true);
            emptyLayout->addWidget(text, 1);
            body->addWidget(empty);
        } else {
            auto *gridHost = new QWidget(card);
            auto *grid = new QGridLayout(gridHost);
            grid->setContentsMargins(0, 0, 0, 0);
            grid->setHorizontalSpacing(6);
            grid->setVerticalSpacing(6);
            for (int index = 0; index < m_project.clonedVoices.size();
                 ++index) {
                const DigitalVoice cloned = m_project.clonedVoices.at(index);
                const bool selected = cloned.id == m_project.voiceId;
                auto *cloneCard = new Card(
                    selected ? Theme::alpha(Theme::Primary, 0.12)
                             : Theme::alpha(Theme::Surface2, 0.45),
                    selected ? Theme::alpha(Theme::Primary, 0.5)
                             : Theme::Border,
                    7, gridHost);
                cloneCard->setHoverEnabled(true);
                cloneCard->setClickable(true);
                cloneCard->setHoverColors(
                    selected ? Theme::alpha(Theme::Primary, 0.12)
                             : Theme::alpha(Theme::Surface2, 0.45),
                    Theme::BorderStrong);
                cloneCard->contentLayout()->setContentsMargins(8, 6, 6, 6);
                auto *cloneRow = new QWidget(cloneCard);
                auto *cloneLayout = new QHBoxLayout(cloneRow);
                cloneLayout->setContentsMargins(0, 0, 0, 0);
                cloneLayout->setSpacing(6);
                cloneLayout->addWidget(
                    DigitalUi::voiceOrb(cloned, 22, cloneRow), 0,
                    Qt::AlignVCenter);
                auto *cloneTexts = new QVBoxLayout;
                cloneTexts->setContentsMargins(0, 0, 0, 0);
                cloneTexts->setSpacing(0);
                auto *cloneName = new ElidedLabel(cloned.name, cloneRow);
                cloneName->setPixelSize(10);
                cloneName->setFontWeight(QFont::Medium);
                cloneName->setTextColor(Theme::Text1);
                cloneTexts->addWidget(cloneName);
                cloneTexts->addWidget(Ui::label(
                    (cloned.gender.isEmpty()
                         ? QStringLiteral("我的声音")
                         : QStringLiteral("%1 · 我的声音").arg(cloned.gender))
                        + (cloned.sampleSrc.isEmpty()
                               ? QStringLiteral(" · 试听仅当次会话")
                               : QString()),
                    8, QFont::Normal, Theme::Text3, cloneRow));
                cloneLayout->addLayout(cloneTexts, 1);
                if (selected) {
                    cloneLayout->addWidget(Studio::tagLabel(
                        QStringLiteral("当前"), Theme::Primary,
                        Theme::alpha(Theme::Primary, 0.14), 7, cloneRow));
                }
                auto *play = new GlyphButton(
                    m_sampleVoiceId == cloned.id ? Icons::Glyph::Pause
                                                 : Icons::Glyph::Play,
                    20, cloneRow);
                m_clonePlayButtons.insert(cloned.id, play);
                play->setGlyphSize(9);
                play->setColors(Theme::Text3, Theme::Primary);
                play->setBackgroundColors(Theme::Surface1, Theme::Surface3);
                play->setToolTipText(
                    QStringLiteral("试听「%1」").arg(cloned.name));
                connect(play, &QAbstractButton::clicked, this,
                        [this, id = cloned.id] { toggleVoiceSample(id); });
                cloneLayout->addWidget(play, 0, Qt::AlignVCenter);
                auto *remove = new GlyphButton(Icons::Glyph::Trash, 20,
                                               cloneRow);
                remove->setGlyphSize(9);
                remove->setColors(Theme::Text3, Theme::Danger);
                remove->setBackgroundColors(Qt::transparent, Theme::Surface3);
                remove->setToolTipText(QStringLiteral("从我的声音删除"));
                connect(remove, &QAbstractButton::clicked, this,
                        [this, cloned] { removeClonedVoice(cloned); });
                cloneLayout->addWidget(remove, 0, Qt::AlignVCenter);
                cloneCard->contentLayout()->addWidget(cloneRow);
                connect(cloneCard, &Card::clicked, this,
                        [this, id = cloned.id] { chooseVoice(id); });
                grid->addWidget(cloneCard, index / 2, index % 2);
            }
            for (int column = 0; column < 2; ++column) {
                grid->setColumnStretch(column, 1);
            }
            body->addWidget(gridHost);
        }
    }

    body->addSpacing(10);
    auto *speedBox = new QWidget(card);
    speedBox->setObjectName(QStringLiteral("digitalVoiceSpeed"));
    speedBox->setStyleSheet(
        QStringLiteral("#digitalVoiceSpeed { background:%1; border:1px solid %2;"
                       " border-radius:7px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.45).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *speedLayout = new QVBoxLayout(speedBox);
    speedLayout->setContentsMargins(10, 8, 10, 8);
    speedLayout->setSpacing(0);
    auto *speedHead = new QWidget(speedBox);
    auto *speedHeadLayout = new QHBoxLayout(speedHead);
    speedHeadLayout->setContentsMargins(0, 0, 0, 0);
    speedHeadLayout->setSpacing(6);
    speedHeadLayout->addWidget(Studio::iconLabel(Icons::Glyph::Bolt, 10,
                                                  Theme::Primary, speedHead));
    speedHeadLayout->addWidget(Ui::label(QStringLiteral("配音语速"), 10,
                                          QFont::Medium, Theme::Text2,
                                          speedHead));
    m_voiceSpeedValue = new QLabel(speedBox);
    m_voiceSpeedValue->setFont(Theme::monoFont(9, QFont::Medium));
    m_voiceSpeedValue->setStyleSheet(
        QStringLiteral("color:%1; background:%2; border-radius:3px;"
                       " padding:1px 4px;")
            .arg(Theme::Primary.name(),
                 Theme::alpha(Theme::Primary, 0.14).name(QColor::HexArgb)));
    m_voiceSpeedValue->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    speedHeadLayout->addWidget(m_voiceSpeedValue, 0, Qt::AlignVCenter);
    m_voiceSpeedHint = new ElidedLabel(QString(), speedHead);
    m_voiceSpeedHint->setPixelSize(8);
    m_voiceSpeedHint->setTextColor(Theme::Text3);
    speedHeadLayout->addWidget(m_voiceSpeedHint, 1);
    auto *reset = new Button(QStringLiteral("默认"), Button::Ghost, speedHead);
    reset->setCompact(true);
    reset->setFixedHeight(22);
    reset->setLeadingGlyph(Icons::Glyph::Reset);
    reset->setToolTip(QStringLiteral("恢复默认语速 1.0×"));
    connect(reset, &QAbstractButton::clicked, this, [this] {
        setVoiceSpeed(1.0);
    });
    m_voiceSpeedReset = reset;
    speedHeadLayout->addWidget(reset, 0, Qt::AlignVCenter);
    speedLayout->addWidget(speedHead);
    speedLayout->addSpacing(6);

    m_voiceSpeedSlider = new QSlider(Qt::Horizontal, speedBox);
    m_voiceSpeedSlider->setRange(kVoiceSpeedMinTenths,
                                 kVoiceSpeedMaxTenths);
    m_voiceSpeedSlider->setSingleStep(1);
    m_voiceSpeedSlider->setPageStep(1);
    m_voiceSpeedSlider->setValue(
        qRound(clampVoiceSpeed(m_project.voiceSpeed) * 10.0));
    m_voiceSpeedSlider->setCursor(Qt::PointingHandCursor);
    m_voiceSpeedSlider->setStyleSheet(QStringLiteral(
        "QSlider { background:transparent; }"
        "QSlider::groove:horizontal { height:4px; background:%1;"
        " border-radius:2px; }"
        "QSlider::sub-page:horizontal { background:%2; border-radius:2px; }"
        "QSlider::add-page:horizontal { background:%1; border-radius:2px; }"
        "QSlider::handle:horizontal { width:12px; height:12px;"
        " margin:-4px 0; border-radius:6px; background:%3;"
        " border:2px solid %2; }")
                                   .arg(Theme::Surface3.name(),
                                        Theme::Primary.name(),
                                        Theme::Text1.name()));
    connect(m_voiceSpeedSlider, &QSlider::valueChanged, this,
            [this](int value) { setVoiceSpeed(value / 10.0); });
    speedLayout->addWidget(m_voiceSpeedSlider);

    auto *ticks = new QWidget(speedBox);
    auto *tickLayout = new QHBoxLayout(ticks);
    tickLayout->setContentsMargins(0, 2, 0, 0);
    tickLayout->setSpacing(0);
    tickLayout->addWidget(DigitalUi::monoLabel(QStringLiteral("0.5×"), 8,
                                                Theme::Text3, ticks));
    tickLayout->addStretch(1);
    tickLayout->addWidget(DigitalUi::monoLabel(QStringLiteral("1.0×"), 8,
                                                Theme::Text3, ticks));
    tickLayout->addStretch(1);
    tickLayout->addWidget(DigitalUi::monoLabel(QStringLiteral("1.5×"), 8,
                                                Theme::Text3, ticks));
    tickLayout->addStretch(1);
    tickLayout->addWidget(DigitalUi::monoLabel(QStringLiteral("2.0×"), 8,
                                                Theme::Text3, ticks));
    speedLayout->addWidget(ticks);
    body->addWidget(speedBox);

    updateVoiceSpeedUi();
    return card;
}

QWidget *DigitalPage::buildScriptCard()
{
    auto *card = new Studio::SectionCard(Icons::Glyph::Sparkle,
                                          QStringLiteral("AI 口播文案"),
                                          m_studioScreen);
    m_scriptMeta = card->metaLabel();
    m_regenerateButton = new Button(QStringLiteral("换一版"), Button::Ghost,
                                    card);
    m_regenerateButton->setCompact(true);
    m_regenerateButton->setLeadingGlyph(Icons::Glyph::Reset);
    m_regenerateButton->setToolTip(QStringLiteral("让 AI 换一版文案（沿用当前输入）"));
    connect(m_regenerateButton, &QAbstractButton::clicked, this,
            &DigitalPage::regenerateScript);
    card->headerLayout()->addWidget(m_regenerateButton);
    card->setBodyMargins(QMargins(12, 12, 12, 12));
    auto *body = card->bodyLayout();

    auto *promptBox = new QWidget(card);
    promptBox->setObjectName(QStringLiteral("digitalPromptBox"));
    promptBox->setStyleSheet(
        QStringLiteral("#digitalPromptBox { background:%1; border:1px solid %2;"
                       " border-radius:7px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.45).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *promptLayout = new QVBoxLayout(promptBox);
    promptLayout->setContentsMargins(8, 7, 8, 8);
    promptLayout->setSpacing(5);
    auto *promptHead = new QWidget(promptBox);
    auto *promptHeadLayout = new QHBoxLayout(promptHead);
    promptHeadLayout->setContentsMargins(0, 0, 0, 0);
    promptHeadLayout->setSpacing(5);
    promptHeadLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 9,
                                                   Theme::Ai, promptHead));
    promptHeadLayout->addWidget(Ui::label(QStringLiteral("文案提示词"), 9,
                                            QFont::Medium, Theme::Text2,
                                            promptHead));
    promptHeadLayout->addWidget(Ui::label(
        QStringLiteral("输入主题、观点，或直接粘贴参考文案"), 8, QFont::Normal,
        Theme::Text3, promptHead));
    promptHeadLayout->addStretch(1);
    auto *expand = new LinkLabel(QStringLiteral("放大"), promptHead);
    m_expandPromptButton = expand;
    expand->setPixelSize(9);
    expand->setTextColor(Theme::Text3);
    expand->setHoverColor(Theme::Text1);
    expand->setLeadingGlyph(Icons::Glyph::Expand, 9);
    expand->setUnderlineOnHover(false);
    connect(expand, &QAbstractButton::clicked, this,
            &DigitalPage::openPromptEditor);
    promptHeadLayout->addWidget(expand);
    promptLayout->addWidget(promptHead);

    auto *promptHost = new QWidget(promptBox);
    auto *promptStack = new QGridLayout(promptHost);
    promptStack->setContentsMargins(0, 0, 0, 0);
    m_promptEdit = new QTextEdit(promptHost);
    Studio::applyTextAreaStyle(m_promptEdit, true, 10);
    m_promptEdit->setPlaceholderText(
        QStringLiteral("输入主题或想表达的观点；也可以直接粘贴参考文案、直播"
                       "话术或产品资料，AI 会统一写成口播终稿"));
    m_promptEdit->setAcceptRichText(false);
    m_promptEdit->setFixedHeight(62);
    m_promptEdit->setPlainText(m_project.prompt);
    connect(m_promptEdit, &QTextEdit::textChanged, this,
            &DigitalPage::updatePromptFromEditor);
    promptStack->addWidget(m_promptEdit, 0, 0);
    m_promptCount = DigitalUi::monoLabel(QString(), 8,
                                         Theme::alpha(Theme::Text3, 0.7),
                                         promptHost);
    m_promptCount->setAlignment(Qt::AlignRight | Qt::AlignBottom);
    m_promptCount->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    promptStack->addWidget(m_promptCount, 0, 0);
    promptLayout->addWidget(promptHost);

    auto *promptBottom = new QWidget(promptBox);
    auto *promptBottomLayout = new QHBoxLayout(promptBottom);
    promptBottomLayout->setContentsMargins(0, 0, 0, 0);
    promptBottomLayout->setSpacing(6);
    auto *lockRow = new QWidget(promptBottom);
    auto *lockLayout = new QHBoxLayout(lockRow);
    lockLayout->setContentsMargins(0, 0, 0, 0);
    lockLayout->setSpacing(4);
    lockLayout->addWidget(Studio::iconLabel(
        Icons::Glyph::Lock, 9, Theme::alpha(Theme::Ai, 0.9), lockRow));
    lockLayout->addWidget(Ui::label(
        QStringLiteral("口播稿只由 AI 生成，不能手动撰写或修改"), 8,
        QFont::Normal, Theme::Text3, lockRow));
    promptBottomLayout->addWidget(lockRow, 1);
    m_generateButton = new Button(QStringLiteral("生成文案"), Button::Ai,
                                  promptBottom);
    m_generateButton->setCompact(true);
    m_generateButton->setLeadingGlyph(Icons::Glyph::Sparkle);
    m_generateButton->setToolTip(
        QStringLiteral("按当前输入生成口播稿（⌘/Ctrl + Enter）"));
    connect(m_generateButton, &QAbstractButton::clicked, this,
            &DigitalPage::generateScript);
    auto *shortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return),
                                   m_promptEdit);
    shortcut->setContext(Qt::WidgetShortcut);
    connect(shortcut, &QShortcut::activated, this, [this] {
        if (m_generateButton && m_generateButton->isEnabled()) {
            generateScript();
        }
    });
    promptBottomLayout->addWidget(m_generateButton, 0, Qt::AlignVCenter);
    promptLayout->addWidget(promptBottom);
    body->addWidget(promptBox);
    body->addSpacing(8);

    auto *scriptHost = new QWidget(card);
    scriptHost->setMinimumHeight(152);
    m_scriptStack = new QStackedWidget(scriptHost);
    m_scriptStack->setStyleSheet(
        QStringLiteral("QStackedWidget { background:transparent; }"));
    auto *scriptStackLayout = new QVBoxLayout(scriptHost);
    scriptStackLayout->setContentsMargins(0, 0, 0, 0);
    scriptStackLayout->addWidget(m_scriptStack);

    // 空状态。
    m_scriptEmpty = new QWidget(m_scriptStack);
    m_scriptEmpty->setObjectName(QStringLiteral("digitalScriptEmpty"));
    m_scriptEmpty->setStyleSheet(
        QStringLiteral("#digitalScriptEmpty { background:%1; border:1px dashed %2;"
                       " border-radius:7px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.2).name(QColor::HexArgb),
                 Theme::alpha(Theme::BorderStrong, 0.6).name(QColor::HexArgb)));
    auto *emptyLayout = new QVBoxLayout(m_scriptEmpty);
    emptyLayout->setContentsMargins(20, 18, 20, 18);
    emptyLayout->setSpacing(4);
    emptyLayout->setAlignment(Qt::AlignCenter);
    auto *emptyIconHost = new QWidget(m_scriptEmpty);
    emptyIconHost->setFixedSize(36, 36);
    auto *emptyIcon = DigitalUi::iconCircle(Icons::Glyph::Doc, 36,
                                             Theme::Text2, Theme::Surface2,
                                             Theme::BorderStrong, emptyIconHost);
    emptyIcon->move(0, 0);
    auto *emptySparkle = new QWidget(emptyIconHost);
    emptySparkle->setFixedSize(16, 16);
    emptySparkle->move(20, 20);
    emptySparkle->setObjectName(QStringLiteral("digitalDocSparkle"));
    emptySparkle->setStyleSheet(
        QStringLiteral("#digitalDocSparkle { background:#1B1509; border:1px solid %1;"
                       " border-radius:8px; }")
            .arg(Theme::alpha(Theme::Ai, 0.35).name(QColor::HexArgb)));
    auto *emptySparkleLayout = new QHBoxLayout(emptySparkle);
    emptySparkleLayout->setContentsMargins(0, 0, 0, 0);
    emptySparkleLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 9,
                                                     Theme::Ai, emptySparkle),
                                  0, Qt::AlignCenter);
    emptySparkle->raise();
    emptyLayout->addWidget(emptyIconHost, 0, Qt::AlignHCenter);
    emptyLayout->addWidget(Ui::label(QStringLiteral("AI 口播稿将显示在这里"), 11,
                                      QFont::Medium, Theme::Text1, m_scriptEmpty),
                           0, Qt::AlignHCenter);
    auto *emptyHint = Ui::label(
        QStringLiteral("输入提示词后，点击「生成文案」。也可以直接粘贴参考文案，"
                       "AI 会统一写成口播终稿；生成后只能换一版，不能手动编辑。"),
        9, QFont::Normal, Theme::Text3, m_scriptEmpty);
    emptyHint->setWordWrap(true);
    emptyHint->setAlignment(Qt::AlignCenter);
    emptyHint->setMaximumWidth(360);
    emptyHint->setMinimumHeight(46);
    emptyHint->setFixedHeight(46);
    emptyLayout->addWidget(emptyHint, 0, Qt::AlignHCenter);
    auto *emptyFeatures = new QWidget(m_scriptEmpty);
    auto *emptyFeaturesLayout = new QHBoxLayout(emptyFeatures);
    emptyFeaturesLayout->setContentsMargins(0, 0, 0, 0);
    emptyFeaturesLayout->setSpacing(12);
    emptyFeaturesLayout->addStretch(1);
    for (const QString &item :
         {QStringLiteral("自动分句"), QStringLiteral("关键词标注"),
          QStringLiteral("按字数估算时长")}) {
        auto *feature = new QWidget(emptyFeatures);
        auto *featureLayout = new QHBoxLayout(feature);
        featureLayout->setContentsMargins(0, 0, 0, 0);
        featureLayout->setSpacing(4);
        auto *dot = new QWidget(feature);
        dot->setFixedSize(4, 4);
        dot->setStyleSheet(QStringLiteral("background:%1;border-radius:2px;")
                               .arg(Theme::Ai.name()));
        featureLayout->addWidget(dot, 0, Qt::AlignVCenter);
        featureLayout->addWidget(Ui::label(item, 8, QFont::Normal,
                                            Theme::Text3, feature));
        emptyFeaturesLayout->addWidget(feature);
    }
    emptyFeaturesLayout->addStretch(1);
    emptyLayout->addWidget(emptyFeatures);
    m_scriptStack->addWidget(m_scriptEmpty);

    // 撰写中骨架。
    m_scriptSkeleton = new QWidget(m_scriptStack);
    m_scriptSkeleton->setObjectName(QStringLiteral("digitalScriptSkeleton"));
    m_scriptSkeleton->setStyleSheet(
        QStringLiteral("#digitalScriptSkeleton { background:#0C0E14;"
                       " border:1px solid %1; border-radius:7px; }")
            .arg(Theme::Border.name()));
    auto *skeletonLayout = new QVBoxLayout(m_scriptSkeleton);
    skeletonLayout->setContentsMargins(12, 12, 12, 10);
    skeletonLayout->setSpacing(8);
    auto *skeletonHead = new QHBoxLayout;
    skeletonHead->setContentsMargins(0, 0, 0, 0);
    skeletonHead->setSpacing(6);
    auto *pulse = new QWidget(m_scriptSkeleton);
    pulse->setFixedSize(6, 6);
    pulse->setStyleSheet(QStringLiteral("background:%1;border-radius:3px;")
                             .arg(Theme::Ai.name()));
    skeletonHead->addWidget(pulse, 0, Qt::AlignVCenter);
    skeletonHead->addWidget(Ui::label(QStringLiteral("正在按提示词撰写口播稿"), 10,
                                       QFont::Normal, Theme::Ai,
                                       m_scriptSkeleton));
    skeletonHead->addStretch(1);
    m_scriptSkeletonProgress = DigitalUi::monoLabel(QStringLiteral("0%"), 9,
                                                     Theme::Text3,
                                                     m_scriptSkeleton);
    skeletonHead->addWidget(m_scriptSkeletonProgress);
    skeletonLayout->addLayout(skeletonHead);
    for (const int widthPercent : {94, 100, 88, 72, 58}) {
        auto *lineHost = new QWidget(m_scriptSkeleton);
        auto *lineHostLayout = new QHBoxLayout(lineHost);
        lineHostLayout->setContentsMargins(0, 0, 0, 0);
        auto *line = new QWidget(lineHost);
        line->setFixedHeight(8);
        line->setStyleSheet(QStringLiteral("background:%1;border-radius:4px;")
                                .arg(Theme::Surface3.name()));
        lineHostLayout->addWidget(line, widthPercent);
        lineHostLayout->addStretch(100 - widthPercent);
        skeletonLayout->addWidget(lineHost);
    }
    skeletonLayout->addStretch(1);
    auto *skeletonBottom = new QWidget(m_scriptSkeleton);
    auto *skeletonBottomLayout = new QVBoxLayout(skeletonBottom);
    skeletonBottomLayout->setContentsMargins(0, 0, 0, 0);
    skeletonBottomLayout->setSpacing(5);
    m_scriptSkeletonBar = new ProgressBar(skeletonBottom);
    m_scriptSkeletonBar->setBarColor(Theme::Ai);
    m_scriptSkeletonBar->setValue(0);
    m_scriptSkeletonBar->setFixedHeight(2);
    skeletonBottomLayout->addWidget(m_scriptSkeletonBar);
    skeletonBottomLayout->addWidget(Ui::label(
        QStringLiteral("生成后会自动分句并标注关键词，可点「换一版」反复调整。"),
        8, QFont::Normal, Theme::Text3, skeletonBottom));
    skeletonLayout->addWidget(skeletonBottom);
    m_scriptStack->addWidget(m_scriptSkeleton);

    // 稿件展示。
    m_scriptPage = new QWidget(m_scriptStack);
    m_scriptPage->setObjectName(QStringLiteral("digitalScriptPage"));
    auto *pageLayout = new QVBoxLayout(m_scriptPage);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(0);
    auto *pageHead = new QWidget(m_scriptPage);
    pageHead->setObjectName(QStringLiteral("digitalScriptHead"));
    auto *pageHeadLayout = new QHBoxLayout(pageHead);
    pageHeadLayout->setContentsMargins(10, 6, 10, 6);
    pageHeadLayout->setSpacing(6);
    pageHeadLayout->addWidget(Studio::tagLabel(
        QStringLiteral("AI 生成"), Theme::Ai, Studio::aiSoft(), 8, pageHead));
    auto *readOnly = new QWidget(pageHead);
    auto *readOnlyLayout = new QHBoxLayout(readOnly);
    readOnlyLayout->setContentsMargins(0, 0, 0, 0);
    readOnlyLayout->setSpacing(3);
    readOnlyLayout->addWidget(Studio::iconLabel(Icons::Glyph::Lock, 9,
                                                 Theme::Text3, readOnly));
    readOnlyLayout->addWidget(Ui::label(QStringLiteral("只读稿件"), 8,
                                         QFont::Normal, Theme::Text3,
                                         readOnly));
    pageHeadLayout->addWidget(readOnly);
    pageHeadLayout->addStretch(1);
    m_scriptPageStats = DigitalUi::monoLabel(QString(), 8, Theme::Text3,
                                              pageHead);
    pageHeadLayout->addWidget(m_scriptPageStats);
    pageHeadLayout->addWidget(DigitalUi::copyButton(
        QStringLiteral("AI 口播文案"),
        [this] { copyText(m_project.script, QStringLiteral("AI 口播文案")); },
        pageHead));
    pageLayout->addWidget(pageHead);

    m_scriptLinesHost = new QWidget(m_scriptPage);
    m_scriptLinesHost->setStyleSheet(
        QStringLiteral("background:#0C0E14;"));
    m_scriptLinesLayout = new QVBoxLayout(m_scriptLinesHost);
    m_scriptLinesLayout->setContentsMargins(10, 8, 10, 8);
    m_scriptLinesLayout->setSpacing(4);
    m_scriptLinesLayout->setAlignment(Qt::AlignTop);
    const QStringList lines = scriptLines(m_project.script);
    const QStringList keywordList =
        keywords(m_project.script, getTemplate(m_project.templateId));
    for (int index = 0; index < lines.size(); ++index) {
        auto *lineRow = new QWidget(m_scriptLinesHost);
        auto *lineLayout = new QHBoxLayout(lineRow);
        lineLayout->setContentsMargins(0, 0, 0, 0);
        lineLayout->setSpacing(8);
        auto *number = DigitalUi::monoLabel(QString::number(index + 1), 8,
                                             Theme::alpha(Theme::Text3, 0.6),
                                             lineRow);
        number->setFixedWidth(14);
        number->setAlignment(Qt::AlignRight | Qt::AlignTop);
        lineLayout->addWidget(number, 0, Qt::AlignTop);
        auto *text = Ui::richLabel(
            DigitalUi::highlightedScriptHtml(lines.at(index), keywordList), 10,
            Theme::Text2, lineRow);
        text->setWordWrap(true);
        lineLayout->addWidget(text, 1);
        m_scriptLinesLayout->addWidget(lineRow);
    }
    auto *pageScroll = new QScrollArea(m_scriptPage);
    pageScroll->setFrameShape(QFrame::NoFrame);
    pageScroll->setWidgetResizable(true);
    pageScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    pageScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    pageScroll->setMaximumHeight(168);
    pageScroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background:#0C0E14; border:none; }"
        "QScrollArea > QWidget > QWidget { background:#0C0E14; }"));
    pageScroll->setWidget(m_scriptLinesHost);
    pageLayout->addWidget(pageScroll);

    m_scriptStaleBanner = new QWidget(m_scriptPage);
    m_scriptStaleBanner->setObjectName(
        QStringLiteral("digitalScriptStale"));
    m_scriptStaleBanner->setStyleSheet(
        QStringLiteral("#digitalScriptStale { background:%1; border-top:1px solid %2; }")
            .arg(Studio::aiSoft().name(QColor::HexArgb),
                 Theme::alpha(Theme::Ai, 0.25).name(QColor::HexArgb)));
    auto *staleLayout = new QHBoxLayout(m_scriptStaleBanner);
    staleLayout->setContentsMargins(10, 6, 10, 6);
    staleLayout->setSpacing(5);
    staleLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 10,
                                              Theme::Ai, m_scriptStaleBanner));
    auto *staleLabel = Ui::label(
        QStringLiteral("输入已更新，当前为旧稿件。请点击「重新生成」，新文案"
                       "生效后才能生成成片。"),
        9, QFont::Normal, Theme::Ai, m_scriptStaleBanner);
    staleLabel->setWordWrap(true);
    staleLayout->addWidget(staleLabel, 1);
    pageLayout->addWidget(m_scriptStaleBanner);

    m_scriptHint = new QWidget(m_scriptPage);
    m_scriptHint->setObjectName(QStringLiteral("digitalScriptHint"));
    m_scriptHint->setStyleSheet(
        QStringLiteral("#digitalScriptHint { background:#0C0E14;"
                       " border-top:1px solid %1; }")
            .arg(Theme::alpha(Theme::Border, 0.6).name(QColor::HexArgb)));
    auto *hintLayout = new QHBoxLayout(m_scriptHint);
    hintLayout->setContentsMargins(10, 6, 10, 6);
    hintLayout->setSpacing(5);
    hintLayout->addWidget(Studio::iconLabel(
        Icons::Glyph::Sparkle, 10, Theme::alpha(Theme::Ai, 0.8),
        m_scriptHint));
    auto *hintLabel = Ui::label(
        QStringLiteral("已按口播节奏自动分句，关键词将在字幕中高亮；如需调整"
                       "表达，点「换一版」。"),
        8, QFont::Normal, Theme::Text3, m_scriptHint);
    hintLabel->setWordWrap(true);
    hintLayout->addWidget(hintLabel, 1);
    pageLayout->addWidget(m_scriptHint);
    m_scriptStack->addWidget(m_scriptPage);
    body->addWidget(scriptHost);
    body->addSpacing(6);

    auto *statsRow = new QWidget(card);
    auto *statsLayout = new QHBoxLayout(statsRow);
    statsLayout->setContentsMargins(0, 0, 0, 0);
    statsLayout->setSpacing(7);
    m_scriptStats = Ui::richLabel(QString(), 9, Theme::Text3, statsRow);
    statsLayout->addWidget(m_scriptStats, 1);
    auto *savedRow = new QWidget(statsRow);
    auto *savedLayout = new QHBoxLayout(savedRow);
    savedLayout->setContentsMargins(0, 0, 0, 0);
    savedLayout->setSpacing(3);
    savedLayout->addWidget(Studio::iconLabel(Icons::Glyph::Check, 9,
                                              Theme::Success, savedRow));
    m_scriptSave = Ui::label(QStringLiteral("输入随项目自动保存"), 9,
                             QFont::Normal, Theme::Success, savedRow);
    savedLayout->addWidget(m_scriptSave);
    statsLayout->addWidget(savedRow, 0);
    body->addWidget(statsRow);

    refreshScriptState();
    return card;
}

QWidget *DigitalPage::buildTemplateCard()
{
    auto *card = new Studio::SectionCard(Icons::Glyph::Palette,
                                          QStringLiteral("包装模板"),
                                          m_studioScreen);
    const DigitalTemplate selected = getTemplate(m_project.templateId);
    card->setMeta(QStringLiteral("已选：%1").arg(selected.name));
    card->setBodyMargins(QMargins(12, 12, 12, 12));
    auto *body = card->bodyLayout();
    const AvatarLook look = hasAvatar() ? m_project.avatar.look
                                        : AvatarLook::Luna;
    auto *gridHost = new QWidget(card);
    auto *grid = new QGridLayout(gridHost);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(8);
    const QVector<DigitalTemplate> list = templates();
    for (int index = 0; index < list.size(); ++index) {
        const DigitalTemplate tmpl = list.at(index);
        auto *tile = new DigitalUi::TemplateTileButton(
            tmpl.id, look, tmpl.id == m_project.templateId, gridHost);
        connect(tile, &QAbstractButton::clicked, this,
                [this, id = tmpl.id] { chooseTemplate(id); });
        grid->addWidget(tile, 0, index);
        grid->setColumnStretch(index, 1);
    }
    body->addWidget(gridHost);
    body->addSpacing(6);
    auto *hintRow = new QWidget(card);
    auto *hintLayout = new QHBoxLayout(hintRow);
    hintLayout->setContentsMargins(2, 0, 2, 0);
    hintLayout->setSpacing(4);
    hintLayout->addWidget(Studio::iconLabel(
        Icons::Glyph::Palette, 10, Theme::alpha(Theme::Ai, 0.8), hintRow));
    auto *hint = new ElidedLabel(
        QStringLiteral("模板决定标题、字幕、装饰与 BGM 的包装方式，不影响 AI 文案。"),
        hintRow);
    hint->setPixelSize(8);
    hint->setTextColor(Theme::Text3);
    hintLayout->addWidget(hint, 1);
    body->addWidget(hintRow);
    return card;
}

QWidget *DigitalPage::buildStudioFooter()
{
    auto *footer = new QWidget(m_studioScreen);
    footer->setFixedHeight(52);
    footer->setObjectName(QStringLiteral("digitalStudioFooter"));
    footer->setStyleSheet(
        QStringLiteral("#digitalStudioFooter { background:%1; }")
            .arg(Theme::Surface1.name()));
    auto *layout = new QHBoxLayout(footer);
    layout->setContentsMargins(22, 0, 22, 0);
    layout->setSpacing(12);

    auto *texts = new QVBoxLayout;
    texts->setContentsMargins(0, 0, 0, 0);
    texts->setSpacing(1);
    m_footerSummary = new ElidedLabel(QString(), footer);
    m_footerSummary->setPixelSize(10);
    m_footerSummary->setTextColor(Theme::Text2);
    texts->addWidget(m_footerSummary);
    m_footerHint = Ui::label(QString(), 9, QFont::Normal, Theme::Text3, footer);
    texts->addWidget(m_footerHint);
    layout->addLayout(texts, 1);

    m_startButton = new Button(QStringLiteral("一键生成"), Button::Primary,
                               footer);
    m_startButton->setLeadingGlyph(Icons::Glyph::Sparkle);
    connect(m_startButton, &QAbstractButton::clicked, this,
            &DigitalPage::startGeneration);
    layout->addWidget(m_startButton);
    return footer;
}

void DigitalPage::refreshStudioState()
{
    if (!m_studioDescription || !m_stepRail || !m_footerSummary) {
        return;
    }
    m_studioDescription->setText(headerDescription());
    m_stepRail->setActiveStep(activeStep());
    const QStringList stepLabels = {QStringLiteral("形象与声音"),
                                    QStringLiteral("AI 口播文案"),
                                    QStringLiteral("包装成片")};
    if (m_studioStepLabel) {
        m_studioStepLabel->setText(stepLabels.value(activeStep() - 1));
    }
    refreshScriptState();
    refreshFooter();
}

void DigitalPage::refreshScriptState()
{
    if (!m_scriptMeta || !m_scriptStack) {
        return;
    }
    const StudioData::MixcutScriptStats stats =
        scriptStats(m_project.script, m_project.voiceSpeed);
    const bool analyzing = m_project.analysis == Analysis::Generating;
    const bool hasScript = stats.chars > 0;
    const bool stale = m_project.scriptStale && hasScript;
    const bool hasInput = !m_project.prompt.trimmed().isEmpty();

    if (analyzing) {
        m_scriptMeta->setText(hasScript ? QStringLiteral("正在重写…")
                                        : QStringLiteral("AI 正在写稿…"));
    } else if (hasScript) {
        m_scriptMeta->setText(QStringLiteral("%1 字 · %2 句")
                                  .arg(stats.chars)
                                  .arg(stats.sentences));
    } else {
        m_scriptMeta->setText(QStringLiteral("仅支持 AI 生成"));
    }

    if (m_promptCount) {
        m_promptCount->setText(
            QStringLiteral("%1 字").arg(m_project.prompt.trimmed().size()));
    }
    if (m_promptEdit) {
        m_promptEdit->setEnabled(!analyzing);
    }
    if (m_generateButton) {
        m_generateButton->setText(analyzing
                                     ? QStringLiteral("生成中…")
                                     : (stale || hasScript
                                            ? QStringLiteral("重新生成")
                                            : QStringLiteral("生成文案")));
        m_generateButton->setEnabled(hasInput && !analyzing);
        m_generateButton->setToolTip(
            !hasInput ? QStringLiteral("请先输入提示词")
                      : (analyzing
                             ? QStringLiteral("AI 正在写稿")
                             : QStringLiteral("按当前输入生成口播稿"
                                              "（⌘/Ctrl + Enter）")));
    }
    if (m_expandPromptButton) {
        m_expandPromptButton->setEnabled(!analyzing);
        m_expandPromptButton->setDisabledVisual(analyzing);
    }
    if (m_regenerateButton) {
        m_regenerateButton->setEnabled(!analyzing && hasScript && hasInput);
        m_regenerateButton->setToolTip(
            hasScript ? QStringLiteral("让 AI 换一版文案（沿用当前输入）")
                      : QStringLiteral("生成文案后可换一版"));
    }

    m_scriptStack->setCurrentWidget(analyzing
                                        ? m_scriptSkeleton
                                        : (hasScript ? m_scriptPage
                                                     : m_scriptEmpty));
    if (m_scriptPageStats) {
        m_scriptPageStats->setText(
            QStringLiteral("%1 字 · 约 %2").arg(stats.chars)
                .arg(stats.durationLabel));
    }
    if (m_scriptStaleBanner) {
        m_scriptStaleBanner->setVisible(stale);
    }
    if (m_scriptHint) {
        m_scriptHint->setVisible(!stale);
    }
    if (m_scriptStats) {
        m_scriptStats->setText(
            hasScript
                ? QStringLiteral(
                      "%1 字 <span style=\"color:%2;\">·</span> %3 句 "
                      "<span style=\"color:%2;\">·</span> 预计口播 "
                      "<b style=\"color:%4;\">%5</b> "
                      "<span style=\"color:%2;\">·</span> 生成时按句切字幕")
                      .arg(stats.chars)
                      .arg(Theme::BorderStrong.name())
                      .arg(stats.sentences)
                      .arg(Theme::Text2.name(), stats.durationLabel)
                : QStringLiteral("示例文案约 120 字 · 成片约 60 秒，"
                                 "可在生成前反复换稿"));
    }
    if (m_scriptSave) {
        m_scriptSave->setVisible(hasInput);
    }
    refreshScriptProgress();
}

void DigitalPage::refreshScriptProgress()
{
    if (!m_scriptSkeletonProgress) {
        return;
    }
    const int progress = qBound(0, m_analysisProgress, 100);
    m_scriptSkeletonProgress->setText(QStringLiteral("%1%").arg(progress));
    if (m_scriptSkeletonBar) {
        m_scriptSkeletonBar->setValue(progress);
    }
}

void DigitalPage::refreshFooter()
{
    if (!m_footerSummary || !m_footerHint) {
        return;
    }
    m_footerSummary->setText(footerSummary());
    m_footerHint->setText(footerHint());
    if (m_startButton) {
        m_startButton->setEnabled(canStart());
        m_startButton->setText(m_project.analysis == Analysis::Generating
                                   ? QStringLiteral("文案生成中…")
                                   : QStringLiteral("一键生成"));
        QString tooltip;
        if (canStart()) {
            const QString speedNote =
                qFuzzyCompare(clampVoiceSpeed(m_project.voiceSpeed), 1.0)
                    ? QString()
                    : QStringLiteral("（%1 语速）")
                          .arg(voiceSpeedLabel(m_project.voiceSpeed));
            tooltip =
                QStringLiteral("套用「%1」模板，生成「%2」配音%3并合成数字人成片"
                               "（语音、口型与云渲染按量计费）")
                    .arg(getTemplate(m_project.templateId).name,
                         getVoice(m_project.voiceId,
                                  m_project.clonedVoices).name,
                         speedNote);
        } else if (m_project.analysis == Analysis::Generating) {
            tooltip = QStringLiteral("AI 正在撰写文案");
        } else if (!hasAvatar()) {
            tooltip = QStringLiteral("请先选择预置数字人或上传数字人形象");
        } else if (m_project.avatar.sample) {
            tooltip = QStringLiteral(
                "示例形象仅用于界面预览，请选择预置数字人或上传本地正脸视频");
        } else if (m_project.avatar.preset && !avatarReady()) {
            tooltip = avatarDownloading()
                ? QStringLiteral("预置数字人视频正在下载，请稍候")
                : QStringLiteral("预置数字人视频尚未下载，请先点击「%1」")
                      .arg(m_avatarDownloadError.isEmpty()
                               ? QStringLiteral("下载形象")
                               : QStringLiteral("重试下载"));
        } else if (!avatarReady()) {
            tooltip = QStringLiteral("人像视频文件不存在，请重新上传");
        } else if (m_project.scriptStale) {
            tooltip = QStringLiteral("请重新生成 AI 文案");
        } else {
            tooltip = QStringLiteral("请先生成 AI 口播文案");
        }
        m_startButton->setToolTip(tooltip);
    }
}

void DigitalPage::refreshVoiceSampleButton()
{
    if (!m_voiceSampleButton) {
        return;
    }
    const bool playing = !m_sampleVoiceId.isEmpty()
        && m_sampleVoiceId == m_project.voiceId;
    m_voiceSampleButton->setText(playing ? QStringLiteral("暂停")
                                         : QStringLiteral("试听"));
    m_voiceSampleButton->setLeadingGlyph(playing ? Icons::Glyph::Pause
                                                 : Icons::Glyph::Play);
    for (auto it = m_clonePlayButtons.constBegin();
         it != m_clonePlayButtons.constEnd(); ++it) {
        if (it.value()) {
            it.value()->setGlyph(it.key() == m_sampleVoiceId
                                     ? Icons::Glyph::Pause
                                     : Icons::Glyph::Play);
        }
    }
    for (auto it = m_voiceOptionTiles.constBegin();
         it != m_voiceOptionTiles.constEnd(); ++it) {
        if (it.value()) {
            it.value()->setPlaying(it.key() == m_sampleVoiceId);
        }
    }
}

bool DigitalPage::startProject()
{
    return beginProject(false);
}

bool DigitalPage::startSampleProject()
{
    if (beginProject(true)) {
        emit toastRequested(
            QStringLiteral("已载入示例项目；真实生成需上传本地正脸视频"));
        return true;
    }
    return false;
}

bool DigitalPage::beginProject(bool sample)
{
    if (isRunning()) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("开始新项目"),
            QStringLiteral("当前有正在生成的数字人口播，开始新项目会取消它，"
                           "是否继续？"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            return false;
        }
        stopPipeline();
    }
    stopScriptTask();
    stopAvatarDownload();
    m_avatarDownloadError.clear();
    m_scriptTimer->stop();
    m_playTimer->stop();
    stopVoiceSample();
    m_playing = false;
    m_playProgress = 0.0;

    const QString voiceId = m_project.voiceId;
    const double voiceSpeed = m_project.voiceSpeed;
    const QVector<DigitalVoice> cloned = m_project.clonedVoices;
    const QString templateId = m_project.templateId;
    const QString ratio = m_project.ratio;
    m_project = defaultProject();
    m_project.voiceId = voiceId;
    m_project.voiceSpeed = voiceSpeed;
    m_project.clonedVoices = cloned;
    m_project.templateId = templateId;
    m_project.ratio = ratio;
    m_avatarTab = 0;
    m_voiceTab = 0;
    m_voiceQuery.clear();
    m_voiceGender = 0;
    if (sample) {
        m_project.hasAvatar = true;
        m_project.avatar = demoAvatar();
        m_project.prompt = QStringLiteral("夏天通勤防晒怎么选");
        m_project.analysis = Analysis::Ready;
        m_project.script = DigitalData::generateScript(m_project.prompt, 0);
        m_project.scriptStale = false;
    }
    m_analysisProgress = sample ? 100 : 0;
    m_scriptVariant = 0;
    m_hasResult = false;
    m_hasRun = false;
    showStudio();
    return true;
}

void DigitalPage::chooseAvatar(const DigitalAvatar &avatar)
{
    stopAvatarDownload();
    m_avatarDownloadError.clear();
    bool newlySaved = false;
    if (!avatar.preset) {
        // 上传的正脸视频自动保存为「我的形象」，跨项目与重启复用。
        bool replaced = false;
        for (int index = 0; index < m_myAvatars.size(); ++index) {
            if (m_myAvatars.at(index).id == avatar.id) {
                m_myAvatars[index] = avatar;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            m_myAvatars.prepend(avatar);
            newlySaved = true;
        }
        saveMyAvatars();
        m_avatarTab = 1;
    }
    m_project.hasAvatar = true;
    m_project.avatar = avatar;
    // 预置数字人优先复用本地缓存；首次选择时才下载。
    Digital::AvatarCache::applyLocalState(&m_project.avatar);
    if (m_project.avatar.preset && !avatarReady()) {
        startAvatarDownload(m_project.avatar, false);
        emit toastRequested(
            QStringLiteral("已选择预置数字人「%1」，正在下载视频…")
                .arg(avatar.name));
    } else if (m_project.avatar.preset) {
        emit toastRequested(
            QStringLiteral("已选择数字人形象「%1」，生成时按配音自动驱动口型")
                .arg(avatar.name));
    } else {
        emit toastRequested(
            newlySaved
                ? QStringLiteral("已上传「%1」并保存到我的形象，后续项目可直接选择")
                      .arg(avatar.name)
                : QStringLiteral("已切换为我的形象「%1」").arg(avatar.name));
    }
    rebuildStudio();
}

void DigitalPage::removeAvatar()
{
    stopAvatarDownload();
    m_avatarDownloadError.clear();
    const DigitalAvatar current = m_project.avatar;
    m_project.hasAvatar = false;
    m_project.avatar = DigitalAvatar();
    if (!current.preset && !current.id.isEmpty()) {
        emit toastRequested(
            QStringLiteral("已取消使用「%1」，仍可在我的形象中重新选择")
                .arg(current.name));
    }
    rebuildStudio();
}

void DigitalPage::removeMyAvatar(const DigitalAvatar &avatar)
{
    if (avatar.id.isEmpty()) {
        return;
    }
    const bool inUse = m_project.avatar.id == avatar.id;
    const auto answer = QMessageBox::question(
        this, QStringLiteral("删除我的形象"),
        inUse ? QStringLiteral("「%1」正在使用，删除后将取消使用，是否继续？")
                    .arg(avatar.name)
              : QStringLiteral("从我的形象中删除「%1」？").arg(avatar.name),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }
    QVector<DigitalAvatar> remaining;
    for (const DigitalAvatar &item : m_myAvatars) {
        if (item.id != avatar.id) {
            remaining.append(item);
        }
    }
    m_myAvatars = remaining;
    if (inUse) {
        m_project.hasAvatar = false;
        m_project.avatar = DigitalAvatar();
    }
    saveMyAvatars();
    emit toastRequested(
        inUse ? QStringLiteral("已从我的形象删除「%1」，并取消使用")
                    .arg(avatar.name)
              : QStringLiteral("已从我的形象删除「%1」").arg(avatar.name));
    rebuildStudio();
}

void DigitalPage::promptRenameMyAvatar(const DigitalAvatar &avatar)
{
    auto *host = window();
    if (!host || avatar.id.isEmpty()) {
        return;
    }
    auto *overlay = new ModalOverlay(host);
    auto *card = new ModalCard(QStringLiteral("重命名我的形象"), 440);
    card->titleLayout()->insertWidget(
        0, Studio::iconLabel(Icons::Glyph::Pencil, 14, Theme::Ai, card));

    auto *info = new QWidget(card);
    info->setObjectName(QStringLiteral("digitalRenameInfo"));
    info->setStyleSheet(
        QStringLiteral("#digitalRenameInfo { background:%1; border:1px solid %2;"
                       " border-radius:8px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.45)
                     .name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *infoLayout = new QHBoxLayout(info);
    infoLayout->setContentsMargins(10, 10, 10, 10);
    infoLayout->setSpacing(10);
    infoLayout->addWidget(DigitalUi::avatarMarkWidget(avatar, 32, info), 0,
                          Qt::AlignVCenter);
    auto *infoTexts = new QVBoxLayout;
    infoTexts->setContentsMargins(0, 0, 0, 0);
    infoTexts->setSpacing(2);
    infoTexts->addWidget(Ui::label(QStringLiteral("形象名称"), 10,
                                    QFont::Medium, Theme::Text1, info));
    auto *infoHint = Ui::label(
        QStringLiteral("用于在我的形象中识别，也会同步显示在预览与成片信息中。"),
        9, QFont::Normal, Theme::Text3, info);
    infoHint->setWordWrap(true);
    infoTexts->addWidget(infoHint);
    infoLayout->addLayout(infoTexts, 1);
    card->contentLayout()->addWidget(info);
    card->contentLayout()->addSpacing(10);

    auto *edit = new QLineEdit(card);
    edit->setText(avatar.name);
    edit->setMaxLength(20);
    edit->setPlaceholderText(QStringLiteral("例如：我的主播形象"));
    edit->setFont(Theme::font(11));
    edit->setFixedHeight(32);
    edit->setStyleSheet(
        QStringLiteral("QLineEdit { background:%1; border:1px solid %2;"
                       " border-radius:7px; padding:0 10px; color:%3;"
                       " selection-background-color:#4A63BC; }"
                       "QLineEdit:focus { border:1px solid %4; }")
            .arg(Theme::alpha(Theme::Surface2, 0.60).name(QColor::HexArgb),
                 Theme::Border.name(), Theme::Text1.name(),
                 Theme::Primary.name()));
    card->contentLayout()->addWidget(edit);
    card->contentLayout()->addSpacing(6);

    auto *hintRow = new QWidget(card);
    auto *hintLayout = new QHBoxLayout(hintRow);
    hintLayout->setContentsMargins(0, 0, 0, 0);
    hintLayout->setSpacing(6);
    hintLayout->addWidget(Ui::label(QStringLiteral("Enter 保存 · Esc 取消"), 9,
                                     QFont::Normal, Theme::Text3, hintRow));
    hintLayout->addStretch(1);
    auto *count = DigitalUi::monoLabel(
        QStringLiteral("%1 字").arg(edit->text().trimmed().size()), 9,
        Theme::Text3, hintRow);
    hintLayout->addWidget(count);
    card->contentLayout()->addWidget(hintRow);

    auto *save = new Button(QStringLiteral("保存"), Button::Primary, card);
    auto *cancel = new Button(QStringLiteral("取消"), Button::Default, card);
    save->setEnabled(!edit->text().trimmed().isEmpty());
    connect(edit, &QLineEdit::textChanged, this,
            [edit, count, save] {
                const int length = edit->text().trimmed().size();
                count->setText(QStringLiteral("%1 字").arg(length));
                save->setEnabled(length > 0);
            });
    connect(cancel, &QAbstractButton::clicked, overlay,
            &ModalOverlay::closeModal);
    connect(edit, &QLineEdit::returnPressed, save, &QAbstractButton::click);
    connect(save, &QAbstractButton::clicked, this,
            [this, overlay, edit, avatar] {
                const QString name = edit->text().trimmed();
                if (name.isEmpty()) {
                    return;
                }
                renameMyAvatar(avatar, name);
                overlay->closeModal();
            });
    card->addFooterButton(cancel);
    card->addFooterButton(save);
    overlay->showModal(card);
    edit->setFocus();
    edit->selectAll();
}

void DigitalPage::renameMyAvatar(const DigitalAvatar &avatar,
                                 const QString &name)
{
    const QString nextName = name.trimmed().left(20);
    if (avatar.id.isEmpty() || nextName.isEmpty()) {
        return;
    }
    for (DigitalAvatar &item : m_myAvatars) {
        if (item.id == avatar.id) {
            item.name = nextName;
        }
    }
    if (m_project.avatar.id == avatar.id) {
        m_project.avatar.name = nextName;
    }
    saveMyAvatars();
    emit toastRequested(QStringLiteral("已重命名为「%1」").arg(nextName));
    rebuildStudio();
}

void DigitalPage::previewAvatar()
{
    if (!hasAvatar()) {
        return;
    }
    if (m_project.avatar.sample) {
        emit toastRequested(
            QStringLiteral("示例形象仅用于界面预览，请选择预置数字人或上传"
                           "本地正脸视频"));
        return;
    }
    if (avatarReady()) {
        emit previewRequested(m_project.avatar.name,
                              m_project.avatar.filePath, true);
        return;
    }
    if (m_project.avatar.preset) {
        if (avatarDownloading()
            && m_avatarDownloadingId == m_project.avatar.id) {
            m_previewAfterAvatarDownload = true;
            emit toastRequested(
                QStringLiteral("正在下载预置数字人视频，完成后自动播放预览"));
            return;
        }
        startAvatarDownload(m_project.avatar, true);
        emit toastRequested(QStringLiteral("正在下载预置数字人「%1」…")
                                .arg(m_project.avatar.name));
        rebuildStudio();
        return;
    }
    emit toastRequested(QStringLiteral("人像视频文件不存在，请重新上传"));
}

void DigitalPage::startAvatarDownload(const DigitalAvatar &avatar,
                                      bool previewAfter)
{
    stopAvatarDownload();
    m_previewAfterAvatarDownload = previewAfter;
    m_avatarDownloadingId = avatar.id;
    m_avatarDownloadProgress = -1;
    m_avatarDownloadError.clear();

    auto *task = new Digital::AvatarDownloadTask(avatar.id);
    auto *thread = new QThread;
    task->moveToThread(thread);
    connect(thread, &QThread::started, task,
            &Digital::AvatarDownloadTask::run);
    connect(task, &Digital::AvatarDownloadTask::progress, this,
            &DigitalPage::onAvatarDownloadProgress);
    connect(task, &Digital::AvatarDownloadTask::finished, this,
            &DigitalPage::onAvatarDownloadFinished);
    connect(thread, &QThread::finished, task, &QObject::deleteLater);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    m_avatarTask = task;
    m_avatarThread = thread;
    thread->start();
}

void DigitalPage::stopAvatarDownload()
{
    if (m_avatarTask) {
        disconnect(m_avatarTask, nullptr, this, nullptr);
        m_avatarTask->cancel();
        m_avatarTask = nullptr;
    }
    if (m_avatarThread) {
        // 取消后下载会在 120ms 内中断，线程随后自行退出并删除。
        m_avatarThread->quit();
        m_avatarThread = nullptr;
    }
    m_avatarDownloadingId.clear();
    m_avatarDownloadProgress = -1;
    m_previewAfterAvatarDownload = false;
}

void DigitalPage::onAvatarDownloadProgress(qint64 received, qint64 total)
{
    if (!m_avatarTask || (sender() && sender() != m_avatarTask)
        || m_avatarDownloadingId.isEmpty() || total <= 0) {
        return;
    }
    const int percent = int(qBound<qint64>(
        qint64(0), received * 100 / total, qint64(100)));
    if (percent == m_avatarDownloadProgress) {
        return;
    }
    m_avatarDownloadProgress = percent;
    if (m_avatarDownloadMeta) {
        m_avatarDownloadMeta->setText(
            QStringLiteral("正在下载预置数字人视频 %1%").arg(percent));
    }
    refreshFooter();
}

void DigitalPage::onAvatarDownloadFinished(bool success,
                                           const QString &avatarId,
                                           const QString &error)
{
    if (!m_avatarTask || (sender() && sender() != m_avatarTask)
        || avatarId != m_avatarDownloadingId) {
        return;
    }
    const bool previewAfter = m_previewAfterAvatarDownload;
    m_avatarTask = nullptr;
    if (m_avatarThread) {
        m_avatarThread->quit();
        m_avatarThread = nullptr;
    }
    m_avatarDownloadingId.clear();
    m_avatarDownloadProgress = -1;
    m_previewAfterAvatarDownload = false;

    if (!success) {
        m_avatarDownloadError = error;
        Telemetry::reportRuntimeError(
            QStringLiteral("avatar_download"),
            QStringLiteral("预置数字人视频下载失败"),
            QStringLiteral("avatarId=%1; error=%2").arg(avatarId, error), avatarId,
            QStringLiteral("download"),
            error.contains(QStringLiteral("已取消")));
        if (m_project.avatar.id == avatarId) {
            emit toastRequested(
                QStringLiteral("预置数字人视频下载失败：%1").arg(error));
            rebuildStudio();
        }
        return;
    }
    m_avatarDownloadError.clear();
    if (m_project.avatar.id != avatarId) {
        return;
    }
    Digital::AvatarCache::applyLocalState(&m_project.avatar);
    emit toastRequested(
        QStringLiteral("预置数字人「%1」已下载到本地，可直接预览")
            .arg(m_project.avatar.name));
    rebuildStudio();
    if (previewAfter && avatarReady()) {
        emit previewRequested(m_project.avatar.name,
                              m_project.avatar.filePath, true);
    }
}

void DigitalPage::uploadAvatar()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("上传正脸视频"), QString(),
        QStringLiteral("视频文件 (*.mp4 *.mov *.m4v *.webm *.avi *.mkv)"));
    if (path.isEmpty()) {
        return;
    }
    if (!isDigitalVideoFile(path)) {
        emit toastRequested(QStringLiteral("请上传正脸视频（MP4 / MOV）"));
        return;
    }
    const QFileInfo info(path);
    chooseAvatar(avatarFromFile(path, info.size(), m_myAvatars.size()));
}

void DigitalPage::chooseVoice(const QString &voiceId)
{
    if (m_project.voiceId == voiceId) {
        return;
    }
    const DigitalVoice voice = getVoice(voiceId, m_project.clonedVoices);
    m_project.voiceId = voiceId;
    saveClonedVoices();
    emit toastRequested(
        QStringLiteral("已选择音色「%1 · %2」，生成时按文案自动配音")
            .arg(voice.name, voice.cloned ? QStringLiteral("克隆")
                                          : voice.label));
    rebuildStudio();
}

void DigitalPage::addClonedVoice(const DigitalVoice &voice)
{
    QVector<DigitalVoice> others = m_project.clonedVoices;
    for (int index = others.size() - 1; index >= 0; --index) {
        if (others.at(index).id == voice.id) {
            others.removeAt(index);
        }
    }
    others.prepend(voice);
    m_project.clonedVoices = others;
    m_project.voiceId = voice.id;
    m_voiceTab = 1;
    saveClonedVoices();
    emit toastRequested(
        QStringLiteral("「%1」已保存到我的声音，并设为当前音色")
            .arg(voice.name));
    rebuildStudio();
}

void DigitalPage::removeClonedVoice(const DigitalVoice &voice)
{
    if (voice.id.isEmpty()) {
        return;
    }
    const bool inUse = voice.id == m_project.voiceId;
    const auto answer = QMessageBox::question(
        this, QStringLiteral("从我的声音删除"),
        inUse ? QStringLiteral("「%1」正在使用，删除后将切换为默认音色，"
                               "是否继续？")
                    .arg(voice.name)
              : QStringLiteral("从我的声音中删除「%1」？").arg(voice.name),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }
    if (m_sampleVoiceId == voice.id) {
        stopVoiceSample();
    }
    QVector<DigitalVoice> remaining;
    for (const DigitalVoice &item : m_project.clonedVoices) {
        if (item.id != voice.id) {
            remaining.append(item);
        }
    }
    m_project.clonedVoices = remaining;
    if (inUse) {
        m_project.voiceId = defaultVoiceId();
    }
    saveClonedVoices();
    emit toastRequested(
        inUse ? QStringLiteral("已从我的声音删除「%1」，并切换为默认音色")
                    .arg(voice.name)
              : QStringLiteral("已从我的声音删除「%1」").arg(voice.name));
    rebuildStudio();
}

void DigitalPage::setVoiceSpeed(double speed)
{
    const double next = clampVoiceSpeed(speed);
    if (qFuzzyCompare(m_project.voiceSpeed, next)) {
        return;
    }
    m_project.voiceSpeed = next;
    updateVoiceSpeedUi();
    refreshStudioState();
}

void DigitalPage::updateVoiceSpeedUi()
{
    if (!m_voiceSpeedSlider) {
        return;
    }
    const double speed = clampVoiceSpeed(m_project.voiceSpeed);
    if (m_voiceSpeedValue) {
        m_voiceSpeedValue->setText(voiceSpeedLabel(speed));
    }
    if (m_voiceSpeedHint) {
        QString hint = voiceSpeedHint(speed);
        const StudioData::MixcutScriptStats stats =
            scriptStats(m_project.script, speed);
        if (stats.chars > 0) {
            hint += QStringLiteral(" · 口播约 %1").arg(stats.durationLabel);
        }
        m_voiceSpeedHint->setText(hint);
        m_voiceSpeedHint->setToolTip(hint);
    }
    if (m_voiceSpeedReset) {
        m_voiceSpeedReset->setEnabled(!qFuzzyCompare(speed, 1.0));
    }
    const int tenths = qRound(speed * 10.0);
    if (m_voiceSpeedSlider->value() != tenths) {
        const QSignalBlocker blocker(m_voiceSpeedSlider);
        m_voiceSpeedSlider->setValue(tenths);
    }
    if (m_samplePlayer && !m_sampleVoiceId.isEmpty()) {
        m_samplePlayer->setPlaybackRate(speed);
    }
    const DigitalVoice voice = getVoice(m_project.voiceId,
                                        m_project.clonedVoices);
    const QString speedNote =
        qFuzzyCompare(speed, 1.0)
            ? QString()
            : QStringLiteral(" · %1× 语速").arg(speed, 0, 'f', 1);
    if (m_studioPreviewVoice) {
        m_studioPreviewVoice->setText(voice.name + speedNote);
        m_studioPreviewVoice->setToolTip(voice.name + speedNote);
    }
    if (m_studioPreviewPoster) {
        Studio::DigitalPosterSpec &spec = m_studioPreviewPoster->spec();
        spec.voiceName = voice.name + speedNote;
        const StudioData::MixcutScriptStats stats =
            scriptStats(m_project.script, speed);
        spec.timecode = stats.chars > 0 ? stats.durationLabel
                                        : QStringLiteral("00:00");
        m_studioPreviewPoster->update();
    }
}

void DigitalPage::chooseTemplate(const QString &templateId)
{
    if (m_project.templateId == templateId) {
        return;
    }
    m_project.templateId = templateId;
    emit toastRequested(
        QStringLiteral("已选择「%1」包装模板，生成时自动套用")
            .arg(getTemplate(templateId).name));
    rebuildStudio();
}

void DigitalPage::updatePromptFromEditor()
{
    if (!m_promptEdit || m_settingText) {
        return;
    }
    m_project.prompt = m_promptEdit->toPlainText();
    m_project.scriptStale = !m_project.script.trimmed().isEmpty();
    refreshStudioState();
}

void DigitalPage::generateScript()
{
    if (m_project.analysis == Analysis::Generating
        || m_project.prompt.trimmed().isEmpty()) {
        return;
    }
    const AppConfig config =
        m_config ? m_config->config() : AppConfig();
    if (config.service.apiKey.trimmed().isEmpty()) {
        emit toastRequested(
            QStringLiteral("AI 写稿需要 API Key，请先在设置中填写"));
        emit navigateRequested(QStringLiteral("settings"));
        return;
    }
    if (!m_project.script.trimmed().isEmpty()) {
        ++m_scriptVariant;
    }
    startScriptJob(QStringLiteral("正在按提示词撰写 AI 口播稿"));
}

void DigitalPage::regenerateScript()
{
    if (m_project.analysis == Analysis::Generating
        || m_project.script.trimmed().isEmpty()
        || m_project.prompt.trimmed().isEmpty()) {
        return;
    }
    ++m_scriptVariant;
    startScriptJob(QStringLiteral("正在换一版 AI 口播稿"));
}

void DigitalPage::startScriptJob(const QString &announce)
{
    const AppConfig config =
        m_config ? m_config->config() : AppConfig();
    if (config.service.apiKey.trimmed().isEmpty()) {
        emit toastRequested(
            QStringLiteral("AI 写稿需要 API Key，请先在设置中填写"));
        emit navigateRequested(QStringLiteral("settings"));
        return;
    }
    m_scriptTimer->stop();
    stopScriptTask();
    m_analysisProgress = 0;
    m_project.analysis = Analysis::Generating;
    m_scriptStartedAt = QDateTime::currentMSecsSinceEpoch();
    m_scriptTimer->start();
    launchScriptRequest();
    refreshStudioState();
    if (!announce.isEmpty()) {
        emit toastRequested(announce);
    }
}

void DigitalPage::launchScriptRequest()
{
    const AppConfig config =
        m_config ? m_config->config() : AppConfig();
    Digital::ScriptRequest request;
    request.baseUrl = config.service.apiUrl;
    request.apiKey = config.service.apiKey.trimmed();
    request.prompt = m_project.prompt;
    request.variant = m_scriptVariant;

    auto *task = new Digital::ScriptTask(request);
    auto *thread = new QThread;
    task->moveToThread(thread);
    connect(thread, &QThread::started, task, &Digital::ScriptTask::run);
    connect(task, &Digital::ScriptTask::finished, this,
            &DigitalPage::onScriptFinished);
    connect(thread, &QThread::finished, task, &QObject::deleteLater);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    m_scriptTask = task;
    m_scriptThread = thread;
    thread->start();
}

void DigitalPage::stopScriptTask()
{
    if (m_scriptTask) {
        disconnect(m_scriptTask, nullptr, this, nullptr);
        m_scriptTask = nullptr;
    }
    if (m_scriptThread) {
        m_scriptThread->quit();
        m_scriptThread->wait(3000);
        m_scriptThread = nullptr;
    }
}

void DigitalPage::onScriptFinished(bool success, const QString &script,
                                   const QString &title,
                                   const QString &description,
                                   const QStringList &topics,
                                   const QString &error)
{
    if (sender() && sender() != m_scriptTask) {
        return;
    }
    m_scriptTimer->stop();
    if (m_scriptThread) {
        m_scriptThread->quit();
        m_scriptThread->wait(2000);
        m_scriptThread = nullptr;
    }
    m_scriptTask = nullptr;
    m_analysisProgress = 100;
    NotificationSound::playIfEnabled(m_config);

    if (!success) {
        m_project.analysis = m_project.script.trimmed().isEmpty()
            ? Analysis::Idle
            : Analysis::Ready;
        refreshStudioState();
        const QString message = error.isEmpty()
            ? QStringLiteral("AI 写稿失败，请稍后重试。")
            : error;
        Telemetry::reportRuntimeError(
            QStringLiteral("digital_script"), QStringLiteral("AI 写稿失败"),
            QStringLiteral("templateId=%1; ratio=%2; error=%3")
                .arg(m_project.templateId, m_project.ratio, message),
            QString(), QStringLiteral("script"));
        QMessageBox::warning(this, QStringLiteral("AI 写稿失败"), message);
        emit toastRequested(QStringLiteral("AI 写稿失败：%1").arg(message));
        return;
    }

    m_project.script = script;
    m_project.scriptTitle = title;
    m_project.scriptDescription = description;
    m_project.scriptTags = topics;
    m_project.analysis = Analysis::Ready;
    m_project.scriptStale = false;
    rebuildStudio();
    emit toastRequested(QStringLiteral("AI 口播稿已生成"));
}

void DigitalPage::tickScript()
{
    if (!m_scriptTimer->isActive()) {
        return;
    }
    const qint64 elapsed =
        QDateTime::currentMSecsSinceEpoch() - m_scriptStartedAt;
    // 真实请求通常在数秒内返回；进度最多走到 92%，完成信号到达后再到 100%。
    const int progress = qBound(
        0, static_cast<int>(elapsed * 92.0 / m_scriptDurationMs), 92);
    if (progress == m_analysisProgress) {
        return;
    }
    m_analysisProgress = progress;
    refreshScriptProgress();
}

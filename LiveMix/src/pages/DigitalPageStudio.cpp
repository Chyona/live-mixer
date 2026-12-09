#include "DigitalPage.h"

#include "DigitalPageHelpers.h"
#include "DigitalPageWidgets.h"

#include "../core/AppConfig.h"
#include "../digital/DigitalAvatarCache.h"
#include "../digital/DigitalAvatarDownloadTask.h"
#include "../digital/DigitalScriptTask.h"
#include "../ui/Controls.h"
#include "../ui/DigitalPosters.h"
#include "../ui/Icons.h"
#include "../ui/StudioPosters.h"
#include "../ui/StudioWidgets.h"
#include "../ui/WindowChrome.h"

#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QTextEdit>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

using namespace DigitalData;

namespace {

// 工作台内联展示 3 个快捷位；完整形象库放在弹窗中。
constexpr int kQuickPresetCount = 3;

QVector<DigitalAvatar> quickPresetAvatars(const DigitalAvatar &current)
{
    const QVector<DigitalAvatar> &all = presetAvatars();
    QVector<DigitalAvatar> quick = all.mid(0, kQuickPresetCount);
    if (!current.preset) {
        return quick;
    }
    for (const DigitalAvatar &preset : quick) {
        if (preset.id == current.id) {
            return quick;
        }
    }
    for (const DigitalAvatar &preset : all) {
        if (preset.id == current.id) {
            // 当前形象在形象库深处时，占掉最后一个快捷位，保持可见。
            if (quick.size() >= kQuickPresetCount) {
                quick.removeLast();
            }
            quick.append(preset);
            break;
        }
    }
    return quick;
}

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

QWidget *overlayPill(const QString &text, const QColor &dot,
                     Icons::Glyph glyph, const QColor &glyphColor,
                     QWidget *parent, int pixelSize = 9)
{
    auto *host = new QWidget(parent);
    host->setObjectName(QStringLiteral("digitalOverlayPill"));
    host->setStyleSheet(
        QStringLiteral("#digitalOverlayPill { background:rgba(0,0,0,115);"
                       " border:1px solid rgba(255,255,255,45);"
                       " border-radius:4px; }"));
    auto *layout = new QHBoxLayout(host);
    layout->setContentsMargins(6, 1, 6, 1);
    layout->setSpacing(4);
    if (dot.isValid()) {
        auto *dotWidget = new QWidget(host);
        dotWidget->setFixedSize(4, 4);
        dotWidget->setStyleSheet(
            QStringLiteral("background:%1;border-radius:2px;").arg(dot.name()));
        layout->addWidget(dotWidget, 0, Qt::AlignVCenter);
    } else if (glyph != Icons::Glyph::Close) {
        layout->addWidget(Studio::iconLabel(glyph, 10, glyphColor, host), 0,
                          Qt::AlignVCenter);
    }
    layout->addWidget(Ui::label(text, pixelSize, QFont::Normal,
                                QColor(255, 255, 255, 217), host));
    host->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return host;
}

QWidget *makeFilmBadgeIcon(QWidget *parent)
{
    auto *host = new QWidget(parent);
    host->setFixedSize(48, 48);
    host->setObjectName(QStringLiteral("digitalFilmBadge"));
    host->setStyleSheet(
        QStringLiteral("#digitalFilmBadge { background:%1; border:1px solid %2;"
                       " border-radius:15px; }")
            .arg(Theme::Surface2.name(), Theme::BorderStrong.name()));
    auto *layout = new QHBoxLayout(host);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(Studio::iconLabel(Icons::Glyph::Film, 20, Theme::Text2,
                                        host),
                      0, Qt::AlignCenter);
    auto *sparkle = new QWidget(host);
    sparkle->setFixedSize(20, 20);
    sparkle->move(32, 32);
    sparkle->setObjectName(QStringLiteral("digitalFilmSparkle"));
    sparkle->setStyleSheet(
        QStringLiteral("#digitalFilmSparkle { background:#1B1509;"
                       " border:1px solid %1; border-radius:10px; }")
            .arg(Theme::alpha(Theme::Ai, 0.35).name(QColor::HexArgb)));
    auto *sparkleLayout = new QHBoxLayout(sparkle);
    sparkleLayout->setContentsMargins(0, 0, 0, 0);
    sparkleLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 10,
                                               Theme::Ai, sparkle),
                             0, Qt::AlignCenter);
    sparkle->raise();
    return host;
}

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
        StudioData::mixcutScriptStats(m_project.script);
    const DigitalVoice voice = getVoice(m_project.voiceId,
                                        m_project.clonedVoices);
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
    return QStringLiteral("预计成片 %1 · %2 · %3 · %4")
        .arg(stats.durationLabel, m_project.avatar.name, voice.name,
             getTemplate(m_project.templateId).name);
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
    return QStringLiteral("将套用「%1」模板并生成「%2」配音 · "
                          "口型、字幕与 BGM 自动完成")
        .arg(getTemplate(m_project.templateId).name,
             getVoice(m_project.voiceId, m_project.clonedVoices).name);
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
    m_clonePlayButtons.clear();

    root->addWidget(buildStudioHeader());
    root->addWidget(Ui::separator(false, m_studioScreen));

    auto *scrollContent = new QWidget;
    auto *outer = new QVBoxLayout(scrollContent);
    outer->setContentsMargins(22, 14, 22, 16);
    outer->setSpacing(0);
    auto *columns = new QWidget(scrollContent);
    auto *body = new QHBoxLayout(columns);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(14);
    body->setAlignment(Qt::AlignTop);

    auto *left = new QWidget(columns);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(14);
    leftLayout->addWidget(buildAvatarCard());
    leftLayout->addWidget(buildVoiceCard());
    leftLayout->addStretch(1);

    auto *right = new QWidget(columns);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(14);
    rightLayout->addWidget(buildScriptCard());
    rightLayout->addWidget(buildTemplateCard());
    rightLayout->addStretch(1);

    body->addWidget(left, 104);
    body->addWidget(right, 96);
    outer->addWidget(columns);
    outer->addSpacing(12);

    auto *tip = new QWidget(scrollContent);
    tip->setObjectName(QStringLiteral("digitalStudioTip"));
    tip->setStyleSheet(
        QStringLiteral("#digitalStudioTip { background:%1; border:1px solid %2;"
                       " border-radius:8px; }")
            .arg(Theme::alpha(Theme::Surface1, 0.6).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *tipLayout = new QHBoxLayout(tip);
    tipLayout->setContentsMargins(12, 9, 12, 9);
    tipLayout->setSpacing(8);
    tipLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 12,
                                           Theme::Ai, tip), 0, Qt::AlignTop);
    auto *tipLabel = Ui::label(
        QStringLiteral("上传的视频形象会按 AI 文案逐句合成语音，由声音驱动口型，"
                       "保留原视频的动作、机位与背景；文案只可由 AI 生成，"
                       "可在生成前反复「换一版」，选好包装模板后再生成成片。"),
        9, QFont::Normal, Theme::Text3, tip);
    tipLabel->setWordWrap(true);
    tipLayout->addWidget(tipLabel, 1);
    outer->addWidget(tip);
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

QWidget *DigitalPage::buildAvatarCard()
{
    auto *card = new Studio::SectionCard(Icons::Glyph::DigitalHuman,
                                          QStringLiteral("数字人形象"),
                                          m_studioScreen);
    QString avatarMeta = QStringLiteral("必填 · 预置数字人或上传视频");
    if (hasAvatar()) {
        if (m_project.avatar.sample) {
            avatarMeta = QStringLiteral("%1 · 示例形象")
                             .arg(m_project.avatar.name);
        } else {
            avatarMeta = QStringLiteral("%1 · %2")
                             .arg(m_project.avatar.name,
                                  m_project.avatar.preset
                                      ? (avatarReady()
                                             ? QStringLiteral("预置数字人")
                                             : QStringLiteral("预置数字人 · 待下载"))
                                      : QStringLiteral("视频形象"));
        }
    }
    card->setMeta(avatarMeta);
    auto *upload = new Button(hasAvatar() ? QStringLiteral("替换视频")
                                          : QStringLiteral("上传视频"),
                              Button::Ghost, card);
    upload->setCompact(true);
    upload->setLeadingGlyph(Icons::Glyph::Upload);
    connect(upload, &QAbstractButton::clicked, this,
            &DigitalPage::uploadAvatar);
    card->headerLayout()->addWidget(upload);
    card->setBodyMargins(QMargins(12, 12, 12, 12));
    auto *body = card->bodyLayout();

    if (hasAvatar()) {
        auto *hint = new QWidget(card);
        auto *hintLayout = new QHBoxLayout(hint);
        hintLayout->setContentsMargins(0, 0, 0, 8);
        hintLayout->setSpacing(4);
        hintLayout->addWidget(Studio::iconLabel(
            Icons::Glyph::Film, 10, Theme::alpha(Theme::Ai, 0.8), hint));
        auto *hintLabel = Ui::label(
            QStringLiteral("视频驱动形象 · 只换口型，保留原片动作与镜头"), 8,
            QFont::Normal, Theme::Text3, hint);
        hintLayout->addWidget(hintLabel, 1);
        body->addWidget(hint);

        auto *scene = new QWidget(card);
        scene->setFixedHeight(182);
        auto *grid = new QGridLayout(scene);
        grid->setContentsMargins(0, 0, 0, 0);
        auto *sceneView = new Studio::DigitalStudioSceneView(scene);
        sceneView->setLook(m_project.avatar.look);
        if (!m_project.avatar.thumbnailPath.isEmpty()) {
            sceneView->setFrameImage(QImage(m_project.avatar.thumbnailPath));
        }
        grid->addWidget(sceneView, 0, 0);
        auto *sceneOverlay = new QWidget(scene);
        sceneOverlay->setStyleSheet(QStringLiteral("background:transparent;"));
        auto *sceneLayout = new QVBoxLayout(sceneOverlay);
        sceneLayout->setContentsMargins(8, 8, 8, 8);
        sceneLayout->setSpacing(0);
        auto *topRow = new QWidget(sceneOverlay);
        auto *topLayout = new QHBoxLayout(topRow);
        topLayout->setContentsMargins(0, 0, 0, 0);
        topLayout->setSpacing(5);
        topLayout->addWidget(overlayPill(QStringLiteral("数字人形象"),
                                         QColor(QStringLiteral("#FFB224")),
                                         Icons::Glyph::Close, Theme::Ai, topRow,
                                         8),
                             0, Qt::AlignVCenter);
        if (m_project.avatar.preset) {
            topLayout->addWidget(
                overlayPill(m_project.avatar.sample
                                ? QStringLiteral("示例形象")
                                : QStringLiteral("预置数字人"),
                            QColor(), Icons::Glyph::Close, Theme::Text3, topRow,
                            8),
                0, Qt::AlignVCenter);
        }
        topLayout->addStretch(1);
        auto *resolution = new QWidget(topRow);
        resolution->setObjectName(QStringLiteral("digitalResolutionPill"));
        resolution->setStyleSheet(
            QStringLiteral("#digitalResolutionPill { background:rgba(0,0,0,140);"
                           " border-radius:4px; }"));
        auto *resolutionLayout = new QHBoxLayout(resolution);
        resolutionLayout->setContentsMargins(6, 1, 6, 1);
        resolutionLayout->addWidget(DigitalUi::monoLabel(
            m_project.avatar.resolution.isEmpty()
                ? (m_project.avatar.preset ? QStringLiteral("预置")
                                           : QStringLiteral("本地"))
                : m_project.avatar.resolution,
            9, QColor(255, 255, 255, 217), resolution));
        topLayout->addWidget(resolution, 0, Qt::AlignVCenter);
        sceneLayout->addWidget(topRow);
        sceneLayout->addStretch(1);
        auto *bottomRow = new QWidget(sceneOverlay);
        auto *bottomLayout = new QHBoxLayout(bottomRow);
        bottomLayout->setContentsMargins(0, 0, 0, 0);
        bottomLayout->setSpacing(6);
        QString previewText = QStringLiteral("预览形象");
        Icons::Glyph previewGlyph = Icons::Glyph::Play;
        bool previewEnabled = true;
        const bool downloadingThis =
            avatarDownloading() && m_avatarDownloadingId == m_project.avatar.id;
        if (m_project.avatar.sample) {
            previewText = QStringLiteral("示例形象");
            previewEnabled = false;
        } else if (m_project.avatar.preset && !avatarReady()) {
            previewEnabled = !downloadingThis;
            if (downloadingThis) {
                previewText = QStringLiteral("下载中…");
                previewGlyph = Icons::Glyph::Film;
            } else if (!m_avatarDownloadError.isEmpty()) {
                previewText = QStringLiteral("重试下载");
                previewGlyph = Icons::Glyph::Download;
            } else {
                previewText = QStringLiteral("下载形象");
                previewGlyph = Icons::Glyph::Download;
            }
        }
        auto *preview = new Button(previewText, Button::Default, bottomRow);
        preview->setCompact(true);
        preview->setLeadingGlyph(previewGlyph);
        preview->setFixedHeight(24);
        preview->setEnabled(previewEnabled);
        connect(preview, &QAbstractButton::clicked, this,
                &DigitalPage::previewAvatar);
        bottomLayout->addWidget(preview, 0, Qt::AlignVCenter);
        bottomLayout->addStretch(1);
        auto *status = new QWidget(bottomRow);
        status->setObjectName(QStringLiteral("digitalFaceStatus"));
        status->setStyleSheet(
            QStringLiteral("#digitalFaceStatus { background:rgba(0,0,0,115);"
                           " border:1px solid rgba(255,255,255,38);"
                           " border-radius:4px; }"));
        auto *statusLayout = new QHBoxLayout(status);
        statusLayout->setContentsMargins(6, 1, 6, 1);
        statusLayout->setSpacing(4);
        statusLayout->addWidget(Studio::iconLabel(Icons::Glyph::FaceScan, 10,
                                                  QColor(QStringLiteral("#FFB224")),
                                                  status));
        statusLayout->addWidget(Ui::label(QStringLiteral("口型 · 待生成"), 8,
                                          QFont::Normal,
                                          QColor(255, 255, 255, 179), status));
        bottomLayout->addWidget(status, 0, Qt::AlignVCenter);
        sceneLayout->addWidget(bottomRow);
        grid->addWidget(sceneOverlay, 0, 0);
        body->addWidget(scene);
        body->addSpacing(8);

        auto *infoRow = new QWidget(card);
        auto *infoLayout = new QHBoxLayout(infoRow);
        infoLayout->setContentsMargins(0, 0, 0, 0);
        infoLayout->setSpacing(8);
        auto *infoTexts = new QVBoxLayout;
        infoTexts->setContentsMargins(0, 0, 0, 0);
        infoTexts->setSpacing(1);
        auto *nameRow = new QHBoxLayout;
        nameRow->setContentsMargins(0, 0, 0, 0);
        nameRow->setSpacing(5);
        auto *name = new ElidedLabel(m_project.avatar.name, infoRow);
        name->setPixelSize(11);
        name->setFontWeight(QFont::Medium);
        name->setTextColor(Theme::Text1);
        nameRow->addWidget(name);
        if (!m_project.avatar.gender.isEmpty()) {
            nameRow->addWidget(
                Studio::tagLabel(m_project.avatar.gender, Theme::Text2,
                                 Theme::Surface3, 8, infoRow));
        }
        nameRow->addWidget(Studio::tagLabel(QStringLiteral("视频驱动"),
                                             Theme::Text2, Theme::Surface3, 8,
                                             infoRow));
        nameRow->addStretch(1);
        infoTexts->addLayout(nameRow);
        m_avatarDownloadMeta = Ui::label(avatarMetaText(), 9, QFont::Normal,
                                         Theme::Text3, infoRow);
        infoTexts->addWidget(m_avatarDownloadMeta);
        infoLayout->addLayout(infoTexts, 1);
        auto *remove = new LinkLabel(QStringLiteral("移除"), infoRow);
        remove->setPixelSize(9);
        remove->setLeadingGlyph(Icons::Glyph::Trash, 10);
        remove->setTextColor(Theme::Text3);
        remove->setHoverColor(Theme::Danger);
        remove->setUnderlineOnHover(false);
        connect(remove, &QAbstractButton::clicked, this,
                &DigitalPage::removeAvatar);
        infoLayout->addWidget(remove, 0, Qt::AlignVCenter);
        body->addWidget(infoRow);
        body->addSpacing(10);
        body->addWidget(Ui::separator(false, card));
        body->addSpacing(10);

        auto *presetHead = new QWidget(card);
        auto *presetHeadLayout = new QHBoxLayout(presetHead);
        presetHeadLayout->setContentsMargins(0, 0, 0, 6);
        presetHeadLayout->setSpacing(8);
        presetHeadLayout->addWidget(Ui::label(QStringLiteral("预置数字人"), 9,
                                               QFont::Normal, Theme::Text3,
                                               presetHead));
        auto *presetHint = new ElidedLabel(
            QStringLiteral("点击切换，所选形象在上方实时预览"), presetHead);
        presetHint->setPixelSize(9);
        presetHint->setTextColor(Theme::alpha(Theme::Text3, 0.7));
        presetHeadLayout->addWidget(presetHint, 1);
        const int presetCount = presetAvatars().size();
        if (presetCount > kQuickPresetCount) {
            auto *libraryButton = new DigitalUi::PresetLibraryButton(
                presetCount, presetHead);
            connect(libraryButton, &QAbstractButton::clicked, this,
                    &DigitalPage::openAvatarPicker);
            presetHeadLayout->addWidget(libraryButton, 0, Qt::AlignVCenter);
        }
        body->addWidget(presetHead);
        auto *presetGridHost = new QWidget(card);
        auto *presetGrid = new QGridLayout(presetGridHost);
        presetGrid->setContentsMargins(0, 0, 0, 0);
        presetGrid->setHorizontalSpacing(6);
        presetGrid->setVerticalSpacing(6);
        const QVector<DigitalAvatar> presets =
            quickPresetAvatars(m_project.avatar);
        for (int index = 0; index < presets.size(); ++index) {
            const DigitalAvatar avatar = presets.at(index);
            auto *tile = new DigitalUi::AvatarPresetTile(
                avatar, avatar.id == m_project.avatar.id, presetGridHost);
            connect(tile, &QAbstractButton::clicked, this,
                    [this, avatar] { chooseAvatar(avatar); });
            presetGrid->addWidget(tile, 0, index);
            presetGrid->setColumnStretch(index, 1);
        }
        body->addWidget(presetGridHost);
        return card;
    }

    auto *drop = new DigitalUi::DashedDropArea(card);
    drop->setMinimumHeight(196);
    auto *dropLayout = drop->contentLayout();
    dropLayout->setSpacing(0);
    dropLayout->addWidget(makeFilmBadgeIcon(drop), 0, Qt::AlignHCenter);
    dropLayout->addSpacing(10);
    auto *dropTitle = Ui::label(
        QStringLiteral("上传一段正脸视频，生成数字人"), 13, QFont::DemiBold,
        Theme::Text1, drop);
    dropTitle->setAlignment(Qt::AlignCenter);
    dropLayout->addWidget(dropTitle);
    dropLayout->addSpacing(3);
    auto *dropDescription = Ui::label(
        QStringLiteral("支持 MP4 / MOV，建议 5–15 秒、正脸清晰、光线均匀。"
                       "AI 会按你选择的声音逐帧替换口型，保留原视频的动作、机位与背景。"),
        10, QFont::Normal, Theme::Text3, drop);
    dropDescription->setWordWrap(true);
    dropDescription->setAlignment(Qt::AlignCenter);
    dropDescription->setMaximumWidth(370);
    dropLayout->addWidget(dropDescription);
    dropLayout->addSpacing(10);
    auto *dropButtons = new QWidget(drop);
    auto *dropButtonLayout = new QHBoxLayout(dropButtons);
    dropButtonLayout->setContentsMargins(0, 0, 0, 0);
    dropButtonLayout->setSpacing(8);
    dropButtonLayout->addStretch(1);
    auto *uploadButton = new Button(QStringLiteral("上传视频"), Button::Primary,
                                    dropButtons);
    uploadButton->setCompact(true);
    uploadButton->setLeadingGlyph(Icons::Glyph::Upload);
    connect(uploadButton, &QAbstractButton::clicked, this,
            &DigitalPage::uploadAvatar);
    dropButtonLayout->addWidget(uploadButton);
    dropButtonLayout->addStretch(1);
    dropLayout->addWidget(dropButtons);
    dropLayout->addSpacing(10);
    auto *checks = new QWidget(drop);
    auto *checksLayout = new QHBoxLayout(checks);
    checksLayout->setContentsMargins(0, 0, 0, 0);
    checksLayout->setSpacing(14);
    checksLayout->addStretch(1);
    for (const QString &item :
         {QStringLiteral("视频驱动"), QStringLiteral("口型自动同步"),
          QStringLiteral("口型逐帧对齐")}) {
        auto *check = new QWidget(checks);
        auto *checkLayout = new QHBoxLayout(check);
        checkLayout->setContentsMargins(0, 0, 0, 0);
        checkLayout->setSpacing(4);
        checkLayout->addWidget(Studio::iconLabel(Icons::Glyph::Check, 10,
                                                  Theme::Success, check));
        checkLayout->addWidget(Ui::label(item, 9, QFont::Normal, Theme::Text3,
                                          check));
        checksLayout->addWidget(check);
    }
    checksLayout->addStretch(1);
    dropLayout->addWidget(checks);
    connect(drop, &DigitalUi::DashedDropArea::filesDropped, this,
            [this](const QStringList &paths) {
                if (paths.isEmpty()) {
                    return;
                }
                if (!isDigitalVideoFile(paths.first())) {
                    emit toastRequested(
                        QStringLiteral("请上传正脸视频（MP4 / MOV）"));
                    return;
                }
                const QFileInfo info(paths.first());
                const DigitalAvatar avatar =
                    avatarFromFile(paths.first(), info.size(), 0);
                chooseAvatar(avatar);
            });
    body->addWidget(drop);
    body->addSpacing(10);

    auto *presetHead = new QWidget(card);
    auto *presetHeadLayout = new QHBoxLayout(presetHead);
    presetHeadLayout->setContentsMargins(0, 0, 0, 6);
    presetHeadLayout->setSpacing(8);
    presetHeadLayout->addWidget(Studio::iconLabel(Icons::Glyph::Plus, 10,
                                                   Theme::Text3, presetHead),
                                0, Qt::AlignVCenter);
    presetHeadLayout->addWidget(Ui::label(
        QStringLiteral("或选择预置数字人"), 9, QFont::Normal, Theme::Text3,
        presetHead));
    auto *presetHint = new ElidedLabel(
        QStringLiteral("无需上传 · 选择后在形象区域预览"), presetHead);
    presetHint->setPixelSize(9);
    presetHint->setTextColor(Theme::alpha(Theme::Text3, 0.7));
    presetHeadLayout->addWidget(presetHint, 1);
    const int presetCount = presetAvatars().size();
    if (presetCount > kQuickPresetCount) {
        auto *libraryButton =
            new DigitalUi::PresetLibraryButton(presetCount, presetHead);
        connect(libraryButton, &QAbstractButton::clicked, this,
                &DigitalPage::openAvatarPicker);
        presetHeadLayout->addWidget(libraryButton, 0, Qt::AlignVCenter);
    }
    body->addWidget(presetHead);
    auto *presetGridHost = new QWidget(card);
    auto *presetGrid = new QGridLayout(presetGridHost);
    presetGrid->setContentsMargins(0, 0, 0, 0);
    presetGrid->setHorizontalSpacing(6);
    presetGrid->setVerticalSpacing(6);
    const QVector<DigitalAvatar> presets = quickPresetAvatars(DigitalAvatar());
    for (int index = 0; index < presets.size(); ++index) {
        const DigitalAvatar avatar = presets.at(index);
        auto *tile = new DigitalUi::AvatarPresetTile(avatar, false,
                                                      presetGridHost);
        connect(tile, &QAbstractButton::clicked, this,
                [this, avatar] { chooseAvatar(avatar); });
        presetGrid->addWidget(tile, 0, index);
        presetGrid->setColumnStretch(index, 1);
    }
    body->addWidget(presetGridHost);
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
                      ? QStringLiteral("%1 · 我的克隆").arg(voice.name)
                      : QStringLiteral("%1 · %2").arg(voice.name, voice.label));
    card->setBodyMargins(QMargins(12, 12, 12, 12));
    auto *body = card->bodyLayout();

    auto *row = new QWidget(card);
    row->setObjectName(QStringLiteral("digitalVoiceRow"));
    row->setStyleSheet(
        QStringLiteral("#digitalVoiceRow { background:%1; border:1px solid %2;"
                       " border-radius:8px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.45).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(8, 8, 8, 8);
    rowLayout->setSpacing(8);
    auto *orbHost = new QWidget(row);
    orbHost->setFixedSize(32, 32);
    auto *orb = DigitalUi::voiceOrb(voice, 30, orbHost);
    orb->move(0, 0);
    auto *badge = DigitalUi::checkBadge(14, Theme::Primary, orbHost);
    badge->move(18, 18);
    badge->raise();
    rowLayout->addWidget(orbHost, 0, Qt::AlignVCenter);

    auto *texts = new QVBoxLayout;
    texts->setContentsMargins(0, 0, 0, 0);
    texts->setSpacing(1);
    auto *nameRow = new QHBoxLayout;
    nameRow->setContentsMargins(0, 0, 0, 0);
    nameRow->setSpacing(5);
    auto *name = new ElidedLabel(voice.name, row);
    name->setPixelSize(11);
    name->setFontWeight(QFont::Medium);
    name->setTextColor(Theme::Text1);
    nameRow->addWidget(name);
    if (voice.cloned) {
        nameRow->addWidget(Studio::tagLabel(QStringLiteral("克隆"), Theme::Ai,
                                             Studio::aiSoft(), 7, row));
    } else if (voice.recommended) {
        nameRow->addWidget(Studio::tagLabel(QStringLiteral("荐"), Theme::Ai,
                                             Studio::aiSoft(), 7, row));
    }
    nameRow->addWidget(Ui::label(
        voice.cloned ? QStringLiteral("我的克隆音色") : voice.scene, 9,
        QFont::Normal, Theme::Text3, row));
    nameRow->addStretch(1);
    texts->addLayout(nameRow);
    QStringList metaParts = {voice.language};
    if (!voice.gender.isEmpty()) {
        metaParts.append(voice.gender);
    }
    if (voice.cloned) {
        metaParts.append(QStringLiteral("自动识别音色"));
    }
    if (!voice.cloneSource.isEmpty()) {
        metaParts.append(QStringLiteral("样本：%1").arg(voice.cloneSource));
    }
    texts->addWidget(Ui::label(metaParts.join(QStringLiteral(" · ")), 9,
                                QFont::Normal, Theme::Text3, row));
    rowLayout->addLayout(texts, 1);

    m_voiceSampleButton = new Button(QStringLiteral("试听"), Button::Default,
                                     row);
    m_voiceSampleButton->setCompact(true);
    m_voiceSampleButton->setFixedHeight(28);
    m_voiceSampleButton->setLeadingGlyph(Icons::Glyph::Play);
    connect(m_voiceSampleButton, &QAbstractButton::clicked, this,
            [this] { toggleVoiceSample(m_project.voiceId); });
    rowLayout->addWidget(m_voiceSampleButton, 0, Qt::AlignVCenter);
    auto *change = new Button(QStringLiteral("更换音色"), Button::Default, row);
    change->setCompact(true);
    connect(change, &QAbstractButton::clicked, this,
            &DigitalPage::openVoicePicker);
    rowLayout->addWidget(change, 0, Qt::AlignVCenter);
    body->addWidget(row);
    refreshVoiceSampleButton();

    if (!m_project.clonedVoices.isEmpty()) {
        body->addSpacing(10);
        auto *clonedHead = new QWidget(card);
        auto *clonedHeadLayout = new QHBoxLayout(clonedHead);
        clonedHeadLayout->setContentsMargins(0, 0, 0, 6);
        clonedHeadLayout->setSpacing(6);
        clonedHeadLayout->addWidget(Ui::label(QStringLiteral("我的克隆"), 9,
                                                QFont::Normal, Theme::Text3,
                                                clonedHead));
        clonedHeadLayout->addWidget(Ui::label(
            QStringLiteral("%1 个 · 点击切换")
                .arg(m_project.clonedVoices.size()),
            8, QFont::Normal, Theme::alpha(Theme::Text3, 0.7), clonedHead));
        clonedHeadLayout->addStretch(1);
        body->addWidget(clonedHead);
        auto *clonedHost = new QWidget(card);
        auto *clonedGrid = new QGridLayout(clonedHost);
        clonedGrid->setContentsMargins(0, 0, 0, 0);
        clonedGrid->setHorizontalSpacing(6);
        clonedGrid->setVerticalSpacing(6);
        for (int index = 0; index < m_project.clonedVoices.size(); ++index) {
            const DigitalVoice cloned = m_project.clonedVoices.at(index);
            const bool selected = cloned.id == m_project.voiceId;
            auto *cloneCard = new Card(
                selected ? Theme::alpha(Theme::Primary, 0.12)
                         : Theme::alpha(Theme::Surface2, 0.45),
                selected ? Theme::alpha(Theme::Primary, 0.5) : Theme::Border, 7,
                clonedHost);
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
            cloneLayout->addWidget(DigitalUi::voiceOrb(cloned, 22, cloneRow),
                                   0, Qt::AlignVCenter);
            auto *cloneTexts = new QVBoxLayout;
            cloneTexts->setContentsMargins(0, 0, 0, 0);
            cloneTexts->setSpacing(0);
            auto *cloneName = new ElidedLabel(cloned.name, cloneRow);
            cloneName->setPixelSize(10);
            cloneName->setFontWeight(QFont::Medium);
            cloneName->setTextColor(Theme::Text1);
            cloneTexts->addWidget(cloneName);
            cloneTexts->addWidget(Ui::label(
                cloned.gender.isEmpty()
                    ? QStringLiteral("我的克隆音色")
                    : QStringLiteral("%1 · 克隆音色").arg(cloned.gender),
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
            play->setToolTipText(QStringLiteral("试听「%1」").arg(cloned.name));
            connect(play, &QAbstractButton::clicked, this,
                    [this, id = cloned.id] { toggleVoiceSample(id); });
            cloneLayout->addWidget(play, 0, Qt::AlignVCenter);
            cloneCard->contentLayout()->addWidget(cloneRow);
            connect(cloneCard, &Card::clicked, this,
                    [this, id = cloned.id] { chooseVoice(id); });
            clonedGrid->addWidget(cloneCard, index / 2, index % 2);
        }
        for (int column = 0; column < 2; ++column) {
            clonedGrid->setColumnStretch(column, 1);
        }
        body->addWidget(clonedHost);
    }

    body->addSpacing(10);
    auto *cloneCta = new QWidget(card);
    cloneCta->setObjectName(QStringLiteral("digitalCloneCta"));
    cloneCta->setStyleSheet(
        QStringLiteral("#digitalCloneCta { background:%1; border:1px dashed %2;"
                       " border-radius:8px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.25).name(QColor::HexArgb),
                 Theme::alpha(Theme::BorderStrong, 0.7).name(QColor::HexArgb)));
    auto *cloneCtaLayout = new QHBoxLayout(cloneCta);
    cloneCtaLayout->setContentsMargins(8, 8, 8, 8);
    cloneCtaLayout->setSpacing(8);
    auto *cloneIconHost = new QWidget(cloneCta);
    cloneIconHost->setFixedSize(32, 32);
    auto *cloneIcon = DigitalUi::iconCircle(Icons::Glyph::Mic, 32, Theme::Ai,
                                             Studio::aiSoft(),
                                             Theme::alpha(Theme::Ai, 0.30),
                                             cloneIconHost);
    cloneIcon->move(0, 0);
    auto *cloneSparkle = new QWidget(cloneIconHost);
    cloneSparkle->setFixedSize(14, 14);
    cloneSparkle->move(18, 18);
    cloneSparkle->setObjectName(QStringLiteral("digitalCloneSparkle"));
    cloneSparkle->setStyleSheet(
        QStringLiteral("#digitalCloneSparkle { background:%1; border:1px solid %2;"
                       " border-radius:7px; }")
            .arg(Theme::Surface1.name(), Theme::Border.name()));
    auto *cloneSparkleLayout = new QHBoxLayout(cloneSparkle);
    cloneSparkleLayout->setContentsMargins(0, 0, 0, 0);
    cloneSparkleLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 8,
                                                     Theme::Ai, cloneSparkle),
                                  0, Qt::AlignCenter);
    cloneSparkle->raise();
    cloneCtaLayout->addWidget(cloneIconHost, 0, Qt::AlignVCenter);
    auto *cloneTexts = new QVBoxLayout;
    cloneTexts->setContentsMargins(0, 0, 0, 0);
    cloneTexts->setSpacing(1);
    cloneTexts->addWidget(Ui::label(QStringLiteral("克隆专属声音"), 10,
                                     QFont::Medium, Theme::Text1, cloneCta));
    cloneTexts->addWidget(Ui::label(
        QStringLiteral("上传 10–60 秒人声样本，生成专属音色"), 8,
        QFont::Normal, Theme::Text3, cloneCta));
    cloneCtaLayout->addLayout(cloneTexts, 1);
    auto *cloneButton = new Button(QStringLiteral("克隆声音"), Button::Ghost,
                                   cloneCta);
    cloneButton->setCompact(true);
    connect(cloneButton, &QAbstractButton::clicked, this,
            &DigitalPage::openCloneVoiceDialog);
    cloneCtaLayout->addWidget(cloneButton);
    body->addWidget(cloneCta);

    body->addSpacing(6);
    auto *hintRow = new QWidget(card);
    auto *hintLayout = new QHBoxLayout(hintRow);
    hintLayout->setContentsMargins(2, 0, 2, 0);
    hintLayout->setSpacing(4);
    hintLayout->addWidget(Studio::iconLabel(
        Icons::Glyph::Sparkle, 10, Theme::alpha(Theme::Ai, 0.8), hintRow));
    auto *hint = new ElidedLabel(
        QStringLiteral("生成时按 AI 文案自动配音，口型同步驱动%1")
            .arg(voice.cloned
                     ? QStringLiteral(" · 克隆音色已保存，可重复使用")
                     : QStringLiteral(" · 预置 %1 种可试听")
                           .arg(presetVoices().size())),
        hintRow);
    hint->setPixelSize(8);
    hint->setTextColor(Theme::Text3);
    hintLayout->addWidget(hint, 1);
    body->addWidget(hintRow);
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
        StudioData::mixcutScriptStats(m_project.script);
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
            tooltip =
                QStringLiteral("套用「%1」模板，生成「%2」配音并合成数字人成片"
                               "（语音、口型与云渲染按量计费）")
                    .arg(getTemplate(m_project.templateId).name,
                         getVoice(m_project.voiceId,
                                  m_project.clonedVoices).name);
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
    const QVector<DigitalVoice> cloned = m_project.clonedVoices;
    const QString templateId = m_project.templateId;
    const QString ratio = m_project.ratio;
    m_project = defaultProject();
    m_project.voiceId = voiceId;
    m_project.clonedVoices = cloned;
    m_project.templateId = templateId;
    m_project.ratio = ratio;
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
    m_project.hasAvatar = true;
    m_project.avatar = avatar;
    // 预置数字人优先复用本地缓存；首次选择时才下载。
    Digital::AvatarCache::applyLocalState(&m_project.avatar);
    if (m_project.avatar.preset && !avatarReady()) {
        startAvatarDownload(m_project.avatar, false);
        emit toastRequested(
            QStringLiteral("已选择预置数字人「%1」，正在下载视频…")
                .arg(avatar.name));
    } else {
        emit toastRequested(
            QStringLiteral("已选择数字人形象「%1」，生成时按配音自动驱动口型")
                .arg(avatar.name));
    }
    rebuildStudio();
}

void DigitalPage::removeAvatar()
{
    stopAvatarDownload();
    m_avatarDownloadError.clear();
    m_project.hasAvatar = false;
    m_project.avatar = DigitalAvatar();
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
    chooseAvatar(avatarFromFile(path, info.size(), 0));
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
    saveClonedVoices();
    emit toastRequested(
        QStringLiteral("「%1」克隆完成，已设为当前音色").arg(voice.name));
    rebuildStudio();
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

    if (!success) {
        m_project.analysis = m_project.script.trimmed().isEmpty()
            ? Analysis::Idle
            : Analysis::Ready;
        refreshStudioState();
        const QString message = error.isEmpty()
            ? QStringLiteral("AI 写稿失败，请稍后重试。")
            : error;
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

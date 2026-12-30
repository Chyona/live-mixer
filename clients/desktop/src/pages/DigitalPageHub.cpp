#include "DigitalPage.h"

#include "DigitalPageHelpers.h"

#include "../ui/Controls.h"
#include "../ui/DigitalPosters.h"
#include "../ui/Icons.h"
#include "../ui/StudioWidgets.h"
#include "../ui/WindowChrome.h"

#include <QEnterEvent>
#include <QGridLayout>
#include <QImage>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QVBoxLayout>

#include <cmath>

using namespace DigitalData;

namespace {

class DigitalHeroButton : public QAbstractButton
{
public:
    explicit DigitalHeroButton(QWidget *parent = nullptr)
        : QAbstractButton(parent)
    {
        setCursor(Qt::PointingHandCursor);
        setMinimumHeight(244);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath clip;
        clip.addRoundedRect(rect, 12, 12);
        painter.setClipPath(clip);
        painter.fillRect(rect, Theme::Surface1);
        QRadialGradient glow(rect.right(), rect.top(), rect.width() * 0.9);
        glow.setColorAt(0, QColor(255, 178, 36, m_hovered ? 34 : 26));
        glow.setColorAt(0.52, QColor(255, 178, 36, 0));
        painter.fillRect(rect, glow);
        painter.setClipping(false);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(m_hovered ? Theme::alpha(Theme::Primary, 0.45)
                                      : Theme::Border,
                            1.0));
        painter.drawRoundedRect(rect, 12, 12);
    }

    void enterEvent(QEnterEvent *event) override
    {
        m_hovered = true;
        update();
        QAbstractButton::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        m_hovered = false;
        update();
        QAbstractButton::leaveEvent(event);
    }

private:
    bool m_hovered = false;
};

class DigitalGradientPanel : public QWidget
{
public:
    explicit DigitalGradientPanel(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 16, 16, 16);
        layout->setSpacing(0);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF rect = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath clip;
        clip.addRoundedRect(rect, 12, 12);
        painter.setClipPath(clip);
        painter.fillRect(rect, Theme::Surface1);
        QRadialGradient glow(rect.left(), rect.top(), rect.width() * 1.1);
        glow.setColorAt(0, QColor(255, 178, 36, 18));
        glow.setColorAt(0.55, QColor(255, 178, 36, 0));
        painter.fillRect(rect, glow);
        painter.setClipping(false);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::Border, 1.0));
        painter.drawRoundedRect(rect, 12, 12);
    }
};

class DigitalHeroArt : public QWidget
{
public:
    explicit DigitalHeroArt(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setMinimumWidth(180);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF area = rect();

        Studio::DigitalPosterSpec back;
        back.templateId = QStringLiteral("business");
        back.look = AvatarLook::Kai;
        back.title = QStringLiteral("早八护肤科普");
        back.caption = QStringLiteral("三步搞定，赶地铁不慌");
        back.avatarName = QStringLiteral("Kai");
        back.timecode = QStringLiteral("01:04");
        back.size = 0;

        Studio::DigitalPosterSpec front;
        front.templateId = QStringLiteral("knowledge");
        front.look = AvatarLook::Luna;
        front.title = QStringLiteral("夏天通勤防晒怎么选");
        front.caption = QStringLiteral("记住这三点");
        front.highlight = QStringLiteral("三点");
        front.avatarName = QStringLiteral("Luna");
        front.voiceName = QStringLiteral("Vivi");
        front.timecode = QStringLiteral("00:58");
        front.progress = 40;
        front.size = 0;

        auto drawPoster = [&](const Studio::DigitalPosterSpec &spec,
                              const QRectF &target, qreal rotation) {
            painter.save();
            painter.translate(target.center());
            painter.rotate(rotation);
            const QRectF local(-target.width() / 2.0, -target.height() / 2.0,
                               target.width(), target.height());
            Studio::paintDigitalPoster(painter, local, spec);
            painter.restore();
        };

        const qreal backWidth = qMin<qreal>(98, area.width() * 0.52);
        const qreal backHeight = backWidth * 174.0 / 98.0;
        const QRectF backRect(area.left() + area.width() * 0.06,
                              area.top() + 16, backWidth, backHeight);
        drawPoster(back, backRect, -7);

        const qreal frontWidth = qMin<qreal>(117, area.width() * 0.62);
        const qreal frontHeight = frontWidth * 208.0 / 117.0;
        const QRectF frontRect(area.right() - frontWidth - area.width() * 0.05,
                               area.top(), frontWidth, frontHeight);
        drawPoster(front, frontRect, 3);

        auto drawPill = [&](const QRectF &box, Icons::Glyph glyph,
                            const QColor &glyphColor, const QString &text,
                            bool dot) {
            painter.setPen(QPen(Theme::BorderStrong, 1.0));
            painter.setBrush(Theme::alpha(Theme::Surface2, 0.95));
            painter.drawRoundedRect(box, 6, 6);
            qreal textLeft = box.left() + 7;
            if (dot) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(Theme::Success);
                painter.drawEllipse(QPointF(textLeft + 3,
                                            box.center().y()),
                                    3, 3);
                textLeft += 10;
            } else if (glyph != Icons::Glyph::Close) {
                Icons::paint(&painter,
                             QRectF(textLeft, box.center().y() - 5, 10, 10),
                             glyph, glyphColor, 1.8);
                textLeft += 13;
            }
            painter.setFont(Theme::font(9));
            painter.setPen(Theme::Text2);
            painter.drawText(QRectF(textLeft, box.top(), box.right() - textLeft - 6,
                                    box.height()),
                             Qt::AlignLeft | Qt::AlignVCenter, text);
        };

        const QFont pillFont = Theme::font(9);
        const QFontMetrics pillMetrics(pillFont);
        const QString lipText = QStringLiteral("口型同步 自动对齐");
        const QRectF lipPill(area.left(),
                             area.top() + 62,
                             pillMetrics.horizontalAdvance(lipText) + 26, 19);
        drawPill(lipPill, Icons::Glyph::FaceScan, Theme::Ai, lipText, false);

        const QString copyText = QStringLiteral("AI 文案已生成");
        const QRectF copyPill(area.right()
                                  - (pillMetrics.horizontalAdvance(copyText) + 26),
                              area.bottom() - 72,
                              pillMetrics.horizontalAdvance(copyText) + 26, 19);
        drawPill(copyPill, Icons::Glyph::Close, Theme::Success, copyText, true);
    }
};

QWidget *makeStepRow(const QString &title, const QString &description,
                     Icons::Glyph glyph, int index, QWidget *parent)
{
    auto *row = new QWidget(parent);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);
    auto *number = new QLabel(QString::number(index + 1), row);
    number->setFixedSize(24, 24);
    number->setAlignment(Qt::AlignCenter);
    number->setFont(Theme::monoFont(9));
    number->setStyleSheet(
        QStringLiteral("color:%1;background:%2;border:1px solid %3;"
                       "border-radius:12px;")
            .arg(Theme::Text2.name(), Theme::Surface2.name(),
                 Theme::BorderStrong.name()));
    layout->addWidget(number, 0, Qt::AlignTop);
    auto *texts = new QVBoxLayout;
    texts->setContentsMargins(0, 0, 0, 0);
    texts->setSpacing(1);
    auto *titleRow = new QHBoxLayout;
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(5);
    titleRow->addWidget(Studio::iconLabel(glyph, 10, Theme::Text3, row));
    titleRow->addWidget(Ui::label(title, 10, QFont::Medium, Theme::Text1, row));
    titleRow->addStretch(1);
    texts->addLayout(titleRow);
    auto *desc = Ui::label(description, 9, QFont::Normal, Theme::Text3, row);
    desc->setWordWrap(true);
    texts->addWidget(desc);
    layout->addLayout(texts, 1);
    return row;
}

} // namespace

void DigitalPage::rebuildHub()
{
    Studio::clearLayout(m_hubLayout);

    auto *stats = new QWidget(m_hubContent);
    auto *statsLayout = new QHBoxLayout(stats);
    statsLayout->setContentsMargins(0, 0, 0, 16);
    statsLayout->setSpacing(10);
    auto addStat = [&](const QString &html) {
        statsLayout->addWidget(Ui::richLabel(html, 10, Theme::Text3, stats));
    };
    addStat(QStringLiteral("已保存 <b style=\"color:%1\">%2</b> 条数字人口播")
                .arg(Theme::Text1.name())
                .arg(m_history.size()));
    statsLayout->addWidget(Ui::label(QStringLiteral("·"), 10, QFont::Normal,
                                     Theme::BorderStrong, stats));
    addStat(QStringLiteral("口型同步 <b style=\"color:%1\">自动对齐</b>")
                .arg(Theme::Success.name()));
    statsLayout->addWidget(Ui::label(QStringLiteral("·"), 10, QFont::Normal,
                                     Theme::BorderStrong, stats));
    addStat(QStringLiteral("配音与字幕由 AI 自动完成"));
    statsLayout->addStretch(1);
    statsLayout->addWidget(new StatusDot(6, Theme::Success, stats));
    statsLayout->addWidget(Ui::label(
        QStringLiteral("形象库已就绪 · %1 个预置 · 我的形象 %2 · 我的声音 %3")
            .arg(presetAvatars().size())
            .arg(m_myAvatars.size())
            .arg(m_project.clonedVoices.size()),
        10, QFont::Normal, Theme::Text3, stats));
    m_hubLayout->addWidget(stats);

    auto *heroRow = new QWidget(m_hubContent);
    heroRow->setMinimumHeight(244);
    heroRow->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *heroLayout = new QHBoxLayout(heroRow);
    heroLayout->setContentsMargins(0, 0, 0, 0);
    heroLayout->setSpacing(14);
    heroLayout->addWidget(buildHubHero(), 146);
    heroLayout->addWidget(buildHubProcessPanel(), 100);
    m_hubLayout->addWidget(heroRow);

    m_hubLayout->addSpacing(20);
    auto *recentMeta = new QWidget(m_hubContent);
    auto *recentMetaLayout = new QHBoxLayout(recentMeta);
    recentMetaLayout->setContentsMargins(0, 0, 0, 0);
    recentMetaLayout->setSpacing(4);
    recentMetaLayout->addWidget(Studio::iconLabel(Icons::Glyph::Clock, 10,
                                                  Theme::Text3, recentMeta));
    recentMetaLayout->addWidget(Ui::label(QStringLiteral("自动保存生成记录"), 10,
                                          QFont::Normal, Theme::Text3,
                                          recentMeta));
    auto *recentHeading = DigitalUi::sectionHeading(
        QStringLiteral("最近数字人口播"),
        m_history.isEmpty() ? QStringLiteral("暂无记录")
                            : QStringLiteral("%1 个项目").arg(m_history.size()),
        recentMeta, m_hubContent);
    auto *recentHeadingRow = new QWidget(m_hubContent);
    auto *recentHeadingLayout = new QHBoxLayout(recentHeadingRow);
    recentHeadingLayout->setContentsMargins(0, 0, 0, 8);
    recentHeadingLayout->addWidget(recentHeading, 1);
    m_hubLayout->addWidget(recentHeadingRow);

    if (!m_history.isEmpty()) {
        auto *recentGridHost = new QWidget(m_hubContent);
        auto *recentGrid = new QGridLayout(recentGridHost);
        recentGrid->setContentsMargins(0, 0, 0, 0);
        recentGrid->setHorizontalSpacing(12);
        recentGrid->setVerticalSpacing(12);
        for (int index = 0; index < m_history.size(); ++index) {
            recentGrid->addWidget(
                createRecentCard(m_history.at(index), recentGridHost),
                index / 3, index % 3);
        }
        for (int column = 0; column < 3; ++column) {
            recentGrid->setColumnStretch(column, 1);
        }
        m_hubLayout->addWidget(recentGridHost);
    } else {
        auto *empty = new Studio::EmptyRecent(
            QStringLiteral("还没有数字人口播记录"),
            QStringLiteral("完成第一条数字人口播后，成片与发布文案会自动保存；"
                           "配置剪映草稿目录后还会自动下载草稿。"),
            {QStringLiteral("成片自动下载"),
             QStringLiteral("AI 文案可换一版"),
             QStringLiteral("可回看与重新生成")},
            QStringLiteral("查看示例工作台"),
            QStringLiteral("创建第一条数字人口播"), m_hubContent);
        connect(empty, &Studio::EmptyRecent::startRequested, this,
                [this] { startProject(); });
        connect(empty, &Studio::EmptyRecent::sampleRequested, this,
                [this] { startSampleProject(); });
        m_hubLayout->addWidget(empty);
    }

    m_hubLayout->addSpacing(16);
    auto *tip = new QWidget(m_hubContent);
    tip->setObjectName(QStringLiteral("digitalHubTip"));
    tip->setStyleSheet(
        QStringLiteral("#digitalHubTip { background:%1; border:1px solid %2;"
                       " border-radius:8px; }")
            .arg(Theme::alpha(Theme::Surface1, 0.6).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *tipLayout = new QHBoxLayout(tip);
    tipLayout->setContentsMargins(12, 9, 12, 9);
    tipLayout->setSpacing(8);
    tipLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 12, Theme::Ai,
                                           tip));
    const int sampleChars = StudioData::mixcutScriptStats(
                                DigitalData::generateScript(QString(), 0))
                                .chars;
    auto *tipLabel = Ui::label(
        QStringLiteral("小提示：口播文案只可由 AI 生成。输入提示词（也可以直接"
                       "粘贴参考文案）后反复「换一版」，选择包装模板再生成成片。"
                       "示例文案约 %1 字。")
            .arg(sampleChars),
        10, QFont::Normal, Theme::Text3, tip);
    tipLabel->setWordWrap(true);
    tipLayout->addWidget(tipLabel, 1);
    auto *ratio = new QWidget(tip);
    auto *ratioLayout = new QHBoxLayout(ratio);
    ratioLayout->setContentsMargins(0, 0, 0, 0);
    ratioLayout->setSpacing(4);
    ratioLayout->addWidget(Studio::iconLabel(Icons::Glyph::DigitalHuman, 10,
                                             Theme::Text2, ratio));
    ratioLayout->addWidget(Ui::label(QStringLiteral("视频驱动 · 声音克隆"), 10,
                                     QFont::Normal, Theme::Text2, ratio));
    tipLayout->addWidget(ratio, 0, Qt::AlignVCenter);
    m_hubLayout->addWidget(tip);
    m_hubLayout->addStretch(1);
}

QWidget *DigitalPage::buildHubHero()
{
    auto *card = new DigitalHeroButton(m_hubContent);
    auto *layout = new QHBoxLayout(card);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(8);

    auto *left = new QWidget(card);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(0);
    leftLayout->addWidget(
        DigitalUi::softPill(Icons::Glyph::Sparkle,
                            QStringLiteral("AI 数字人 · 口型同步 · 声音克隆"),
                            Theme::Ai, Studio::aiSoft(),
                            Theme::alpha(Theme::Ai, 0.30), left),
        0, Qt::AlignLeft);
    leftLayout->addSpacing(9);
    leftLayout->addWidget(Ui::label(
        QStringLiteral("上传一段视频，生成你的数字人口播"), 17,
        QFont::DemiBold, Theme::Text1, left));
    leftLayout->addSpacing(4);
    auto *description = Ui::label(
        QStringLiteral("上传正脸视频生成数字人并存为「我的形象」，选择或克隆声音"
                       "存为「我的声音」；之后输入提示词，AI 写好口播稿并一键生成"
                       "口型同步的成片。"),
        11, QFont::Normal, Theme::Text2, left);
    description->setWordWrap(true);
    description->setMaximumWidth(380);
    leftLayout->addWidget(description);
    leftLayout->addSpacing(10);
    leftLayout->addWidget(DigitalUi::bullet(
        QStringLiteral("上传正脸视频，保存为我的形象"), Theme::Ai, left));
    leftLayout->addWidget(DigitalUi::bullet(
        QStringLiteral("预置音色，或克隆为我的声音"), Theme::Ai, left));
    leftLayout->addWidget(DigitalUi::bullet(
        QStringLiteral("3 套包装模板：知识付费 / 商业认知 / 财经金融"),
        Theme::Ai, left));
    leftLayout->addWidget(DigitalUi::bullet(
        QStringLiteral("只换口型，保留原视频动作与镜头"), Theme::Ai, left));
    leftLayout->addStretch(1);
    auto *action = new QWidget(left);
    auto *actionLayout = new QHBoxLayout(action);
    actionLayout->setContentsMargins(0, 0, 0, 0);
    actionLayout->setSpacing(4);
    actionLayout->addWidget(Ui::label(QStringLiteral("开始数字人口播"), 11,
                                      QFont::Medium, Theme::Primary, action));
    actionLayout->addWidget(Studio::iconLabel(Icons::Glyph::ChevronRight, 11,
                                              Theme::Primary, action));
    actionLayout->addStretch(1);
    leftLayout->addWidget(action);
    layout->addWidget(left, 108);

    layout->addWidget(new DigitalHeroArt(card), 92);
    connect(card, &QAbstractButton::clicked, this, [this] { startProject(); });
    return card;
}

QWidget *DigitalPage::buildHubProcessPanel()
{
    auto *panel = new DigitalGradientPanel(m_hubContent);
    auto *layout = qobject_cast<QVBoxLayout *>(panel->layout());
    auto *header = new QWidget(panel);
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);
    headerLayout->addWidget(
        DigitalUi::iconCircle(Icons::Glyph::Wand, 24, Theme::Ai,
                              Studio::aiSoft(), Theme::alpha(Theme::Ai, 0.30),
                              header),
        0, Qt::AlignVCenter);
    auto *titles = new QVBoxLayout;
    titles->setContentsMargins(0, 0, 0, 0);
    titles->setSpacing(1);
    titles->addWidget(Ui::label(
        QStringLiteral("形象、文案、声音，三步成片"), 12, QFont::DemiBold,
        Theme::Text1, header));
    titles->addWidget(Ui::label(
        QStringLiteral("数字人形象与口型由 AI 自动驱动"), 9, QFont::Normal,
        Theme::Text3, header));
    headerLayout->addLayout(titles, 1);
    layout->addWidget(header);
    layout->addSpacing(12);

    layout->addWidget(makeStepRow(
        QStringLiteral("形象与声音"),
        QStringLiteral("上传正脸视频生成数字人并存为「我的形象」，选择或克隆声音存为「我的声音」。"),
        Icons::Glyph::DigitalHuman, 0, panel));
    layout->addSpacing(8);
    layout->addWidget(makeStepRow(
        QStringLiteral("AI 口播文案"),
        QStringLiteral("输入提示词，AI 写出最终口播稿。"),
        Icons::Glyph::Sparkle, 1, panel));
    layout->addSpacing(8);
    layout->addWidget(makeStepRow(
        QStringLiteral("包装成片"),
        QStringLiteral("选择包装模板，语音、口型、字幕与 BGM 自动完成。"),
        Icons::Glyph::Wand, 2, panel));
    layout->addStretch(1);

    auto *note = new QWidget(panel);
    note->setObjectName(QStringLiteral("digitalProcessNote"));
    note->setStyleSheet(
        QStringLiteral("#digitalProcessNote { background:%1; border:1px solid %2;"
                       " border-radius:6px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.6).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *noteLayout = new QHBoxLayout(note);
    noteLayout->setContentsMargins(10, 7, 10, 7);
    noteLayout->setSpacing(6);
    noteLayout->addWidget(Studio::iconLabel(Icons::Glyph::Clock, 9,
                                            Theme::Text3, note));
    auto *noteLabel = Ui::label(
        QStringLiteral("可切到其他页面，任务在后台继续，完成后自动下载"), 9,
        QFont::Normal, Theme::Text3, note);
    noteLabel->setWordWrap(true);
    noteLayout->addWidget(noteLabel, 1);
    layout->addSpacing(8);
    layout->addWidget(note);
    return panel;
}

QWidget *DigitalPage::createRecentCard(const DigitalResult &result,
                                       QWidget *parent)
{
    auto *card = new Card(Theme::Surface1, Theme::Border, 10, parent);
    card->setFixedHeight(142);
    card->setHoverEnabled(true);
    card->setClickable(true);
    card->setHoverColors(Theme::Surface1, Theme::BorderStrong);
    card->contentLayout()->setContentsMargins(10, 10, 10, 10);
    card->contentLayout()->setSpacing(0);
    auto *row = new QWidget(card);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);

    auto *poster = new Studio::DigitalPosterWidget(row);
    poster->setFixedSize(66, 118);
    Studio::DigitalPosterSpec spec;
    spec.templateId = result.templateId;
    spec.look = result.avatarLook;
    spec.title = result.projectName.split(QStringLiteral(" · ")).value(0);
    spec.caption = shortCaption(result.script, 12);
    spec.avatarName = result.avatarName;
    spec.timecode = result.durationLabel;
    spec.badge = QStringLiteral("成片");
    spec.size = 0;
    if (!result.previewPath.trimmed().isEmpty()) {
        spec.frameImage = QImage(result.previewPath);
    }
    if (!spec.frameImage.isNull()) {
        spec.title.clear();
        spec.caption.clear();
        spec.highlight.clear();
    }
    poster->setSpec(spec);
    layout->addWidget(poster, 0, Qt::AlignTop);

    auto *texts = new QWidget(row);
    auto *textsLayout = new QVBoxLayout(texts);
    textsLayout->setContentsMargins(0, 1, 0, 0);
    textsLayout->setSpacing(0);
    auto *top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->addWidget(new Chip(QStringLiteral("已完成"), Chip::Ok, texts));
    top->addStretch(1);
    auto *time = Ui::label(StudioData::formatGenerationTime(result.generatedAt),
                           9, QFont::Normal, Theme::Text3, texts);
    time->setToolTip(QStringLiteral("生成时间：%1")
                         .arg(StudioData::formatGenerationFullTime(
                             result.generatedAt)));
    top->addWidget(time);
    textsLayout->addLayout(top);
    textsLayout->addSpacing(6);
    auto *name = new ElidedLabel(result.projectName, texts);
    name->setPixelSize(12);
    name->setFontWeight(QFont::Medium);
    name->setTextColor(Theme::Text1);
    textsLayout->addWidget(name);
    textsLayout->addSpacing(2);
    textsLayout->addWidget(Ui::label(
        QStringLiteral("%1 · %2 · %3")
            .arg(result.avatarName, result.durationLabel, result.ratio),
        9, QFont::Normal, Theme::Text3, texts));
    textsLayout->addStretch(1);
    auto *bottom = new QHBoxLayout;
    bottom->setContentsMargins(0, 0, 0, 0);
    bottom->setSpacing(4);
    auto *title = new ElidedLabel(result.title, texts);
    title->setPixelSize(10);
    title->setTextColor(Theme::Text2);
    bottom->addWidget(title, 1);
    bottom->addWidget(Studio::iconLabel(Icons::Glyph::ChevronRight, 11,
                                        Theme::Text3, texts));
    textsLayout->addLayout(bottom);
    layout->addWidget(texts, 1);
    card->contentLayout()->addWidget(row);
    connect(card, &Card::clicked, this,
            [this, result] { openRecent(result); });
    return card;
}

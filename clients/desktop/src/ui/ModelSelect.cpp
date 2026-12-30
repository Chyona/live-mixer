// 文件作用：AI 模型选择下拉的具体实现。
// 自绘触发框 + Qt::Popup 浮层：顶部搜索框、按厂商分组的模型列表与底部键盘提示。
// 列表项为 QAbstractButton，子类自绘悬停 / 键盘高亮 / 选中状态，保持与全局 Theme 一致。

#include "ModelSelect.h"

#include "../data/LlmModels.h"

#include <QAbstractButton>
#include <QApplication>
#include <QEnterEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <functional>

namespace {

constexpr int kRowHeight = 48;
constexpr int kHeaderHeight = 26;
constexpr int kEmptyHeight = 96;
constexpr int kSearchHeight = 42;
constexpr int kFooterHeight = 30;

QColor providerAccent(const QString &provider)
{
    if (provider == QLatin1String("OpenAI")) {
        return QColor(QStringLiteral("#3ECF8E"));
    }
    if (provider == QLatin1String("阿里百炼")) {
        return QColor(QStringLiteral("#FF8A4C"));
    }
    if (provider == QLatin1String("深度求索")) {
        return QColor(QStringLiteral("#6E8BFF"));
    }
    if (provider == QLatin1String("火山方舟")) {
        return QColor(QStringLiteral("#4EA8FF"));
    }
    if (provider == QLatin1String("Google Gemini")) {
        return QColor(QStringLiteral("#A78BFA"));
    }
    return Theme::Primary;
}

// 浮层内的小图标（搜索框左侧）。
class GlyphView : public QWidget
{
public:
    GlyphView(Icons::Glyph glyph, const QColor &color, int size, QWidget *parent = nullptr)
        : QWidget(parent)
        , m_glyph(glyph)
        , m_color(color)
    {
        setFixedSize(size, size);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        Icons::paint(&painter, QRectF(rect()), m_glyph, m_color, 1.9);
    }

private:
    Icons::Glyph m_glyph;
    QColor m_color;
};

// 单个可选模型行：第一行名称 / 别名 ID + 右侧价格，第二行厂商 + 特点。
class ModelOptionRow : public QAbstractButton
{
public:
    explicit ModelOptionRow(QWidget *parent = nullptr)
        : QAbstractButton(parent)
    {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setFixedHeight(kRowHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setAutoRow(const QString &defaultModelId)
    {
        m_auto = true;
        m_defaultModelId = defaultModelId;
        setText(QStringLiteral("自动"));
        setAccessibleName(QStringLiteral("自动：沿用默认模型 %1").arg(defaultModelId));
        setToolTip(QStringLiteral("自动：沿用默认模型 %1（与当前实现一致）")
                       .arg(defaultModelId));
        update();
    }

    void setModel(const LlmModels::ModelInfo &model)
    {
        m_auto = false;
        m_model = model;
        m_searchText = LlmModels::searchText(model);
        setText(model.name);
        setAccessibleName(QStringLiteral("%1 · %2").arg(model.name, model.provider));
        QString tip = model.id;
        if (model.name != model.id) {
            tip += QStringLiteral("（%1）").arg(model.name);
        }
        tip += QStringLiteral("\n%1 · %2\n%3\n价格为输入 / 输出（元/百万 token），以控制台为准。")
                   .arg(model.provider, model.summary, model.priceDetail);
        setToolTip(tip);
        update();
    }

    bool isAutoRow() const { return m_auto; }
    QString modelId() const { return m_auto ? QString() : m_model.id; }
    QString labelText() const { return m_auto ? QStringLiteral("自动") : m_model.name; }

    QString searchText() const
    {
        if (m_auto) {
            // 只匹配「自动」本身的关键词：搜索具体模型 ID（如 qwen）时
            // 不应混入自动项，避免回车误选默认模型。
            return QStringLiteral("自动 推荐 默认 auto");
        }
        return m_searchText;
    }

    void setSelected(bool selected)
    {
        if (m_selected == selected) {
            return;
        }
        m_selected = selected;
        update();
    }

    void setHighlighted(bool highlighted)
    {
        if (m_highlighted == highlighted) {
            return;
        }
        m_highlighted = highlighted;
        update();
    }

    std::function<void(ModelOptionRow *)> onHover;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QColor fill = Qt::transparent;
        QColor border = Qt::transparent;
        if (m_selected) {
            fill = Theme::alpha(Theme::Primary, 0.14);
            border = Theme::alpha(Theme::Primary, 0.55);
        } else if (m_highlighted) {
            fill = Theme::alpha(Theme::Primary, 0.08);
            border = Theme::alpha(Theme::Primary, 0.30);
        }
        if (border.alpha() > 0) {
            painter.setPen(QPen(border, 1.0));
        } else {
            painter.setPen(Qt::NoPen);
        }
        painter.setBrush(fill);
        painter.drawRoundedRect(r, 7, 7);

        // 右侧单选圆圈，样式与音色选择卡片保持一致。
        const qreal checkSize = 14;
        const QRectF check(width() - 10 - checkSize, (height() - checkSize) / 2.0, checkSize,
                           checkSize);
        painter.setPen(QPen(m_selected ? Theme::Primary : Theme::BorderStrong, 1.0));
        painter.setBrush(m_selected ? QBrush(Theme::Primary) : QBrush(Qt::NoBrush));
        painter.drawEllipse(check);
        if (m_selected) {
            Icons::paint(&painter, check.adjusted(3.5, 3.5, -3.5, -3.5),
                         Icons::Glyph::Check, Theme::OnAccent, 2.4);
        }

        const qreal left = 10;
        const qreal textRight = check.left() - 8;
        const qreal textWidth = qMax<qreal>(0, textRight - left);

        const QFont nameFont = Theme::font(12, 500);
        const QFontMetrics nameMetrics(nameFont);
        const QFont smallFont = Theme::font(10);
        const QFontMetrics smallMetrics(smallFont);
        const QFont tinyFont = Theme::font(9);
        const QFontMetrics tinyMetrics(tinyFont);
        const QFont monoFont = Theme::monoFont(10);
        const QFontMetrics monoMetrics(monoFont);

        if (m_auto) {
            painter.setFont(nameFont);
            painter.setPen(Theme::Text1);
            const QString title = QStringLiteral("自动");
            const qreal titleWidth = nameMetrics.horizontalAdvance(title);
            painter.drawText(QRectF(left, 6, titleWidth, 18),
                             Qt::AlignLeft | Qt::AlignVCenter, title);

            // 「推荐」小标签。
            const QString chipText = QStringLiteral("推荐");
            const qreal chipWidth = tinyMetrics.horizontalAdvance(chipText) + 12;
            const QRectF chip(left + titleWidth + 7, 7.0, chipWidth, 16);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Theme::alpha(Theme::Primary, 0.16));
            painter.drawRoundedRect(chip, 4, 4);
            painter.setFont(tinyFont);
            painter.setPen(Theme::Primary);
            painter.drawText(chip, Qt::AlignCenter, chipText);

            painter.setFont(smallFont);
            painter.setPen(Theme::Text3);
            painter.drawText(
                QRectF(left, 24, textWidth, 16), Qt::AlignLeft | Qt::AlignVCenter,
                smallMetrics.elidedText(
                    QStringLiteral("沿用默认模型 %1").arg(m_defaultModelId),
                    Qt::ElideRight, int(textWidth)));
            return;
        }

        // 第一行右侧价格。
        const QString priceText = QStringLiteral("¥%1 / ¥%2")
                                      .arg(m_model.priceInput, m_model.priceOutput);
        const qreal priceWidth = tinyMetrics.horizontalAdvance(priceText);
        const QRectF priceRect(textRight - priceWidth, 6, priceWidth, 18);
        painter.setFont(tinyFont);
        painter.setPen(Theme::Text3);
        painter.drawText(priceRect, Qt::AlignRight | Qt::AlignVCenter, priceText);

        const qreal nameAreaRight = priceRect.left() - 8;
        const qreal nameMaxWidth = qMax<qreal>(0, nameAreaRight - left);

        painter.setFont(nameFont);
        painter.setPen(Theme::Text1);
        const QString elidedName =
            nameMetrics.elidedText(m_model.name, Qt::ElideRight, int(nameMaxWidth));
        const qreal nameWidth = nameMetrics.horizontalAdvance(elidedName);
        painter.drawText(QRectF(left, 6, nameWidth, 18),
                         Qt::AlignLeft | Qt::AlignVCenter, elidedName);

        if (m_model.name != m_model.id) {
            const qreal idLeft = left + nameWidth + 6;
            const qreal idMaxWidth = nameAreaRight - idLeft;
            if (idMaxWidth > 28) {
                painter.setFont(monoFont);
                painter.setPen(Theme::Text3);
                painter.drawText(
                    QRectF(idLeft, 6, idMaxWidth, 18),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    monoMetrics.elidedText(m_model.id, Qt::ElideRight, int(idMaxWidth)));
            }
        }

        // 第二行：厂商 · 特点。
        painter.setFont(smallFont);
        painter.setPen(Theme::Text3);
        painter.drawText(
            QRectF(left, 24, textWidth, 16), Qt::AlignLeft | Qt::AlignVCenter,
            smallMetrics.elidedText(
                QStringLiteral("%1 · %2").arg(m_model.provider, m_model.summary),
                Qt::ElideRight, int(textWidth)));
    }

    void enterEvent(QEnterEvent *event) override
    {
        if (onHover) {
            onHover(this);
        }
        QAbstractButton::enterEvent(event);
    }

private:
    bool m_auto = false;
    QString m_defaultModelId;
    LlmModels::ModelInfo m_model;
    QString m_searchText;
    bool m_selected = false;
    bool m_highlighted = false;
};

// 厂商分组标题：彩色圆点 + 厂商名 + 数量。
class ModelGroupHeader : public QWidget
{
public:
    ModelGroupHeader(const QString &provider, int count, QWidget *parent = nullptr)
        : QWidget(parent)
        , m_provider(provider)
        , m_count(count)
    {
        setFixedHeight(kHeaderHeight);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const qreal dotY = height() / 2.0 - 2.5;
        painter.setPen(Qt::NoPen);
        painter.setBrush(providerAccent(m_provider));
        painter.drawEllipse(QRectF(6, dotY, 5, 5));

        painter.setFont(Theme::font(10, 500));
        painter.setPen(Theme::Text3);
        painter.drawText(QRectF(17, 0, width() - 50, height()),
                         Qt::AlignLeft | Qt::AlignVCenter, m_provider);

        painter.setFont(Theme::monoFont(9));
        painter.setPen(Theme::Text3);
        painter.drawText(QRectF(width() - 32, 0, 22, height()),
                         Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(m_count));
    }

private:
    QString m_provider;
    int m_count = 0;
};

} // namespace

// -----------------------------------------------------------------------------
// ModelSelectPopup
// -----------------------------------------------------------------------------

class ModelSelectPopup : public QFrame
{
public:
    static constexpr int kShadowMargin = 12;
    static constexpr int kChromeHeight =
        kSearchHeight + 1 + 1 + kFooterHeight; // 搜索栏 + 两条分隔线 + 底部提示
    static constexpr int kMaxListHeight = 304;

    explicit ModelSelectPopup(LlmModelSelect *owner);

    void prepareOpen();
    void focusSearch();
    void syncSelection();
    void setListHeight(int maxListHeight);
    int listHeight() const { return m_currentListHeight; }
    int contentHeight() const;
    void ensureHighlightVisible();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Group
    {
        QWidget *header = nullptr;
        QVector<ModelOptionRow *> rows;
    };

    void updateFilter(const QString &query);
    void handleQueryChanged(const QString &text);
    ModelOptionRow *firstVisibleRow() const;
    ModelOptionRow *selectedRow() const;
    QVector<ModelOptionRow *> visibleRows() const;
    void setHighlighted(ModelOptionRow *row, bool ensureVisible);
    void moveHighlight(int delta);
    void activateHighlighted();

    LlmModelSelect *m_owner = nullptr;
    QLineEdit *m_search = nullptr;
    GlyphButton *m_clear = nullptr;
    QLabel *m_countLabel = nullptr;
    QLabel *m_empty = nullptr;
    QScrollArea *m_scroll = nullptr;
    QWidget *m_list = nullptr;
    QVBoxLayout *m_listLayout = nullptr;
    ModelOptionRow *m_autoRow = nullptr;
    QVector<Group> m_groups;
    ModelOptionRow *m_highlighted = nullptr;
    int m_currentListHeight = 0;
};

ModelSelectPopup::ModelSelectPopup(LlmModelSelect *owner)
    : QFrame(nullptr)
    , m_owner(owner)
{
    setWindowFlags(Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFocusPolicy(Qt::NoFocus);
    setObjectName(QStringLiteral("llmModelPopup"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(kShadowMargin, kShadowMargin, kShadowMargin, kShadowMargin);
    root->setSpacing(0);

    auto *panel = new QFrame(this);
    panel->setObjectName(QStringLiteral("llmModelPanel"));
    panel->setAttribute(Qt::WA_StyledBackground, true);
    panel->setStyleSheet(QStringLiteral(
        "#llmModelPanel { background:#14171F; border:1px solid #343B4E;"
        " border-radius:10px; }"));
    auto *shadow = new QGraphicsDropShadowEffect(panel);
    shadow->setBlurRadius(26);
    shadow->setOffset(0, 8);
    shadow->setColor(QColor(0, 0, 0, 160));
    panel->setGraphicsEffect(shadow);
    root->addWidget(panel);

    auto *panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(0, 0, 0, 0);
    panelLayout->setSpacing(0);

    // 顶部搜索栏。
    auto *searchHost = new QWidget(panel);
    searchHost->setFixedHeight(kSearchHeight);
    auto *searchLayout = new QHBoxLayout(searchHost);
    searchLayout->setContentsMargins(12, 0, 10, 0);
    searchLayout->setSpacing(8);
    searchLayout->addWidget(new GlyphView(Icons::Glyph::Search, Theme::Text3, 14, searchHost));

    m_search = new QLineEdit(searchHost);
    m_search->setPlaceholderText(QStringLiteral("搜索模型名称、ID、厂商或特点"));
    m_search->setFont(Theme::font(12));
    m_search->setStyleSheet(QStringLiteral(
        "QLineEdit { background:transparent; border:none; padding:0; color:#E9ECF4;"
        " selection-background-color:#4A63BC; selection-color:#FFFFFF; }"));
    m_search->setAttribute(Qt::WA_MacShowFocusRect, false);
    m_search->installEventFilter(this);
    searchLayout->addWidget(m_search, 1);

    m_clear = new GlyphButton(Icons::Glyph::Close, 18, searchHost);
    m_clear->setGlyphSize(8);
    m_clear->setColors(Theme::Text3, Theme::Text1);
    m_clear->setBackgroundColors(Qt::transparent, Theme::Surface3);
    m_clear->setFocusPolicy(Qt::NoFocus);
    m_clear->setToolTipText(QStringLiteral("清空搜索"));
    m_clear->hide();
    searchLayout->addWidget(m_clear);

    m_countLabel = Ui::label(QString(), 9, QFont::Normal, Theme::Text3, searchHost);
    m_countLabel->setFont(Theme::font(9));
    m_countLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_countLabel->setMinimumWidth(52);
    searchLayout->addWidget(m_countLabel);
    panelLayout->addWidget(searchHost);
    panelLayout->addWidget(Ui::separator(false, panel));

    // 可滚动的模型列表。
    m_list = new QWidget;
    m_list->setAttribute(Qt::WA_TranslucentBackground, true);
    m_listLayout = new QVBoxLayout(m_list);
    m_listLayout->setContentsMargins(6, 4, 6, 6);
    m_listLayout->setSpacing(2);
    m_listLayout->setAlignment(Qt::AlignTop);

    m_scroll = new QScrollArea(panel);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_scroll->setFocusPolicy(Qt::NoFocus);
    m_scroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background: transparent; border: none; }"
        "QScrollArea > QWidget > QWidget { background: transparent; }"));
    m_scroll->viewport()->setAutoFillBackground(false);
    m_scroll->setWidget(m_list);
    panelLayout->addWidget(m_scroll);
    panelLayout->addWidget(Ui::separator(false, panel));

    // 底部键盘提示与价格口径说明。
    auto *footer = new QWidget(panel);
    footer->setFixedHeight(kFooterHeight);
    auto *footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(12, 0, 12, 0);
    footerLayout->setSpacing(8);
    footerLayout->addWidget(
        Ui::label(QStringLiteral("↑↓ 选择 · Enter 确认 · Esc 关闭"), 9,
                  QFont::Normal, Theme::Text3, footer));
    footerLayout->addStretch(1);
    footerLayout->addWidget(
        Ui::label(QStringLiteral("模型与价格以控制台为准"), 9, QFont::Normal,
                  Theme::Text3, footer));
    panelLayout->addWidget(footer);

    // 「自动」选项置顶。
    m_autoRow = new ModelOptionRow(m_list);
    m_autoRow->setAutoRow(LlmModels::defaultModelId());
    m_autoRow->onHover = [this](ModelOptionRow *row) { setHighlighted(row, false); };
    connect(m_autoRow, &QAbstractButton::clicked, this,
            [this] { m_owner->selectModel(QString()); });
    m_listLayout->addWidget(m_autoRow);

    // 按厂商分组构建模型行。
    const QVector<LlmModels::ModelInfo> models = LlmModels::supported();
    QHash<QString, int> providerCounts;
    for (const LlmModels::ModelInfo &model : models) {
        ++providerCounts[model.provider];
    }
    QString currentProvider;
    for (const LlmModels::ModelInfo &model : models) {
        if (model.provider != currentProvider) {
            currentProvider = model.provider;
            auto *header = new ModelGroupHeader(model.provider,
                                                providerCounts.value(model.provider),
                                                m_list);
            m_listLayout->addWidget(header);
            Group group;
            group.header = header;
            m_groups.append(group);
        }
        auto *row = new ModelOptionRow(m_list);
        row->setModel(model);
        row->onHover = [this](ModelOptionRow *hovered) {
            setHighlighted(hovered, false);
        };
        connect(row, &QAbstractButton::clicked, this,
                [this, row] { m_owner->selectModel(row->modelId()); });
        m_listLayout->addWidget(row);
        m_groups.last().rows.append(row);
    }

    m_empty = Ui::label(QStringLiteral("没有找到匹配的模型\n试试模型 ID、厂商或特点"),
                        10, QFont::Normal, Theme::Text3, m_list);
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setFixedHeight(kEmptyHeight - 12);
    m_empty->hide();
    m_listLayout->addWidget(m_empty);

    connect(m_search, &QLineEdit::textChanged, this,
            [this](const QString &text) { handleQueryChanged(text); });
    connect(m_clear, &QAbstractButton::clicked, m_search, &QLineEdit::clear);

    updateFilter(QString());
    syncSelection();
}

void ModelSelectPopup::prepareOpen()
{
    {
        QSignalBlocker blocker(m_search);
        m_search->setText(QString());
    }
    m_clear->hide();
    updateFilter(QString());
    syncSelection();
    setHighlighted(selectedRow() ? selectedRow() : firstVisibleRow(), false);
}

void ModelSelectPopup::focusSearch()
{
    m_search->setFocus(Qt::PopupFocusReason);
    m_search->selectAll();
}

void ModelSelectPopup::syncSelection()
{
    const QString selected = m_owner->selectedModelId();
    m_autoRow->setSelected(selected.isEmpty());
    for (const Group &group : m_groups) {
        for (ModelOptionRow *row : group.rows) {
            row->setSelected(row->modelId() == selected);
        }
    }
}

int ModelSelectPopup::contentHeight() const
{
    int height = 4 + 6; // 列表布局上下留白
    int count = 0;
    const auto add = [&](QWidget *widget, int itemHeight) {
        if (!widget || widget->isHidden()) {
            return;
        }
        if (count > 0) {
            height += 2; // 布局间距
        }
        height += itemHeight;
        ++count;
    };
    add(m_autoRow, kRowHeight);
    for (const Group &group : m_groups) {
        add(group.header, kHeaderHeight);
        for (ModelOptionRow *row : group.rows) {
            add(row, kRowHeight);
        }
    }
    add(m_empty, kEmptyHeight);
    return height;
}

void ModelSelectPopup::setListHeight(int maxListHeight)
{
    const int bounded = qMax(64, maxListHeight);
    m_currentListHeight = qMin(contentHeight(), bounded);
    m_scroll->setFixedHeight(m_currentListHeight);
}

void ModelSelectPopup::updateFilter(const QString &query)
{
    const QString keyword = query.trimmed().toLower();
    bool anyVisible = false;

    const bool autoVisible =
        keyword.isEmpty() || m_autoRow->searchText().contains(keyword);
    m_autoRow->setVisible(autoVisible);
    anyVisible = anyVisible || autoVisible;

    int visibleModels = 0;
    for (Group &group : m_groups) {
        bool groupVisible = false;
        for (ModelOptionRow *row : group.rows) {
            const bool match = keyword.isEmpty() || row->searchText().contains(keyword);
            row->setVisible(match);
            if (match) {
                ++visibleModels;
                groupVisible = true;
            }
        }
        group.header->setVisible(groupVisible);
        anyVisible = anyVisible || groupVisible;
    }

    m_empty->setVisible(!anyVisible);
    const int totalModels = int(LlmModels::supported().size());
    m_countLabel->setText(keyword.isEmpty()
                              ? QStringLiteral("%1 个模型").arg(totalModels)
                              : QStringLiteral("%1/%2").arg(visibleModels).arg(totalModels));

    // 弹窗隐藏时不要重新布局：隐藏状态下 sizeHint 宽度只包含布局边距，
    // adjustSize 会把列表压缩成 0 宽，再次打开时模型行宽度为 0 显示成空列表。
    m_listLayout->invalidate();
    if (m_list->isVisible()) {
        m_listLayout->activate();
        m_list->adjustSize();
    }
}

void ModelSelectPopup::handleQueryChanged(const QString &text)
{
    m_clear->setVisible(!text.isEmpty());
    updateFilter(text);
    if (text.trimmed().isEmpty()) {
        syncSelection();
        setHighlighted(selectedRow(), false);
    } else {
        setHighlighted(firstVisibleRow(), false);
    }
    m_owner->resizePopup();
    ensureHighlightVisible();
}

ModelOptionRow *ModelSelectPopup::firstVisibleRow() const
{
    if (m_autoRow && !m_autoRow->isHidden()) {
        return m_autoRow;
    }
    for (const Group &group : m_groups) {
        for (ModelOptionRow *row : group.rows) {
            if (!row->isHidden()) {
                return row;
            }
        }
    }
    return nullptr;
}

ModelOptionRow *ModelSelectPopup::selectedRow() const
{
    const QString selected = m_owner->selectedModelId();
    if (selected.isEmpty()) {
        return m_autoRow;
    }
    for (const Group &group : m_groups) {
        for (ModelOptionRow *row : group.rows) {
            if (row->modelId() == selected) {
                return row;
            }
        }
    }
    return nullptr;
}

QVector<ModelOptionRow *> ModelSelectPopup::visibleRows() const
{
    QVector<ModelOptionRow *> rows;
    if (m_autoRow && !m_autoRow->isHidden()) {
        rows.append(m_autoRow);
    }
    for (const Group &group : m_groups) {
        for (ModelOptionRow *row : group.rows) {
            if (!row->isHidden()) {
                rows.append(row);
            }
        }
    }
    return rows;
}

void ModelSelectPopup::setHighlighted(ModelOptionRow *row, bool ensureVisible)
{
    if (m_highlighted == row) {
        if (ensureVisible) {
            ensureHighlightVisible();
        }
        return;
    }
    if (m_highlighted) {
        m_highlighted->setHighlighted(false);
    }
    m_highlighted = row;
    if (m_highlighted) {
        m_highlighted->setHighlighted(true);
    }
    if (ensureVisible) {
        ensureHighlightVisible();
    }
}

void ModelSelectPopup::ensureHighlightVisible()
{
    if (!m_highlighted || !m_scroll || !m_scroll->isVisible()) {
        return;
    }
    m_scroll->ensureWidgetVisible(m_highlighted, 0, 12);
}

void ModelSelectPopup::moveHighlight(int delta)
{
    const QVector<ModelOptionRow *> rows = visibleRows();
    if (rows.isEmpty()) {
        return;
    }
    const int current = rows.indexOf(m_highlighted);
    int next = 0;
    if (current < 0) {
        next = delta >= 0 ? 0 : rows.size() - 1;
    } else {
        next = qBound(0, current + delta, int(rows.size()) - 1);
    }
    setHighlighted(rows.at(next), true);
}

void ModelSelectPopup::activateHighlighted()
{
    if (!m_highlighted || m_highlighted->isHidden()) {
        return;
    }
    m_owner->selectModel(m_highlighted->modelId());
}

bool ModelSelectPopup::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_search && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        switch (keyEvent->key()) {
        case Qt::Key_Down:
            moveHighlight(1);
            return true;
        case Qt::Key_Up:
            moveHighlight(-1);
            return true;
        case Qt::Key_PageDown:
            moveHighlight(6);
            return true;
        case Qt::Key_PageUp:
            moveHighlight(-6);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            activateHighlighted();
            return true;
        case Qt::Key_Escape:
            m_owner->closePopup();
            return true;
        case Qt::Key_Tab:
        case Qt::Key_Backtab:
            // 弹窗只有搜索框接收键盘输入，保持焦点不跳走。
            return true;
        default:
            break;
        }
    }
    return QFrame::eventFilter(watched, event);
}

// -----------------------------------------------------------------------------
// LlmModelSelect
// -----------------------------------------------------------------------------

LlmModelSelect::LlmModelSelect(QWidget *parent)
    : QAbstractButton(parent)
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setFixedHeight(35);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName(QStringLiteral("AI 模型"));
    setToolTip(QStringLiteral("选择本次成片使用的 AI 模型，默认自动沿用当前模型"));
    connect(this, &QAbstractButton::clicked, this, [this] { openPopup(); });
    applySelection(QString(), false);
}

LlmModelSelect::~LlmModelSelect()
{
    if (m_popup) {
        delete m_popup;
        m_popup = nullptr;
    }
}

QSize LlmModelSelect::sizeHint() const
{
    return QSize(300, 35);
}

QSize LlmModelSelect::minimumSizeHint() const
{
    return QSize(160, 35);
}

const LlmModels::ModelInfo *LlmModelSelect::currentModel() const
{
    return m_selectedId.isEmpty() ? nullptr : LlmModels::find(m_selectedId);
}

QString LlmModelSelect::selectedLabel() const
{
    if (m_selectedId.isEmpty()) {
        return QStringLiteral("自动");
    }
    const LlmModels::ModelInfo *model = currentModel();
    return model ? model->name : QStringLiteral("自动");
}

void LlmModelSelect::setSelectedModelId(const QString &modelId)
{
    applySelection(modelId, false);
}

void LlmModelSelect::applySelection(const QString &modelId, bool notify)
{
    QString normalized = modelId.trimmed();
    if (!normalized.isEmpty() && !LlmModels::find(normalized)) {
        normalized.clear();
    }
    const bool changed = normalized != m_selectedId;
    m_selectedId = normalized;
    setText(selectedLabel());
    if (const LlmModels::ModelInfo *model = currentModel()) {
        setAccessibleDescription(
            QStringLiteral("%1 · %2").arg(model->provider, model->summary));
    } else {
        setAccessibleDescription(
            QStringLiteral("沿用默认模型 %1").arg(LlmModels::defaultModelId()));
    }
    if (m_popup) {
        m_popup->syncSelection();
    }
    update();
    if (changed && notify) {
        emit selectionChanged(m_selectedId);
    }
}

void LlmModelSelect::selectModel(const QString &modelId)
{
    if (m_popup && m_popup->isVisible()) {
        m_popup->hide();
    }
    m_popupOpen = false;
    applySelection(modelId, true);
    update();
    setFocus(Qt::OtherFocusReason);
}

void LlmModelSelect::ensurePopup()
{
    if (m_popup) {
        return;
    }
    m_popup = new ModelSelectPopup(this);
    m_popup->installEventFilter(this);
}

void LlmModelSelect::openPopup()
{
    if (!isEnabled()) {
        return;
    }
    if (m_popup && m_popup->isVisible()) {
        closePopup();
        return;
    }
    ensurePopup();
    m_popup->prepareOpen();

    const int margin = ModelSelectPopup::kShadowMargin;
    const int gap = 4;
    const QPoint topLeft = mapToGlobal(QPoint(0, 0));
    const QPoint bottomLeft = mapToGlobal(QPoint(0, height()));
    QScreen *screen = QGuiApplication::screenAt(bottomLeft);
    if (!screen) {
        screen = QGuiApplication::screenAt(topLeft);
    }
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    QRect available(0, 0, 1280, 800);
    if (screen) {
        available = screen->availableGeometry();
    }

    const int desiredList =
        qMin(m_popup->contentHeight(), ModelSelectPopup::kMaxListHeight);
    const int desiredOuter =
        2 * margin + ModelSelectPopup::kChromeHeight + desiredList;
    const int spaceBelow = available.bottom() + 1 - bottomLeft.y() - gap;
    const int spaceAbove = topLeft.y() - available.top() - gap;
    const bool below = spaceBelow >= desiredOuter || spaceBelow >= spaceAbove;
    const int chosenSpace = below ? spaceBelow : spaceAbove;
    int maxList = chosenSpace - 2 * margin - ModelSelectPopup::kChromeHeight;
    maxList = qBound(88, maxList, ModelSelectPopup::kMaxListHeight);
    m_popupBelow = below;
    m_popupMaxListHeight = maxList;
    m_popup->setListHeight(maxList);

    const int panelHeight = ModelSelectPopup::kChromeHeight + m_popup->listHeight();
    const int outerHeight = panelHeight + 2 * margin;
    const int outerWidth = width() + 2 * margin;

    // 水平方向尽量与触发框左对齐，靠右越界时向左收进屏幕。
    int panelLeft = topLeft.x();
    if (panelLeft + width() > available.right() + 1 - 4) {
        panelLeft = available.right() + 1 - 4 - width();
    }
    panelLeft = qMax(available.left() + 4, panelLeft);
    const int outerX = panelLeft - margin;
    const int outerY = below
        ? bottomLeft.y() + gap - margin
        : topLeft.y() - gap - margin - panelHeight;

    m_popup->setGeometry(outerX, outerY, outerWidth, outerHeight);
    m_popup->show();
    m_popup->raise();
    m_popupOpen = true;
    update();
    m_popup->focusSearch();
    m_popup->ensureHighlightVisible();
}

void LlmModelSelect::closePopup()
{
    if (!m_popup) {
        return;
    }
    if (m_popup->isVisible()) {
        m_popup->hide();
    }
    m_popupOpen = false;
    update();
    setFocus(Qt::PopupFocusReason);
}

void LlmModelSelect::resizePopup()
{
    if (!m_popup || !m_popup->isVisible()) {
        return;
    }
    m_popup->setListHeight(m_popupMaxListHeight);
    const int outerHeight = 2 * ModelSelectPopup::kShadowMargin
        + ModelSelectPopup::kChromeHeight + m_popup->listHeight();
    const int outerWidth = width() + 2 * ModelSelectPopup::kShadowMargin;
    const QRect current = m_popup->geometry();
    const int y = m_popupBelow
        ? current.y()
        : current.y() + current.height() - outerHeight;
    m_popup->setGeometry(current.x(), y, outerWidth, outerHeight);
}

void LlmModelSelect::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const bool active = hasFocus() || m_popupOpen;
    const QColor border = active ? Theme::Primary
        : (m_hovered ? Theme::BorderStrong : Theme::Border);
    painter.setPen(QPen(border, 1.0));
    painter.setBrush(isEnabled() ? Theme::Surface2 : Theme::alpha(Theme::Surface2, 0.5));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);

    const qreal left = 11;
    const qreal rightEdge = width() - 32;
    const QFont nameFont = Theme::font(12, 500);
    const QFontMetrics nameMetrics(nameFont);

    if (m_selectedId.isEmpty()) {
        const QString title = QStringLiteral("自动");
        const QFontMetrics titleMetrics(nameFont);
        const qreal titleWidth = titleMetrics.horizontalAdvance(title);
        painter.setFont(nameFont);
        painter.setPen(Theme::Text1);
        painter.drawText(QRectF(left, 0, titleWidth, height()),
                         Qt::AlignLeft | Qt::AlignVCenter, title);

        const QFont tinyFont = Theme::font(9, 500);
        const QFontMetrics tinyMetrics(tinyFont);
        const QString chipText = QStringLiteral("推荐");
        const qreal chipWidth = tinyMetrics.horizontalAdvance(chipText) + 12;
        const qreal chipLeft = left + titleWidth + 7;
        const QRectF chip(chipLeft, (height() - 16) / 2.0, chipWidth, 16);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Theme::alpha(Theme::Primary, 0.16));
        painter.drawRoundedRect(chip, 4, 4);
        painter.setFont(tinyFont);
        painter.setPen(Theme::Primary);
        painter.drawText(chip, Qt::AlignCenter, chipText);

        const QFont monoFont = Theme::monoFont(10);
        const QFontMetrics monoMetrics(monoFont);
        const qreal secondaryLeft = chipLeft + chipWidth + 10;
        const qreal secondaryWidth = rightEdge - secondaryLeft;
        if (secondaryWidth > 36) {
            painter.setFont(monoFont);
            painter.setPen(Theme::Text3);
            painter.drawText(
                QRectF(secondaryLeft, 0, secondaryWidth, height()),
                Qt::AlignRight | Qt::AlignVCenter,
                monoMetrics.elidedText(LlmModels::defaultModelId(), Qt::ElideRight,
                                       int(secondaryWidth)));
        }
    } else {
        const LlmModels::ModelInfo *model = currentModel();
        const QString name = model ? model->name : QStringLiteral("自动");
        const QString provider = model ? model->provider : QString();

        const QFont providerFont = Theme::font(10);
        const QFontMetrics providerMetrics(providerFont);
        const qreal providerWidth = provider.isEmpty()
            ? 0
            : providerMetrics.horizontalAdvance(provider);
        const qreal providerLeft = rightEdge - providerWidth;
        const qreal contentRight =
            (providerWidth > 0 && providerLeft > left + 60) ? providerLeft - 10 : rightEdge;
        const qreal contentWidth = qMax<qreal>(0, contentRight - left);

        const QString elidedName =
            nameMetrics.elidedText(name, Qt::ElideRight, int(contentWidth));
        const qreal nameWidth = nameMetrics.horizontalAdvance(elidedName);
        painter.setFont(nameFont);
        painter.setPen(isEnabled() ? Theme::Text1 : Theme::Text3);
        painter.drawText(QRectF(left, 0, nameWidth, height()),
                         Qt::AlignLeft | Qt::AlignVCenter, elidedName);

        if (model && model->name != model->id) {
            const QFont monoFont = Theme::monoFont(10);
            const QFontMetrics monoMetrics(monoFont);
            const qreal idLeft = left + nameWidth + 6;
            const qreal idWidth = contentRight - idLeft;
            if (idWidth > 30) {
                painter.setFont(monoFont);
                painter.setPen(Theme::Text3);
                painter.drawText(
                    QRectF(idLeft, 0, idWidth, height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    monoMetrics.elidedText(model->id, Qt::ElideRight, int(idWidth)));
            }
        }

        if (providerWidth > 0 && providerWidth <= 140) {
            painter.setFont(providerFont);
            painter.setPen(Theme::Text3);
            painter.drawText(QRectF(providerLeft, 0, providerWidth, height()),
                             Qt::AlignRight | Qt::AlignVCenter, provider);
        }
    }

    // 右侧箭头：展开时旋转 180°。
    painter.save();
    painter.translate(width() - 18, height() / 2.0);
    if (m_popupOpen) {
        painter.rotate(180);
    }
    Icons::paint(&painter, QRectF(-6, -6, 12, 12), Icons::Glyph::ChevronDown,
                 m_popupOpen ? Theme::Primary : Theme::Text3, 2.0);
    painter.restore();
}

void LlmModelSelect::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void LlmModelSelect::leaveEvent(QEvent *event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

void LlmModelSelect::keyPressEvent(QKeyEvent *event)
{
    if (!isEnabled()) {
        QAbstractButton::keyPressEvent(event);
        return;
    }
    switch (event->key()) {
    case Qt::Key_Down:
    case Qt::Key_Up:
    case Qt::Key_F4:
    case Qt::Key_Space:
    case Qt::Key_Return:
    case Qt::Key_Enter:
        openPopup();
        event->accept();
        return;
    default:
        break;
    }
    QAbstractButton::keyPressEvent(event);
}

void LlmModelSelect::hideEvent(QHideEvent *event)
{
    if (m_popup && m_popup->isVisible()) {
        m_popup->hide();
    }
    m_popupOpen = false;
    QAbstractButton::hideEvent(event);
}

void LlmModelSelect::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::EnabledChange && !isEnabled()) {
        closePopup();
    }
    QAbstractButton::changeEvent(event);
}

bool LlmModelSelect::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_popup && event->type() == QEvent::Hide) {
        m_popupOpen = false;
        update();
    }
    return QAbstractButton::eventFilter(watched, event);
}

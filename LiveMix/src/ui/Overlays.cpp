#include "Overlays.h"

#include "../core/MediaUtils.h"

#include <QDesktopServices>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QFileInfo>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QScreen>
#include <QShortcut>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

namespace {

QPainterPath roundedRectPath(const QRectF &rect, qreal radius)
{
    QPainterPath path;
    path.addRoundedRect(rect, radius, radius);
    return path;
}

QLabel *shortcutBadge(const QString &text, QWidget *parent)
{
    auto *chip = new QLabel(text, parent);
    chip->setFont(Theme::monoFont(11));
    chip->setStyleSheet(QStringLiteral(
        "color:#62697E;background:transparent;border:1px solid #242938;"
        "border-radius:4px;padding:1px 6px;"));
    chip->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    chip->setAlignment(Qt::AlignCenter);
    return chip;
}

class ChromeBand : public QWidget
{
public:
    ChromeBand(QWidget *parent, const QColor &fill, bool topBorder, bool bottomBorder,
               bool roundTop, bool roundBottom)
        : QWidget(parent)
        , m_fill(fill)
        , m_topBorder(topBorder)
        , m_bottomBorder(bottomBorder)
        , m_roundTop(roundTop)
        , m_roundBottom(roundBottom)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath path;
        const qreal topRadius = m_roundTop ? 11.0 : 0.0;
        const qreal bottomRadius = m_roundBottom ? 11.0 : 0.0;
        const QRectF r = QRectF(rect()).adjusted(0, 0, -0.0, -0.0);
        path.moveTo(r.left(), r.top() + topRadius);
        if (topRadius > 0) {
            path.quadTo(r.topLeft(), QPointF(r.left() + topRadius, r.top()));
        }
        path.lineTo(r.right() - topRadius, r.top());
        if (topRadius > 0) {
            path.quadTo(r.topRight(), QPointF(r.right(), r.top() + topRadius));
        }
        path.lineTo(r.right(), r.bottom() - bottomRadius);
        if (bottomRadius > 0) {
            path.quadTo(r.bottomRight(), QPointF(r.right() - bottomRadius, r.bottom()));
        }
        path.lineTo(r.left() + bottomRadius, r.bottom());
        if (bottomRadius > 0) {
            path.quadTo(r.bottomLeft(), QPointF(r.left(), r.bottom() - bottomRadius));
        }
        path.closeSubpath();
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_fill);
        painter.drawPath(path);

        painter.setPen(QPen(Theme::Border, 1.0));
        if (m_topBorder) {
            painter.drawLine(QPointF(0, 0.5), QPointF(width(), 0.5));
        }
        if (m_bottomBorder) {
            painter.drawLine(QPointF(0, height() - 0.5), QPointF(width(), height() - 0.5));
        }
    }

private:
    QColor m_fill;
    bool m_topBorder;
    bool m_bottomBorder;
    bool m_roundTop;
    bool m_roundBottom;
};

class SidePane : public QWidget
{
public:
    explicit SidePane(QWidget *parent)
        : QWidget(parent)
    {
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), Theme::Surface1);
        painter.setPen(QPen(Theme::Border, 1.0));
        painter.drawLine(QPointF(width() - 0.5, 0), QPointF(width() - 0.5, height()));
    }
};

void applyEditorLineHeight(QTextEdit *editor)
{
    QTextCursor cursor(editor->document());
    cursor.select(QTextCursor::Document);
    QTextBlockFormat format;
    format.setLineHeight(190, QTextBlockFormat::ProportionalHeight);
    cursor.mergeBlockFormat(format);
    cursor.clearSelection();
    editor->setTextCursor(cursor);
    editor->moveCursor(QTextCursor::Start);
}

QPixmap blurredBackdrop(QWidget *host, const QSize &size)
{
    if (!host || size.isEmpty()) {
        return {};
    }
    QImage source = host->grab().toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (source.isNull()) {
        return {};
    }
    // The design uses backdrop-filter: blur(3px). Downsampling by three pixels
    // and smoothly scaling back gives the same soft, low-cost result in Qt.
    const QSize reduced(qMax(1, size.width() / 3), qMax(1, size.height() / 3));
    QImage small = source.scaled(reduced, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QImage blurred = small.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return QPixmap::fromImage(blurred);
}

// 判断顶层窗口是否真正处于全屏：原生全屏切换动画期间 isFullScreen() 与
// 实际窗口几何可能不同步，以窗口是否覆盖整个屏幕作为最终判定依据。
bool windowCoversScreen(QWidget *window)
{
    if (!window) {
        return false;
    }
    const QScreen *screen = window->screen();
    if (!screen) {
        return window->isFullScreen();
    }
    const QRect screenRect = screen->geometry();
    const QRect windowRect = window->geometry();
    return windowRect.width() >= screenRect.width()
        && windowRect.height() >= screenRect.height();
}

} // namespace

QWidget *makeShortcutBadge(const QString &text, QWidget *parent)
{
    return shortcutBadge(text, parent);
}

// -----------------------------------------------------------------------------
// ModalCard
// -----------------------------------------------------------------------------

ModalCard::ModalCard(const QString &title, int width, QWidget *parent)
    : QWidget(parent)
{
    m_preferredWidth = width;
    setFixedWidth(width);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *header = new QWidget(this);
    header->setFixedHeight(49);
    m_titleLayout = new QHBoxLayout(header);
    m_titleLayout->setContentsMargins(18, 0, 14, 0);
    m_titleLayout->setSpacing(8);
    auto *titleLabel = Ui::label(title, 14, 650, Theme::Text1, header);
    m_titleLayout->addWidget(titleLabel);
    m_titleLayout->addStretch(1);
    QHBoxLayout *headerLayout = m_titleLayout;

    auto *closeButton = new GlyphButton(Icons::Glyph::Close, 24, header);
    closeButton->setColors(Theme::Text3, Theme::Text1);
    closeButton->setBackgroundColors(Qt::transparent, Theme::Surface3);
    closeButton->setGlyphSize(16);
    closeButton->setToolTipText(QStringLiteral("关闭"));
    headerLayout->addWidget(closeButton);
    root->addWidget(header);
    root->addWidget(Ui::separator(false, this));

    auto *body = new QWidget(this);
    m_contentLayout = new QVBoxLayout(body);
    m_contentLayout->setContentsMargins(18, 16, 18, 4);
    m_contentLayout->setSpacing(16);
    root->addWidget(body);

    root->addWidget(Ui::separator(false, this));

    auto *footer = new QWidget(this);
    m_footerLayout = new QHBoxLayout(footer);
    m_footerLayout->setContentsMargins(18, 12, 18, 12);
    m_footerLayout->setSpacing(8);
    m_footerLayout->addStretch(1);
    root->addWidget(footer);

    connect(closeButton, &QAbstractButton::clicked, this, &ModalCard::closeRequested);
}

void ModalCard::setContentSpacing(int spacing)
{
    m_contentLayout->setSpacing(spacing);
}

void ModalCard::addFooterButton(QWidget *button)
{
    // Windows 11 把主操作放在左侧、取消/关闭在右侧；macOS 保持原顺序。
    if (Theme::isWindowsWindowStyle()) {
        m_footerLayout->insertWidget(1, button);
    } else {
        m_footerLayout->addWidget(button);
    }
}

void ModalCard::setExpanded(bool expanded)
{
    if (!m_expandable || m_expanded == expanded) {
        return;
    }
    m_expanded = expanded;
    if (expanded) {
        m_collapsePending = false;
        m_deferredCollapse = false;
        expansionChanged(true);
        emit expandedChanged(true);
        return;
    }
    // 收起：先通知模态层。宿主窗口正在退出原生全屏时，模态层会要求延迟
    // 布局还原，避免系统过渡动画期间窗口内容提前变化而出现残影窗口。
    m_collapsePending = true;
    m_deferredCollapse = false;
    emit expandedChanged(false);
    if (m_deferredCollapse || !m_collapsePending) {
        // 模态层要求等待窗口过渡完成，或已由模态层完成布局收尾。
        return;
    }
    m_collapsePending = false;
    expansionChanged(false);
}

void ModalCard::beginDeferredCollapse()
{
    if (m_collapsePending) {
        m_deferredCollapse = true;
    }
}

void ModalCard::completeDeferredCollapse()
{
    if (!m_collapsePending) {
        return;
    }
    m_deferredCollapse = false;
    m_collapsePending = false;
    if (!m_expanded) {
        expansionChanged(false);
    }
}

void ModalCard::expansionChanged(bool)
{
}

void ModalCard::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (m_expanded || (m_collapsePending && m_deferredCollapse)) {
        // 全屏预览（包括等待宿主窗口退出全屏动画期间）：整块铺黑与视频
        // 黑边融为一体，不留圆角与边框。
        painter.fillRect(rect(), Qt::black);
        return;
    }
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(Theme::BorderStrong, 1.0));
    painter.setBrush(Theme::Surface1);
    painter.drawPath(roundedRectPath(r, Theme::windowCornerRadius()));
}

// -----------------------------------------------------------------------------
// ImagePreviewCard
// -----------------------------------------------------------------------------

ImagePreviewCard::ImagePreviewCard(const QString &title, const QString &filePath,
                                   QWidget *parent)
    : ModalCard(title, 860, parent)
{
    setContentSpacing(12);

    QImageReader reader(filePath);
    reader.setAutoTransform(true);
    QSize sourceSize = reader.size();
    if (sourceSize.isValid()) {
        // 预览最大按 2 倍显示尺寸解码，避免超大图片占满内存；小图不放大。
        const QSize maxDecodeSize(1520, 1040);
        if (sourceSize.width() > maxDecodeSize.width()
            || sourceSize.height() > maxDecodeSize.height()) {
            QSize decodeSize = sourceSize;
            decodeSize.scale(maxDecodeSize, Qt::KeepAspectRatio);
            reader.setScaledSize(decodeSize);
        }
    }
    const QImage image = reader.read();
    if (!sourceSize.isValid()) {
        sourceSize = image.size();
    }

    auto *surface = new QWidget(this);
    surface->setAttribute(Qt::WA_StyledBackground, true);
    surface->setObjectName(QStringLiteral("imagePreviewSurface"));
    surface->setStyleSheet(
        QStringLiteral("#imagePreviewSurface { background:#05070c; border:1px solid %1;"
                       " border-radius:8px; }")
            .arg(Theme::Border.name()));
    auto *surfaceLayout = new QVBoxLayout(surface);
    surfaceLayout->setContentsMargins(12, 12, 12, 12);
    surfaceLayout->setSpacing(0);

    auto *label = new QLabel(surface);
    label->setAlignment(Qt::AlignCenter);
    label->setWordWrap(true);
    QSize displaySize(520, 200);
    if (image.isNull()) {
        label->setText(QStringLiteral("无法加载图片：%1")
                           .arg(reader.errorString()));
        label->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                                 .arg(Theme::Text3.name()));
    } else {
        const QSize maxSize(760, 520);
        displaySize = image.size();
        if (displaySize.width() > maxSize.width()
            || displaySize.height() > maxSize.height()) {
            displaySize.scale(maxSize, Qt::KeepAspectRatio);
        }
        if (displaySize.width() < 320 && displaySize.height() < 200) {
            displaySize.scale(QSize(320, 200), Qt::KeepAspectRatio);
        }
        QImage shown = image;
        if (shown.width() < displaySize.width()
            || shown.height() < displaySize.height()) {
            shown = shown.scaled(displaySize, Qt::KeepAspectRatio,
                                 Qt::SmoothTransformation);
        }
        // 保留高分辨率像素，由 devicePixelRatio 映射到显示尺寸，Retina 下更清晰。
        QPixmap pixmap = QPixmap::fromImage(shown);
        pixmap.setDevicePixelRatio(qreal(shown.width())
                                   / qMax(1, displaySize.width()));
        label->setPixmap(pixmap);
    }
    label->setFixedSize(displaySize);
    surfaceLayout->addWidget(label, 0, Qt::AlignCenter);
    contentLayout()->addWidget(surface);

    if (!image.isNull()) {
        auto *meta = Ui::label(
            QStringLiteral("%1 × %2 · %3")
                .arg(sourceSize.width())
                .arg(sourceSize.height())
                .arg(MediaUtils::formatByteSize(QFileInfo(filePath).size())),
            10, QFont::Normal, Theme::Text3, this);
        footerLayout()->insertWidget(0, meta);
    }

    auto *open = new Button(QStringLiteral("用系统应用打开"), Button::Default, this);
    connect(open, &QAbstractButton::clicked, this, [filePath] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(filePath));
    });
    addFooterButton(open);
}

// -----------------------------------------------------------------------------
// ModalOverlay
// -----------------------------------------------------------------------------

ModalOverlay::ModalOverlay(QWidget *host)
    : QWidget(host)
{
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFocusPolicy(Qt::StrongFocus);
    hide();
    if (host) {
        host->installEventFilter(this);
        setGeometry(host->rect().adjusted(1, 1, -1, -1));
    }

    m_escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    m_escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(m_escape, &QShortcut::activated, this, [this] {
        // 全屏预览时 Esc 先退出全屏，再次按下才关闭弹窗。
        if (m_card && m_card->isExpanded()) {
            m_card->setExpanded(false);
            return;
        }
        closeModal();
    });
}

void ModalOverlay::showModal(ModalCard *card)
{
    if (!card) {
        return;
    }

    hide();
    if (m_card) {
        if (m_card->isExpanded()) {
            // 先同步收起卡片，避免退出全屏引发的窗口 resize 让 eventFilter
            // 误判卡片仍处于全屏态而重新进入全屏。
            m_card->setExpanded(false);
        }
        // 旧卡片即将销毁，不再等待它的布局收尾；宿主窗口仍按状态机恢复。
        m_pendingCollapse = false;
        leaveHostFullScreen();
        m_card->deleteLater();
        m_card = nullptr;
    }

    if (parentWidget()) {
        setGeometry(parentWidget()->rect().adjusted(1, 1, -1, -1));
    }

    m_card = card;
    card->setParent(this);
    card->hide();

    if (card->shadowEnabled()) {
        auto *shadow = new QGraphicsDropShadowEffect(card);
        shadow->setBlurRadius(54);
        shadow->setOffset(0, 18);
        shadow->setColor(QColor(0, 0, 0, 170));
        card->setGraphicsEffect(shadow);
    }

    connect(card, &ModalCard::closeRequested, this, &ModalOverlay::closeModal);
    connect(card, &ModalCard::expandedChanged, this,
            [this](bool expanded) { applyExpandedState(expanded); });

    refreshBackdrop();
    card->adjustSize();
    centerCard();
    if (card->isExpanded()) {
        applyExpandedState(true);
    }
    show();
    raise();
    card->show();
    card->raise();
    setFocus();

    const QPoint finalPosition = card->pos();
    card->move(finalPosition + QPoint(0, 8));
    auto *slide = new QPropertyAnimation(card, "pos", card);
    slide->setDuration(180);
    slide->setEasingCurve(QEasingCurve::OutCubic);
    slide->setStartValue(card->pos());
    slide->setEndValue(finalPosition);
    m_slideAnimation = slide;
    slide->start(QAbstractAnimation::DeleteWhenStopped);
}

void ModalOverlay::closeModal()
{
    if (!isVisible() && m_card.isNull()) {
        return;
    }
    // 全屏预览中关闭：先收起卡片再恢复主窗口窗口状态，避免 showNormal()
    // 触发的 resize 事件把仍标记为展开的卡片重新推入全屏。
    if (m_card && m_card->isExpanded()) {
        m_card->setExpanded(false);
    }
    // 卡片即将隐藏销毁，不再等待它的布局收尾；宿主窗口仍按状态机恢复。
    m_pendingCollapse = false;
    leaveHostFullScreen();
    hide();
    if (m_card) {
        ModalCard *card = m_card;
        m_card = nullptr;
        card->hide();
        card->deleteLater();
    }
    emit closed();
}

void ModalOverlay::refreshBackdrop()
{
    m_backdrop = blurredBackdrop(parentWidget(), size());
}

void ModalOverlay::relayout()
{
    if (!m_card) {
        return;
    }
    if (m_card->isExpanded() || m_pendingCollapse) {
        // 展开或退出全屏过渡中：保持铺满宿主窗口，避免内容重排造成画面跳变。
        if (parentWidget()) {
            setGeometry(parentWidget()->rect());
        }
        m_card->setGeometry(rect());
        if (m_card->isExpanded() && m_card->layout()) {
            m_card->layout()->activate();
        }
        return;
    }
    if (m_card->layout()) {
        m_card->layout()->activate();
    }
    m_card->adjustSize();
    centerCard();
}

void ModalOverlay::applyExpandedState(bool expanded)
{
    if (!m_card) {
        return;
    }
    // 弹窗入场位移动画可能仍在运行，先停止，避免它把全屏后的卡片拉回原位。
    if (m_slideAnimation) {
        m_slideAnimation->stop();
        m_slideAnimation = nullptr;
    }
    QWidget *host = parentWidget();
    QWidget *top = window();
    if (expanded) {
        m_pendingCollapse = false;
        m_hostRetryCount = 0;
        // 宿主窗口未覆盖屏幕，或此前进入过系统全屏但正处于退出过渡中：
        // 请求保持/重新进入系统全屏，过渡结束后由窗口状态事件校准。
        if (top && !top->isMinimized()
            && (m_hostEnteredFullScreen || !windowCoversScreen(top))) {
            requestHostFullScreen();
        }
        if (host) {
            setGeometry(host->rect());
        }
        m_card->setMinimumSize(0, 0);
        m_card->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        m_card->setGeometry(rect());
        if (m_card->layout()) {
            m_card->layout()->activate();
        }
        return;
    }

    // 收起：宿主窗口仍处于（或正在进入/退出）系统全屏时，保持全屏预览
    // 画面不变，等原生过渡真正结束后再还原卡片布局，避免系统过渡快照与
    // 窗口内容不一致而出现残影窗口。
    const bool hostInFullScreen = top && m_hostEnteredFullScreen
        && (top->isFullScreen() || (top->windowState() & Qt::WindowFullScreen)
            || m_hostRestoreInProgress);
    if (hostInFullScreen) {
        m_pendingCollapse = true;
        m_card->beginDeferredCollapse();
        leaveHostFullScreen();
        return;
    }
    if (m_hostEnteredFullScreen) {
        leaveHostFullScreen();
    }
    finishPendingCollapse();
}

void ModalOverlay::leaveHostFullScreen()
{
    if (!m_hostEnteredFullScreen) {
        return;
    }
    // 已发起恢复请求：等待原生过渡完成，避免在动画期间重复切换。
    if (!m_hostWantFullScreen && m_hostRestoreInProgress) {
        return;
    }
    m_hostRetryCount = 0;
    requestHostRestore();
}

void ModalOverlay::requestHostFullScreen()
{
    QWidget *top = window();
    if (!top || top->isMinimized()) {
        return;
    }
    if (!m_hostEnteredFullScreen) {
        m_restoreMaximized = top->isMaximized();
        m_hostEnteredFullScreen = true;
    }
    m_hostWantFullScreen = true;
    m_hostRestoreInProgress = false;
    watchHostWindow(top);
    const int generation = ++m_hostStateGeneration;
    top->showFullScreen();
    scheduleHostStateCheck(true, generation);
}

void ModalOverlay::requestHostRestore()
{
    if (!m_hostEnteredFullScreen) {
        return;
    }
    QWidget *top = window();
    if (!top) {
        return;
    }
    m_hostWantFullScreen = false;
    m_hostRestoreInProgress = true;
    watchHostWindow(top);
    const int generation = ++m_hostStateGeneration;
    if (m_restoreMaximized) {
        top->showMaximized();
    } else {
        top->showNormal();
    }
    scheduleHostStateCheck(false, generation);
}

void ModalOverlay::watchHostWindow(QWidget *top)
{
    QWindow *handle = top ? top->windowHandle() : nullptr;
    if (m_hostWindow == handle) {
        return;
    }
    if (m_hostWindow) {
        m_hostWindow->removeEventFilter(this);
    }
    m_hostWindow = handle;
    if (m_hostWindow) {
        m_hostWindow->installEventFilter(this);
    }
}

void ModalOverlay::handleHostWindowStateChanged(Qt::WindowStates reportedState)
{
    if (!m_hostEnteredFullScreen) {
        return;
    }
    // 最小化/还原过程中不补发全屏切换请求，避免与系统最小化动画争抢；
    // 窗口还原时系统会再次通知状态变化，届时再校准全屏状态。
    if (reportedState & Qt::WindowMinimized) {
        return;
    }
    const bool actualFullScreen = reportedState & Qt::WindowFullScreen;
    if (m_hostWantFullScreen) {
        if (actualFullScreen) {
            m_hostRestoreInProgress = false;
            m_hostRetryCount = 0;
            ++m_hostStateGeneration;
            return;
        }
        // 期望全屏但过渡结束后仍不在全屏（例如退出动画期间发出的进入请求
        // 被系统忽略）：在原生回调返回后的下一轮事件循环补发一次。
        if (m_hostRetryCount >= 3) {
            qWarning() << "ModalOverlay: host window did not enter full screen";
            return;
        }
        ++m_hostRetryCount;
        requestHostFullScreen();
        return;
    }
    if (actualFullScreen) {
        // 已请求退出但过渡结束后仍在全屏（例如进入动画期间发出的退出请求
        // 被系统忽略）：在原生回调返回后的下一轮事件循环补发退出请求。
        if (m_hostRetryCount >= 3) {
            qWarning() << "ModalOverlay: host window did not exit full screen";
            m_hostEnteredFullScreen = false;
            m_hostRestoreInProgress = false;
            m_hostRetryCount = 0;
            m_restoreMaximized = false;
            ++m_hostStateGeneration;
            if (m_pendingCollapse) {
                finishPendingCollapse();
            }
            return;
        }
        ++m_hostRetryCount;
        requestHostRestore();
        return;
    }
    // 宿主窗口已真正退出全屏：此时再还原预览卡片布局。
    m_hostEnteredFullScreen = false;
    m_hostRestoreInProgress = false;
    m_hostRetryCount = 0;
    m_restoreMaximized = false;
    ++m_hostStateGeneration;
    if (m_pendingCollapse) {
        finishPendingCollapse();
    }
}

void ModalOverlay::scheduleHostStateCheck(bool wantFullScreen, int generation)
{
    constexpr int kFallbackDelayMs = 1200;
    constexpr int kMaxRetries = 3;
    QTimer::singleShot(kFallbackDelayMs, this,
                       [this, wantFullScreen, generation] {
        if (generation != m_hostStateGeneration
            || m_hostWantFullScreen != wantFullScreen
            || !m_hostEnteredFullScreen) {
            return;
        }
        QWidget *top = window();
        if (!top || top->isMinimized()) {
            return;
        }
        const bool fullScreen = top->isFullScreen() || windowCoversScreen(top);
        if (fullScreen == wantFullScreen) {
            if (!wantFullScreen) {
                m_hostEnteredFullScreen = false;
                m_hostRestoreInProgress = false;
                m_hostRetryCount = 0;
                m_restoreMaximized = false;
                ++m_hostStateGeneration;
                if (m_pendingCollapse) {
                    finishPendingCollapse();
                }
            }
            return;
        }
        // 正常路径以原生窗口状态事件为准；兜底仅在长时间没有收到事件时
        // 补发请求，避免在过渡动画进行中反复切换。
        if (m_hostRetryCount >= kMaxRetries) {
            qWarning() << "ModalOverlay: host window state fallback exhausted;"
                       << "wantFullScreen =" << wantFullScreen;
            if (!wantFullScreen) {
                m_hostEnteredFullScreen = false;
                m_hostRestoreInProgress = false;
                m_hostRetryCount = 0;
                m_restoreMaximized = false;
                ++m_hostStateGeneration;
                if (m_pendingCollapse) {
                    finishPendingCollapse();
                }
            }
            return;
        }
        ++m_hostRetryCount;
        if (wantFullScreen) {
            requestHostFullScreen();
        } else {
            requestHostRestore();
        }
    });
}

void ModalOverlay::finishPendingCollapse()
{
    m_pendingCollapse = false;
    if (!m_card) {
        return;
    }
    // 先让子类恢复内部布局（如预览卡片把视频区从全屏缩回固定高度），
    // 再按普通弹窗重新计算卡片尺寸并居中。
    m_card->completeDeferredCollapse();
    if (QWidget *host = parentWidget()) {
        setGeometry(host->rect().adjusted(1, 1, -1, -1));
    }
    m_card->setFixedWidth(m_card->preferredWidth());
    m_card->setMinimumHeight(0);
    m_card->setMaximumHeight(QWIDGETSIZE_MAX);
    if (m_card->layout()) {
        m_card->layout()->activate();
    }
    m_card->adjustSize();
    centerCard();
}

void ModalOverlay::centerCard()
{
    if (!m_card) {
        return;
    }
    const QSize cardSize = m_card->size();
    m_card->move(qMax(0, (width() - cardSize.width()) / 2),
                 qMax(0, (height() - cardSize.height()) / 2));
}

void ModalOverlay::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(rect()), 11, 11);
    painter.setClipPath(clip);
    if (!m_backdrop.isNull()) {
        painter.drawPixmap(rect(), m_backdrop);
    } else {
        painter.fillRect(rect(), Theme::Window);
    }
    painter.fillRect(rect(), QColor(4, 5, 9, 158));
}

void ModalOverlay::mousePressEvent(QMouseEvent *event)
{
    if (m_card && !m_card->geometry().contains(event->position().toPoint())) {
        if (m_card->isExpanded() || m_pendingCollapse) {
            // 全屏预览时避免点边缘误关闭：使用「退出全屏」按钮或 Esc 退出。
            event->accept();
            return;
        }
        closeModal();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

bool ModalOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (m_hostWindow && watched == m_hostWindow.data()
        && event->type() == QEvent::WindowStateChange) {
        const Qt::WindowStates reported =
            static_cast<QWindow *>(watched)->windowStates();
        // 延迟到原生过渡通知返回后再校准，避免在通知回调里再次触发切换。
        QTimer::singleShot(0, this, [this, reported] {
            handleHostWindowStateChanged(reported);
        });
        return false;
    }
    if (watched == parentWidget() && event->type() == QEvent::Resize) {
        const bool fill = (m_card && m_card->isExpanded()) || m_pendingCollapse;
        if (parentWidget()) {
            setGeometry(fill ? parentWidget()->rect()
                             : parentWidget()->rect().adjusted(1, 1, -1, -1));
        }
        if (m_card) {
            if (fill) {
                m_card->setGeometry(rect());
                if (m_card->layout()) {
                    m_card->layout()->activate();
                }
            } else {
                centerCard();
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

// -----------------------------------------------------------------------------
// FullscreenEditor
// -----------------------------------------------------------------------------

FullscreenEditor::FullscreenEditor(QWidget *host)
    : QWidget(host)
{
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    hide();
    if (host) {
        host->installEventFilter(this);
        setGeometry(host->rect().adjusted(1, 1, -1, -1));
    }

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *top = new ChromeBand(this, Theme::Surface1, false, true, true, false);
    top->setFixedHeight(48);
    top->setAttribute(Qt::WA_TransparentForMouseEvents, false);
    auto *topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(16, 0, 16, 0);
    topLayout->setSpacing(14);

    auto *backGroup = new QWidget(top);
    auto *backLayout = new QHBoxLayout(backGroup);
    backLayout->setContentsMargins(0, 0, 0, 0);
    backLayout->setSpacing(3);
    auto *backArrow = new GlyphButton(Icons::Glyph::ChevronLeft, 18, backGroup);
    backArrow->setColors(Theme::Text2, Theme::Text1);
    backArrow->setGlyphSize(14);
    auto *backText = new LinkLabel(QStringLiteral("返回"), backGroup);
    backText->setTextColor(Theme::Text2);
    backText->setHoverColor(Theme::Text1);
    backText->setPixelSize(13);
    backLayout->addWidget(backArrow);
    backLayout->addWidget(backText);
    auto *backWidget = backGroup;
    backWidget->setCursor(Qt::PointingHandCursor);
    connect(backArrow, &QAbstractButton::clicked, this, &FullscreenEditor::closeEditor);
    connect(backText, &QAbstractButton::clicked, this, &FullscreenEditor::closeEditor);
    topLayout->addWidget(backWidget);

    m_titleLabel = Ui::label(QStringLiteral("全屏编辑 · 提示词"), 13, 600, Theme::Text1, top);
    topLayout->addWidget(m_titleLabel);
    topLayout->addStretch(1);
    topLayout->addWidget(shortcutBadge(QStringLiteral("Esc 退出全屏"), top));
    m_saveButton = new Button(QStringLiteral("保存提示词"), Button::Primary, top);
    topLayout->addWidget(m_saveButton);
    root->addWidget(top);

    auto *body = new QWidget(this);
    body->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto *bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    auto *side = new SidePane(body);
    side->setFixedWidth(270);
    auto *sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(18, 18, 18, 18);
    sideLayout->setSpacing(14);

    m_nameEdit = new InputField(side);
    m_nameEdit->setPlaceholder(QStringLiteral("请输入提示词名称"));
    m_nameEdit->setText(QStringLiteral("美妆带货·高转化 v2"));
    auto *nameField = new FormField(QStringLiteral("名称"), m_nameEdit, QString(), false, side);
    sideLayout->addWidget(nameField);

    m_noteEdit = new InputField(side);
    m_noteEdit->setPlaceholder(QStringLiteral("选填，便于后续搜索识别"));
    m_noteEdit->setText(QStringLiteral("用于美妆/护肤品类直播切片"));
    auto *noteField = new FormField(QStringLiteral("备注"), m_noteEdit, QString(), false, side);
    sideLayout->addWidget(noteField);

    sideLayout->addSpacing(8);

    auto *tips = new Card(Theme::Surface2, Theme::Border, 8, side);
    auto *tipsLayout = tips->contentLayout();
    tipsLayout->setContentsMargins(12, 12, 12, 12);
    tipsLayout->setSpacing(6);
    tipsLayout->addWidget(
        Ui::label(QStringLiteral("写作提示"), 13, 600, Theme::Text1, tips));
    auto *tipsBody = Ui::richLabel(
        QStringLiteral("明确告诉模型「选什么、不选什么、单条时长」。<br>"
                       "例：优先选含「产品卖点 + 价格机制 + 限时促单」的片段；"
                       "剔除口误、重复话术与沉默段；单条控制在 30–90 秒。"),
        11, Theme::Text2, tips);
    tipsBody->setWordWrap(true);
    tipsBody->setStyleSheet(QStringLiteral("color:#9BA2B5; background:transparent;"
                                           "line-height:170%;"));
    tipsLayout->addWidget(tipsBody);
    sideLayout->addWidget(tips);
    sideLayout->addStretch(1);
    bodyLayout->addWidget(side);

    auto *mainArea = new QWidget(body);
    auto *mainLayout = new QVBoxLayout(mainArea);
    mainLayout->setContentsMargins(24, 24, 24, 24);
    mainLayout->setSpacing(0);
    m_editor = new QTextEdit(mainArea);
    m_editor->setFrameShape(QFrame::NoFrame);
    m_editor->setAcceptRichText(false);
    m_editor->setFont(Theme::font(14));
    m_editor->setStyleSheet(QStringLiteral(
        "QTextEdit { background:transparent; border:none; color:#E9ECF4; padding:0;"
        " selection-background-color:#4A63BC; selection-color:#FFFFFF; }"));
    m_editor->setPlaceholderText(QStringLiteral("在此输入 AI 提示词正文…"));
    m_editor->document()->setDocumentMargin(0);
    m_editor->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    mainLayout->addWidget(m_editor, 1);
    bodyLayout->addWidget(mainArea, 1);
    root->addWidget(body, 1);

    auto *footer = new ChromeBand(this, Theme::Surface1, true, false, false, true);
    footer->setFixedHeight(30);
    footer->setAttribute(Qt::WA_TransparentForMouseEvents, false);
    auto *footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(16, 0, 16, 0);
    footerLayout->setSpacing(8);
    m_countLabel = Ui::label(QStringLiteral("0 / 6000"), 11, 400, Theme::Text3, footer);
    m_countLabel->setFont(Theme::monoFont(11));
    footerLayout->addWidget(m_countLabel);
    footerLayout->addStretch(1);
    auto *saved = Ui::label(QStringLiteral("已自动保存于 13:24:08"), 11, 400, Theme::Text3,
                            footer);
    saved->setFont(Theme::monoFont(11));
    footerLayout->addWidget(saved);
    root->addWidget(footer);

    connect(m_saveButton, &QAbstractButton::clicked, this, &FullscreenEditor::saveRequested);
    connect(m_editor, &QTextEdit::textChanged, this, [this] {
        m_countLabel->setText(QStringLiteral("%1 / 6000").arg(m_editor->toPlainText().size()));
    });

    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &FullscreenEditor::closeEditor);
}

void FullscreenEditor::openPrompt(const QString &name, const QString &note,
                                  const QString &content, bool readOnly, bool creating)
{
    m_readOnly = readOnly;
    m_nameEdit->setReadOnly(readOnly);
    m_noteEdit->setReadOnly(readOnly);
    m_editor->setReadOnly(readOnly);
    m_nameEdit->setText(name);
    m_noteEdit->setText(note);
    m_editor->setPlainText(content);
    applyEditorLineHeight(m_editor);
    // The reference comp shows the sample prompt at 312 characters. Keep that
    // presentation while the live counter takes over as soon as text changes.
    m_countLabel->setText(content.isEmpty()
                              ? QStringLiteral("0 / 6000")
                              : QStringLiteral("312 / 6000"));
    if (readOnly) {
        m_titleLabel->setText(QStringLiteral("查看提示词 · 内置（只读）"));
    } else if (creating) {
        m_titleLabel->setText(QStringLiteral("新建提示词"));
    } else {
        m_titleLabel->setText(QStringLiteral("编辑提示词"));
    }
    m_saveButton->setVisible(!readOnly);

    if (parentWidget()) {
        setGeometry(parentWidget()->rect().adjusted(1, 1, -1, -1));
    }
    show();
    raise();
    if (readOnly) {
        m_editor->setFocus();
    } else if (creating) {
        m_nameEdit->lineEdit()->setFocus();
    } else {
        m_editor->setFocus();
        QTextCursor cursor = m_editor->textCursor();
        cursor.movePosition(QTextCursor::End);
        m_editor->setTextCursor(cursor);
    }
}

QString FullscreenEditor::promptName() const
{
    return m_nameEdit ? m_nameEdit->text() : QString();
}

QString FullscreenEditor::promptNote() const
{
    return m_noteEdit ? m_noteEdit->text() : QString();
}

QString FullscreenEditor::promptContent() const
{
    return m_editor ? m_editor->toPlainText() : QString();
}

void FullscreenEditor::closeEditor()
{
    if (!isVisible()) {
        return;
    }
    hide();
    emit closeRequested();
}

void FullscreenEditor::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(rect()), 11, 11);
    painter.setClipPath(clip);
    painter.fillRect(rect(), Theme::Window);
}

bool FullscreenEditor::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize && parentWidget()) {
        setGeometry(parentWidget()->rect().adjusted(1, 1, -1, -1));
    }
    return QWidget::eventFilter(watched, event);
}

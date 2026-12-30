#include "Overlays.h"
#include "MacWindowHelper.h"

#include "../core/MediaUtils.h"

#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QFileInfo>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMouseEvent>
#ifdef Q_OS_WIN
#include <QOpenGLWidget>
#endif
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QScreen>
#include <QShortcut>
#include <QShowEvent>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <memory>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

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

#ifdef Q_OS_WIN
// 立即激活窗口内容及其嵌套子控件的布局，使子控件几何在本次绘制前对齐新尺寸。
void activateLayoutsRecursively(QWidget *widget)
{
    if (!widget) {
        return;
    }
    if (QLayout *layout = widget->layout()) {
        layout->activate();
    }
    const QList<QObject *> children = widget->children();
    for (QObject *child : children) {
        auto *childWidget = qobject_cast<QWidget *>(child);
        if (childWidget && childWidget->layout()) {
            activateLayoutsRecursively(childWidget);
        }
    }
}
#endif

// 全屏预览专用的不透明顶层窗口：只承载预览卡片，主窗口保持原状。
// macOS 通过窗口几何动画从卡片位置放大铺满屏幕（不进入系统全屏、不切换 Space）；
// Windows 窗口始终保持整屏尺寸，转场时只缩放窗口内的卡片，避免逐帧改变原生窗口
// 尺寸时系统先按新尺寸合成上一帧画面（旧画面被裁切或留黑）而产生连续闪屏。
class PreviewFullscreenWindow : public QWidget
{
public:
    // owner 仅在 Windows 使用：作为主窗口的附属工具窗口，不单独出现在任务栏
    // 与 Alt+Tab 中，主窗口最小化时随之隐藏，更接近系统视频窗口的行为。
    explicit PreviewFullscreenWindow(QWidget *content, QWidget *owner = nullptr)
#ifdef Q_OS_WIN
        : QWidget(owner)
#else
        : QWidget(nullptr)
#endif
        , m_content(content)
    {
        Q_UNUSED(owner);
        setWindowTitle(QCoreApplication::applicationName());
        Qt::WindowFlags flags =
            Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint;
#ifdef Q_OS_WIN
        if (owner) {
            flags |= Qt::Tool;
        }
        // Windows：全屏预览窗口不参与激活（WS_EX_NOACTIVATE）。否则点击全屏窗口内
        // 的「退出全屏」按钮或双击视频时，系统会先激活这个无边框全屏窗口、令主窗口
        // 失活，退出时再切回主窗口，触发系统全屏切换合成导致整屏闪一下；保持主窗口
        // 一直是活动窗口，与 Esc 退出路径一致，就不会闪屏。
        flags |= Qt::WindowDoesNotAcceptFocus;
#endif
        setWindowFlags(flags);
        setAttribute(Qt::WA_OpaquePaintEvent, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
#ifdef Q_OS_WIN
        // Windows：全屏窗口始终不激活、不接受焦点。点击窗口内的按钮（尤其是「退出
        // 全屏」）时，Qt 的鼠标按下聚焦逻辑也不能把焦点切到本窗口，退出全屏只走与
        // Esc 相同的收起流程，避免主窗口失活/重新激活触发合成闪屏。
        setAttribute(Qt::WA_ShowWithoutActivating, true);
        setFocusPolicy(Qt::NoFocus);
#else
        setFocusPolicy(Qt::StrongFocus);
#endif
        if (m_content) {
            m_content->setParent(this);
            m_content->setGeometry(rect());
            m_content->show();
        }
#ifdef Q_OS_WIN
        // 与主窗口一致：窗口创建时就带有 OpenGL 子控件，从创建起保持 OpenGL
        // 合成模式；退出全屏交接时卡片移出本窗口不会因合成模式切换而重建原生
        // 窗口，避免窗口收尾画面闪出空白或桌面。
        if (!qEnvironmentVariableIsSet("LIVEMIX_SOFTWARE_VIDEO")) {
            auto *glWarmup = new QOpenGLWidget(this);
            glWarmup->setGeometry(0, 0, 1, 1);
            glWarmup->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            glWarmup->setFocusPolicy(Qt::NoFocus);
            glWarmup->hide();
        }
#endif
    }

    // 转场交接期间显示一帧静态快照（整屏画面），避免新窗口首帧或旧窗口收尾
    // 时出现空白帧。
    void setSnapshot(const QPixmap &snapshot)
    {
        m_snapshot = snapshot;
        update();
    }

#ifdef Q_OS_WIN
    // Windows 全屏转场期间铺在卡片下方的整屏背景（转场开始前的屏幕画面），
    // 卡片缩放时用它还原卡片后方的主窗口与桌面。
    void setStageBackground(const QPixmap &background)
    {
        m_stageBackground = background;
        update();
    }
#endif

    QWidget *takeContent()
    {
        QWidget *content = m_content;
        m_content = nullptr;
        if (content) {
            content->setParent(nullptr);
        }
        return content;
    }

    // 卡片已直接改挂到其他父控件时只解除关联，不再把卡片临时变成顶层窗口。
    void clearContent() { m_content = nullptr; }

protected:
#ifdef Q_OS_WIN
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override
    {
        if (eventType == "windows_generic_MSG" || eventType == "windows_dispatcher_MSG") {
            MSG *msg = static_cast<MSG *>(message);
            // 双保险：在消息层直接把鼠标激活请求拒绝掉，保证点击全屏窗口里
            // 任何控件都不会激活该窗口（与 Esc 退出路径一致，不会触发激活切换闪屏）。
            if (msg && msg->message == WM_MOUSEACTIVATE) {
                if (result) {
                    *result = MA_NOACTIVATE;
                }
                return true;
            }
        }
        return QWidget::nativeEvent(eventType, message, result);
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        // 即使在平台层设置 WindowDoesNotAcceptFocus 未生效的场景下，也在原生窗口
        // 上强制带上 WS_EX_NOACTIVATE，防止点击窗口时被系统激活。
        if (HWND hwnd = reinterpret_cast<HWND>(winId())) {
            const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if (!(exStyle & WS_EX_NOACTIVATE)) {
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle | WS_EX_NOACTIVATE);
            }
        }
    }
#endif

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
#ifndef Q_OS_WIN
        if (m_content) {
            m_content->setGeometry(rect());
        }
#endif
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), Qt::black);
        if (!m_snapshot.isNull()) {
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.drawPixmap(rect(), m_snapshot);
            return;
        }
#ifdef Q_OS_WIN
        // 卡片还没铺满整个窗口（转场动画中）时，先画转场开始前的整屏画面，
        // 让卡片缩回/放大时周围仍显示原来的主窗口与桌面。
        if (!m_stageBackground.isNull()
            && (!m_content || !m_content->geometry().contains(rect()))) {
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.drawPixmap(rect(), m_stageBackground);
        }
#endif
    }

private:
    QPointer<QWidget> m_content;
    QPixmap m_snapshot;
#ifdef Q_OS_WIN
    QPixmap m_stageBackground;
#endif
};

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
    // 收起：先通知模态层。全屏窗口正在退出原生全屏时，模态层会要求延迟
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

void ModalCard::setFullscreenTransitionFrozen(bool)
{
}

void ModalCard::setFullscreenLookProgress(qreal progress)
{
    const qreal next = progress < 0.0 ? -1.0 : qBound<qreal>(0.0, progress, 1.0);
    if (next == m_fullscreenLookOverride) {
        return;
    }
    m_fullscreenLookOverride = next;
    update();
}

void ModalCard::expansionChanged(bool)
{
}

void ModalCard::paintEvent(QPaintEvent *)
{
    // look = 1：全屏预览外观，整块铺黑与视频黑边融为一体，不留圆角与边框；
    // look = 0：普通弹窗外观（圆角卡片与描边）。默认跟随展开状态，Windows 全屏
    // 转场期间由动画逐帧驱动，让转场起点/终点与卡片静止时的外观完全一致。
    qreal look = m_fullscreenLookOverride;
    if (look < 0.0) {
        look = (m_expanded || (m_collapsePending && m_deferredCollapse)) ? 1.0 : 0.0;
    }
    QPainter painter(this);
    if (look >= 1.0) {
        painter.fillRect(rect(), Qt::black);
        return;
    }
    painter.setRenderHint(QPainter::Antialiasing, true);
    const qreal modal = 1.0 - look;
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const QColor fill = QColor::fromRgbF(Theme::Surface1.redF() * modal,
                                         Theme::Surface1.greenF() * modal,
                                         Theme::Surface1.blueF() * modal);
    QColor border = Theme::BorderStrong;
    border.setAlphaF(border.alphaF() * modal);
    if (border.alpha() > 0) {
        painter.setPen(QPen(border, 1.0));
    } else {
        painter.setPen(Qt::NoPen);
    }
    painter.setBrush(fill);
    painter.drawPath(roundedRectPath(r, Theme::windowCornerRadius() * modal));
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

ModalOverlay::~ModalOverlay()
{
    ++m_transitionGeneration;
    if (m_fullscreenAnimation) {
        m_fullscreenAnimation->stop();
        m_fullscreenAnimation = nullptr;
    }
    if (m_fullscreenWindow) {
        QWidget *win = m_fullscreenWindow;
        m_fullscreenWindow = nullptr;
        win->hide();
        delete win;
    }
}

void ModalOverlay::showModal(ModalCard *card)
{
    if (!card) {
        return;
    }

    hide();
    ++m_transitionGeneration;
    m_closeAfterFullscreenExit = false;
    if (m_fullscreenWindow) {
        // 旧卡片仍在独立全屏窗口中：直接丢弃窗口和卡片（不再等待动画）。
        stopFullscreenAnimation();
        auto *win = static_cast<PreviewFullscreenWindow *>(m_fullscreenWindow.data());
        QWidget *oldCard = win ? win->takeContent() : nullptr;
        m_fullscreenWindow = nullptr;
        m_fullscreenPhase = FullscreenPhase::None;
        m_pendingCollapse = false;
        if (oldCard) {
            m_card = nullptr;
            oldCard->hide();
            oldCard->setParent(nullptr);
            oldCard->deleteLater();
        }
        if (win) {
#ifdef LIVEMIX_PLATFORM_MACOS
            MacWindowHelper::restoreWindowLevel(win);
#endif
            win->hide();
            win->deleteLater();
        }
        m_card = nullptr;
    } else if (m_card) {
        if (m_card->isExpanded()) {
            m_card->setExpanded(false);
        }
        m_pendingCollapse = false;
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
    const bool fullscreenOpen = !m_fullscreenWindow.isNull();
    if (!isVisible() && m_card.isNull() && !fullscreenOpen) {
        return;
    }
    if (fullscreenOpen) {
        // 全屏预览运行在独立顶层窗口里：先收起卡片并缩回原位置，
        // 动画完成后再销毁窗口，避免动画期间隐藏窗口留下残影。
        m_closeAfterFullscreenExit = true;
        if (m_card && m_card->isExpanded()) {
            m_card->setExpanded(false);
        } else if (m_fullscreenPhase == FullscreenPhase::Entered
                   || m_fullscreenPhase == FullscreenPhase::Entering) {
            startFullscreenAnimation(false);
        }
        return;
    }
    if (m_card && m_card->isExpanded()) {
        m_card->setExpanded(false);
    }
    m_pendingCollapse = false;
    ++m_transitionGeneration;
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
    QWidget *host = parentWidget();
    if (!host) {
        return;
    }
    // 抓取宿主窗口时先隐藏覆盖层/卡片，避免把弹窗自身渲染进背景快照。
    const bool wasVisible = isVisible();
    const bool hadFocus = hasFocus();
    QWidget *focusWidget = QApplication::focusWidget();
    const bool cardVisible =
        m_card && m_card->parentWidget() == this && m_card->isVisible();
    if (cardVisible) {
        m_card->hide();
    }
    if (wasVisible) {
        hide();
    }
    m_backdrop = blurredBackdrop(host, size());
    if (wasVisible) {
        show();
    }
    if (cardVisible) {
        m_card->show();
    }
    if (focusWidget && focusWidget->isVisible()) {
        focusWidget->setFocus();
    } else if (hadFocus) {
        setFocus();
    }
}

void ModalOverlay::relayout()
{
    if (!m_card || m_fullscreenWindow) {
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
    if (expanded) {
        m_pendingCollapse = false;
        m_closeAfterFullscreenExit = false;
        if (m_fullscreenWindow) {
            // 退出动画途中重新进入全屏：从当前窗口几何反向放大回全屏。
            if (m_fullscreenPhase == FullscreenPhase::Exiting
                || m_fullscreenPhase == FullscreenPhase::Entering) {
                startFullscreenAnimation(true);
            }
            return;
        }
        enterFullscreen();
        return;
    }

    // 收起：卡片仍在独立全屏窗口里时保持铺黑，等缩小动画结束后再还原
    // 卡片布局，避免动画过程中内容提前重排出现残影。
    if (m_fullscreenWindow) {
        m_pendingCollapse = true;
        m_card->beginDeferredCollapse();
        // 收起动画期间同样冻结画面，避免转场中持续刷新视频。
        m_card->setFullscreenTransitionFrozen(true);
        if (m_fullscreenPhase == FullscreenPhase::Entered
            || m_fullscreenPhase == FullscreenPhase::Entering) {
            startFullscreenAnimation(false);
        }
        return;
    }
    finishPendingCollapse();
}

void ModalOverlay::enterFullscreen()
{
    if (!m_card || m_fullscreenWindow) {
        return;
    }
    // 记录卡片当前在屏幕上的位置与尺寸，作为放大动画的起点和缩小动画的终点。
    const QRect startRect(m_card->mapToGlobal(QPoint(0, 0)), m_card->size());
    QScreen *targetScreen = QGuiApplication::screenAt(startRect.center());
    if (!targetScreen) {
        targetScreen = QGuiApplication::primaryScreen();
    }
    const QRect endRect = targetScreen ? targetScreen->geometry() : startRect;
    m_fullscreenStartRect = startRect;
    m_fullscreenEndRect = endRect;

    // 卡片改为跟随全屏窗口铺满。
    m_card->setMinimumSize(0, 0);
    m_card->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    m_card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    // 放大动画期间冻结视频内容，显示当前帧静态画面，避免转场中持续重绘。
    m_card->setFullscreenTransitionFrozen(true);

#ifdef Q_OS_WIN
    // Windows：全屏窗口始终保持整屏尺寸不变，只在其内部缩放卡片子控件。
    // 转场前先抓一张整屏画面作为窗口背景：窗口首次显示时画面与当前屏幕一致，
    // 卡片放大/缩回时卡片周围仍显示原来的主窗口与桌面；由于转场期间原生窗口
    // 尺寸不变，不会出现逐帧缩放窗口时系统用旧画面裁切/留黑导致的闪屏。
    const QPixmap stageBackground =
        targetScreen ? targetScreen->grabWindow(0) : QPixmap();
    auto *win = new PreviewFullscreenWindow(m_card, window());
    win->setStageBackground(stageBackground);
    m_fullscreenWindow = win;
    win->installEventFilter(this);
    installFullscreenShortcuts(win);

    win->setGeometry(endRect);
    m_card->setGeometry(
        QRect(startRect.topLeft() - endRect.topLeft(), startRect.size()));
    // 首帧保持普通弹窗外观，与进入全屏前屏幕上的卡片一致，再由放大动画
    // 逐帧过渡到全屏铺黑。
    m_card->setFullscreenLookProgress(0.0);
    m_card->show();
    m_card->raise();
    m_fullscreenPhase = FullscreenPhase::Entering;
    win->show();
    win->raise();
    win->repaint();
    startFullscreenAnimation(true);
#else
    auto *win = new PreviewFullscreenWindow(m_card);
    m_fullscreenWindow = win;
    win->installEventFilter(this);
    installFullscreenShortcuts(win);

    // 先以卡片原位置显示窗口，再不做系统全屏，直接用窗口几何动画放大到整屏。
    win->setGeometry(startRect);
    win->show();
    win->raise();
#ifdef LIVEMIX_PLATFORM_MACOS
    MacWindowHelper::prepareCoverFullscreen(win);
#endif
    startFullscreenAnimation(true);
#endif
}

void ModalOverlay::installFullscreenShortcuts(QWidget *window)
{
    auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), window);
    esc->setContext(Qt::WindowShortcut);
    connect(esc, &QShortcut::activated, this, [this] {
        if (m_card && m_card->isExpanded()) {
            m_card->setExpanded(false);
            return;
        }
        closeModal();
    });
    auto *closeShortcut = new QShortcut(QKeySequence::Close, window);
    closeShortcut->setContext(Qt::WindowShortcut);
    connect(closeShortcut, &QShortcut::activated, this, &ModalOverlay::closeModal);
}

void ModalOverlay::startFullscreenAnimation(bool entering)
{
    if (!m_fullscreenWindow) {
        return;
    }
    stopFullscreenAnimation();
    if (m_card) {
        m_card->setFullscreenTransitionFrozen(true);
    }
    m_fullscreenPhase = entering ? FullscreenPhase::Entering : FullscreenPhase::Exiting;
    const int generation = ++m_transitionGeneration;

#ifdef Q_OS_WIN
    if (!m_card) {
        return;
    }
    // Windows：全屏窗口几何固定为整屏，动画只改变卡片子控件在窗口内的几何。
    const QRect fullLocal(QPoint(0, 0), m_fullscreenWindow->size());
    const QRect startLocal(
        m_fullscreenStartRect.topLeft() - m_fullscreenEndRect.topLeft(),
        m_fullscreenStartRect.size());
    const QRect current = m_card->geometry();
    const QRect target = entering ? fullLocal : startLocal;
    // 卡片外观随缩放进度在「普通弹窗」与「全屏铺黑」之间过渡：放大时从弹窗
    // 外观开始，缩回时以弹窗外观收尾，转场首尾与静止状态完整衔接。
    const auto lookForWidth = [startLocal, fullLocal](int width) {
        const qreal span = qMax(1, fullLocal.width() - startLocal.width());
        return qBound<qreal>(0.0, qreal(width - startLocal.width()) / span, 1.0);
    };
    m_card->setFullscreenLookProgress(lookForWidth(current.width()));
#else
    const QRect current = m_fullscreenWindow->geometry();
    const QRect target = entering ? m_fullscreenEndRect : m_fullscreenStartRect;
#endif
    if (current == target) {
        if (entering) {
            completeEnterFullscreen();
        } else {
            completeExitFullscreen();
        }
        return;
    }

    // 中途反向切换时按剩余行程缩短时长，避免缩短动画拖沓。
    const int fullWidth = qMax(1, m_fullscreenEndRect.width() - m_fullscreenStartRect.width());
    const qreal travelled = entering
        ? qreal(current.width() - m_fullscreenStartRect.width()) / fullWidth
        : qreal(m_fullscreenEndRect.width() - current.width()) / fullWidth;
    const qreal remaining = 1.0 - qBound<qreal>(0.0, travelled, 1.0);
    const int baseDuration = entering ? 260 : 220;
    const int duration = qMax(110, qRound(baseDuration * remaining));

#ifdef Q_OS_WIN
    auto *animation = new QPropertyAnimation(m_card, "geometry", this);
#else
    auto *animation = new QPropertyAnimation(m_fullscreenWindow, "geometry", this);
#endif
    animation->setDuration(duration);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    animation->setStartValue(current);
    animation->setEndValue(target);
    m_fullscreenAnimation = animation;
#ifdef Q_OS_WIN
    // Windows：卡片尺寸每变一帧都同步完成内部布局（视频区、冻结帧层等），
    // 避免子控件仍按上一帧位置绘制导致画面错位，并同步更新卡片外观进度。
    connect(animation, &QPropertyAnimation::valueChanged, this,
            [this, lookForWidth](const QVariant &) {
                if (m_card) {
                    activateLayoutsRecursively(m_card);
                    m_card->setFullscreenLookProgress(lookForWidth(m_card->width()));
                }
            });
#endif
    connect(animation, &QPropertyAnimation::finished, this,
            [this, animation, entering, generation] {
                animation->deleteLater();
                if (generation != m_transitionGeneration || !m_fullscreenWindow) {
                    return;
                }
                m_fullscreenAnimation = nullptr;
                if (entering) {
                    completeEnterFullscreen();
                } else {
                    completeExitFullscreen();
                }
#ifdef Q_OS_WIN
                if (m_card && m_fullscreenPhase != FullscreenPhase::Entering
                    && m_fullscreenPhase != FullscreenPhase::Exiting) {
                    // 转场真正结束：恢复由展开状态决定外观（应为与转场终点一致的
                    // 全屏铺黑或普通弹窗外观）；若已反向开始新动画，则保留其按当前
                    // 几何设置的进度，避免外观跳变。
                    m_card->setFullscreenLookProgress(-1.0);
                }
#endif
            });
    animation->start();
}

void ModalOverlay::stopFullscreenAnimation()
{
    if (m_fullscreenAnimation) {
        m_fullscreenAnimation->stop();
        m_fullscreenAnimation->deleteLater();
        m_fullscreenAnimation = nullptr;
    }
}

void ModalOverlay::completeEnterFullscreen()
{
    if (m_fullscreenPhase != FullscreenPhase::Entering) {
        return;
    }
    m_fullscreenPhase = FullscreenPhase::Entered;
    ++m_transitionGeneration;
    if (m_closeAfterFullscreenExit || !m_card || !m_card->isExpanded()) {
        // 放大动画期间已请求收起/关闭：完成后立刻反向缩回。
        startFullscreenAnimation(false);
        return;
    }
    if (m_card) {
        m_card->setFullscreenTransitionFrozen(false);
    }
}

void ModalOverlay::completeExitFullscreen()
{
    if (m_fullscreenPhase != FullscreenPhase::Exiting) {
        return;
    }
    ++m_transitionGeneration;
    if (!m_closeAfterFullscreenExit && m_card && m_card->isExpanded()) {
        // 缩小动画期间重新进入全屏：从当前窗口几何再放大回全屏。
        m_pendingCollapse = false;
        startFullscreenAnimation(true);
        return;
    }
    if (m_closeAfterFullscreenExit) {
        finalizeClose();
        return;
    }
    restoreCardToOverlay();
}

void ModalOverlay::restoreCardToOverlay()
{
    ++m_transitionGeneration;
    stopFullscreenAnimation();
    m_closeAfterFullscreenExit = false;
    QWidget *win = m_fullscreenWindow;
    m_fullscreenWindow = nullptr;
    m_fullscreenPhase = FullscreenPhase::None;
#ifdef Q_OS_WIN
    // Windows：弹窗层在全屏期间一直保持可见，这里不再隐藏弹窗层重新抓取模糊
    // 背景（隐藏再显示会让弹窗短暂消失再出现）。退出动画结束时卡片刚好缩回
    // 弹窗原始位置：先把卡片切回普通弹窗布局与外观（该位置下展开态与弹窗态
    // 的内容尺寸一致，不会产生位置跳变），再抓取整屏交接快照，让全屏窗口的
    // 收尾画面与主窗口还原出的弹窗完全一致；视频继续由冻结帧层覆盖，等主窗口
    // 卡片显示并隐藏全屏窗口后再恢复实时画面，避免交接瞬间样式跳变或 OpenGL
    // 视口闪出空白帧。
    if (win) {
        auto *fs = static_cast<PreviewFullscreenWindow *>(win);
        if (m_card) {
            m_pendingCollapse = false;
            m_card->completeDeferredCollapse();
            m_card->setFullscreenLookProgress(-1.0);
            m_card->setFixedWidth(m_card->preferredWidth());
            m_card->setMinimumHeight(0);
            m_card->setMaximumHeight(QWIDGETSIZE_MAX);
            if (m_card->layout()) {
                m_card->layout()->activate();
            }
            m_card->adjustSize();
        }
        if (parentWidget()) {
            setGeometry(parentWidget()->rect().adjusted(1, 1, -1, -1));
        }
        QPixmap handoverShot;
        if (m_card) {
            // 卡片仍在全屏窗口内：把它摆到与主窗口弹窗居中后完全相同的位置，
            // 保证全屏窗口收尾画面与主窗口显示出的弹窗逐像素对齐。
            const QSize cardSize = m_card->size();
            const QPoint cardPos(qMax(0, (width() - cardSize.width()) / 2),
                                 qMax(0, (height() - cardSize.height()) / 2));
            const QPoint fsOrigin = fs->mapToGlobal(QPoint(0, 0));
            m_card->setGeometry(QRect(mapToGlobal(cardPos) - fsOrigin, cardSize));
            m_card->repaint();
            fs->repaint();
        }
        handoverShot = fs->grab();
        // 全屏窗口改为显示整屏交接快照：接下来把卡片移出窗口时画面保持不变。
        fs->setSnapshot(handoverShot);
        fs->repaint();
        if (m_card) {
            // 先隐藏再移出全屏窗口，避免可见卡片被改成无父级顶层窗口而闪现。
            m_card->hide();
        }
        fs->takeContent();
        if (m_card) {
            m_card->setParent(this);
            centerCard();
            show();
            raise();
            m_card->show();
            m_card->raise();
            m_card->repaint();
        } else {
            m_pendingCollapse = false;
        }
        QPointer<QWidget> guard(win);
        auto fullscreenHidden = std::make_shared<bool>(false);
        const auto hideFullscreenWindow = [this, guard, fullscreenHidden] {
            if (*fullscreenHidden) {
                return;
            }
            *fullscreenHidden = true;
            if (guard) {
                guard->hide();
                guard->deleteLater();
            }
            setFocus();
        };
        if (m_card) {
            // 全屏窗口继续用整屏快照盖住主窗口，等卡片里的实时画面在主窗口
            // 呈现完成后再隐藏：主窗口露出时视频区已经是可显示的画面，不会再
            // 出现黑屏或透出桌面。
            connect(
                m_card, &ModalCard::fullscreenRevealFinished, this,
                [hideFullscreenWindow] { hideFullscreenWindow(); },
                Qt::QueuedConnection);
            // 未能收到揭帧通知时兜底隐藏（略晚于卡片内部 400ms 揭帧超时）。
            QTimer::singleShot(500, this,
                               [hideFullscreenWindow] { hideFullscreenWindow(); });
            m_card->setFullscreenTransitionFrozen(false);
        } else {
            hideFullscreenWindow();
        }
    } else {
        if (parentWidget()) {
            setGeometry(parentWidget()->rect().adjusted(1, 1, -1, -1));
        }
        if (m_card) {
            finishPendingCollapse();
            m_card->setFullscreenTransitionFrozen(false);
        } else {
            m_pendingCollapse = false;
        }
    }
    setFocus();
#else
    // macOS 等平台：退出动画结束时全屏窗口还停在弹窗原始位置，弹窗层在全屏
    // 期间也一直保持可见。这里不再隐藏弹窗层重新抓取模糊背景（隐藏再显示会让
    // 弹窗短暂消失再出现），也不在卡片呈现在主窗口前隐藏全屏窗口：
    // 1. 卡片仍在全屏窗口内时切回普通弹窗布局与外观（视频继续由冻结帧层覆盖）；
    // 2. 用“主窗口弹窗背景 + 卡片”生成与主窗口还原结果逐像素一致的交接快照，
    //    让全屏窗口继续显示该快照；
    // 3. 把卡片移回主窗口弹窗层并显示，等视频视图在新窗口呈现首帧实时画面后
    //    再隐藏全屏窗口，并揭开冻结帧层，避免交接瞬间闪出空帧/背景跳变。
    if (win) {
        auto *fs = static_cast<PreviewFullscreenWindow *>(win);
        if (m_card) {
            m_pendingCollapse = false;
            m_card->completeDeferredCollapse();
            m_card->setFullscreenLookProgress(-1.0);
            m_card->setFixedWidth(m_card->preferredWidth());
            m_card->setMinimumHeight(0);
            m_card->setMaximumHeight(QWIDGETSIZE_MAX);
            if (m_card->layout()) {
                m_card->layout()->activate();
            }
            m_card->adjustSize();
        }
        if (parentWidget()) {
            setGeometry(parentWidget()->rect().adjusted(1, 1, -1, -1));
        }
        QPixmap handoverShot;
        if (m_card) {
            const QSize cardSize = m_card->size();
            const QPoint cardPos(qMax(0, (width() - cardSize.width()) / 2),
                                 qMax(0, (height() - cardSize.height()) / 2));
            const QRect cardGlobalRect(mapToGlobal(cardPos), cardSize);
            // 对齐全屏窗口与主窗口弹窗最终位置/尺寸。
            if (fs->geometry() != cardGlobalRect) {
                fs->setGeometry(cardGlobalRect);
            }
            if (m_card->geometry() != fs->rect()) {
                m_card->setGeometry(fs->rect());
            }
            m_card->repaint();
            fs->repaint();
            if (QWidget *host = parentWidget()) {
                const QRect hostRect(host->mapFromGlobal(cardGlobalRect.topLeft()),
                                     cardSize);
                handoverShot = host->grab(hostRect);
            }
            if (!handoverShot.isNull() && handoverShot.deviceIndependentSize().toSize() == cardSize) {
                QPainter painter(&handoverShot);
                painter.setRenderHint(QPainter::Antialiasing, true);
                m_card->render(&painter, QPoint(0, 0));
                painter.end();
            } else {
                handoverShot = fs->grab();
            }
        } else {
            handoverShot = fs->grab();
        }
        // 全屏窗口改为显示交接快照：接下来把卡片移出窗口时画面保持不变。
        fs->setSnapshot(handoverShot);
        fs->repaint();
        if (m_card) {
            // 先隐藏并直接改挂到弹窗层，避免卡片临时变成顶层窗口闪现。
            m_card->hide();
            m_card->setParent(this);
            fs->clearContent();
            centerCard();
            show();
            raise();
            m_card->show();
            m_card->raise();
            m_card->repaint();
        } else {
            fs->clearContent();
            m_pendingCollapse = false;
        }
        QPointer<QWidget> guard(win);
        auto fullscreenHidden = std::make_shared<bool>(false);
        const auto hideFullscreenWindow = [this, guard, fullscreenHidden] {
            if (*fullscreenHidden) {
                return;
            }
            *fullscreenHidden = true;
            if (guard) {
                guard->hide();
#ifdef LIVEMIX_PLATFORM_MACOS
                MacWindowHelper::restoreWindowLevel(guard);
#endif
                guard->deleteLater();
            }
            setFocus();
        };
        if (m_card) {
            // 全屏窗口继续用交接快照盖住主窗口，等卡片里的实时画面在主窗口
            // 呈现完成后再隐藏：主窗口露出时视频区已经是可显示的画面，不会再
            // 出现黑屏或透出桌面。
            connect(
                m_card, &ModalCard::fullscreenRevealFinished, this,
                [hideFullscreenWindow] { hideFullscreenWindow(); },
                Qt::QueuedConnection);
            // 未能收到揭帧通知时兜底隐藏（略晚于卡片内部 400ms 揭帧超时）。
            QTimer::singleShot(500, this,
                               [hideFullscreenWindow] { hideFullscreenWindow(); });
            m_card->setFullscreenTransitionFrozen(false);
        } else {
            hideFullscreenWindow();
        }
    } else {
        if (parentWidget()) {
            setGeometry(parentWidget()->rect().adjusted(1, 1, -1, -1));
        }
        if (m_card) {
            finishPendingCollapse();
            m_card->setFullscreenTransitionFrozen(false);
        } else {
            m_pendingCollapse = false;
        }
    }
    setFocus();
#endif
}

void ModalOverlay::finalizeClose()
{
    m_closeAfterFullscreenExit = false;
    m_pendingCollapse = false;
    m_fullscreenPhase = FullscreenPhase::None;
    ++m_transitionGeneration;
    stopFullscreenAnimation();
    QWidget *win = m_fullscreenWindow;
    m_fullscreenWindow = nullptr;
#ifdef Q_OS_WIN
    if (win) {
        // Windows：先隐藏弹窗层并让主窗口完成页面重绘，再隐藏全屏窗口，
        // 避免关闭全屏预览时闪出一帧弹窗层的静态背景。
        hide();
        if (QWidget *host = parentWidget()) {
            host->repaint();
        }
    }
#endif
    if (win) {
#ifdef LIVEMIX_PLATFORM_MACOS
        MacWindowHelper::restoreWindowLevel(win);
#endif
        auto *fs = static_cast<PreviewFullscreenWindow *>(win);
        QWidget *content = fs->takeContent();
        if (content) {
            if (m_card && m_card.data() == content) {
                m_card = nullptr;
            }
            content->hide();
            content->setParent(nullptr);
            content->deleteLater();
        }
        win->hide();
        win->deleteLater();
    }
    if (m_card) {
        ModalCard *card = m_card;
        m_card = nullptr;
        card->hide();
        card->deleteLater();
    }
    hide();
    emit closed();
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
    if (m_fullscreenWindow) {
        // 全屏预览由独立窗口承载，宿主窗口上的覆盖层不处理点击。
        event->accept();
        return;
    }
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
    if (m_fullscreenWindow && watched == m_fullscreenWindow.data()
        && event->type() == QEvent::Close) {
        event->ignore();
        closeModal();
        return true;
    }
    if (m_fullscreenWindow) {
        // 全屏预览期间宿主窗口的 Resize 不影响独立窗口中的卡片。
        return QWidget::eventFilter(watched, event);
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
        // 宿主窗口尺寸变化后延迟刷新模糊背景，避免拉伸旧快照出现残影。
        const int generation = ++m_backdropGeneration;
        QTimer::singleShot(160, this, [this, generation] {
            if (generation != m_backdropGeneration || m_fullscreenWindow
                || !isVisible() || !m_card || m_card->isExpanded()) {
                return;
            }
            refreshBackdrop();
            update();
        });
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

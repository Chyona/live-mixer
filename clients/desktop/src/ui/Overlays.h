#pragma once

#include "Controls.h"

#include <QPointer>
#include <QPixmap>
#include <QRect>
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QPropertyAnimation;
class QShortcut;
class QTextEdit;
class QVBoxLayout;

class ModalCard : public QWidget
{
    Q_OBJECT

public:
    explicit ModalCard(const QString &title, int width, QWidget *parent = nullptr);

    QVBoxLayout *contentLayout() const { return m_contentLayout; }
    QHBoxLayout *footerLayout() const { return m_footerLayout; }
    QHBoxLayout *titleLayout() const { return m_titleLayout; }
    void setContentSpacing(int spacing);
    void addFooterButton(QWidget *button);
    // 视频等原生渲染内容不需要父级阴影特效。
    void setShadowEnabled(bool enabled) { m_shadowEnabled = enabled; }
    bool shadowEnabled() const { return m_shadowEnabled; }
    // 可全屏卡片：进入系统全屏并铺满整个显示器（视频预览等）。
    void setExpandable(bool expandable) { m_expandable = expandable; }
    bool isExpandable() const { return m_expandable; }
    void setExpanded(bool expanded);
    bool isExpanded() const { return m_expanded; }
    int preferredWidth() const { return m_preferredWidth; }
    // 收起时先通知模态层；全屏窗口正在执行原生退出动画时，由模态层
    // 延迟布局还原，等窗口真正退出全屏后再调用 completeDeferredCollapse()。
    void beginDeferredCollapse();
    void completeDeferredCollapse();
    // 全屏窗口原生进入/退出动画期间冻结内容刷新（视频预览显示静态帧），
    // 避免转场动画期间持续绘制导致掉帧和系统快照不一致。
    virtual void setFullscreenTransitionFrozen(bool frozen);
    // Windows 全屏转场期间逐帧指定卡片外观进度（1 全屏铺黑 … 0 普通弹窗圆角卡片），
    // 使转场首尾与静止状态外观一致；传入负数恢复由展开状态自动决定。
    void setFullscreenLookProgress(qreal progress);

signals:
    void closeRequested();
    void expandedChanged(bool expanded);
    // Windows 退出全屏交接：卡片实时画面已在主窗口呈现，可隐藏全屏窗口。
    void fullscreenRevealFinished();

protected:
    void paintEvent(QPaintEvent *event) override;
    // 全屏/还原时子类调整内部布局（如让视频区域随卡片伸缩）。
    virtual void expansionChanged(bool expanded);

private:
    QVBoxLayout *m_contentLayout = nullptr;
    QHBoxLayout *m_footerLayout = nullptr;
    QHBoxLayout *m_titleLayout = nullptr;
    int m_preferredWidth = 0;
    bool m_shadowEnabled = true;
    bool m_expandable = false;
    bool m_expanded = false;
    // 收起流程已开始但 expansionChanged(false) 尚未应用。
    bool m_collapsePending = false;
    // 模态层要求等待全屏窗口退出原生全屏后再应用收起布局。
    bool m_deferredCollapse = false;
    // 全屏转场外观进度覆盖值（0~1）；负数时由展开状态自动决定。
    qreal m_fullscreenLookOverride = -1.0;
};

// 图片素材的应用内预览：等比适配弹窗，并在底栏显示尺寸与体积。
class ImagePreviewCard : public ModalCard
{
    Q_OBJECT

public:
    ImagePreviewCard(const QString &title, const QString &filePath,
                     QWidget *parent = nullptr);
};

class ModalOverlay : public QWidget
{
    Q_OBJECT

public:
    explicit ModalOverlay(QWidget *host);
    ~ModalOverlay() override;

    void showModal(ModalCard *card);
    void closeModal();
    // 弹窗内容动态变化（如显示视频预览）后，重新计算高度并居中。
    void relayout();
    bool isOpen() const
    {
        return !m_card.isNull() && (isVisible() || !m_fullscreenWindow.isNull());
    }

signals:
    void closed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    enum class FullscreenPhase { None, Entering, Entered, Exiting };

    void refreshBackdrop();
    void centerCard();
    void applyExpandedState(bool expanded);
    // 全屏预览运行在独立的、不透明顶层窗口里，通过窗口几何动画从卡片
    // 原始位置放大/缩回，不触发 macOS 原生全屏的 Space 切换。
    void enterFullscreen();
    void startFullscreenAnimation(bool entering);
    void stopFullscreenAnimation();
    void completeEnterFullscreen();
    void completeExitFullscreen();
    void restoreCardToOverlay();
    void finalizeClose();
    void finishPendingCollapse();
    void installFullscreenShortcuts(QWidget *window);
    void dismiss();

    QPointer<ModalCard> m_card;
    QPointer<QPropertyAnimation> m_slideAnimation;
    QPixmap m_backdrop;
    QShortcut *m_escape = nullptr;
    // 卡片已收起，但布局还原被延迟到全屏窗口真正退出全屏之后。
    bool m_pendingCollapse = false;
    // 关闭请求发生在全屏切换过程中：等原生动画结束后再销毁窗口。
    bool m_closeAfterFullscreenExit = false;
    QPointer<QWidget> m_fullscreenWindow;
    QPointer<QPropertyAnimation> m_fullscreenAnimation;
    QRect m_fullscreenStartRect;
    QRect m_fullscreenEndRect;
    FullscreenPhase m_fullscreenPhase = FullscreenPhase::None;
    // 递增令牌用于取消过期的过渡回调。
    int m_transitionGeneration = 0;
    // 宿主窗口尺寸变化后延迟刷新模糊背景，避免拉伸旧快照出现残影。
    int m_backdropGeneration = 0;
};

class FullscreenEditor : public QWidget
{
    Q_OBJECT

public:
    explicit FullscreenEditor(QWidget *host);

    void openPrompt(const QString &name, const QString &note, const QString &content,
                    bool readOnly, bool creating = false);
    void closeEditor();

    QString promptName() const;
    QString promptNote() const;
    QString promptContent() const;

signals:
    void closeRequested();
    void saveRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    InputField *m_nameEdit = nullptr;
    InputField *m_noteEdit = nullptr;
    QTextEdit *m_editor = nullptr;
    QLabel *m_countLabel = nullptr;
    QLabel *m_titleLabel = nullptr;
    Button *m_saveButton = nullptr;
    bool m_readOnly = false;
};

QWidget *makeShortcutBadge(const QString &text, QWidget *parent = nullptr);

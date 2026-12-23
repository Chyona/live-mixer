#pragma once

#include "Controls.h"

#include <QPointer>
#include <QPixmap>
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

signals:
    void closeRequested();
    void expandedChanged(bool expanded);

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

    void showModal(ModalCard *card);
    void closeModal();
    // 弹窗内容动态变化（如显示视频预览）后，重新计算高度并居中。
    void relayout();
    bool isOpen() const { return !m_card.isNull() && isVisible(); }

signals:
    void closed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void refreshBackdrop();
    void centerCard();
    void applyExpandedState(bool expanded);
    void leaveHostFullScreen();
    // 校准主窗口是否真正到达期望的全屏/窗口状态：原生全屏过渡动画期间
    // showFullScreen()/showNormal() 可能被系统忽略，需要持续复查直到一致。
    void scheduleHostStateCheck(bool expanded, int generation, int attempt);
    void dismiss();

    QPointer<ModalCard> m_card;
    QPointer<QPropertyAnimation> m_slideAnimation;
    QPixmap m_backdrop;
    QShortcut *m_escape = nullptr;
    // 记录进入全屏前的窗口状态，退出全屏/关闭预览时恢复。
    bool m_hostEnteredFullScreen = false;
    bool m_restoreMaximized = false;
    // 递增令牌用于取消过期的全屏状态复查回调。
    int m_hostStateGeneration = 0;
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

#pragma once

// 数字人口播工作台的局部交互控件：形象缩略图、拖放区、模板卡、
// 音色选项与声音授权确认。视觉参数对应设计稿的同名组件。

#include "../data/DigitalData.h"

#include <QAbstractButton>
#include <QWidget>

#include <functional>

class QLabel;
class QVBoxLayout;
class QTimer;

namespace Studio {
class DigitalPosterWidget;
class VoiceOrbWidget;
}

namespace DigitalUi {

class PlayBadgeWidget : public QWidget
{
public:
    explicit PlayBadgeWidget(QWidget *parent = nullptr);

    void setPlaying(bool playing);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    bool m_playing = false;
    int m_phase = 0;
    QTimer *m_timer = nullptr;
};

class CheckDotWidget : public QWidget
{
public:
    explicit CheckDotWidget(QWidget *parent = nullptr);

    void setSelected(bool selected);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    bool m_selected = false;
};

// 彩色人形标识：预置形象、我的形象与形象库统一使用。
QLabel *avatarMarkWidget(const DigitalData::DigitalAvatar &avatar, int size,
                         QWidget *parent = nullptr);

// 卡片内的页签：预置形象 / 我的形象、预置音色 / 我的声音共用。
class TabBar : public QWidget
{
    Q_OBJECT

public:
    TabBar(const QStringList &labels, const QVector<int> &counts,
           QWidget *parent = nullptr);

    void setCurrentIndex(int index);
    int currentIndex() const { return m_current; }
    void setCounts(const QVector<int> &counts);
    QSize sizeHint() const override;

signals:
    void currentChanged(int index);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    int indexAt(const QPoint &point) const;

    QStringList m_labels;
    QVector<int> m_counts;
    int m_current = 0;
    int m_hovered = -1;
    QVector<QRect> m_hitAreas;
};

// 工作台内联的快捷形象位：彩色图标 + 姓名 + 性别标识 + 选中勾。
class AvatarPresetTile : public QAbstractButton
{
public:
    AvatarPresetTile(const DigitalData::DigitalAvatar &avatar, bool selected,
                     QWidget *parent = nullptr);

    void setSelected(bool selected);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    DigitalData::DigitalAvatar m_avatar;
    bool m_selected = false;
    bool m_hovered = false;
};

// 我的形象条目：选择 + 重命名 + 删除，与设计稿的资产库行一致。
class MyAvatarTile : public QWidget
{
    Q_OBJECT

public:
    MyAvatarTile(const DigitalData::DigitalAvatar &avatar, bool selected,
                 QWidget *parent = nullptr);

    void setSelected(bool selected);

signals:
    void selectRequested();
    void renameRequested();
    void removeRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    DigitalData::DigitalAvatar m_avatar;
    bool m_selected = false;
    bool m_hovered = false;
};

// 形象库弹窗中的候选项：单选圆点 + 姓名 + 「当前」/性别标识。
class AvatarOptionTile : public QAbstractButton
{
public:
    AvatarOptionTile(const DigitalData::DigitalAvatar &avatar, bool selected,
                     bool current, QWidget *parent = nullptr);

    void setSelected(bool selected);
    QString avatarId() const { return m_avatar.id; }
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    DigitalData::DigitalAvatar m_avatar;
    bool m_selected = false;
    bool m_current = false;
    bool m_hovered = false;
};

// 预置形象标题行右侧的「全部 N 个」入口。
class PresetLibraryButton : public QAbstractButton
{
public:
    explicit PresetLibraryButton(int count, QWidget *parent = nullptr);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QString m_text;
    bool m_hovered = false;
};

class DashedDropArea : public QWidget
{
    Q_OBJECT

public:
    explicit DashedDropArea(QWidget *parent = nullptr);

    QVBoxLayout *contentLayout() const { return m_layout; }
    void setDragging(bool dragging);

signals:
    void filesDropped(const QStringList &paths);

protected:
    void paintEvent(QPaintEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    QVBoxLayout *m_layout = nullptr;
    bool m_dragging = false;
};

class TemplateTileButton : public QAbstractButton
{
public:
    TemplateTileButton(const QString &templateId,
                       DigitalData::AvatarLook look, bool selected,
                       QWidget *parent = nullptr);

    void setSelected(bool selected);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QString m_templateId;
    bool m_selected = false;
    bool m_hovered = false;
    QWidget *m_check = nullptr;
};

class VoiceOptionTile : public QAbstractButton
{
public:
    VoiceOptionTile(const DigitalData::DigitalVoice &voice, bool selected,
                    bool current, QWidget *parent = nullptr);

    void setSelected(bool selected);
    void setPlaying(bool playing);
    QString voiceId() const { return m_voice.id; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    DigitalData::DigitalVoice m_voice;
    bool m_selected = false;
    bool m_hovered = false;
    PlayBadgeWidget *m_badge = nullptr;
    CheckDotWidget *m_check = nullptr;
};

class ConsentRow : public QAbstractButton
{
public:
    explicit ConsentRow(const QString &text, QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QString m_text;
    bool m_hovered = false;
};

} // namespace DigitalUi

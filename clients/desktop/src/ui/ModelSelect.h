#pragma once

// 文件作用：一键成片弹窗的 AI 模型选择下拉。
// 默认「自动」（沿用当前默认模型），点击展开可搜索的浮层列表：
// 按厂商分组，展示模型 ID / 名称、特点与价格，支持键盘上下选择、回车确认、Esc 关闭。

#include "Controls.h"
#include "../data/LlmModels.h"

#include <QAbstractButton>

class ModelSelectPopup;

class LlmModelSelect : public QAbstractButton
{
    Q_OBJECT

public:
    explicit LlmModelSelect(QWidget *parent = nullptr);
    ~LlmModelSelect() override;

    // 返回所选模型 ID；空字符串表示「自动」。
    QString selectedModelId() const { return m_selectedId; }
    void setSelectedModelId(const QString &modelId);
    QString selectedLabel() const;

    void openPopup();
    void closePopup();

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void selectionChanged(const QString &modelId);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    friend class ModelSelectPopup;

    void ensurePopup();
    void applySelection(const QString &modelId, bool notify);
    void selectModel(const QString &modelId);
    void resizePopup();
    const LlmModels::ModelInfo *currentModel() const;

    QString m_selectedId; // 空字符串 = 自动
    bool m_hovered = false;
    bool m_popupOpen = false;
    bool m_popupBelow = true;
    int m_popupMaxListHeight = 304;
    ModelSelectPopup *m_popup = nullptr;
};

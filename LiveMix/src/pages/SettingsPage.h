#pragma once

#include "../data/PromptTypes.h"
#include "../ui/WindowChrome.h"

#include <QVector>

#include <functional>

class ConfigStore;
class InputField;
class QLabel;
class QNetworkAccessManager;
class QWidget;
class SelectBox;

class SettingsPage : public Page
{
    Q_OBJECT

public:
    explicit SettingsPage(ConfigStore *configStore, QWidget *parent = nullptr);

    // 提示词新增 / 删除后刷新「默认提示词」下拉框，保留当前选择。
    void setPrompts(const QVector<PromptEntry> &prompts);

    // 切到「存储与输出」面板，并刷新剪映草稿目录输入框。
    // 导出草稿时若未检测到剪映草稿目录，主窗口用它引导用户完成配置。
    void showStoragePane();

signals:
    void toastRequested(const QString &message);
    void settingsSaved();

private:
    // 按 UpdateService 的待安装更新状态刷新「关于」中的新版本已准备好提示。
    void refreshUpdateStatus();

    ConfigStore *m_config = nullptr;
    QNetworkAccessManager *m_network = nullptr;
    QWidget *m_serviceWarning = nullptr;
    QWidget *m_updateReadyRow = nullptr;
    QLabel *m_updateReadyLabel = nullptr;
    SelectBox *m_promptSelect = nullptr;
    InputField *m_draftInput = nullptr;
    // 切换左侧导航与右侧面板；保存为回调以便按索引跳转。
    std::function<void(int)> m_selectPane;
};

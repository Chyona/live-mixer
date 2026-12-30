#pragma once

// 数字人 AI 写稿任务：在独立线程调用大模型生成口播稿与发布文案。
// 与智能口播 / 智能混剪的 LLM 客户端完全独立，模型固定 deepseek-flash。

#include <QObject>
#include <QString>
#include <QStringList>

namespace Digital {

struct ScriptRequest
{
    QString baseUrl;
    QString apiKey;
    QString prompt;
    int variant = 0;
};

class ScriptTask : public QObject
{
    Q_OBJECT

public:
    explicit ScriptTask(const ScriptRequest &request,
                        QObject *parent = nullptr);

public slots:
    void run();

signals:
    void finished(bool success, const QString &script, const QString &title,
                  const QString &description, const QStringList &topics,
                  const QString &error);

private:
    ScriptRequest m_request;
};

} // namespace Digital

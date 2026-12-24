// 文件作用：大模型网关支持的模型清单与解析规则。
// 价格单位统一为元/百万 token；OpenAI 三条按输入长度分档，标价取 <272K 档，
// 完整两档说明放在 priceDetail 中。

#include "LlmModels.h"

#include <QStringList>

namespace LlmModels {

namespace {

ModelInfo makeModel(const QString &id, const QString &name, const QString &provider,
                    const QString &summary, const QString &priceInput,
                    const QString &priceOutput, const QString &priceDetail = QString())
{
    ModelInfo info;
    info.id = id;
    info.name = name.isEmpty() ? id : name;
    info.provider = provider;
    info.summary = summary;
    info.priceInput = priceInput;
    info.priceOutput = priceOutput;
    info.priceDetail = priceDetail.isEmpty()
        ? QStringLiteral("输入 ¥%1 / 输出 ¥%2（元/百万 token）")
              .arg(priceInput, priceOutput)
        : priceDetail;
    return info;
}

QString openAiPriceDetail(const QString &baseInput, const QString &baseOutput,
                          const QString &longInput, const QString &longOutput)
{
    return QStringLiteral(
               "输入 <272K：¥%1 / 输出 ¥%2；输入 ≥272K：¥%3 / 输出 ¥%4"
               "（元/百万 token）")
        .arg(baseInput, baseOutput, longInput, longOutput);
}

const QVector<ModelInfo> &catalog()
{
    static const QVector<ModelInfo> models = {
        // OpenAI：按输入长度分两档计价（<272K / ≥272K）。
        makeModel(QStringLiteral("gpt-6-luna"), QStringLiteral("gpt-6-luna"),
                  QStringLiteral("OpenAI"), QStringLiteral("轻量低价 · 长输入分档计价"),
                  QStringLiteral("0.75"), QStringLiteral("3.75"),
                  openAiPriceDetail(QStringLiteral("0.75"), QStringLiteral("3.75"),
                                    QStringLiteral("1.5"),
                                    QStringLiteral("5.625"))),
        makeModel(QStringLiteral("gpt-6.1-sol"), QStringLiteral("gpt-6.1-sol"),
                  QStringLiteral("OpenAI"), QStringLiteral("均衡主力 · 长输入分档计价"),
                  QStringLiteral("15"), QStringLiteral("75"),
                  openAiPriceDetail(QStringLiteral("15"), QStringLiteral("75"),
                                    QStringLiteral("30"),
                                    QStringLiteral("112.5"))),
        makeModel(QStringLiteral("gpt-6-astra"), QStringLiteral("gpt-6-astra"),
                  QStringLiteral("OpenAI"), QStringLiteral("顶配旗舰 · 长输入分档计价"),
                  QStringLiteral("75"), QStringLiteral("375"),
                  openAiPriceDetail(QStringLiteral("75"), QStringLiteral("375"),
                                    QStringLiteral("150"),
                                    QStringLiteral("562.5"))),

        // 阿里百炼。
        makeModel(QStringLiteral("qwen3.8-max-prime"),
                  QStringLiteral("qwen3.8-max-prime"), QStringLiteral("阿里百炼"),
                  QStringLiteral("旗舰优速档，吞吐约 1.5–2 倍"),
                  QStringLiteral("24"), QStringLiteral("72")),
        makeModel(QStringLiteral("qwen3.8-max"), QStringLiteral("qwen3.8-max"),
                  QStringLiteral("阿里百炼"), QStringLiteral("旗舰模型"),
                  QStringLiteral("12"), QStringLiteral("36")),
        makeModel(QStringLiteral("qwen3.7-plus"), QStringLiteral("qwen3.7-plus"),
                  QStringLiteral("阿里百炼"), QStringLiteral("均衡增强"),
                  QStringLiteral("6"), QStringLiteral("24")),
        makeModel(QStringLiteral("qwen3.8-flash"), QStringLiteral("qwen3.8-flash"),
                  QStringLiteral("阿里百炼"), QStringLiteral("轻量快速"),
                  QStringLiteral("0.8"), QStringLiteral("2.7")),
        makeModel(QStringLiteral("qwen3.8-omni-flash"),
                  QStringLiteral("qwen3.8-omni-flash"), QStringLiteral("阿里百炼"),
                  QStringLiteral("全模态，支持音频与视频输入"),
                  QStringLiteral("0.8"), QStringLiteral("2.7")),
        makeModel(QStringLiteral("qwen-max"), QStringLiteral("qwen-max"),
                  QStringLiteral("阿里百炼"),
                  QStringLiteral("经典旗舰（非思考模式）"),
                  QStringLiteral("2.4"), QStringLiteral("9.6")),
        makeModel(QStringLiteral("qwen-plus"), QStringLiteral("qwen-plus"),
                  QStringLiteral("阿里百炼"), QStringLiteral("经典均衡"),
                  QStringLiteral("2.4"), QStringLiteral("24")),
        makeModel(QStringLiteral("qwen-flash"), QStringLiteral("qwen-flash"),
                  QStringLiteral("阿里百炼"), QStringLiteral("经典轻量"),
                  QStringLiteral("0.6"), QStringLiteral("6")),

        // 深度求索：界面展示官方型号，请求体仍使用固定 ID。
        makeModel(QStringLiteral("deepseek-v4-pro"),
                  QStringLiteral("DeepSeek-V4-Pro"), QStringLiteral("深度求索"),
                  QStringLiteral("旗舰 · 复杂推理与 Agent · 1M 上下文"),
                  QStringLiteral("0.3"), QStringLiteral("27")),
        makeModel(QStringLiteral("deepseek-flash"),
                  QStringLiteral("DeepSeek-V4.1-Flash"), QStringLiteral("深度求索"),
                  QStringLiteral("轻快 · 高并发与批量任务 · 1M 上下文"),
                  QStringLiteral("0.04"), QStringLiteral("8")),

        // 火山方舟。
        makeModel(QStringLiteral("doubao-seed-2.1-pro"),
                  QStringLiteral("doubao-seed-2.1-pro"), QStringLiteral("火山方舟"),
                  QStringLiteral("豆包旗舰"), QStringLiteral("3"),
                  QStringLiteral("15")),
        makeModel(QStringLiteral("doubao-seed-evolving"),
                  QStringLiteral("doubao-seed-evolving"), QStringLiteral("火山方舟"),
                  QStringLiteral("滚动 ID，自动指向最新版"), QStringLiteral("3"),
                  QStringLiteral("15")),
        makeModel(QStringLiteral("doubao-seed-2.1-turbo"),
                  QStringLiteral("doubao-seed-2.1-turbo"), QStringLiteral("火山方舟"),
                  QStringLiteral("均衡轻快"), QStringLiteral("1.5"),
                  QStringLiteral("7.5")),
        makeModel(QStringLiteral("doubao-seed-2.1-lite"),
                  QStringLiteral("doubao-seed-2.1-lite"), QStringLiteral("火山方舟"),
                  QStringLiteral("轻量，支持音频输入"), QStringLiteral("0.4"),
                  QStringLiteral("1.35")),

        // Google Gemini：三条均支持文本 / 图片 / 视频 / 音频 / PDF 输入。
        makeModel(QStringLiteral("gemini-3.8-flash"),
                  QStringLiteral("gemini-3.8-flash"), QStringLiteral("Google Gemini"),
                  QStringLiteral("多模态输入（文本/图片/视频/音频/PDF）"),
                  QStringLiteral("11.25"), QStringLiteral("56.25")),
        makeModel(QStringLiteral("gemini-3.5-flash-lite"),
                  QStringLiteral("gemini-3.5-flash-lite"),
                  QStringLiteral("Google Gemini"),
                  QStringLiteral("轻量多模态，价格更低"), QStringLiteral("2.25"),
                  QStringLiteral("18.75")),
        makeModel(QStringLiteral("gemini-3.1-flash-lite"),
                  QStringLiteral("gemini-3.1-flash-lite"),
                  QStringLiteral("Google Gemini"),
                  QStringLiteral("上一代轻量款，输入略高、输出更低"),
                  QStringLiteral("3.75"), QStringLiteral("11.25")),
    };
    return models;
}

QStringList providerAliases(const QString &provider)
{
    if (provider == QStringLiteral("OpenAI")) {
        return {QStringLiteral("openai"), QStringLiteral("gpt")};
    }
    if (provider == QStringLiteral("阿里百炼")) {
        return {QStringLiteral("阿里"), QStringLiteral("百炼"), QStringLiteral("通义"),
                QStringLiteral("千问"), QStringLiteral("qwen")};
    }
    if (provider == QStringLiteral("深度求索")) {
        return {QStringLiteral("deepseek"), QStringLiteral("深度求索")};
    }
    if (provider == QStringLiteral("火山方舟")) {
        return {QStringLiteral("火山"), QStringLiteral("方舟"), QStringLiteral("豆包"),
                QStringLiteral("doubao")};
    }
    if (provider == QStringLiteral("Google Gemini")) {
        return {QStringLiteral("google"), QStringLiteral("gemini"),
                QStringLiteral("谷歌")};
    }
    return {};
}

} // namespace

QVector<ModelInfo> supported()
{
    return catalog();
}

const ModelInfo *find(const QString &id)
{
    const QString normalized = id.trimmed();
    if (normalized.isEmpty()) {
        return nullptr;
    }
    const QVector<ModelInfo> &models = catalog();
    for (const ModelInfo &model : models) {
        if (model.id == normalized) {
            return &model;
        }
    }
    return nullptr;
}

QString defaultModelId()
{
    return QStringLiteral("qwen3.8-flash");
}

QString resolve(const QString &selectedId)
{
    const QString trimmed = selectedId.trimmed();
    return trimmed.isEmpty() ? defaultModelId() : trimmed;
}

QString searchText(const ModelInfo &model)
{
    QStringList parts = {model.id,      model.name,       model.provider,
                         model.summary, model.priceInput, model.priceOutput,
                         model.priceDetail};
    parts.append(providerAliases(model.provider));
    return parts.join(QLatin1Char(' ')).toLower();
}

} // namespace LlmModels

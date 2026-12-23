// 数字人口播网关客户端实现。
// 所有网关接口统一走 OpenAI 兼容的 /v1 路径；复刻音色与视频对口型按文档
// 传递对应模型，字幕对齐走 autosubrt 独立服务。

#include "DigitalApiClient.h"

#include "../api/HttpClient.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrl>

#include <cmath>

namespace {

constexpr char kScriptModel[] = "deepseek-flash";
constexpr char kAutosubrtBaseUrl[] = "https://autosubrt.jcaigc.cn";

QUrl endpoint(const QString &baseUrl, const QString &relative)
{
    QUrl url = QUrl::fromUserInput(baseUrl.trimmed());
    if (!url.isValid() || url.host().isEmpty()) {
        return QUrl();
    }
    QString path = url.path();
    if (!path.endsWith(QLatin1Char('/'))) {
        path += QLatin1Char('/');
    }
    url.setPath(path + relative);
    return url;
}

QUrl autosubrtEndpoint(const QString &relative)
{
    QUrl url(QString::fromLatin1(kAutosubrtBaseUrl));
    QString path = url.path();
    if (!path.endsWith(QLatin1Char('/'))) {
        path += QLatin1Char('/');
    }
    url.setPath(path + QStringLiteral("openapi/autosubrt/v1/") + relative);
    return url;
}

QByteArray bearer(const QString &apiKey)
{
    return QByteArrayLiteral("Bearer ") + apiKey.trimmed().toUtf8();
}

QString apiError(const HttpResponse &response)
{
    const QJsonObject error =
        response.json.value(QStringLiteral("error")).toObject();
    QString message = error.value(QStringLiteral("message")).toString().trimmed();
    if (message.isEmpty()) {
        message =
            response.json.value(QStringLiteral("message")).toString().trimmed();
    }
    if (message.isEmpty()) {
        message = response.error.trimmed();
    }
    if (message.isEmpty() && response.httpStatus > 0) {
        message = QStringLiteral("HTTP %1").arg(response.httpStatus);
    }
    return httpErrorMessage(response,
                            message.isEmpty() ? QStringLiteral("请求失败。") : message);
}

QString contentText(const QJsonValue &value)
{
    if (value.isString()) {
        return value.toString();
    }
    if (value.isArray()) {
        QString text;
        for (const QJsonValue &part : value.toArray()) {
            const QJsonObject object = part.toObject();
            if (object.value(QStringLiteral("type")).toString()
                == QLatin1String("text")) {
                text += object.value(QStringLiteral("text")).toString();
            } else if (object.contains(QStringLiteral("text"))) {
                text += object.value(QStringLiteral("text")).toString();
            }
        }
        return text;
    }
    return QString();
}

QString stripMarkdownFence(QString content)
{
    content = content.trimmed();
    if (!content.startsWith(QLatin1String("```"))) {
        return content;
    }
    content.remove(0, 3);
    if (content.startsWith(QLatin1String("json"), Qt::CaseInsensitive)) {
        content.remove(0, 4);
    }
    const int end = content.lastIndexOf(QLatin1String("```"));
    if (end >= 0) {
        content.truncate(end);
    }
    return content.trimmed();
}

QString extractJsonObject(const QString &text)
{
    const int start = text.indexOf(QLatin1Char('{'));
    if (start < 0) {
        return QString();
    }
    int depth = 0;
    bool inString = false;
    bool escape = false;
    for (int index = start; index < text.size(); ++index) {
        const QChar ch = text.at(index);
        if (inString) {
            if (escape) {
                escape = false;
            } else if (ch == QLatin1Char('\\')) {
                escape = true;
            } else if (ch == QLatin1Char('"')) {
                inString = false;
            }
            continue;
        }
        if (ch == QLatin1Char('"')) {
            inString = true;
        } else if (ch == QLatin1Char('{')) {
            ++depth;
        } else if (ch == QLatin1Char('}')) {
            --depth;
            if (depth == 0) {
                return text.mid(start, index - start + 1);
            }
        }
    }
    return QString();
}

QString cleanScript(QString script)
{
    script = script.trimmed();
    script.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    script.replace(QRegularExpression(QStringLiteral("[ \t]+")),
                   QStringLiteral(" "));
    QStringList lines;
    for (const QString &line : script.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty()) {
            lines.append(trimmed);
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString scriptSystemPrompt()
{
    return QString::fromUtf8(R"PROMPT(你是短视频数字人口播文案写手。请把用户给的主题、观点或参考文案写成可以直接朗读的中文口播终稿。

要求：
- 口语化、短句为主，开头三秒抓住注意力，结构清楚。
- 全文 80～260 字，朗读约 20～60 秒；不要分镜、序号、括号说明或 Markdown。
- 保留用户给出的事实、卖点和观点，不编造数据与功效。
- 如果用户给的是成段参考文案，在保留原意与关键信息的前提下整理成口播终稿。
- 只输出一个 JSON 对象，不要输出任何额外文字：
  {"script":"每句一行的口播终稿","title":"2~16字标题","description":"30~80字发布描述","topics":["话题1","话题2","话题3"]}
- topics 每个 2～12 个汉字，不带 # 号。)PROMPT");
}

QString scriptUserPrompt(const QString &prompt, int variant)
{
    QString user = QStringLiteral("## 口播主题 / 参考文案\n%1\n").arg(prompt.trimmed());
    if (variant > 0) {
        user += QStringLiteral(
            "\n## 本次要求\n这是第 %1 版，请换一个切入角度重写，避免与上一版重复。\n")
                    .arg(variant + 1);
    }
    return user;
}

} // namespace

namespace Digital {

ApiClient::ApiClient(HttpClient *http)
    : m_http(http)
{
}

QString ApiClient::ttsModelForVoice(const DigitalData::DigitalVoice &voice)
{
    if (voice.cloned) {
        return voice.cloneModel.trimmed();
    }
    return QStringLiteral("seed-tts-2.0");
}

bool ApiClient::submitAvatarVideo(const QString &baseUrl, const QString &apiKey,
                                  const QString &videoUrl,
                                  const QString &audioUrl, bool extendVideo,
                                  QString *taskId, QString *error)
{
    if (!m_http) {
        if (error) {
            *error = QStringLiteral("数字人网关客户端未初始化。");
        }
        return false;
    }
    if (apiKey.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("尚未配置 API 密钥，请先在设置中填写。");
        }
        return false;
    }
    const QUrl url = endpoint(baseUrl, QStringLiteral("video/generations"));
    if (!url.isValid() || url.host().isEmpty()) {
        if (error) {
            *error = QStringLiteral("API 地址无效：%1").arg(baseUrl);
        }
        return false;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("model"), QStringLiteral("videoretalk"));
    payload.insert(QStringLiteral("video_url"), videoUrl);
    payload.insert(QStringLiteral("audio_url"), audioUrl);
    payload.insert(QStringLiteral("video_extension"), extendVideo);

    const HttpResponse response =
        m_http->postJson(url, payload, bearer(apiKey), 120000);
    if (!response.isHttpOk()
        || response.json.value(QStringLiteral("error")).isObject()) {
        if (error) {
            *error = QStringLiteral("提交数字人任务失败：%1").arg(apiError(response));
        }
        return false;
    }
    QString id = response.json.value(QStringLiteral("task_id")).toString();
    if (id.isEmpty()) {
        id = response.json.value(QStringLiteral("id")).toString();
    }
    if (id.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("数字人任务提交成功，但未返回任务号。");
        }
        return false;
    }
    if (taskId) {
        *taskId = id.trimmed();
    }
    return true;
}

bool ApiClient::pollAvatarVideo(const QString &baseUrl, const QString &apiKey,
                                const QString &taskId, AvatarTaskStatus *status,
                                QString *error,
                                const std::function<bool()> &shouldAbort)
{
    if (!m_http || taskId.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("数字人任务号为空，无法查询结果。");
        }
        return false;
    }
    QUrl url = endpoint(baseUrl,
                        QStringLiteral("video/generations/%1").arg(taskId));
    if (!url.isValid() || url.host().isEmpty()) {
        if (error) {
            *error = QStringLiteral("API 地址无效：%1").arg(baseUrl);
        }
        return false;
    }

    Q_UNUSED(shouldAbort);
    const QVector<QPair<QByteArray, QByteArray>> headers = {
        {QByteArrayLiteral("Authorization"), bearer(apiKey)},
        {QByteArrayLiteral("x-api-key"), apiKey.trimmed().toUtf8()}};
    const HttpResponse response = m_http->getWithHeaders(url, headers, 60000);
    if (!response.isHttpOk()) {
        if (error) {
            *error = QStringLiteral("查询数字人任务失败：%1").arg(apiError(response));
        }
        return false;
    }

    if (status) {
        status->status =
            response.json.value(QStringLiteral("status")).toString().trimmed();
        status->progress =
            qBound(0, response.json.value(QStringLiteral("progress")).toInt(), 100);
        status->videoUrl =
            response.json.value(QStringLiteral("video_url")).toString().trimmed();
        if (status->videoUrl.isEmpty()) {
            const QJsonArray data =
                response.json.value(QStringLiteral("data")).toArray();
            if (!data.isEmpty()) {
                status->videoUrl = data.first()
                                       .toObject()
                                       .value(QStringLiteral("url"))
                                       .toString()
                                       .trimmed();
            }
        }
        const QJsonValue errorValue =
            response.json.value(QStringLiteral("error"));
        if (errorValue.isString()) {
            status->error = errorValue.toString().trimmed();
        } else {
            status->error =
                errorValue.toObject()
                    .value(QStringLiteral("message"))
                    .toString()
                    .trimmed();
        }
    }
    return true;
}

bool ApiClient::synthesizeSpeech(const QString &baseUrl, const QString &apiKey,
                                 const QString &text,
                                 const DigitalData::DigitalVoice &voice,
                                 double speed, const QString &outputPath,
                                 QString *error,
                                 const StatusCallback &onStatus)
{
    if (!m_http || outputPath.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("语音合成客户端未初始化。");
        }
        return false;
    }
    if (apiKey.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("配音需要 API 密钥，请先在设置中填写。");
        }
        return false;
    }
    const QString input = text.trimmed();
    if (input.isEmpty()) {
        if (error) {
            *error = QStringLiteral("口播文案为空，无法合成配音。");
        }
        return false;
    }
    const QString model = ttsModelForVoice(voice);
    if (model.isEmpty() || voice.id.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral(
                "当前音色缺少合成模型，已失效的克隆音色请重新克隆。");
        }
        return false;
    }
    if (voice.cloned && voice.id.endsWith(QLatin1String("_uranus_bigtts"))) {
        if (error) {
            *error = QStringLiteral(
                "克隆音色「%1」与语音模型不配套，请重新克隆。").arg(voice.name);
        }
        return false;
    }
    if (!voice.cloned
        && !voice.id.endsWith(QLatin1String("_uranus_bigtts"))) {
        if (error) {
            *error = QStringLiteral(
                "预置音色「%1」与语音模型不配套，请在音色库重新选择。")
                         .arg(voice.name);
        }
        return false;
    }

    const QUrl url = endpoint(baseUrl, QStringLiteral("audio/speech"));
    if (!url.isValid() || url.host().isEmpty()) {
        if (error) {
            *error = QStringLiteral("API 地址无效：%1").arg(baseUrl);
        }
        return false;
    }
    if (onStatus) {
        onStatus(QStringLiteral("正在合成配音…"));
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("model"), model);
    payload.insert(QStringLiteral("input"), input);
    payload.insert(QStringLiteral("voice"), voice.id);
    payload.insert(QStringLiteral("response_format"), QStringLiteral("mp3"));
    payload.insert(QStringLiteral("speed"),
                   DigitalData::clampVoiceSpeed(speed));

    const HttpResponse response =
        m_http->postJson(url, payload, bearer(apiKey), 10 * 60 * 1000);
    if (!response.isHttpOk() || response.body.isEmpty()) {
        if (error) {
            *error = QStringLiteral("配音合成失败：%1").arg(apiError(response));
        }
        return false;
    }
    // 失败时网关返回 JSON 错误体（HTTP 也可能为 200）；音频不会被解析成 JSON。
    if (!response.json.isEmpty()
        && response.json.contains(QStringLiteral("error"))) {
        if (error) {
            *error = QStringLiteral("配音合成失败：%1").arg(apiError(response));
        }
        return false;
    }
    const QFileInfo info(outputPath);
    if (!QDir().mkpath(info.absolutePath())) {
        if (error) {
            *error = QStringLiteral("无法创建配音目录：%1").arg(info.absolutePath());
        }
        return false;
    }
    QSaveFile file(outputPath);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(response.body) != response.body.size() || !file.commit()) {
        if (error) {
            *error = QStringLiteral("无法写入配音文件：%1").arg(outputPath);
        }
        return false;
    }
    QFile written(outputPath);
    if (!written.open(QIODevice::ReadOnly) || written.size() < 1024) {
        written.close();
        QFile::remove(outputPath);
        if (error) {
            *error = QStringLiteral("配音文件为空，请检查音色与模型是否配套。");
        }
        return false;
    }
    return true;
}

bool ApiClient::createClonedVoice(const QString &baseUrl,
                                  const QString &apiKey,
                                  const QString &samplePath,
                                  const QString &name, const QString &model,
                                  VoiceCloneStatus *status, QString *error)
{
    if (!m_http || samplePath.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("人声样本为空，无法克隆音色。");
        }
        return false;
    }
    const QUrl url = endpoint(baseUrl, QStringLiteral("audio/voices"));
    if (!url.isValid() || url.host().isEmpty()) {
        if (error) {
            *error = QStringLiteral("API 地址无效：%1").arg(baseUrl);
        }
        return false;
    }

    const QString suffix = QFileInfo(samplePath).suffix().toLower();
    QString mime = QStringLiteral("audio/mpeg");
    if (suffix == QLatin1String("wav")) {
        mime = QStringLiteral("audio/wav");
    } else if (suffix == QLatin1String("m4a")
               || suffix == QLatin1String("mp4")) {
        mime = QStringLiteral("audio/mp4");
    }

    const HttpResponse response = m_http->postMultipart(
        url,
        {{QStringLiteral("name"), name.trimmed()},
         {QStringLiteral("model"), model}},
        samplePath, mime, bearer(apiKey), 10 * 60 * 1000);
    if (!response.isHttpOk()) {
        if (error) {
            *error = QStringLiteral("创建克隆音色失败：%1").arg(apiError(response));
        }
        return false;
    }
    const QString voiceId =
        response.json.value(QStringLiteral("voice_id")).toString().trimmed();
    if (voiceId.isEmpty()) {
        if (error) {
            *error = QStringLiteral("创建克隆音色成功，但未返回音色 ID。");
        }
        return false;
    }
    if (status) {
        status->voiceId = voiceId;
        status->name = response.json.value(QStringLiteral("name")).toString();
        status->model = response.json.value(QStringLiteral("model")).toString();
        status->status =
            response.json.value(QStringLiteral("status")).toString().trimmed();
        if (status->model.isEmpty()) {
            status->model = model;
        }
    }
    return true;
}

bool ApiClient::clonedVoiceStatus(const QString &baseUrl,
                                  const QString &apiKey,
                                  const QString &voiceId,
                                  VoiceCloneStatus *status, QString *error,
                                  const std::function<bool()> &shouldAbort)
{
    if (!m_http || voiceId.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("音色 ID 为空，无法查询状态。");
        }
        return false;
    }
    const QUrl url = endpoint(
        baseUrl, QStringLiteral("audio/voices/%1").arg(voiceId));
    Q_UNUSED(shouldAbort);
    const QVector<QPair<QByteArray, QByteArray>> headers = {
        {QByteArrayLiteral("Authorization"), bearer(apiKey)},
        {QByteArrayLiteral("x-api-key"), apiKey.trimmed().toUtf8()}};
    const HttpResponse response = m_http->getWithHeaders(url, headers, 60000);
    if (!response.isHttpOk()) {
        if (error) {
            *error = QStringLiteral("查询克隆音色状态失败：%1")
                         .arg(apiError(response));
        }
        return false;
    }
    if (status) {
        status->voiceId =
            response.json.value(QStringLiteral("voice_id")).toString();
        status->name = response.json.value(QStringLiteral("name")).toString();
        status->model = response.json.value(QStringLiteral("model")).toString();
        status->status =
            response.json.value(QStringLiteral("status")).toString().trimmed();
    }
    return true;
}

bool ApiClient::alignCaptions(const QString &apiKey, const QString &audioUrl,
                              const QString &text, int maxCharsPerLine,
                              QVector<AlignedCaption> *captions, QString *error)
{
    if (!m_http) {
        if (error) {
            *error = QStringLiteral("字幕对齐客户端未初始化。");
        }
        return false;
    }
    if (apiKey.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("字幕对齐需要 API 密钥。");
        }
        return false;
    }
    if (audioUrl.trimmed().isEmpty() || text.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("字幕对齐缺少音频或文案。");
        }
        return false;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("audio_url"), audioUrl);
    payload.insert(QStringLiteral("text"), text);
    payload.insert(QStringLiteral("max_chars_per_line"),
                   qBound(6, maxCharsPerLine, 30));
    payload.insert(QStringLiteral("apiKey"), apiKey.trimmed());

    const HttpResponse response = m_http->postJson(
        autosubrtEndpoint(QStringLiteral("asr/text/align")), payload,
        QByteArray(), 10 * 60 * 1000);
    if (!response.isHttpOk()) {
        if (error) {
            *error = QStringLiteral("字幕对齐请求失败：%1").arg(apiError(response));
        }
        return false;
    }
    const int code =
        response.json.value(QStringLiteral("code")).toInt(-1);
    if (code != 0) {
        if (error) {
            const QString message = response.json
                                        .value(QStringLiteral("message"))
                                        .toString()
                                        .trimmed();
            *error = httpErrorMessage(
                response, message.isEmpty()
                              ? QStringLiteral("字幕对齐失败：错误码 %1").arg(code)
                              : QStringLiteral("字幕对齐失败：%1").arg(message));
        }
        return false;
    }

    const QJsonObject data =
        response.json.value(QStringLiteral("data")).toObject();
    const QJsonArray texts = data.value(QStringLiteral("texts")).toArray();
    const QJsonArray timelines =
        data.value(QStringLiteral("timelines")).toArray();
    QVector<AlignedCaption> result;
    const int count = qMin(texts.size(), timelines.size());
    for (int index = 0; index < count; ++index) {
        const QString line = texts.at(index).toString().trimmed();
        const QJsonObject timeline = timelines.at(index).toObject();
        const qint64 start = qint64(
            timeline.value(QStringLiteral("start")).toDouble());
        const qint64 end =
            qint64(timeline.value(QStringLiteral("end")).toDouble());
        if (line.isEmpty() || end <= start) {
            continue;
        }
        result.append({start, end, line});
    }
    if (result.isEmpty()) {
        if (error) {
            *error = QStringLiteral("字幕对齐没有返回有效时间线。");
        }
        return false;
    }
    if (captions) {
        *captions = result;
    }
    return true;
}

bool ApiClient::generateScript(const QString &baseUrl, const QString &apiKey,
                               const QString &prompt, int variant,
                               ScriptResult *result, QString *error,
                               const StatusCallback &onStatus)
{
    if (!m_http || !result) {
        if (error) {
            *error = QStringLiteral("AI 写稿客户端未初始化。");
        }
        return false;
    }
    if (apiKey.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("AI 写稿需要 API 密钥，请先在设置中填写。");
        }
        return false;
    }
    if (prompt.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("请先输入口播主题或参考文案。");
        }
        return false;
    }
    const QUrl url = endpoint(baseUrl, QStringLiteral("chat/completions"));
    if (!url.isValid() || url.host().isEmpty()) {
        if (error) {
            *error = QStringLiteral("API 地址无效：%1").arg(baseUrl);
        }
        return false;
    }

    QJsonArray messages;
    QJsonObject system;
    system.insert(QStringLiteral("role"), QStringLiteral("system"));
    system.insert(QStringLiteral("content"), scriptSystemPrompt());
    messages.append(system);
    QJsonObject user;
    user.insert(QStringLiteral("role"), QStringLiteral("user"));
    user.insert(QStringLiteral("content"), scriptUserPrompt(prompt, variant));
    messages.append(user);

    QJsonObject payload;
    payload.insert(QStringLiteral("model"), QString::fromLatin1(kScriptModel));
    payload.insert(QStringLiteral("messages"), messages);
    payload.insert(QStringLiteral("temperature"), 0.85);
    payload.insert(QStringLiteral("max_tokens"), 2000);
    payload.insert(QStringLiteral("stream"), false);

    if (onStatus) {
        onStatus(QStringLiteral("正在按提示词撰写口播稿…"));
    }
    const HttpResponse response =
        m_http->postJson(url, payload, bearer(apiKey), 180000);
    if (!response.isHttpOk()
        || response.json.value(QStringLiteral("error")).isObject()) {
        if (error) {
            *error = QStringLiteral("AI 写稿失败：%1").arg(apiError(response));
        }
        return false;
    }

    QString content;
    const QJsonArray choices =
        response.json.value(QStringLiteral("choices")).toArray();
    if (!choices.isEmpty()) {
        const QJsonObject message =
            choices.first().toObject().value(QStringLiteral("message")).toObject();
        content = contentText(message.value(QStringLiteral("content")));
    }
    if (content.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("AI 没有返回口播稿，请稍后重试。");
        }
        return false;
    }

    ScriptResult parsed;
    const QString cleaned = stripMarkdownFence(content);
    const QString objectText = extractJsonObject(cleaned);
    bool parsedJson = false;
    if (!objectText.isEmpty()) {
        QJsonParseError parseError;
        const QJsonDocument document =
            QJsonDocument::fromJson(objectText.toUtf8(), &parseError);
        if (parseError.error == QJsonParseError::NoError
            && document.isObject()) {
            const QJsonObject object = document.object();
            parsed.script =
                object.value(QStringLiteral("script")).toString();
            parsed.title = object.value(QStringLiteral("title")).toString();
            parsed.description =
                object.value(QStringLiteral("description")).toString();
            for (const QJsonValue &topic :
                 object.value(QStringLiteral("topics")).toArray()) {
                const QString text = topic.toString().trimmed();
                if (!text.isEmpty()) {
                    parsed.topics.append(text);
                }
            }
            parsedJson = !parsed.script.trimmed().isEmpty();
        }
    }
    if (!parsedJson) {
        // 模型偶尔只输出纯文本；正文本身就是口播稿，不能直接判失败。
        parsed.script = cleaned;
    }
    parsed.script = cleanScript(parsed.script);
    if (parsed.script.isEmpty()) {
        if (error) {
            *error = QStringLiteral("AI 返回的口播稿为空，请重试。");
        }
        return false;
    }
    if (parsed.title.trimmed().isEmpty()) {
        parsed.title = parsed.script.split(QLatin1Char('\n')).value(0).left(16);
    }
    if (parsed.description.trimmed().isEmpty()) {
        parsed.description =
            parsed.script.left(80).replace(QLatin1Char('\n'), QString());
    }
    if (onStatus) {
        onStatus(QStringLiteral("口播稿已生成"));
    }
    *result = parsed;
    return true;
}

} // namespace Digital

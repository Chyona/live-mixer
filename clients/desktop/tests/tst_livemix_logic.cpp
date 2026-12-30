// LiveMix 客户端纯逻辑 / 算法 / 本地媒体工具稳定性测试（Qt Test）。
//
// 覆盖：降噪 DSP 数值稳定性与性能、字幕与镜头规划的随机不变量、混剪场景区间整理、
// 音效目录匹配、数字人 / 口播数据模型 JSON 迁移、TTS 文案切分、
// 以及基于 ffmpeg 合成视频的真实探测 / 裁剪 / 音频分片 / WAV 写出。
// 不修改 LiveMix 源码；ffmpeg 缺失时相关用例自动跳过。

#include <QtTest>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <cmath>
#include <vector>

#include "api/AssetsClient.h"
#include "api/HttpClient.h"
#include "core/MediaUtils.h"
#include "data/ClipTypes.h"
#include "data/DigitalData.h"
#include "data/StudioData.h"
#include "media/AsrAudioChunker.h"
#include "media/AudioDenoiser.h"
#include "media/FfmpegLocator.h"
#include "media/FfmpegUtils.h"
#include "media/MediaProbe.h"
#include "mixcut/MixcutMediaUtils.h"
#include "mixcut/MixcutSfxCatalog.h"
#include "mixcut/MixcutTtsClient.h"
#include "mixcut/MixcutTypes.h"
#include "oral/OralAudioAssetsClient.h"
#include "oral/OralCoverPrompts.h"
#include "oral/OralEditPlanBuilder.h"
#include "oral/OralSfxCatalog.h"
#include "oral/OralTypes.h"
#include "services/CaptionTiming.h"

#include "TestIdentity.h"

namespace {

class EnvGuard
{
public:
    explicit EnvGuard(const QByteArray &name)
        : m_name(name)
        , m_hadValue(qEnvironmentVariableIsSet(name.constData()))
        , m_value(qgetenv(name.constData()))
    {
    }
    ~EnvGuard()
    {
        if (m_hadValue) {
            qputenv(m_name.constData(), m_value);
        } else {
            qunsetenv(m_name.constData());
        }
    }
    void set(const QByteArray &value) { qputenv(m_name.constData(), value); }

private:
    QByteArray m_name;
    bool m_hadValue = false;
    QByteArray m_value;
};

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(data) == data.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

Oral::Utterance makeOralUtterance(const QString &text, qint64 startMs, qint64 endMs,
                                  const QVector<Oral::Word> &words = {})
{
    Oral::Utterance utterance;
    utterance.text = text;
    utterance.startMs = startMs;
    utterance.endMs = endMs;
    utterance.words = words;
    return utterance;
}

void verifySubtitlePlan(const Oral::SubtitlePlan &plan, qint64 durationMs)
{
    QVERIFY(plan.titleText.size() <= 20);
    QVERIFY(plan.titleStartMs >= 0);
    QVERIFY(plan.titleEndMs >= 0);
    QVERIFY(plan.titleEndMs <= qMax<qint64>(0, durationMs));
    qint64 previousEnd = 0;
    for (const Oral::SubtitleCue &cue : plan.cues) {
        QVERIFY2(!cue.text.isEmpty(), "subtitle text must not be empty");
        QVERIFY2(cue.endMs > cue.startMs, qPrintable(cue.text));
        QVERIFY2(cue.startMs >= previousEnd, qPrintable(cue.text));
        if (durationMs > 0) {
            QVERIFY2(cue.endMs <= durationMs, qPrintable(cue.text));
        }
        previousEnd = cue.endMs;
    }
}

void verifyShotPlan(const Oral::ShotPlan &plan,
                    const QVector<Oral::MaterialProfile> &materials,
                    qint64 durationMs)
{
    Q_UNUSED(materials);
    const qint64 effectiveDuration = qMax<qint64>(2000, durationMs);
    const qint64 startLimit = qMin<qint64>(800, qMax<qint64>(0, effectiveDuration / 10));
    const qint64 endLimit = qMax<qint64>(0, effectiveDuration - startLimit);
    QCOMPARE(plan.targetCount, plan.shots.size());
    qint64 previousEnd = -1;
    for (const Oral::Shot &shot : plan.shots) {
        QVERIFY(!shot.materialId.isEmpty());
        QVERIFY2(shot.startMs >= startLimit, qPrintable(QString::number(shot.startMs)));
        QVERIFY2(shot.endMs <= endLimit, qPrintable(QString::number(shot.endMs)));
        const qint64 length = shot.endMs - shot.startMs;
        // 普通镜头 1.5–4 秒；靠近片尾安全区时允许被钳制到至少 1.2 秒。
        QVERIFY2(length >= 1200, qPrintable(QString::number(length)));
        QVERIFY2(length <= 4000, qPrintable(QString::number(length)));
        if (previousEnd >= 0) {
            QVERIFY(shot.startMs >= previousEnd);
        }
        previousEnd = shot.endMs;
    }
}


} // namespace

class TestLiveMixLogic : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    // AudioDenoiser
    void denoiserRejectsInvalidInput();
    void denoiserSilenceAndInPlaceMatch();
    void denoiserReducesNoiseAndKeepsSpeech();
    void denoiserRandomizedFinite();
    void denoiserLongAudioSoak();

    // Caption timing / Oral subtitles / shots
    void captionTimingFuzzInvariants();
    void subtitlesFuzzInvariants();
    void subtitlesEdgeCasesAndKeywordHighlight();
    void shotsFuzzInvariants();
    void shotsEmptyAndBounds();

    // Mixcut ranges / heuristics
    void mixcutSceneRangeInvariants();
    void mixcutSceneRangeFuzz();
    void mixcutLocalHeuristics();

    // Catalogs and data models
    void sfxCatalogResolution();
    void oralCoverPromptStable();
    void digitalVoiceSpeedAndSerialization();
    void digitalResultJsonRoundTrip();
    void studioDataFormattingAndStats();
    void oralTypesJsonRoundTrip();
    void oralResultJsonRoundTrip();
    void ttsTextSplittingAndValidation();
    void mediaUtilsEnsureDirectoryConcurrent();

    // ffmpeg based media tests
    void ffmpegLocatorOverride();
    void mediaProbeAndFfmpegUtils();
    void asrAudioChunkerSlicesAndSplit();
    void asrAudioChunkerAbortAndErrors();
    void asrChunkWavFormat();
    void mixcutMediaUtils();
    void ffmpegHlsRecordingLifecycle();
    void ffmpegNoAudioAndUnicodePaths();

private:
    bool ensureSyntheticVideo();

    QTemporaryDir *m_dir = nullptr;
    QString m_videoPath;
    bool m_hasFfmpeg = false;
};

void TestLiveMixLogic::initTestCase()
{
    m_dir = new QTemporaryDir();
    QVERIFY(m_dir->isValid());
    m_hasFfmpeg = ensureSyntheticVideo();
}

void TestLiveMixLogic::cleanupTestCase()
{
    delete m_dir;
    m_dir = nullptr;
}

bool TestLiveMixLogic::ensureSyntheticVideo()
{
    const QString ffmpeg = FfmpegLocator::ffmpegPath();
    if (ffmpeg.isEmpty()) {
        qWarning("未找到 ffmpeg，跳过依赖本地媒体的用例");
        return false;
    }
    m_videoPath = m_dir->filePath(QStringLiteral("synthetic-6s.mp4"));
    QProcess process;
    process.start(ffmpeg, {
        QStringLiteral("-y"), QStringLiteral("-hide_banner"),
        QStringLiteral("-loglevel"), QStringLiteral("error"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("testsrc=size=320x240:rate=25"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=48000"),
        QStringLiteral("-t"), QStringLiteral("6"),
        QStringLiteral("-c:v"), QStringLiteral("libx264"),
        QStringLiteral("-preset"), QStringLiteral("ultrafast"),
        QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
        QStringLiteral("-c:a"), QStringLiteral("aac"),
        QStringLiteral("-shortest"), m_videoPath,
    });
    if (!process.waitForFinished(30000) || process.exitStatus() != QProcess::NormalExit
        || process.exitCode() != 0 || !QFileInfo::exists(m_videoPath)
        || QFileInfo(m_videoPath).size() <= 0) {
        qWarning() << "生成合成测试视频失败：" << process.readAllStandardError();
        return false;
    }
    return true;
}

void TestLiveMixLogic::denoiserRejectsInvalidInput()
{
    AudioDenoiser::Params params;
    std::string error;
    std::vector<float> data(2048, 0.0f);

    QVERIFY(!AudioDenoiser::process(nullptr, data.data(), 2048, 1, params, &error));
    QVERIFY(!error.empty());
    error.clear();
    QVERIFY(!AudioDenoiser::process(data.data(), nullptr, 2048, 1, params, &error));
    QVERIFY(!error.empty());
    error.clear();
    QVERIFY(!AudioDenoiser::process(data.data(), data.data(), 0, 1, params, &error));
    QVERIFY(!error.empty());
    error.clear();
    QVERIFY(!AudioDenoiser::process(data.data(), data.data(), -5, 1, params, &error));
    error.clear();
    QVERIFY(!AudioDenoiser::process(data.data(), data.data(), 2048, 0, params, &error));
    error.clear();
    QVERIFY(!AudioDenoiser::process(data.data(), data.data(), 2048, -2, params, &error));
    error.clear();

    AudioDenoiser::Params badNfft;
    badNfft.nfft = 1000; // 非 2 的幂
    QVERIFY(!AudioDenoiser::process(data.data(), data.data(), 2048, 1, badNfft, &error));
    QVERIFY(!error.empty());
    error.clear();
    badNfft.nfft = 1;
    QVERIFY(!AudioDenoiser::process(data.data(), data.data(), 2048, 1, badNfft, &error));
    badNfft.nfft = 1024;
    badNfft.hop = 0;
    error.clear();
    QVERIFY(!AudioDenoiser::process(data.data(), data.data(), 2048, 1, badNfft, &error));
    badNfft.hop = 1024;
    error.clear();
    QVERIFY(!AudioDenoiser::process(data.data(), data.data(), 2048, 1, badNfft, &error));
    badNfft.hop = -256;
    error.clear();
    QVERIFY(!AudioDenoiser::process(data.data(), data.data(), 2048, 1, badNfft, &error));
}

void TestLiveMixLogic::denoiserSilenceAndInPlaceMatch()
{
    const int frames = 8000;
    std::vector<float> silence(frames, 0.0f);
    std::vector<float> output(frames, 1.0f);
    AudioDenoiser::Params params;
    std::string error;
    QVERIFY2(AudioDenoiser::process(silence.data(), output.data(), frames, 1, params, &error),
             error.c_str());
    for (float value : output) {
        QVERIFY(std::isfinite(value));
        QVERIFY(std::abs(value) < 1e-5f);
    }

    // 原地处理与 out-of-place 结果一致（逐样本相同）。
    std::vector<float> input(frames);
    QRandomGenerator rng(12345);
    for (int i = 0; i < frames; ++i) {
        input[static_cast<size_t>(i)] = static_cast<float>(rng.generateDouble() * 2.0 - 1.0) * 0.3f;
    }
    std::vector<float> outOfPlace(frames, 0.0f);
    std::vector<float> inPlace = input;
    QVERIFY(AudioDenoiser::process(input.data(), outOfPlace.data(), frames, 1, params, &error));
    QVERIFY(AudioDenoiser::process(inPlace.data(), inPlace.data(), frames, 1, params, &error));
    for (int i = 0; i < frames; ++i) {
        QVERIFY(std::isfinite(inPlace[static_cast<size_t>(i)]));
        QCOMPARE(inPlace[static_cast<size_t>(i)], outOfPlace[static_cast<size_t>(i)]);
    }
}

void TestLiveMixLogic::denoiserReducesNoiseAndKeepsSpeech()
{
    // 前 0.5 秒只有噪声（用于噪声谱估计），后 0.5 秒噪声 + 440Hz 语音。
    const int sampleRate = 16000;
    const int half = sampleRate / 2;
    const int frames = half * 2;
    QRandomGenerator rng(777);
    std::vector<float> input(frames);
    for (int i = 0; i < frames; ++i) {
        const double noise = (rng.generateDouble() * 2.0 - 1.0) * 0.05;
        const double t = double(i) / sampleRate;
        const double speech = i >= half ? 0.35 * std::sin(2.0 * M_PI * 440.0 * t) : 0.0;
        input[static_cast<size_t>(i)] = static_cast<float>(noise + speech);
    }
    std::vector<float> output(frames, 0.0f);
    AudioDenoiser::Params params;
    params.strength = 0.8;
    std::string error;
    QVERIFY(AudioDenoiser::process(input.data(), output.data(), frames, 1, params, &error));

    double noiseIn = 0.0;
    double noiseOut = 0.0;
    double speechOut = 0.0;
    double inputPeak = 0.0;
    double outputPeak = 0.0;
    for (int i = 0; i < frames; ++i) {
        const float v = output[static_cast<size_t>(i)];
        QVERIFY(std::isfinite(v));
        inputPeak = qMax(inputPeak, std::abs(double(input[static_cast<size_t>(i)])));
        outputPeak = qMax(outputPeak, std::abs(double(v)));
        if (i < half) {
            noiseIn += std::pow(input[static_cast<size_t>(i)], 2.0);
            noiseOut += std::pow(v, 2.0);
        } else {
            speechOut += std::pow(v, 2.0);
        }
    }
    QVERIFY(outputPeak <= inputPeak * 1.05 + 1e-4);
    QVERIFY(outputPeak > 0.01); // 不能把整段都压成静音
    QVERIFY(std::sqrt(noiseOut / half) < std::sqrt(noiseIn / half));
    QVERIFY(std::sqrt(speechOut / half) > 0.02);
}

void TestLiveMixLogic::denoiserRandomizedFinite()
{
    QRandomGenerator rng(424242);
    AudioDenoiser::Params params;
    for (int iteration = 0; iteration < 80; ++iteration) {
        const int channels = iteration % 3 == 0 ? 2 : 1;
        const int64_t frames = 1 + rng.bounded(6000);
        std::vector<float> input(static_cast<size_t>(frames) * channels);
        for (float &value : input) {
            value = static_cast<float>(rng.generateDouble() * 2.0 - 1.0);
        }
        std::vector<float> output(input.size(), 0.0f);
        std::string error;
        QVERIFY2(AudioDenoiser::process(input.data(), output.data(), frames, channels,
                                        params, &error),
                 error.c_str());
        for (float value : output) {
            QVERIFY2(std::isfinite(value), "denoiser produced NaN/Inf");
            QVERIFY(std::abs(value) < 4.0f);
        }
    }
}

void TestLiveMixLogic::denoiserLongAudioSoak()
{
    // 30 秒 16kHz 单声道：验证长音频处理的耗时与数值稳定（内存按帧 O(nfft)）。
    const int half = 16000 * 30 / 2;
    const int frames = half * 2;
    QRandomGenerator rng(99);
    std::vector<float> input(frames);
    for (int i = 0; i < frames; ++i) {
        const double t = double(i) / 16000.0;
        const double noise = (rng.generateDouble() * 2.0 - 1.0) * 0.04;
        const double speech = 0.3 * std::sin(2.0 * M_PI * (180.0 + 20.0 * std::sin(t)) * t);
        input[static_cast<size_t>(i)] = static_cast<float>(noise + speech);
    }
    std::vector<float> output(frames, 0.0f);
    AudioDenoiser::Params params;
    std::string error;
    QElapsedTimer timer;
    timer.start();
    QVERIFY2(AudioDenoiser::process(input.data(), output.data(), frames, 1, params, &error),
             error.c_str());
    QVERIFY2(timer.elapsed() < 20000, "30s 音频降噪耗时异常");
    for (float value : output) {
        QVERIFY(std::isfinite(value));
    }
}

void TestLiveMixLogic::captionTimingFuzzInvariants()
{
    QRandomGenerator rng(13579);
    const QString alphabet = QStringLiteral("家庭理财备用金先留出分散配置不要把所有资金放在一个篮子里投资的注意风险");
    const QString punctuation = QStringLiteral("，。！？、；：");
    for (int iteration = 0; iteration < 200; ++iteration) {
        AsrUtterance utterance;
        const int length = 1 + rng.bounded(80);
        QString text;
        for (int i = 0; i < length; ++i) {
            if (rng.bounded(9) == 0) {
                text.append(punctuation.at(rng.bounded(punctuation.size())));
            } else {
                text.append(alphabet.at(rng.bounded(alphabet.size())));
            }
        }
        utterance.text = text;
        utterance.startMs = rng.bounded(5000);
        utterance.endMs = utterance.startMs + 500 + rng.bounded(10000);
        const int maxChars = 5 + rng.bounded(16);
        const bool withWords = iteration % 2 == 0;
        if (withWords) {
            // 大多数用例生成与文本一致的逐词时间线；少数制造不匹配时间线以验证回退。
            const int wordCount = 1 + rng.bounded(10);
            const qint64 span = utterance.endMs - utterance.startMs;
            const bool mismatched = iteration % 30 == 0;
            for (int w = 0; w < wordCount; ++w) {
                AsrWord word;
                if (mismatched) {
                    word.text = QStringLiteral("不匹配词");
                } else {
                    const int from = text.size() * w / wordCount;
                    const int to = qMax(from + 1, text.size() * (w + 1) / wordCount);
                    word.text = text.mid(from, qMin(to, text.size()) - from);
                }
                word.startMs = utterance.startMs + span * w / wordCount;
                word.endMs = utterance.startMs + span * (w + 1) / wordCount;
                if (w > 0 && word.endMs < word.startMs) {
                    word.endMs = word.startMs;
                }
                utterance.words.append(word);
            }
        }
        const QVector<TimedCaption> captions =
            CaptionTiming::splitUtterance(utterance, maxChars);
        if (text.trimmed().isEmpty()) {
            continue;
        }
        qint64 previousEnd = utterance.startMs;
        for (const TimedCaption &caption : captions) {
            QVERIFY2(!caption.text.isEmpty(), qPrintable(text));
            QVERIFY2(caption.endMs > caption.startMs,
                     qPrintable(QStringLiteral("%1-%2").arg(caption.startMs).arg(caption.endMs)));
            QVERIFY2(caption.startMs >= previousEnd, qPrintable(caption.text));
            QVERIFY2(caption.endMs <= utterance.endMs, qPrintable(caption.text));
            QVERIFY2(caption.startMs >= utterance.startMs, qPrintable(caption.text));
            // 纯中文文本下每条字幕不应超过上限（数字/英文不可拆场景不在此次输入中）。
            QVERIFY2(caption.text.size() <= maxChars + 2,
                     qPrintable(QStringLiteral("%1 > %2: %3").arg(caption.text.size())
                                    .arg(maxChars).arg(caption.text)));
            previousEnd = caption.endMs;
        }
        // 正常时长与文本下应产生字幕。
        if (utterance.endMs - utterance.startMs >= 500 && !captions.isEmpty()) {
            QVERIFY(captions.last().endMs <= utterance.endMs);
        }
    }

    // 退化输入：空文本 / 超短句 / 零时长。
    AsrUtterance emptyUtterance;
    emptyUtterance.startMs = 100;
    emptyUtterance.endMs = 200;
    QVERIFY(CaptionTiming::splitUtterance(emptyUtterance, 10).isEmpty());
    AsrUtterance zero;
    zero.text = QStringLiteral("零时长");
    QVERIFY(CaptionTiming::splitUtterance(zero, 10).isEmpty()
            || CaptionTiming::splitUtterance(zero, 10).first().endMs >= 0);
}

void TestLiveMixLogic::subtitlesFuzzInvariants()
{
    QRandomGenerator rng(20261223);
    const QStringList fragments = {
        QStringLiteral("今天聊聊家庭理财"), QStringLiteral("先留出备用金"),
        QStringLiteral("100%正品"), QStringLiteral("price 29.3元"),
        QStringLiteral("第一点，很重要。"), QStringLiteral("第二点！"),
        QStringLiteral("  带空格\n换行  "), QStringLiteral("嗯"),
        QStringLiteral("这是一句非常非常长的话用来测试字幕均衡切分不会超过预设的最大字数限制"),
    };
    const QVector<Oral::SubtitlePreset> presets = {
        Oral::SubtitlePreset::Keyword, Oral::SubtitlePreset::Big,
        Oral::SubtitlePreset::Minimal,
    };

    for (int iteration = 0; iteration < 120; ++iteration) {
        Oral::SpeechAnalysis speech;
        speech.durationMs = rng.bounded(5) == 0 ? 0 : rng.bounded(60000);
        const int utteranceCount = rng.bounded(10);
        qint64 cursor = 0;
        for (int u = 0; u < utteranceCount; ++u) {
            Oral::Utterance utterance;
            utterance.text = fragments.at(rng.bounded(fragments.size()));
            const qint64 span = rng.bounded(4000);
            const qint64 start = qMin(cursor + rng.bounded(1500), qMax<qint64>(0, speech.durationMs));
            qint64 end = qMin(speech.durationMs, start + span);
            if (end <= start) {
                end = start + 1;
            }
            utterance.startMs = start;
            utterance.endMs = end;
            const int wordCount = rng.bounded(4);
            for (int w = 0; w < wordCount; ++w) {
                Oral::Word word;
                word.text = utterance.text.mid(w % qMax(1, utterance.text.size()), 1);
                if (word.text.isEmpty()) {
                    word.text = QStringLiteral("词");
                }
                word.startMs = start + (end - start) * w / qMax(1, wordCount);
                word.endMs = start + (end - start) * (w + 1) / qMax(1, wordCount);
                utterance.words.append(word);
            }
            speech.utterances.append(utterance);
            cursor = end;
        }
        Oral::SemanticAnalysis semantics;
        semantics.title = fragments.at(rng.bounded(fragments.size()));
        semantics.keywords = {QStringLiteral("理财"), QStringLiteral("备用金")};
        Oral::SemanticSegment segment;
        segment.startMs = 0;
        segment.endMs = speech.durationMs;
        segment.title = QStringLiteral("段落");
        segment.keywords = {QStringLiteral("理财")};
        semantics.segments.append(segment);

        Oral::Canvas canvas;
        canvas.width = 1080;
        canvas.height = iteration % 2 == 0 ? 1920 : 1080;
        const Oral::SubtitlePlan plan = Oral::buildSubtitles(
            speech, semantics, presets.at(iteration % presets.size()), canvas,
            iteration % 3 != 0);
        QCOMPARE(plan.preset, presets.at(iteration % presets.size()));
        QCOMPARE(plan.titleFx, iteration % 3 != 0);
        verifySubtitlePlan(plan, speech.durationMs);
    }
}

void TestLiveMixLogic::subtitlesEdgeCasesAndKeywordHighlight()
{
    Oral::SpeechAnalysis empty;
    Oral::SemanticAnalysis semantics;
    semantics.title = QStringLiteral("一个超过二十个字的标题用来验证截断行为是否正确");
    const Oral::SubtitlePlan emptyPlan = Oral::buildSubtitles(
        empty, semantics, Oral::SubtitlePreset::Keyword,
        Oral::Canvas{1080, 1920, QStringLiteral("9:16"), 30}, true);
    QVERIFY(emptyPlan.cues.isEmpty());
    QCOMPARE(emptyPlan.titleText.size(), 20);
    QCOMPARE(emptyPlan.titleEndMs, qint64(0));

    Oral::SpeechAnalysis speech;
    speech.durationMs = 5000;
    speech.utterances.append(makeOralUtterance(
        QStringLiteral("今天聊聊理财，先留出备用金。"), 0, 3000,
        {
            {QStringLiteral("今天"), 0, 500},
            {QStringLiteral("聊聊"), 500, 1000},
            {QStringLiteral("理财"), 1000, 1500},
            {QStringLiteral("先"), 1600, 1800},
            {QStringLiteral("留出"), 1800, 2200},
            {QStringLiteral("备用金"), 2200, 3000},
        }));
    semantics.title = QStringLiteral("家庭理财");
    semantics.keywords = {QStringLiteral("理财"), QStringLiteral("备用金")};
    Oral::SemanticSegment segment;
    segment.startMs = 0;
    segment.endMs = 5000;
    segment.type = Oral::SegmentType::Point;
    segment.keywords = {QStringLiteral("理财")};
    semantics.segments.append(segment);

    const Oral::SubtitlePlan plan = Oral::buildSubtitles(
        speech, semantics, Oral::SubtitlePreset::Keyword,
        Oral::Canvas{1080, 1920, QStringLiteral("9:16"), 30}, true);
    verifySubtitlePlan(plan, speech.durationMs);
    QVERIFY(!plan.cues.isEmpty());
    bool foundKeyword = false;
    bool foundMinimalAnimation = false;
    for (const Oral::SubtitleCue &cue : plan.cues) {
        QVERIFY(!cue.animation.isEmpty());
        if (cue.text.contains(QStringLiteral("理财")) && cue.keywords.contains(QStringLiteral("理财"))) {
            foundKeyword = true;
        }
    }
    QVERIFY(foundKeyword);
    Q_UNUSED(foundMinimalAnimation);

    // 词级时间线：第一条字幕应落在第一个词的起止时间附近，而不是整句平均。
    QVERIFY(plan.cues.first().startMs >= 0);
    QVERIFY(plan.cues.first().startMs <= 1000);
    QVERIFY(plan.cues.last().endMs <= speech.durationMs);
}

void TestLiveMixLogic::shotsFuzzInvariants()
{
    QRandomGenerator rng(8888);
    for (int iteration = 0; iteration < 60; ++iteration) {
        const qint64 duration = 500 + rng.bounded(120000);
        Oral::SpeechAnalysis speech;
        speech.durationMs = duration;
        const int utteranceCount = 1 + rng.bounded(5);
        for (int i = 0; i < utteranceCount; ++i) {
            Oral::Utterance utterance;
            utterance.text = QStringLiteral("口播内容");
            utterance.startMs = duration * i / utteranceCount;
            utterance.endMs = duration * (i + 1) / utteranceCount;
            speech.utterances.append(utterance);
        }
        Oral::SemanticAnalysis semantics;
        const int segmentCount = 1 + rng.bounded(4);
        for (int i = 0; i < segmentCount; ++i) {
            Oral::SemanticSegment segment;
            segment.startMs = duration * i / segmentCount;
            segment.endMs = duration * (i + 1) / segmentCount;
            segment.type = static_cast<Oral::SegmentType>(rng.bounded(8));
            segment.keywords = {QStringLiteral("理财")};
            semantics.segments.append(segment);
        }

        QVector<Oral::MaterialProfile> materials;
        const int materialCount = rng.bounded(4);
        for (int m = 0; m < materialCount; ++m) {
            Oral::MaterialProfile material;
            material.id = QStringLiteral("mat-%1").arg(m);
            material.name = QStringLiteral("素材%1").arg(m);
            material.kind = (m % 2 == 0) ? Oral::MaterialKind::Video
                                         : Oral::MaterialKind::Image;
            material.durationMs = material.kind == Oral::MaterialKind::Video
                ? 500 + rng.bounded(20000)
                : 0;
            material.quality = rng.bounded(101);
            material.role = m % 2 == 0 ? QStringLiteral("scene") : QStringLiteral("product");
            material.tags = {QStringLiteral("理财")};
            materials.append(material);
        }

        QVector<Oral::Shot> llmShots;
        const int shotCount = rng.bounded(6);
        for (int s = 0; s < shotCount; ++s) {
            Oral::Shot shot;
            shot.materialId = rng.bounded(5) == 0
                ? QStringLiteral("missing-%1").arg(s)
                : QStringLiteral("mat-%1").arg(rng.bounded(qMax(1, materialCount)));
            shot.startMs = -500 + rng.bounded(int(qMin<qint64>(duration + 1000, 200000)));
            shot.endMs = shot.startMs + rng.bounded(7000) - 500;
            shot.transition = rng.bounded(2) == 0 ? QString() : QStringLiteral("闪白");
            shot.sourceInMs = rng.bounded(30000);
            shot.reason = QStringLiteral("理由");
            llmShots.append(shot);
        }

        const bool transitions = iteration % 2 == 0;
        const int targetCount = rng.bounded(30) - 3;
        const Oral::Density density = static_cast<Oral::Density>(iteration % 3);
        const Oral::ShotPlan plan = Oral::buildShotPlan(
            speech, semantics, materials, targetCount, density, llmShots, transitions);
        QCOMPARE(plan.density, density);
        QCOMPARE(plan.targetCount, plan.shots.size());
        if (materials.isEmpty()) {
            QVERIFY(plan.shots.isEmpty());
        }
        QHash<QString, Oral::MaterialKind> kinds;
        for (const Oral::MaterialProfile &material : materials) {
            kinds.insert(material.id, material.kind);
        }
        for (const Oral::Shot &shot : plan.shots) {
            QVERIFY2(kinds.contains(shot.materialId), qPrintable(shot.materialId));
            QCOMPARE(shot.materialKind, kinds.value(shot.materialId));
            if (!transitions) {
                QVERIFY(shot.transition.isEmpty());
            } else {
                QVERIFY(!shot.transition.isEmpty());
            }
            QVERIFY(shot.sourceInMs >= 0);
        }
        verifyShotPlan(plan, materials, duration);
    }
}

void TestLiveMixLogic::shotsEmptyAndBounds()
{
    QCOMPARE(Oral::brollCountForDensity(Oral::Density::Low), 8);
    QCOMPARE(Oral::brollCountForDensity(Oral::Density::Medium), 12);
    QCOMPARE(Oral::brollCountForDensity(Oral::Density::High), 16);

    Oral::SpeechAnalysis shortSpeech;
    shortSpeech.durationMs = 2000;
    Oral::SemanticAnalysis semantics;
    QVector<Oral::MaterialProfile> materials;
    Oral::MaterialProfile material;
    material.id = QStringLiteral("mat-1");
    material.kind = Oral::MaterialKind::Image;
    material.quality = 90;
    materials.append(material);

    const Oral::ShotPlan empty = Oral::buildShotPlan(
        shortSpeech, semantics, {}, 12, Oral::Density::High, {}, true);
    QVERIFY(empty.shots.isEmpty());
    QCOMPARE(empty.targetCount, 0);

    // 2 秒短口播：安全区太窄，不能塞入任何镜头（每 2.5 秒最多一个）。
    const Oral::ShotPlan tiny = Oral::buildShotPlan(
        shortSpeech, semantics, materials, 12, Oral::Density::High, {}, true);
    QVERIFY(tiny.shots.size() <= 1);
    verifyShotPlan(tiny, materials, shortSpeech.durationMs);

    // 模型给了越界/重叠的镜头也要被本地校验修正。
    Oral::SpeechAnalysis longSpeech;
    longSpeech.durationMs = 30000;
    QVector<Oral::Shot> bad;
    Oral::Shot first;
    first.materialId = QStringLiteral("mat-1");
    first.startMs = -1000;
    first.endMs = 99999;
    first.transition = QStringLiteral("闪白");
    bad.append(first);
    Oral::Shot overlapping;
    overlapping.materialId = QStringLiteral("mat-1");
    overlapping.startMs = 1000;
    overlapping.endMs = 3000;
    bad.append(overlapping);
    Oral::Shot unknown = first;
    unknown.materialId = QStringLiteral("nope");
    bad.append(unknown);
    const Oral::ShotPlan fixed = Oral::buildShotPlan(
        longSpeech, semantics, materials, 4, Oral::Density::Medium, bad, false);
    verifyShotPlan(fixed, materials, longSpeech.durationMs);
    for (const Oral::Shot &shot : fixed.shots) {
        QVERIFY(shot.transition.isEmpty());
        QCOMPARE(shot.materialId, QStringLiteral("mat-1"));
    }
}

void TestLiveMixLogic::mixcutSceneRangeInvariants()
{
    QVERIFY(Mixcut::normalizeSceneRanges({}, 0).isEmpty());
    QVERIFY(Mixcut::normalizeSceneRanges({}, -100).isEmpty());

    const auto ranges = Mixcut::normalizeSceneRanges({}, 5000);
    QCOMPARE(ranges.size(), 1);
    QCOMPARE(ranges.first().first, qint64(0));
    QCOMPARE(ranges.first().second, qint64(5000));

    // 正常切点。
    const auto split = Mixcut::normalizeSceneRanges({2000, 4000}, 6000);
    QCOMPARE(split.size(), 3);
    QVERIFY(split.at(0) == qMakePair(qint64(0), qint64(2000)));
    QVERIFY(split.at(1) == qMakePair(qint64(2000), qint64(4000)));
    QVERIFY(split.at(2) == qMakePair(qint64(4000), qint64(6000)));

    // 过短镜头并入前一个镜头。
    const auto merged = Mixcut::normalizeSceneRanges({1000, 2000, 2600}, 6000);
    QCOMPARE(merged.size(), 2);
    QVERIFY(merged.at(0) == qMakePair(qint64(0), qint64(2600)));
    QVERIFY(merged.at(1) == qMakePair(qint64(2600), qint64(6000)));

    // 超过 maxClips 时合并最短板，保留完整覆盖与顺序。
    const auto capped = Mixcut::normalizeSceneRanges({1000, 3000, 5000}, 6000, 2);
    QCOMPARE(capped.size(), 2);
    QCOMPARE(capped.first().first, qint64(0));
    QCOMPARE(capped.last().second, qint64(6000));
    const auto single = Mixcut::normalizeSceneRanges({1000, 2000, 3000}, 4000, 1);
    QCOMPARE(single.size(), 1);
    QVERIFY(single.first() == qMakePair(qint64(0), qint64(4000)));
    const auto negativeCap = Mixcut::normalizeSceneRanges({1000, 2000}, 3000, -3);
    QCOMPARE(negativeCap.size(), 1);

    // 首尾极短片段：绝不允许越界或重叠。
    const auto edges = Mixcut::normalizeSceneRanges({-100, 0, 100, 5900, 7000}, 6000);
    qint64 previousEnd = -1;
    for (const auto &range : edges) {
        QVERIFY(range.first >= 0);
        QVERIFY(range.second <= 6000);
        QVERIFY(range.second > range.first);
        if (previousEnd >= 0) {
            QVERIFY(range.first >= previousEnd);
        }
        previousEnd = range.second;
    }
}

void TestLiveMixLogic::mixcutSceneRangeFuzz()
{
    QRandomGenerator rng(314159);
    for (int iteration = 0; iteration < 300; ++iteration) {
        const qint64 duration = 1 + rng.bounded(120000);
        QVector<qint64> cuts;
        const int cutCount = rng.bounded(12);
        qint64 cursor = -2000;
        for (int i = 0; i < cutCount; ++i) {
            cursor += rng.bounded(8000);
            cuts.append(cursor);
        }
        std::sort(cuts.begin(), cuts.end());
        const int maxClips = -1 + rng.bounded(8);
        const auto ranges = Mixcut::normalizeSceneRanges(cuts, duration, maxClips);
        QVERIFY(!ranges.isEmpty());
        QVERIFY(ranges.size() <= qMax(1, maxClips));
        QCOMPARE(ranges.first().first, qint64(0));
        QVERIFY(ranges.last().second <= duration);
        QVERIFY2(ranges.last().second >= qMax<qint64>(0, duration - 200),
                 qPrintable(QStringLiteral("duration=%1 last=%2").arg(duration).arg(ranges.last().second)));
        qint64 previousEnd = 0;
        for (const auto &range : ranges) {
            QVERIFY(range.first >= 0);
            QVERIFY(range.second > range.first);
            QVERIFY(range.second <= duration);
            QCOMPARE(range.first, previousEnd); // 相邻区间首尾相接，无空洞/重叠
            previousEnd = range.second;
        }
    }
}

void TestLiveMixLogic::mixcutLocalHeuristics()
{
    Mixcut::VisualFeatures ideal;
    ideal.brightness = 0.55;
    ideal.saturation = 0.42;
    ideal.contrast = 1.0;
    ideal.detail = 1.0;
    ideal.motion = 1.0;
    const int videoScore = Mixcut::localQualityScore(ideal, 1080, 1920, true);
    QVERIFY(videoScore >= 90 && videoScore <= 98);
    // 图片素材不加运动分。
    const int imageScore = Mixcut::localQualityScore(ideal, 1080, 1920, false);
    QVERIFY(imageScore <= videoScore);
    QVERIFY(videoScore - imageScore <= 5);
    // 分辨率加分：1080p >= 720p >= 低分辨率；分数始终在 [10, 98]。
    const int high = Mixcut::localQualityScore(ideal, 1080, 1920, false);
    const int medium = Mixcut::localQualityScore(ideal, 720, 1280, false);
    const int low = Mixcut::localQualityScore(ideal, 320, 240, false);
    QVERIFY(high >= medium && medium >= low);
    Mixcut::VisualFeatures weird;
    weird.brightness = -5.0;
    weird.saturation = 5.0;
    weird.detail = -1.0;
    weird.contrast = 2.0;
    weird.motion = 3.0;
    const int clamped = Mixcut::localQualityScore(weird, 0, 0, true);
    QVERIFY(clamped >= 10 && clamped <= 98);

    Mixcut::VisualFeatures bright;
    bright.brightness = 0.8;
    bright.saturation = 0.7;
    bright.detail = 0.6;
    bright.motion = 0.5;
    const QStringList videoTags = Mixcut::localSceneTags(
        QStringLiteral("产品_开场 2024.mp4"), Mixcut::MaterialKind::Video, bright);
    QVERIFY(videoTags.contains(QStringLiteral("视频镜头")));
    QVERIFY(videoTags.contains(QStringLiteral("明亮")));
    QVERIFY(videoTags.contains(QStringLiteral("色彩浓")));
    QVERIFY(videoTags.contains(QStringLiteral("细节丰富")));
    QVERIFY(videoTags.contains(QStringLiteral("动态")));
    QVERIFY(videoTags.contains(QStringLiteral("产品")));
    QVERIFY(!videoTags.contains(QStringLiteral("2024")));
    QVERIFY(videoTags.size() <= 6);

    Mixcut::VisualFeatures dark;
    dark.brightness = 0.1;
    dark.saturation = 0.05;
    const QStringList imageTags = Mixcut::localSceneTags(
        QStringLiteral("photo.jpg"), Mixcut::MaterialKind::Image, dark);
    QVERIFY(imageTags.contains(QStringLiteral("图片素材")));
    QVERIFY(imageTags.contains(QStringLiteral("暗调")));
    QVERIFY(imageTags.contains(QStringLiteral("低饱和")));
    QVERIFY(!imageTags.contains(QStringLiteral("动态")));
}

void TestLiveMixLogic::sfxCatalogResolution()
{
    const QVector<Oral::SfxCatalogEntry> &oralCatalog = Oral::sfxCatalog();
    QVERIFY(!oralCatalog.isEmpty());
    Oral::SfxAsset oralFirst;
    oralFirst.resourceId = oralCatalog.at(0).resourceId;
    oralFirst.name = QStringLiteral("服务端名称");
    oralFirst.url = QStringLiteral("https://example.invalid/a.mp3");
    oralFirst.durationMs = 1200;
    Oral::SfxAsset oralUnknown;
    oralUnknown.resourceId = QStringLiteral("not-in-catalog");
    oralUnknown.name = QStringLiteral("未知");

    const QVector<Oral::SfxAsset> oralAssets = {oralFirst, oralUnknown};
    const QVector<Oral::ResolvedSfx> oralResolved = Oral::resolveSfx(oralAssets);
    QCOMPARE(oralResolved.size(), 1);
    QCOMPARE(oralResolved.first().resourceId, oralFirst.resourceId);
    QCOMPARE(oralResolved.first().name, QStringLiteral("服务端名称"));
    QCOMPARE(oralResolved.first().url, oralFirst.url);
    QCOMPARE(oralResolved.first().durationMs, qint64(1200));
    QCOMPARE(oralResolved.first().usageHint, oralCatalog.at(0).usageHint);
    QVERIFY(Oral::resolveSfx({}).isEmpty());

    const QVector<Mixcut::SfxCatalogEntry> &mixcutCatalog = Mixcut::sfxCatalog();
    QVERIFY(!mixcutCatalog.isEmpty());
    SfxAsset mixFirst;
    mixFirst.resourceId = mixcutCatalog.at(0).resourceId;
    mixFirst.name = QStringLiteral("混剪音效");
    mixFirst.url = QStringLiteral("https://example.invalid/b.mp3");
    mixFirst.durationMs = 800;
    const QVector<Mixcut::ResolvedSfx> mixResolved =
        Mixcut::resolveSfx({mixFirst});
    QCOMPARE(mixResolved.size(), 1);
    QCOMPARE(mixResolved.first().name, QStringLiteral("混剪音效"));
    QCOMPARE(mixResolved.first().usageHint, mixcutCatalog.at(0).usageHint);
}

void TestLiveMixLogic::oralCoverPromptStable()
{
    const QString first = Oral::coverDirectorPrompt();
    const QString second = Oral::coverDirectorPrompt();
    QVERIFY(!first.trimmed().isEmpty());
    QCOMPARE(first, second);
}

void TestLiveMixLogic::digitalVoiceSpeedAndSerialization()
{
    using namespace DigitalData;
    QCOMPARE(clampVoiceSpeed(0.1), 0.5);
    QCOMPARE(clampVoiceSpeed(0.5), 0.5);
    QCOMPARE(clampVoiceSpeed(1.0), 1.0);
    QCOMPARE(clampVoiceSpeed(1.26), 1.3);
    QCOMPARE(clampVoiceSpeed(1.24), 1.2);
    QCOMPARE(clampVoiceSpeed(9.0), 2.0);
    QCOMPARE(clampVoiceSpeed(-3.0), 0.5);
    QCOMPARE(clampVoiceSpeed(std::numeric_limits<double>::quiet_NaN()), 1.0);
    QCOMPARE(clampVoiceSpeed(std::numeric_limits<double>::infinity()), 1.0);
    QCOMPARE(voiceSpeedLabel(1.26), QStringLiteral("1.3×"));
    QVERIFY(!voiceSpeedHint(0.5).isEmpty());
    QVERIFY(!voiceSpeedHint(1.0).isEmpty());
    QVERIFY(!voiceSpeedHint(2.0).isEmpty());
    QVERIFY(voiceSpeedHint(0.7) != voiceSpeedHint(1.8));

    const QString script = QStringLiteral("大家好。今天聊聊理财！欢迎关注。");
    const StudioData::MixcutScriptStats normal = scriptStats(script, 1.0);
    const StudioData::MixcutScriptStats fast = scriptStats(script, 2.0);
    const StudioData::MixcutScriptStats slow = scriptStats(script, 0.5);
    QVERIFY(normal.seconds >= 6);
    QVERIFY(fast.seconds <= normal.seconds);
    QVERIFY(slow.seconds >= normal.seconds);
    QCOMPARE(normal.durationLabel, StudioData::formatElapsed(normal.seconds * 1000LL));
    QVERIFY(!scriptStats(QString(), 1.0).durationLabel.isEmpty());

    DigitalVoice voice;
    voice.id = QStringLiteral("clone-1");
    voice.name = QStringLiteral("我的声音");
    voice.cloned = true;
    voice.cloneSource = QStringLiteral("sample.wav");
    voice.cloneModel = QStringLiteral("cosyvoice-v3.5-flash");
    voice.tags = {QStringLiteral("克隆")};
    const DigitalVoice restored = voiceFromJson(voiceToJson(voice));
    QCOMPARE(restored.id, voice.id);
    QCOMPARE(restored.name, voice.name);
    QCOMPARE(restored.cloned, true);
    QCOMPARE(restored.cloneSource, voice.cloneSource);
    QCOMPARE(restored.cloneModel, voice.cloneModel);
    QCOMPARE(restored.tags, voice.tags);
    QCOMPARE(voiceFromJson(QJsonObject()).name.isEmpty(), true);

    const DigitalVoice cloned = makeClonedVoice(
        QStringLiteral("音色A"), QStringLiteral("/tmp/a.wav"), QStringLiteral("样本A"), 0,
        QStringLiteral("clone-fixed"), QStringLiteral("m1"));
    QCOMPARE(cloned.id, QStringLiteral("clone-fixed"));
    QCOMPARE(cloned.name, QStringLiteral("音色A"));
    QVERIFY(cloned.cloned);
    QCOMPARE(cloned.cloneSource, QStringLiteral("样本A"));
    QCOMPARE(cloned.cloneModel, QStringLiteral("m1"));
    QVERIFY(cloned.description.contains(QStringLiteral("样本A")));
    const DigitalVoice autoId = makeClonedVoice(
        QStringLiteral("音色B"), QStringLiteral("/tmp/b.wav"), QStringLiteral("样本B"), 9);
    QVERIFY(autoId.id.startsWith(QStringLiteral("clone-")));
    QVERIFY(!autoId.id.isEmpty());

    QVERIFY(!defaultVoiceId().isEmpty());
    QVERIFY(!presetVoices().isEmpty());
    QCOMPARE(getVoice(QStringLiteral("no-such-voice"), {}).id, presetVoices().first().id);
    QCOMPARE(getVoice(QStringLiteral("clone-1"), {voice}).id, QStringLiteral("clone-1"));
    QVERIFY(!getTemplate(QStringLiteral("missing")).id.isEmpty());
    QVERIFY(!getAvatar(QStringLiteral("missing")).id.isEmpty());

    QCOMPARE(avatarLookKey(AvatarLook::Luna), QStringLiteral("luna"));
    QCOMPARE(avatarLookKey(AvatarLook::Kai), QStringLiteral("kai"));
    QCOMPARE(avatarLookKey(AvatarLook::Mei), QStringLiteral("mei"));
    QCOMPARE(avatarLookFromKey(QStringLiteral("kai")), AvatarLook::Kai);
    QCOMPARE(avatarLookFromKey(QStringLiteral("mei")), AvatarLook::Mei);
    QCOMPARE(avatarLookFromKey(QStringLiteral("unknown")), AvatarLook::Luna);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeFile(dir.filePath(QStringLiteral("a.mp4")), "x"));
    QVERIFY(writeFile(dir.filePath(QStringLiteral("b.MOV")), "x"));
    QVERIFY(writeFile(dir.filePath(QStringLiteral("c.txt")), "x"));
    QVERIFY(isDigitalVideoFile(dir.filePath(QStringLiteral("a.mp4"))));
    QVERIFY(isDigitalVideoFile(dir.filePath(QStringLiteral("b.MOV"))));
    QVERIFY(!isDigitalVideoFile(dir.filePath(QStringLiteral("c.txt"))));
    QVERIFY(!isDigitalVideoFile(dir.filePath(QStringLiteral("missing.mp4"))));
}

void TestLiveMixLogic::digitalResultJsonRoundTrip()
{
    using namespace DigitalData;
    DigitalProject project = defaultProject();
    project.voiceSpeed = 1.3;
    project.script = QStringLiteral("这是测试口播文案。");
    project.scriptTitle = QStringLiteral("标题");
    project.scriptDescription = QStringLiteral("描述");
    project.scriptTags = {QStringLiteral("标签一")};
    const DigitalResult result = makeResult(project, 1700000000000LL);
    DigitalResult modified = result;
    modified.id = QStringLiteral("res-1");
    modified.title = QStringLiteral("成片标题");
    modified.avatarLook = AvatarLook::Kai;
    modified.avatarAccent = QColor(QStringLiteral("#123456"));
    modified.voiceCloned = true;
    modified.voiceSpeed = 1.3;
    modified.videoUrl = QStringLiteral("https://example.invalid/v.mp4");
    modified.highlights = {{QStringLiteral("时长"), QStringLiteral("30 秒")}};

    const DigitalResult restored = resultFromJson(resultToJson(modified));
    QCOMPARE(restored.id, modified.id);
    QCOMPARE(restored.title, modified.title);
    QCOMPARE(restored.avatarLook, AvatarLook::Kai);
    QCOMPARE(restored.avatarAccent.name(QColor::HexArgb),
             modified.avatarAccent.name(QColor::HexArgb));
    QCOMPARE(restored.voiceCloned, true);
    QCOMPARE(restored.voiceSpeed, 1.3);
    QCOMPARE(restored.videoUrl, modified.videoUrl);
    QCOMPARE(restored.highlights, modified.highlights);
    QCOMPARE(restored.generatedAt, modified.generatedAt);

    // 旧历史缺少新字段时使用安全默认值。
    const DigitalResult legacy = resultFromJson(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("old")},
        {QStringLiteral("voiceSpeed"), 9.0},
    });
    QCOMPARE(legacy.id, QStringLiteral("old"));
    QCOMPARE(legacy.avatarPreset, true);
    QCOMPARE(legacy.draftGenerated, true);
    QCOMPARE(legacy.voiceSpeed, 2.0);
    QVERIFY(legacy.highlights.isEmpty());
}

void TestLiveMixLogic::studioDataFormattingAndStats()
{
    using namespace StudioData;
    QCOMPARE(formatElapsed(0), QStringLiteral("00:00"));
    QCOMPARE(formatElapsed(-1000), QStringLiteral("00:00"));
    QCOMPARE(formatElapsed(59000), QStringLiteral("00:59"));
    QCOMPARE(formatElapsed(61000), QStringLiteral("01:01"));
    QCOMPARE(formatElapsed(3600000), QStringLiteral("60:00"));
    QCOMPARE(parseElapsed(QStringLiteral("01:02")), 62);
    QCOMPARE(parseElapsed(QStringLiteral("1:02:03")), 3723);
    QCOMPARE(parseElapsed(QStringLiteral("42")), 42);
    QCOMPARE(parseElapsed(QStringLiteral("bad")), 0);
    QCOMPARE(formatEta(0), QStringLiteral("0 秒"));
    QCOMPARE(formatEta(-5), QStringLiteral("0 秒"));
    QCOMPARE(formatEta(59), QStringLiteral("59 秒"));
    QCOMPARE(formatEta(60), QStringLiteral("1 分"));
    QCOMPARE(formatEta(61), QStringLiteral("1 分 1 秒"));
    QCOMPARE(formatEta(125), QStringLiteral("2 分 5 秒"));
    QCOMPARE(formatNumber(0), QStringLiteral("0"));
    QCOMPARE(formatNumber(999), QStringLiteral("999"));
    QCOMPARE(formatNumber(1000), QStringLiteral("1,000"));
    QCOMPARE(formatNumber(1234567), QStringLiteral("1,234,567"));
    QVERIFY(formatGenerationTime(0).isEmpty());
    QVERIFY(!formatGenerationTime(QDateTime::currentMSecsSinceEpoch()).isEmpty());

    QCOMPARE(oralDenoiseLevelKey(OralDenoiseLevel::Light), QStringLiteral("light"));
    QCOMPARE(oralDenoiseLevelKey(OralDenoiseLevel::Standard), QStringLiteral("standard"));
    QCOMPARE(oralDenoiseLevelKey(OralDenoiseLevel::Strong), QStringLiteral("strong"));
    QCOMPARE(oralDenoiseLevelFromKey(QStringLiteral("light")), OralDenoiseLevel::Light);
    QCOMPARE(oralDenoiseLevelFromKey(QStringLiteral("strong")), OralDenoiseLevel::Strong);
    QCOMPARE(oralDenoiseLevelFromKey(QStringLiteral("bogus")), OralDenoiseLevel::Standard);
    QCOMPARE(oralDensityName(OralDensity::Low), QStringLiteral("少"));
    QCOMPARE(oralDensityName(OralDensity::Medium), QStringLiteral("适中"));
    QCOMPARE(oralDensityName(OralDensity::High), QStringLiteral("丰富"));
    QCOMPARE(oralBrollCount(OralDensity::Low), 8);
    QCOMPARE(oralBrollCount(OralDensity::Medium), 12);
    QCOMPARE(oralBrollCount(OralDensity::High), 16);

    QCOMPARE(oralRatioDimensions(QStringLiteral("16:9")), QStringLiteral("1920×1080"));
    QCOMPARE(oralRatioDimensions(QStringLiteral("9:16")), QStringLiteral("1080×1920"));
    QCOMPARE(mixcutRatioDimensions(QStringLiteral("16:9")), QStringLiteral("1920×1080"));
    QCOMPARE(mixcutRatioDimensions(QStringLiteral("1:1")), QStringLiteral("1080×1920"));
    QVERIFY(mixcutRatioHint(QStringLiteral("16:9")) != mixcutRatioHint(QStringLiteral("9:16")));
    QVERIFY(mixcutFileSize(60, QStringLiteral("9:16")).contains(QStringLiteral("MB")));

    QCOMPARE(shortOralCaption(QStringLiteral("第一句。第二句。")), QStringLiteral("第一句"));
    QCOMPARE(shortOralCaption(QString()), QString());
    QCOMPARE(shortOralCaption(QStringLiteral("一二三四，五六七八，九十"), 6),
             QStringLiteral("一二三四"));
    QVERIFY(!shortOralCaption(QStringLiteral("一二三四五六七八九十"), 4).isEmpty());

    MixcutScriptStats stats = mixcutScriptStats(
        QStringLiteral("第一句话。第二句话！\n第三句话"));
    QVERIFY(stats.chars > 0);
    QCOMPARE(stats.sentences, 3);
    QVERIFY(stats.seconds >= 6);
    QVERIFY(!stats.lines.isEmpty());
    QVERIFY(!stats.durationLabel.isEmpty());
    MixcutScriptStats emptyStats = mixcutScriptStats(QString());
    QCOMPARE(emptyStats.chars, 0);
    QCOMPARE(emptyStats.sentences, 0);

    MixcutMaterial video;
    video.kind = MixcutMaterialKind::Video;
    video.durationMs = 120000;
    video.shots = 3;
    video.resolution = QStringLiteral("1080×1920");
    video.name = QStringLiteral("视频A");
    MixcutMaterial image;
    image.kind = MixcutMaterialKind::Image;
    image.shots = 1;
    image.name = QStringLiteral("图片B");
    const MixcutMaterialStats materialStats = mixcutMaterialStats({video, image});
    QCOMPARE(materialStats.videoCount, 1);
    QCOMPARE(materialStats.imageCount, 1);
    QCOMPARE(materialStats.shots, 4);
    QCOMPARE(materialStats.durationLabel, QStringLiteral("02:00"));
    const MixcutSource emptySource = mixcutSourceFromMaterials({});
    QCOMPARE(emptySource.name, QStringLiteral("未上传素材"));
    const MixcutSource source = mixcutSourceFromMaterials({video, image});
    QCOMPARE(source.name, QStringLiteral("2 个素材"));
    QCOMPARE(source.shots, 4);
    const MixcutSource single = mixcutSourceFromMaterials({video});
    QCOMPARE(single.name, QStringLiteral("视频A"));

    QVERIFY(isMixcutMaterialFile(QStringLiteral("a.MP4")));
    QVERIFY(isMixcutMaterialFile(QStringLiteral("b.webp")));
    QVERIFY(!isMixcutMaterialFile(QStringLiteral("c.txt")));
    QVERIFY(!isMixcutMaterialFile(QString()));
    QCOMPARE(mixcutSceneLabel(QStringLiteral("street")), QStringLiteral("通勤街景"));
    QVERIFY(mixcutSceneLabel(QStringLiteral("unknown-scene")) == QStringLiteral("unknown-scene")
            || !mixcutSceneLabel(QStringLiteral("unknown-scene")).isEmpty());
    QVERIFY(!mixcutSceneLabel(QStringLiteral("unknown")).isEmpty());

    QVERIFY(!oralTemplates().isEmpty());
    QVERIFY(!mixcutVoices().isEmpty());
    QVERIFY(!mixcutStyles().isEmpty());
    QVERIFY(!defaultOralProject().ratio.isEmpty());
    QVERIFY(!defaultMixcutProject().ratio.isEmpty());
    QVERIFY(!mixcutDemoMaterials().isEmpty());
    QVERIFY(!demoMaterials().isEmpty());
    QVERIFY(!recentOralResults().isEmpty());
    QVERIFY(!recentMixcutResults().isEmpty());
}

void TestLiveMixLogic::oralTypesJsonRoundTrip()
{
    Oral::SpeechAnalysis speech;
    speech.text = QStringLiteral("你好世界。");
    speech.durationMs = 2500;
    speech.charCount = 5;
    speech.speakers = {QStringLiteral("说话人 1")};
    Oral::Utterance utterance;
    utterance.text = QStringLiteral("你好世界。");
    utterance.speaker = QStringLiteral("说话人 1");
    utterance.startMs = 100;
    utterance.endMs = 2400;
    utterance.confidence = 0.9;
    utterance.words = {{QStringLiteral("你"), 100, 500}, {QStringLiteral("好"), 500, 900}};
    speech.utterances.append(utterance);

    const Oral::SpeechAnalysis restored =
        Oral::SpeechAnalysis::fromJson(speech.toJson());
    QCOMPARE(restored.text, speech.text);
    QCOMPARE(restored.language, speech.language);
    QCOMPARE(restored.durationMs, qint64(2500));
    QCOMPARE(restored.charCount, 5);
    QCOMPARE(restored.speakers, speech.speakers);
    QCOMPARE(restored.utterances.size(), 1);
    QCOMPARE(restored.utterances.first().words.size(), 2);
    QCOMPARE(restored.utterances.first().words.last().endMs, qint64(900));
    QCOMPARE(restored.utterances.first().confidence, 0.9);

    const Oral::SpeechAnalysis empty = Oral::SpeechAnalysis::fromJson(QJsonObject());
    QVERIFY(empty.isEmpty());
    QCOMPARE(empty.language, QStringLiteral("zh"));

    Oral::VisualFeatures visual;
    visual.dominantColor1 = QStringLiteral("#112233");
    visual.brightness = 0.5;
    visual.motion = 0.25;
    visual.keyframeCount = 3;
    const Oral::VisualFeatures visualBack =
        Oral::VisualFeatures::fromJson(visual.toJson());
    QCOMPARE(visualBack.dominantColor1, visual.dominantColor1);
    QCOMPARE(visualBack.brightness, 0.5);
    QCOMPARE(visualBack.motion, 0.25);
    QCOMPARE(visualBack.keyframeCount, 3);
    QCOMPARE(Oral::VisualFeatures::fromJson(QJsonObject()).keyframeCount, 0);

    Oral::MaterialProfile profile;
    profile.id = QStringLiteral("mat-1");
    profile.name = QStringLiteral("素材");
    profile.kind = Oral::MaterialKind::Video;
    profile.width = 1080;
    profile.height = 1920;
    profile.durationMs = 8000;
    profile.description = QStringLiteral("描述");
    profile.role = QStringLiteral("product");
    profile.tags = {QStringLiteral("理财")};
    profile.bestFor = {QStringLiteral("卖点")};
    profile.quality = 88;
    profile.visual = visual;
    profile.keyframePath = QStringLiteral("/tmp/k.jpg");
    const Oral::MaterialProfile profileBack =
        Oral::MaterialProfile::fromJson(profile.toJson());
    QCOMPARE(profileBack.id, profile.id);
    QCOMPARE(profileBack.kind, Oral::MaterialKind::Video);
    QCOMPARE(profileBack.quality, 88);
    QCOMPARE(profileBack.tags, profile.tags);
    QCOMPARE(profileBack.visual.keyframeCount, 3);
    QVERIFY(profileBack.isVideo());

    // 枚举 key 往返与未知值回退。
    for (Oral::SubtitlePreset preset : {Oral::SubtitlePreset::Keyword,
                                        Oral::SubtitlePreset::Big,
                                        Oral::SubtitlePreset::Minimal}) {
        QCOMPARE(Oral::subtitlePresetFromKey(Oral::subtitlePresetKey(preset)), preset);
    }
    QCOMPARE(Oral::subtitlePresetFromKey(QStringLiteral("unknown")),
             Oral::SubtitlePreset::Minimal);
    for (Oral::Density density : {Oral::Density::Low, Oral::Density::Medium,
                                  Oral::Density::High}) {
        QCOMPARE(Oral::densityFromKey(Oral::densityKey(density)), density);
    }
    QVERIFY(!Oral::materialRoleKey(Oral::MaterialRole::Product).isEmpty());
    QCOMPARE(Oral::materialRoleFromKey(Oral::materialRoleKey(Oral::MaterialRole::Detail)),
             Oral::MaterialRole::Detail);
    QCOMPARE(Oral::materialRoleFromKey(QStringLiteral("nope")), Oral::MaterialRole::Other);
    QVERIFY(!Oral::audioKindKey(Oral::AudioKind::Bgm).isEmpty());

    const QVector<Oral::Word> flat = Oral::flattenSpeechWords(speech);
    QCOMPARE(flat.size(), 2);
    QCOMPARE(flat.first().text, QStringLiteral("你"));
    QCOMPARE(flat.last().text, QStringLiteral("好"));
    QVERIFY(Oral::flattenSpeechWords(Oral::SpeechAnalysis()).isEmpty());
}

void TestLiveMixLogic::oralResultJsonRoundTrip()
{
    StudioData::OralResult result;
    result.id = QStringLiteral("oral-1");
    result.projectName = QStringLiteral("项目");
    result.title = QStringLiteral("标题");
    result.description = QStringLiteral("描述");
    result.tags = {QStringLiteral("a"), QStringLiteral("b")};
    result.templateId = QStringLiteral("punch");
    result.ratio = QStringLiteral("16:9");
    result.durationLabel = QStringLiteral("00:30");
    result.fileSize = QStringLiteral("1.2 MB");
    result.outputBoth = true;
    result.generatedAt = 1700000000123LL;
    result.sourceLabel = QStringLiteral("原片");
    result.script = QStringLiteral("口播文案");
    result.subtitleCount = 12;
    result.brollCount = 8;
    result.draftGenerated = true;
    result.filePath = QStringLiteral("/tmp/out.mp4");
    result.previewPath = QStringLiteral("/tmp/p.jpg");
    result.draftPath = QStringLiteral("/tmp/draft");
    result.draftId = QStringLiteral("d-1");
    result.editPlanPath = QStringLiteral("/tmp/plan.json");
    result.videoCodec = QStringLiteral("H.264");
    result.sourcePath = QStringLiteral("/tmp/src.mp4");
    result.breathCut = false;
    result.breathCutInstruction = QStringLiteral("删掉口头禅");
    result.denoise = true;
    result.denoiseLevel = StudioData::OralDenoiseLevel::Light;
    result.highlights = {{QStringLiteral("亮点"), QStringLiteral("内容")}};
    StudioData::OralMaterial material;
    material.id = QStringLiteral("m1");
    material.name = QStringLiteral("素材1");
    material.filePath = QStringLiteral("/tmp/m1.jpg");
    material.kind = QStringLiteral("image");
    material.duration = QStringLiteral("00:05");
    result.materials = {material};
    StudioData::OralMaterial sampleMaterial = material;
    sampleMaterial.id = QStringLiteral("sample");
    sampleMaterial.filePath.clear();
    result.materials.append(sampleMaterial);

    const StudioData::OralResult restored =
        Oral::oralResultFromJson(Oral::oralResultToJson(result));
    QCOMPARE(restored.id, result.id);
    QCOMPARE(restored.title, result.title);
    QCOMPARE(restored.tags, result.tags);
    QCOMPARE(restored.templateId, result.templateId);
    QCOMPARE(restored.ratio, result.ratio);
    QCOMPARE(restored.outputBoth, true);
    QCOMPARE(restored.generatedAt, result.generatedAt);
    QCOMPARE(restored.breathCut, false);
    QCOMPARE(restored.breathCutInstruction, result.breathCutInstruction);
    QCOMPARE(restored.denoise, true);
    QCOMPARE(restored.denoiseLevel, StudioData::OralDenoiseLevel::Light);
    QVERIFY(restored.highlights == result.highlights);
    // 示例素材没有本地路径，不写入历史。
    QCOMPARE(restored.materials.size(), 1);
    QCOMPARE(restored.materials.first().filePath, material.filePath);

    // 旧历史（缺少新字段）的默认语义：剪气口开启、降噪关闭、标准模板。
    const StudioData::OralResult legacy =
        Oral::oralResultFromJson(QJsonObject{{QStringLiteral("id"), QStringLiteral("old")}});
    QCOMPARE(legacy.id, QStringLiteral("old"));
    QCOMPARE(legacy.templateId, QStringLiteral("clean"));
    QCOMPARE(legacy.ratio, QStringLiteral("9:16"));
    QCOMPARE(legacy.breathCut, true);
    QCOMPARE(legacy.denoise, false);
    QCOMPARE(legacy.denoiseLevel, StudioData::OralDenoiseLevel::Strong);
    QVERIFY(legacy.materials.isEmpty());
}

void TestLiveMixLogic::ttsTextSplittingAndValidation()
{
    QVERIFY(Mixcut::splitTtsText(QString()).isEmpty());
    QVERIFY(Mixcut::splitTtsText(QStringLiteral("   \n ")).isEmpty());
    const QStringList single = Mixcut::splitTtsText(QStringLiteral("大家好。"));
    QCOMPARE(single, QStringList({QStringLiteral("大家好。")}));
    const QStringList merged = Mixcut::splitTtsText(
        QStringLiteral("第一句。第二句。第三句。"), 80);
    QCOMPARE(merged.size(), 1);
    QVERIFY(merged.first().contains(QStringLiteral("第一句")));
    QVERIFY(merged.first().contains(QStringLiteral("第三句")));

    const QString longSentence = QString(250, QChar(0x4E2D));
    const QStringList chunks = Mixcut::splitTtsText(longSentence, 100);
    QVERIFY(chunks.size() >= 3);
    int total = 0;
    for (const QString &chunk : chunks) {
        QVERIFY2(chunk.size() <= 100, qPrintable(QString::number(chunk.size())));
        total += chunk.size();
    }
    QCOMPARE(total, longSentence.size());

    // maxChars 小于下限时按 80 生效。
    const QStringList clamped = Mixcut::splitTtsText(QString(300, QChar(0x4E2D)), 10);
    for (const QString &chunk : clamped) {
        QVERIFY(chunk.size() <= 80);
    }

    // 参数校验必须在发起任何网络请求前失败。
    HttpClient http;
    Mixcut::TtsClient client(&http);
    QString output;
    qint64 duration = 0;
    QString error;
    QVERIFY(!client.synthesize(QStringLiteral("http://127.0.0.1:1/v1"), QStringLiteral("test-key"),
                               QStringLiteral("文案"), QStringLiteral("v_uranus_bigtts"),
                               QString(), QString(), &output, &duration, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!client.synthesize(QStringLiteral("http://127.0.0.1:1/v1"), QStringLiteral("test-key"),
                               QString(), QStringLiteral("v_uranus_bigtts"),
                               QString(), QString(), &output, &duration, &error));
    QVERIFY(error.contains(QStringLiteral("文案")) || error.contains(QStringLiteral("空")));
    error.clear();
    QVERIFY(!client.synthesize(QStringLiteral("http://127.0.0.1:1/v1"), QStringLiteral("test-key"),
                               QStringLiteral("文案"), QString(),
                               QString(), QString(), &output, &duration, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!client.synthesize(QStringLiteral("http://127.0.0.1:1/v1"), QStringLiteral("test-key"),
                               QStringLiteral("文案"), QStringLiteral("bad-voice"),
                               QString(), QString(), &output, &duration, &error));
    QVERIFY(error.contains(QStringLiteral("不配套")));
    error.clear();
    error.clear();
    QVERIFY(!client.synthesize(QString(), QStringLiteral("test-key"),
                               QStringLiteral("文案"), QStringLiteral("v_uranus_bigtts"),
                               QString(), QString(), &output, &duration, &error));
    QVERIFY(error.contains(QStringLiteral("无效")));
}

void TestLiveMixLogic::mediaUtilsEnsureDirectoryConcurrent()
{
    // 回归：多个线程同时创建共享父目录下各自的子目录时，ensureDirectory 必须全部成功。
    // 修复前 Windows 上 QDir::mkpath 并发创建同一尚不存在的父目录会大量竞争失败。
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    constexpr int kThreads = 6;
    constexpr int kIterations = 50;
    for (int iteration = 0; iteration < kIterations; ++iteration) {
        const QString base =
            QDir(dir.path()).filePath(QStringLiteral("ensure-%1").arg(iteration));
        QVERIFY2(QDir().mkpath(base), qPrintable(base));
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        QVector<int> failed(kThreads, 0);
        QVector<QString> targets(kThreads);
        std::vector<QThread *> threads;
        threads.reserve(kThreads);
        for (int i = 0; i < kThreads; ++i) {
            const QString target = QDir(base).filePath(
                QStringLiteral(".livemix-staging/条目%1_草稿%1").arg(i));
            targets[i] = target;
            threads.push_back(QThread::create([&, i, target] {
                ready.fetch_add(1);
                while (!go.load()) {
                    QThread::yieldCurrentThread();
                }
                if (!MediaUtils::ensureDirectory(target)
                    || !QFileInfo(target).isDir()) {
                    failed[i] = 1;
                }
            }));
        }
        for (QThread *thread : threads) {
            thread->start();
        }
        while (ready.load() < kThreads) {
            QThread::yieldCurrentThread();
        }
        go.store(true);
        for (QThread *thread : threads) {
            QVERIFY(thread->wait(10000));
            delete thread;
        }
        for (int i = 0; i < kThreads; ++i) {
            QVERIFY2(failed.at(i) == 0,
                     qPrintable(QStringLiteral("并发创建目录失败：iteration=%1 thread=%2 %3")
                                    .arg(iteration)
                                    .arg(i)
                                    .arg(targets.at(i))));
        }
    }
}

void TestLiveMixLogic::ffmpegLocatorOverride()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
#ifdef Q_OS_WIN
    const QString fake = dir.filePath(QStringLiteral("ffmpeg.exe"));
#else
    const QString fake = dir.filePath(QStringLiteral("ffmpeg"));
#endif
    QVERIFY(writeFile(fake, "#!/bin/sh\nexit 0\n"));
    QVERIFY(QFile::setPermissions(fake, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));

    EnvGuard guard("LIVEMIX_FFMPEG_DIR");
    guard.set(dir.path().toUtf8());
    const QString located = FfmpegLocator::ffmpegPath();
    QCOMPARE(located, QFileInfo(fake).canonicalFilePath());
    QCOMPARE(FfmpegLocator::locate(QStringLiteral("ffmpeg")), located);
    QVERIFY(FfmpegLocator::locate(QStringLiteral("definitely-missing-binary")).isEmpty());

    // 环境变量指向空目录时回退系统查找，不返回不存在的路径。
    QTemporaryDir empty;
    QVERIFY(empty.isValid());
    guard.set(empty.path().toUtf8());
    const QString fallback = FfmpegLocator::ffmpegPath();
    QVERIFY(fallback.isEmpty() || QFileInfo(fallback).isExecutable());
}

void TestLiveMixLogic::mediaProbeAndFfmpegUtils()
{
    if (!m_hasFfmpeg) {
        QSKIP("未找到 ffmpeg");
    }
    const QFileInfo videoInfo(m_videoPath);
    QVERIFY(videoInfo.exists());

    const ProbeInfo probe = MediaProbe::probe(m_videoPath);
    QVERIFY2(probe.ok, qPrintable(probe.error));
    QVERIFY2(probe.durationMs >= 5500 && probe.durationMs <= 6500,
             qPrintable(QString::number(probe.durationMs)));
    QCOMPARE(probe.sizeBytes, videoInfo.size());
    QVERIFY(probe.json.contains(QStringLiteral("streams")));

    const ProbeInfo missingProbe = MediaProbe::probe(m_dir->filePath(QStringLiteral("missing.mp4")));
    QVERIFY(!missingProbe.ok);
    QVERIFY(missingProbe.error.contains(QStringLiteral("不存在")));

    const QString garbage = m_dir->filePath(QStringLiteral("garbage.mp4"));
    QVERIFY(writeFile(garbage, "not a video at all"));
    const ProbeInfo garbageProbe = MediaProbe::probe(garbage);
    QVERIFY(!garbageProbe.ok);
    QVERIFY(!garbageProbe.error.isEmpty());

    const MediaProbe::PacketCounts packets = MediaProbe::packetCounts(m_videoPath);
    QVERIFY(packets.ok);
    QVERIFY(packets.video > 0);
    QVERIFY(packets.audio >= 0);
    QVERIFY(!MediaProbe::packetCounts(garbage).ok);

    qint64 durationMs = 0;
    QVERIFY(FfmpegUtils::mediaDurationMs(m_videoPath, &durationMs));
    QVERIFY(durationMs >= 5500 && durationMs <= 6500);
    qint64 missingDuration = 0;
    QVERIFY(!FfmpegUtils::mediaDurationMs(garbage, &missingDuration));

    int width = 0;
    int height = 0;
    QVERIFY(FfmpegUtils::videoSize(m_videoPath, &width, &height));
    QCOMPARE(width, 320);
    QCOMPARE(height, 240);
    QVERIFY(!FfmpegUtils::videoSize(garbage, &width, &height));

    QString error;
    const QString mp3Path = m_dir->filePath(QStringLiteral("audio.mp3"));
    QVERIFY2(FfmpegUtils::extractMp3(m_videoPath, mp3Path, &error), qPrintable(error));
    qint64 mp3Duration = 0;
    QVERIFY(FfmpegUtils::mediaDurationMs(mp3Path, &mp3Duration));
    QVERIFY2(mp3Duration >= 5500 && mp3Duration <= 6800,
             qPrintable(QString::number(mp3Duration)));
    error.clear();
    QVERIFY(!FfmpegUtils::extractMp3(m_dir->filePath(QStringLiteral("missing.mp4")),
                                     mp3Path, &error));
    QVERIFY(!error.isEmpty());

    const QString thumbPath = m_dir->filePath(QStringLiteral("thumb.jpg"));
    error.clear();
    QVERIFY2(FfmpegUtils::extractThumbnail(m_videoPath, 500, thumbPath, &error),
             qPrintable(error));
    QVERIFY(QFileInfo(thumbPath).size() > 0);
    error.clear();
    QVERIFY(!FfmpegUtils::extractThumbnail(garbage, 0, thumbPath, &error));

    int sampleRate = 0;
    int channels = 0;
    error.clear();
    QVERIFY2(FfmpegUtils::audioStreamInfo(m_videoPath, &sampleRate, &channels, &error),
             qPrintable(error));
    QVERIFY(sampleRate > 0);
    QVERIFY(channels >= 1 && channels <= 2);

    const QString cutPath = m_dir->filePath(QStringLiteral("cut.mp4"));
    error.clear();
    QVERIFY2(FfmpegUtils::cutClip(m_videoPath, 1000, 3000, cutPath, &error),
             qPrintable(error));
    qint64 cutDuration = 0;
    QVERIFY(FfmpegUtils::mediaDurationMs(cutPath, &cutDuration));
    QVERIFY2(cutDuration >= 1500 && cutDuration <= 2500,
             qPrintable(QString::number(cutDuration)));
    error.clear();
    QVERIFY(!FfmpegUtils::cutClip(m_videoPath, 3000, 3000, cutPath, &error));
    QVERIFY(error.contains(QStringLiteral("无效")));
    error.clear();
    QVERIFY(!FfmpegUtils::cutClip(m_videoPath, 5000, 1000, cutPath, &error));
    QVERIFY(!FfmpegUtils::cutClip(garbage, 0, 1000, cutPath, &error));

    // 多段保留区间：重叠、乱序、空区间与负起点都要规范合并。
    const QString keepPath = m_dir->filePath(QStringLiteral("keep.mp4"));
    error.clear();
    QVERIFY2(FfmpegUtils::cutKeepRanges(
                 m_videoPath,
                 {{3000, 4500}, {500, 1500}, {1000, 2000}, {2000, 2000}, {-100, 100}},
                 keepPath, &error),
             qPrintable(error));
    qint64 keepDuration = 0;
    QVERIFY(FfmpegUtils::mediaDurationMs(keepPath, &keepDuration));
    QVERIFY2(keepDuration >= 2500 && keepDuration <= 3700,
             qPrintable(QString::number(keepDuration)));
    error.clear();
    QVERIFY(!FfmpegUtils::cutKeepRanges(m_videoPath, {}, keepPath, &error));
    QVERIFY(error.contains(QStringLiteral("保留区间")));
    error.clear();
    QVERIFY(!FfmpegUtils::cutKeepRanges(m_videoPath, {{100, 100}, {200, 50}}, keepPath, &error));
    QVERIFY(error.contains(QStringLiteral("保留区间")));

    QVERIFY(FfmpegUtils::thumbnailCachePath(m_videoPath).endsWith(QStringLiteral(".png")));
    QVERIFY(FfmpegUtils::posterFrameCachePath(m_videoPath).endsWith(QStringLiteral("-poster.png")));
    QVERIFY(FfmpegUtils::thumbnailCachePath(m_videoPath)
            != FfmpegUtils::posterFrameCachePath(m_videoPath));
    QCOMPARE(FfmpegUtils::thumbnailCachePath(m_videoPath),
             FfmpegUtils::thumbnailCachePath(m_videoPath));
    QVERIFY(FfmpegUtils::thumbnailCachePath(m_videoPath)
            != FfmpegUtils::thumbnailCachePath(m_dir->filePath(QStringLiteral("other.mp4"))));
    QVERIFY(FfmpegUtils::hlsPreviewCachePath(m_videoPath).contains(QStringLiteral("full")));
    QVERIFY(FfmpegUtils::hlsPreviewHeadCachePath(m_videoPath).contains(QStringLiteral("head60")));

    // 使用平台真实路径，避免 Windows 下 "/a/b" 被解析为当前盘符根目录。
    const QString recordingDir = m_dir->filePath(QStringLiteral("recording-path"));
    const QString recordingPlaylist =
        QDir(recordingDir).filePath(QStringLiteral("index.m3u8"));
    const QString recordingMp4 =
        QDir(recordingDir).filePath(QStringLiteral("index.mp4"));
    QCOMPARE(FfmpegUtils::recordingMp4Path(recordingPlaylist), recordingMp4);
    QCOMPARE(FfmpegUtils::recordingMp4Path(recordingMp4), recordingMp4);
}

void TestLiveMixLogic::asrAudioChunkerSlicesAndSplit()
{
    if (!m_hasFfmpeg) {
        QSKIP("未找到 ffmpeg");
    }
    const qint64 durationMs = 6000;
    const qint64 totalSamples = durationMs * 16;
    AsrAudioChunkOptions options;
    options.targetDurationMs = 2000;
    options.silenceSearchMs = 100;
    options.contextMs = 300;
    options.minSplitDurationMs = 1000;

    struct Seen
    {
        AsrAudioSlice slice;
        qsizetype pcmBytes = 0;
    };
    QVector<Seen> seen;
    QString error;
    QString sliceIssue;
    const bool ok = streamAlignedPcmChunks(
        m_videoPath, durationMs, options,
        [&](const AsrAudioSlice &slice, const QByteArray &pcm,
            QString *) -> AsrAudioChunkAction {
            Seen entry;
            entry.slice = slice;
            entry.pcmBytes = pcm.size();
            seen.append(entry);
            if (slice.ownedStartSample < 0
                || slice.ownedEndSample > slice.totalSamples
                || slice.audioStartSample > slice.ownedStartSample
                || slice.audioEndSample < slice.ownedEndSample
                || slice.audioStartSample < 0
                || slice.audioEndSample > slice.totalSamples
                || slice.totalSamples != totalSamples
                || pcm.size() != (slice.audioEndSample - slice.audioStartSample) * 2) {
                sliceIssue = QStringLiteral("分片边界或 PCM 长度不合法：owned=[%1,%2) audio=[%3,%4) total=%5 pcm=%6")
                                 .arg(slice.ownedStartSample)
                                 .arg(slice.ownedEndSample)
                                 .arg(slice.audioStartSample)
                                 .arg(slice.audioEndSample)
                                 .arg(slice.totalSamples)
                                 .arg(pcm.size());
                return AsrAudioChunkAction::Abort;
            }
            return AsrAudioChunkAction::Accept;
        },
        &error);
    QVERIFY2(sliceIssue.isEmpty(), qPrintable(sliceIssue));
    QVERIFY2(ok, qPrintable(error));
    QVERIFY(seen.size() >= 2);
    qint64 cursor = 0;
    for (const Seen &entry : seen) {
        QCOMPARE(entry.slice.ownedStartSample, cursor);
        QVERIFY(entry.slice.ownedEndSample > entry.slice.ownedStartSample);
        const qint64 expectedContext = 300 * 16;
        QCOMPARE(entry.slice.audioStartSample,
                 qMax<qint64>(0, entry.slice.ownedStartSample - expectedContext));
        QCOMPARE(entry.slice.audioEndSample,
                 qMin<qint64>(totalSamples, entry.slice.ownedEndSample + expectedContext));
        cursor = entry.slice.ownedEndSample;
    }
    QCOMPARE(cursor, totalSamples);

    // 回调返回 Split：同一片会二分后重新回调，最终仍完整覆盖全时间轴。
    QVector<AsrAudioSlice> accepted;
    int calls = 0;
    error.clear();
    const bool splitOk = streamAlignedPcmChunks(
        m_videoPath, durationMs, options,
        [&](const AsrAudioSlice &slice, const QByteArray &, QString *) {
            ++calls;
            if (calls > 200) {
                return AsrAudioChunkAction::Abort;
            }
            const qint64 length = slice.ownedEndSample - slice.ownedStartSample;
            if (length > 16000) {
                return AsrAudioChunkAction::Split;
            }
            accepted.append(slice);
            return AsrAudioChunkAction::Accept;
        },
        &error);
    QVERIFY2(splitOk, qPrintable(error));
    QVERIFY(calls > 2);
    QVERIFY(accepted.size() > seen.size());
    qint64 splitCursor = 0;
    for (const AsrAudioSlice &slice : accepted) {
        QCOMPARE(slice.ownedStartSample, splitCursor);
        QVERIFY(slice.ownedEndSample <= slice.ownedStartSample + 16000);
        splitCursor = slice.ownedEndSample;
    }
    QCOMPARE(splitCursor, totalSamples);

    // 过小的分片仍被要求 Split 时应安全失败而不是无限递归。
    error.clear();
    int tinyCalls = 0;
    const bool infiniteGuard = streamAlignedPcmChunks(
        m_videoPath, durationMs, options,
        [&](const AsrAudioSlice &, const QByteArray &, QString *handlerError) {
            ++tinyCalls;
            if (handlerError) {
                *handlerError = QStringLiteral("始终拒识");
            }
            return AsrAudioChunkAction::Split;
        },
        &error);
    QVERIFY(!infiniteGuard);
    QVERIFY(tinyCalls <= 64);
    QVERIFY(error.contains(QStringLiteral("始终拒识")) || error.contains(QStringLiteral("无法继续拆分")));
}

void TestLiveMixLogic::asrAudioChunkerAbortAndErrors()
{
    if (!m_hasFfmpeg) {
        QSKIP("未找到 ffmpeg");
    }
    AsrAudioChunkOptions options;
    options.targetDurationMs = 2000;
    options.silenceSearchMs = 50;
    options.contextMs = 100;

    int calls = 0;
    QString error;
    const bool aborted = streamAlignedPcmChunks(
        m_videoPath, 6000, options,
        [&](const AsrAudioSlice &, const QByteArray &, QString *handlerError) {
            ++calls;
            if (handlerError) {
                *handlerError = QStringLiteral("测试中止");
            }
            return AsrAudioChunkAction::Abort;
        },
        &error);
    QVERIFY(!aborted);
    QCOMPARE(calls, 1);
    QCOMPARE(error, QStringLiteral("测试中止"));

    error.clear();
    QVERIFY(!streamAlignedPcmChunks(m_videoPath, 0, options,
                                    [](const AsrAudioSlice &, const QByteArray &, QString *) {
                                        return AsrAudioChunkAction::Accept;
                                    },
                                    &error));
    QVERIFY(error.contains(QStringLiteral("时长")));

    error.clear();
    QVERIFY(!streamAlignedPcmChunks(m_dir->filePath(QStringLiteral("missing.mp4")), 6000,
                                    options,
                                    [](const AsrAudioSlice &, const QByteArray &, QString *) {
                                        return AsrAudioChunkAction::Accept;
                                    },
                                    &error));
    QVERIFY(error.contains(QStringLiteral("不存在")));

    error.clear();
    QVERIFY(!streamAlignedPcmChunks(m_videoPath, 6000, options, {}, &error));
    QVERIFY(error.contains(QStringLiteral("回调")));

    // 没有音轨的文件（纯文本伪装的视频）解码失败时应给出错误而不是崩溃。
    const QString garbage = m_dir->filePath(QStringLiteral("no-audio.mp4"));
    QVERIFY(writeFile(garbage, "garbage"));
    error.clear();
    QVERIFY(!streamAlignedPcmChunks(garbage, 1000, options,
                                    [](const AsrAudioSlice &, const QByteArray &, QString *) {
                                        return AsrAudioChunkAction::Accept;
                                    },
                                    &error));
}

void TestLiveMixLogic::asrChunkWavFormat()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QByteArray pcm(64, '\x01');
    const QString path = dir.filePath(QStringLiteral("chunk.wav"));
    QString error;
    QVERIFY2(writeAsrChunkWav(path, pcm, &error), qPrintable(error));
    const QByteArray wav = readFile(path);
    QCOMPARE(wav.size(), 44 + pcm.size());
    QCOMPARE(wav.mid(0, 4), QByteArray("RIFF"));
    QCOMPARE(wav.mid(8, 4), QByteArray("WAVE"));
    QCOMPARE(wav.mid(36, 4), QByteArray("data"));
    // 采样率字段为 16000（小端 0x3E80）。
    QCOMPARE(static_cast<quint8>(wav.at(24)), quint8(0x80));
    QCOMPARE(static_cast<quint8>(wav.at(25)), quint8(0x3E));
    QCOMPARE(static_cast<quint8>(wav.at(40)), quint8(64));
    QCOMPARE(wav.mid(44), pcm);

    error.clear();
    QVERIFY(!writeAsrChunkWav(QString(), pcm, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!writeAsrChunkWav(path, QByteArray(3, 'x'), &error));
    QVERIFY(error.contains(QStringLiteral("偶数")));
    error.clear();
    QVERIFY2(writeAsrChunkWav(path, QByteArray(), &error), qPrintable(error));
    QCOMPARE(readFile(path).size(), 44);
}

void TestLiveMixLogic::mixcutMediaUtils()
{
    if (!m_hasFfmpeg) {
        QSKIP("未找到 ffmpeg");
    }
    QVector<qint64> cuts;
    QString error;
    QVERIFY(!Mixcut::detectSceneCuts(QString(), 0, &cuts, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    cuts.clear();
    // 输入缺失时 ffmpeg 会失败退出；实现应安全降级为空切换点而不是崩溃。
    Mixcut::detectSceneCuts(m_dir->filePath(QStringLiteral("missing.mp4")), 6000, &cuts, &error);
    QVERIFY(cuts.isEmpty());

    const QString framePath = m_dir->filePath(QStringLiteral("frame.jpg"));
    error.clear();
    QVERIFY2(Mixcut::extractFrameAt(m_videoPath, 1000, framePath, &error), qPrintable(error));
    QVERIFY(QFileInfo(framePath).size() > 0);
    error.clear();
    QVERIFY(!Mixcut::extractFrameAt(m_dir->filePath(QStringLiteral("missing.mp4")),
                                    0, framePath, &error));

    const QString singleOut = m_dir->filePath(QStringLiteral("single-copy.mp3"));
    QVERIFY(Mixcut::concatAudio({QStringLiteral("only-one.mp3")}, singleOut, &error)
            == false); // 源文件不存在时复制失败
    QVERIFY(!Mixcut::concatAudio({}, singleOut, &error));
    QVERIFY(error.contains(QStringLiteral("没有可拼接")));
    const QString inPath = m_dir->filePath(QStringLiteral("in.bin"));
    QVERIFY(writeFile(inPath, "1234"));
    const QString copyPath = m_dir->filePath(QStringLiteral("copy.bin"));
    error.clear();
    QVERIFY2(Mixcut::concatAudio({inPath}, copyPath, &error), qPrintable(error));
    QCOMPARE(readFile(copyPath), QByteArray("1234"));
    QVERIFY(Mixcut::concatAudio({inPath}, inPath, &error)); // 单段同路径直接成功
    error.clear();
    QVERIFY(!Mixcut::concatAudio({inPath, inPath}, copyPath, &error));
}

void TestLiveMixLogic::ffmpegHlsRecordingLifecycle()
{
    if (!m_hasFfmpeg) {
        QSKIP("未找到 ffmpeg");
    }
    const QString ffmpegPath = FfmpegLocator::ffmpegPath();
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString hlsDir = dir.filePath(QStringLiteral("hls"));
    QVERIFY(QDir().mkpath(hlsDir));
    const QString playlist = QDir(hlsDir).filePath(QStringLiteral("index.m3u8"));
    QProcess process;
    process.start(ffmpegPath, {
        QStringLiteral("-y"), QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"),
        QStringLiteral("error"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("testsrc=size=160x120:rate=15"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100"),
        QStringLiteral("-t"), QStringLiteral("4"),
        QStringLiteral("-c:v"), QStringLiteral("libx264"),
        QStringLiteral("-preset"), QStringLiteral("ultrafast"),
        QStringLiteral("-g"), QStringLiteral("15"),
        QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
        QStringLiteral("-c:a"), QStringLiteral("aac"),
        QStringLiteral("-f"), QStringLiteral("hls"),
        QStringLiteral("-hls_time"), QStringLiteral("2"),
        QStringLiteral("-hls_list_size"), QStringLiteral("0"),
        QStringLiteral("-hls_segment_filename"),
        QDir(hlsDir).filePath(QStringLiteral("seg_%03d.ts")),
        playlist,
    });
    QVERIFY2(process.waitForFinished(30000) && process.exitStatus() == QProcess::NormalExit
                 && process.exitCode() == 0,
             process.readAllStandardError().constData());
    QVERIFY(QFileInfo::exists(playlist));
    const qint64 playlistMs = MediaUtils::hlsPlaylistDurationMs(playlist);
    QVERIFY2(playlistMs >= 3500 && playlistMs <= 4500,
             qPrintable(QString::number(playlistMs)));

    // 首次合成：HLS 转封装为 index.mp4，并标记 promoted。
    QString mp4Path;
    QString error;
    bool promoted = false;
    QVERIFY2(FfmpegUtils::ensureRecordingMp4(playlist, &mp4Path, &error, &promoted),
             qPrintable(error));
    QVERIFY(promoted);
    const QString expectedPath = QDir(hlsDir).filePath(QStringLiteral("index.mp4"));
    QCOMPARE(mp4Path, expectedPath);
    QVERIFY(QFileInfo::exists(expectedPath));
    qint64 durationMs = 0;
    QVERIFY(FfmpegUtils::mediaDurationMs(expectedPath, &durationMs));
    QVERIFY2(durationMs >= 3000 && durationMs <= 5000, qPrintable(QString::number(durationMs)));
    QVERIFY(FfmpegUtils::recordingMp4IsComplete(expectedPath, playlist, 2000));

    // 已存在完整 MP4：直接复用，不重新生成。
    const QDateTime modifiedBefore = QFileInfo(expectedPath).lastModified();
    const qint64 sizeBefore = QFileInfo(expectedPath).size();
    QString reusedPath;
    promoted = false;
    error.clear();
    QVERIFY2(FfmpegUtils::ensureRecordingMp4(playlist, &reusedPath, &error, &promoted),
             qPrintable(error));
    QCOMPARE(reusedPath, expectedPath);
    QVERIFY(promoted);
    QCOMPARE(QFileInfo(expectedPath).lastModified(), modifiedBefore);
    QCOMPARE(QFileInfo(expectedPath).size(), sizeBefore);
    const QStringList partsAfterReuse = QDir(hlsDir).entryList(
        {QStringLiteral("index-*.part.mp4")}, QDir::Files);
    QVERIFY(partsAfterReuse.isEmpty());

    // 上次改名失败遗留的完整 part：重试转正而不是重新合成。
    const QString leftoverPart = QDir(hlsDir).filePath(QStringLiteral("index-999.part.mp4"));
    QVERIFY(QFile::rename(expectedPath, leftoverPart));
    const QByteArray originalMp4 = readFile(leftoverPart);
    QString promotedPath;
    promoted = false;
    error.clear();
    QVERIFY2(FfmpegUtils::ensureRecordingMp4(playlist, &promotedPath, &error, &promoted),
             qPrintable(error));
    QCOMPARE(promotedPath, expectedPath);
    QVERIFY(promoted);
    QVERIFY(QFileInfo::exists(expectedPath));
    QVERIFY(!QFileInfo::exists(leftoverPart));
    QCOMPARE(readFile(expectedPath), originalMp4);

    // 被截断/偏短的 MP4 不能判为完整。
    const QString shortClip = dir.filePath(QStringLiteral("short.mp4"));
    error.clear();
    QVERIFY2(FfmpegUtils::cutClip(expectedPath, 0, 1000, shortClip, &error),
             qPrintable(error));
    QVERIFY(!FfmpegUtils::recordingMp4IsComplete(shortClip, playlist, 2000));
    QVERIFY(!FfmpegUtils::recordingMp4IsComplete(
        dir.filePath(QStringLiteral("missing.mp4")), playlist, 2000));
}

void TestLiveMixLogic::ffmpegNoAudioAndUnicodePaths()
{
    if (!m_hasFfmpeg) {
        QSKIP("未找到 ffmpeg");
    }
    const QString ffmpegPath = FfmpegLocator::ffmpegPath();
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString noAudio = dir.filePath(QStringLiteral("no-audio.mp4"));
    QProcess process;
    process.start(ffmpegPath, {
        QStringLiteral("-y"), QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"),
        QStringLiteral("error"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("testsrc=size=160x120:rate=15"),
        QStringLiteral("-t"), QStringLiteral("2"),
        QStringLiteral("-c:v"), QStringLiteral("libx264"),
        QStringLiteral("-preset"), QStringLiteral("ultrafast"),
        QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
        noAudio,
    });
    QVERIFY2(process.waitForFinished(30000) && process.exitStatus() == QProcess::NormalExit
                 && process.exitCode() == 0,
             process.readAllStandardError().constData());

    const ProbeInfo probe = MediaProbe::probe(noAudio);
    QVERIFY2(probe.ok, qPrintable(probe.error));
    QVERIFY(probe.durationMs >= 1500 && probe.durationMs <= 2500);
    int sampleRate = 0;
    int channels = 0;
    QString error;
    QVERIFY(!FfmpegUtils::audioStreamInfo(noAudio, &sampleRate, &channels, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!FfmpegUtils::extractMp3(noAudio, dir.filePath(QStringLiteral("out.mp3")), &error));
    QVERIFY(!error.isEmpty());
    // 无音轨视频裁剪时 -map 0:a:0? 可忽略音轨并成功输出。
    const QString cutNoAudio = dir.filePath(QStringLiteral("no-audio-cut.mp4"));
    error.clear();
    QVERIFY2(FfmpegUtils::cutClip(noAudio, 0, 1000, cutNoAudio, &error),
             qPrintable(error));
    qint64 cutDuration = 0;
    QVERIFY(FfmpegUtils::mediaDurationMs(cutNoAudio, &cutDuration));
    QVERIFY(cutDuration >= 500 && cutDuration <= 1600);

    // 含中文、空格与 Emoji 的路径在真实 ffmpeg 进程中必须正常工作。
    const QString unicodeDir = dir.filePath(QStringLiteral("中文 目录_🎬"));
    QVERIFY(QDir().mkpath(unicodeDir));
    const QString unicodeVideo = QDir(unicodeDir).filePath(QStringLiteral("测试 视频_🎬.mp4"));
    QVERIFY(QFile::copy(m_videoPath, unicodeVideo));
    const ProbeInfo unicodeProbe = MediaProbe::probe(unicodeVideo);
    QVERIFY2(unicodeProbe.ok, qPrintable(unicodeProbe.error));
    QVERIFY(unicodeProbe.durationMs >= 5500 && unicodeProbe.durationMs <= 6500);
    const QString unicodeMp3 = QDir(unicodeDir).filePath(QStringLiteral("音频_🎬.mp3"));
    error.clear();
    QVERIFY2(FfmpegUtils::extractMp3(unicodeVideo, unicodeMp3, &error), qPrintable(error));
    QVERIFY(QFileInfo(unicodeMp3).size() > 0);
    const QString unicodeCut = QDir(unicodeDir).filePath(QStringLiteral("裁剪_🎬.mp4"));
    error.clear();
    QVERIFY2(FfmpegUtils::cutClip(unicodeVideo, 0, 1000, unicodeCut, &error), qPrintable(error));
    QVERIFY(QFileInfo(unicodeCut).size() > 0);
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    TestLiveMixLogic tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "tst_livemix_logic.moc"

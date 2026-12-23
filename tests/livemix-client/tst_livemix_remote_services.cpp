// LiveMix 客户端固定域名服务 / 草稿下载 / 成片导出可靠性测试（Qt Test）。
//
// 覆盖：经本地 TLS MITM 代理拦截固定域名（capcut-mate / assets）后的客户端行为：
// 素材服务解析与错误映射、剪映小助手上传/建草稿/添加轨道/云渲染/文件列表/失败重试、
// 草稿下载成功/复用/迁移/失败、草稿批量下载 6 路并发与失败重试/取消、
// 成片导出成功/续传/失败/取消、成片批量导出 3 路并发与失败重试/取消。
// 所有请求只经本地 mock（MOCK_URL + MOCK_HTTPS_PROXY + MOCK_CA_CERT），不访问外网。

#include <QtTest>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>

#include "api/AssetsClient.h"
#include "api/CapCutMateClient.h"
#include "api/HttpClient.h"
#include "data/ClipTypes.h"
#include "data/MediaRepository.h"
#include "services/DraftDownloadManager.h"
#include "services/DraftDownloader.h"
#include "services/VideoExportManager.h"
#include "services/VideoExporter.h"

#include "TestIdentity.h"

namespace {

const char *kDraftUrlBase = "https://capcut-mate.jcaigc.cn/draft/detail?draft_id=";
const char *kMockFileBase = "https://capcut-mate.jcaigc.cn/mockfiles/";

QString mockUrl()
{
    return qEnvironmentVariable("MOCK_URL").trimmed();
}

QString proxyEnv()
{
    return qEnvironmentVariable("MOCK_HTTPS_PROXY").trimmed();
}

QString caCertPath()
{
    return qEnvironmentVariable("MOCK_CA_CERT").trimmed();
}

bool writeTextFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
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

QStringList listFilesRecursive(const QString &root)
{
    QStringList files;
    QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        files.append(QDir(root).relativeFilePath(it.next()));
    }
    files.sort();
    return files;
}

void cleanTestPaths()
{
    for (QStandardPaths::StandardLocation location :
         {QStandardPaths::AppConfigLocation, QStandardPaths::CacheLocation,
          QStandardPaths::AppDataLocation}) {
        const QString path = QStandardPaths::writableLocation(location);
        if (!path.isEmpty() && path.contains(livemixTestOrg())) {
            QDir(path).removeRecursively();
        }
    }
}

struct AdminResponse
{
    int status = 0;
    QByteArray body;
    QJsonObject json;
};

// 管理接口直连 mock HTTP，显式绕过测试进程设置的 HTTPS 代理。
AdminResponse adminCall(const QString &method, const QString &path,
                        const QJsonObject &payload = QJsonObject())
{
    AdminResponse result;
    QNetworkAccessManager manager;
    manager.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    QNetworkRequest request(QUrl(mockUrl() + path));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    QNetworkReply *reply = nullptr;
    if (method == QLatin1String("GET")) {
        reply = manager.get(request);
    } else if (method == QLatin1String("DELETE")) {
        reply = manager.sendCustomRequest(request, "DELETE");
    } else {
        const QByteArray body = payload.isEmpty()
            ? QByteArray("{}")
            : QJsonDocument(payload).toJson(QJsonDocument::Compact);
        reply = manager.post(request, body);
    }
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (reply->isRunning()) {
        loop.exec();
    }
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.body = reply->readAll();
    result.json = QJsonDocument::fromJson(result.body).object();
    reply->deleteLater();
    return result;
}

QJsonArray ledger()
{
    const AdminResponse response = adminCall(QStringLiteral("GET"),
                                             QStringLiteral("/__admin/requests"));
    return response.json.value(QStringLiteral("requests")).toArray();
}

QJsonArray ledgerFor(const QString &method, const QString &path)
{
    QJsonArray filtered;
    for (const QJsonValue &value : ledger()) {
        const QJsonObject record = value.toObject();
        if (record.value(QStringLiteral("method")).toString() == method
            && record.value(QStringLiteral("path")).toString() == path) {
            filtered.append(record);
        }
    }
    return filtered;
}

int ledgerCount(const QString &method, const QString &path)
{
    return ledgerFor(method, path).size();
}

void addFault(const QJsonObject &fault)
{
    const AdminResponse response = adminCall(QStringLiteral("POST"),
                                             QStringLiteral("/__admin/faults"), fault);
    QCOMPARE(response.status, 200);
}

void setConfig(const QJsonObject &patch)
{
    const AdminResponse response = adminCall(QStringLiteral("POST"),
                                             QStringLiteral("/__admin/config"), patch);
    QCOMPARE(response.status, 200);
}

bool waitForCondition(const std::function<bool()> &predicate, int timeoutMs = 8000)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (predicate()) {
            return true;
        }
        QTest::qWait(15);
    }
    return predicate();
}

ClipDraft makeDraft(qint64 rowId, const QString &draftId, const QString &title = QString())
{
    ClipDraft draft;
    draft.id = rowId;
    draft.sourceId = 1;
    draft.draftId = draftId;
    draft.draftUrl = QString::fromLatin1(kDraftUrlBase) + draftId;
    draft.title = title.isEmpty() ? QStringLiteral("切片%1").arg(rowId) : title;
    draft.description = QStringLiteral("描述");
    draft.durationMs = 60000;
    draft.sourceStartMs = 1000;
    draft.sourceEndMs = 61000;
    return draft;
}

QString draftContentJson(const QString &videoUrl, const QString &audioUrl)
{
    QJsonObject content;
    content.insert(QStringLiteral("config"),
                   QJsonObject{{QStringLiteral("material_save_mode"), 0}});
    QJsonObject materials;
    materials.insert(QStringLiteral("videos"), QJsonArray{
        QJsonObject{
            {QStringLiteral("path"), videoUrl},
            {QStringLiteral("material_name"), QStringLiteral("主视频")},
        },
    });
    materials.insert(QStringLiteral("audios"), QJsonArray{
        QJsonObject{
            {QStringLiteral("path"), audioUrl},
            {QStringLiteral("material_name"), QStringLiteral("背景音乐")},
        },
    });
    content.insert(QStringLiteral("materials"), materials);
    return QString::fromUtf8(QJsonDocument(content).toJson(QJsonDocument::Compact));
}

} // namespace

class TestLiveMixRemoteServices : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();

    void assetsClientParsingAndErrors();
    void capCutMateClientUploadCreateAndPayloads();
    void capCutMateClientRetriesAndDraftFiles();
    void draftDownloaderSuccessReuseAndMigration();
    void draftDownloaderFailureModes();
    void draftDownloadManagerSingleRetryAndCancel();
    void draftDownloadManagerBatchConcurrency();
    void draftDownloadManagerBatchFailureIsolationAndRetry();
    void draftDownloadManagerCancelBatch();
    void videoExporterSuccessResumeAndFailures();
    void videoExportManagerBatchConcurrency();
    void videoExportManagerBatchFailureRetryAndCancel();

private:
    bool ready() const { return m_ready; }

    void configureUrlSession(const QByteArray &videoContent = QByteArray(2048, 'V'),
                             const QByteArray &audioContent = QByteArray(1024, 'A'),
                             int delayMs = 0)
    {
        const QString videoUrl = QString::fromLatin1(kMockFileBase) + QStringLiteral("video1.mp4");
        const QString audioUrl = QStringLiteral("https://assets.gogoshine.com/mockfiles/audio1.mp3");
        QJsonObject files;
        files.insert(QStringLiteral("draft_content.json"),
                     draftContentJson(videoUrl, audioUrl));
        files.insert(QStringLiteral("video1.mp4"), QString::fromLatin1(videoContent));
        files.insert(QStringLiteral("audio1.mp3"), QString::fromLatin1(audioContent));
        setConfig(QJsonObject{
            {QStringLiteral("mock_files"), files},
            {QStringLiteral("capcut_get_draft_files"),
             QJsonArray{QStringLiteral("draft_content.json")}},
            {QStringLiteral("capcut_video_mode"), QString()},
            {QStringLiteral("capcut_fail_drafts"), QJsonArray()},
            {QStringLiteral("mock_file_delay_ms"), delayMs},
        });
    }

    QTemporaryDir *m_dir = nullptr;
    bool m_ready = false;
};

void TestLiveMixRemoteServices::initTestCase()
{
    QCoreApplication::setOrganizationName(livemixTestOrg());
    QCoreApplication::setApplicationName(livemixTestApp());
    QCoreApplication::setApplicationVersion(QStringLiteral("2.1.7"));
    cleanTestPaths();

    m_dir = new QTemporaryDir();
    QVERIFY(m_dir->isValid());

    const QString proxy = proxyEnv();
    const QString caPath = caCertPath();
    m_ready = !mockUrl().isEmpty() && !proxy.isEmpty()
        && !caPath.isEmpty() && QFileInfo::exists(caPath);
    if (!m_ready) {
        qWarning("MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT 未设置：固定域名测试将被跳过");
        return;
    }
    const int colon = proxy.lastIndexOf(QLatin1Char(':'));
    QVERIFY(colon > 0);
    const QString host = proxy.left(colon);
    const quint16 port = quint16(proxy.mid(colon + 1).toUShort());

    QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
    QList<QSslCertificate> cas = ssl.caCertificates();
    const QList<QSslCertificate> extra = QSslCertificate::fromPath(caPath);
    QVERIFY(!extra.isEmpty());
    cas.append(extra);
    ssl.setCaCertificates(cas);
    QSslConfiguration::setDefaultConfiguration(ssl);

    QNetworkProxy::setApplicationProxy(
        QNetworkProxy(QNetworkProxy::HttpProxy, host, port));
}

void TestLiveMixRemoteServices::cleanupTestCase()
{
    QNetworkProxy::setApplicationProxy(QNetworkProxy::DefaultProxy);
    cleanTestPaths();
    delete m_dir;
    m_dir = nullptr;
}

void TestLiveMixRemoteServices::init()
{
    if (!m_ready) {
        return;
    }
    cleanTestPaths();
    const AdminResponse faults = adminCall(QStringLiteral("DELETE"),
                                           QStringLiteral("/__admin/faults"));
    QCOMPARE(faults.status, 200);
    const AdminResponse reset = adminCall(QStringLiteral("POST"),
                                          QStringLiteral("/__admin/reset"));
    QCOMPARE(reset.status, 200);
    setConfig(QJsonObject{
        {QStringLiteral("mock_files"), QJsonObject()},
        {QStringLiteral("capcut_get_draft_files"), QJsonArray()},
        {QStringLiteral("capcut_video_mode"), QString()},
        {QStringLiteral("capcut_video_progress"), 0},
        {QStringLiteral("capcut_video_error"), QString()},
        {QStringLiteral("capcut_fail_drafts"), QJsonArray()},
        {QStringLiteral("mock_file_delay_ms"), 0},
    });
}

void TestLiveMixRemoteServices::assetsClientParsingAndErrors()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    HttpClient http;
    AssetsClient client(&http);
    QString error;

    BgmTrack bgm;
    QVERIFY2(client.randomBgm(&bgm, &error), qPrintable(error));
    QCOMPARE(bgm.resourceId, QStringLiteral("bgm-mock-1"));
    QCOMPARE(bgm.name, QStringLiteral("Mock 背景音乐"));
    QVERIFY(bgm.url.endsWith(QStringLiteral("/mockfiles/assets/bgm-mock-1.mp3")));
    QCOMPARE(bgm.durationMs, qint64(120000));
    const QJsonArray bgmRecords =
        ledgerFor(QStringLiteral("GET"), QStringLiteral("/openapi/assets/v1/bgm/random"));
    QCOMPARE(bgmRecords.size(), 1);
    QCOMPARE(bgmRecords.first().toObject().value(QStringLiteral("status")).toInt(), 200);
    QVERIFY(bgmRecords.first().toObject().value(QStringLiteral("query")).toString()
                .contains(QStringLiteral("limit=1")));

    QVector<SfxAsset> sfx;
    error.clear();
    QVERIFY2(client.listSfx(&sfx, &error), qPrintable(error));
    QCOMPARE(sfx.size(), 2); // 缺少时长 / 缺少 resource_id 的坏数据被忽略
    QCOMPARE(sfx.at(0).resourceId, QStringLiteral("sfx-mock-1"));
    QCOMPARE(sfx.at(0).durationMs, qint64(800));
    QCOMPARE(sfx.at(1).resourceId, QStringLiteral("sfx-mock-2"));
    const QJsonArray sfxRecords =
        ledgerFor(QStringLiteral("GET"), QStringLiteral("/openapi/assets/v1/sfx"));
    QVERIFY(sfxRecords.first().toObject().value(QStringLiteral("query")).toString()
                .contains(QStringLiteral("page=1")));
    QVERIFY(sfxRecords.first().toObject().value(QStringLiteral("query")).toString()
                .contains(QStringLiteral("page_size=100")));

    QVector<ImageAsset> images;
    error.clear();
    QVERIFY2(client.randomImages(3, QStringLiteral("去重"), &images, &error),
             qPrintable(error));
    QCOMPARE(images.size(), 2); // 缺少 file_url 的坏数据被忽略
    QCOMPARE(images.at(0).resourceId, QStringLiteral("img-mock-1"));
    QCOMPARE(images.at(0).width, 1080);
    QCOMPARE(images.at(0).height, 1920);
    QCOMPARE(images.at(1).resourceId, QStringLiteral("42")); // 数字 ID 转字符串
    const QJsonArray imageRecords =
        ledgerFor(QStringLiteral("GET"), QStringLiteral("/openapi/assets/v1/images/random"));
    const QString imageQuery = imageRecords.first().toObject()
                                   .value(QStringLiteral("query")).toString();
    QVERIFY2(imageQuery.contains(QStringLiteral("limit=3")), qPrintable(imageQuery));
    QVERIFY2(imageQuery.contains(QStringLiteral("tags=")), qPrintable(imageQuery));

    QString url;
    error.clear();
    QVERIFY2(client.resourceUrl(QStringLiteral("res-123"), &url, &error), qPrintable(error));
    QVERIFY(url.endsWith(QStringLiteral("/mockfiles/resources/res-123.mp3")));
    error.clear();
    QVERIFY(!client.resourceUrl(QStringLiteral("missing-url"), &url, &error));
    QVERIFY2(error.contains(QStringLiteral("缺少文件地址")), qPrintable(error));
    error.clear();
    QVERIFY(!client.resourceUrl(QString(), &url, &error));
    QVERIFY2(error.contains(QStringLiteral("为空")), qPrintable(error));

    // 错误映射：401 鉴权、403 权限、业务 code、500。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("assets-401")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/openapi/assets/v1/bgm/random")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 401},
        {QStringLiteral("body"), QStringLiteral("{\"code\":401,\"message\":\"denied\"}")},
    });
    error.clear();
    QVERIFY(!client.randomBgm(&bgm, &error));
    // Qt 会把 HTTP 401 归类为网络错误，AssetsClient 此时走 networkOk 分支；
    // 错误里必须保留 HTTP 状态与业务 body 以便排查。
    QVERIFY2(error.contains(QStringLiteral("401")) || error.contains(QStringLiteral("鉴权失败")),
             qPrintable(error));
    QVERIFY2(error.contains(QStringLiteral("denied")), qPrintable(error));

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("assets-403-sfx")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/openapi/assets/v1/sfx")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 403},
        {QStringLiteral("body"), QStringLiteral("{\"code\":403,\"message\":\"denied\"}")},
    });
    error.clear();
    QVERIFY(!client.listSfx(&sfx, &error));
    QVERIFY2(error.contains(QStringLiteral("403")) || error.contains(QStringLiteral("拒绝访问")),
             qPrintable(error));

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("assets-code")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/openapi/assets/v1/images/random")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 200},
        {QStringLiteral("body"), QStringLiteral("{\"code\":1234,\"message\":\"quota exceeded\"}")},
    });
    error.clear();
    QVERIFY(!client.randomImages(1, QString(), &images, &error));
    QVERIFY2(error.contains(QStringLiteral("quota exceeded")), qPrintable(error));

    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("assets-500")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/openapi/assets/v1/bgm/random")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 500},
        {QStringLiteral("body"), QStringLiteral("{\"code\":500,\"message\":\"busy\"}")},
    });
    error.clear();
    QVERIFY(!client.randomBgm(&bgm, &error));
    QVERIFY2(error.contains(QStringLiteral("HTTP 500")), qPrintable(error));
}

void TestLiveMixRemoteServices::capCutMateClientUploadCreateAndPayloads()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    HttpClient http;
    CapCutMateClient client(&http);
    QString error;
    const QString sampleFile = m_dir->filePath(QStringLiteral("upload-sample.mp4"));
    QVERIFY(writeTextFile(sampleFile, QByteArray(4096, 'U')));

    QString uploadedUrl;
    QVERIFY2(client.uploadFile(sampleFile, QStringLiteral("test-key-upload"),
                               &uploadedUrl, &error),
             qPrintable(error));
    QCOMPARE(uploadedUrl,
             QStringLiteral("https://capcut-mate.jcaigc.cn/mockfiles/uploaded.bin"));
    const QJsonArray uploadRecords =
        ledgerFor(QStringLiteral("POST"), QStringLiteral("/openapi/capcut-mate/v1/upload_file"));
    QCOMPARE(uploadRecords.size(), 1);
    QCOMPARE(uploadRecords.first().toObject().value(QStringLiteral("status")).toInt(), 200);
    QVERIFY(uploadRecords.first().toObject().value(QStringLiteral("body_preview")).toString()
                .contains(QStringLiteral("test-key-upload")));
    error.clear();
    QVERIFY(!client.uploadFile(m_dir->filePath(QStringLiteral("missing.mp4")),
                               QStringLiteral("test-key"), &uploadedUrl, &error));
    QVERIFY2(error.contains(QStringLiteral("不存在")), qPrintable(error));

    CapCutDraftInfo draft;
    error.clear();
    QVERIFY2(client.createDraft(1080, 1920, &draft, &error), qPrintable(error));
    QCOMPARE(draft.draftId, QStringLiteral("mock-draft-0001"));
    QVERIFY(draft.draftUrl.contains(QStringLiteral("draft_id=mock-draft-0001")));
    const QJsonArray createRecords =
        ledgerFor(QStringLiteral("POST"), QStringLiteral("/openapi/capcut-mate/v1/create_draft"));
    QCOMPARE(createRecords.size(), 1);
    const QJsonObject createBody = QJsonDocument::fromJson(
        createRecords.first().toObject().value(QStringLiteral("body")).toString().toUtf8())
                                       .object();
    QCOMPARE(createBody.value(QStringLiteral("width")).toInt(), 1080);
    QCOMPARE(createBody.value(QStringLiteral("height")).toInt(), 1920);

    CapCutDraftInfo secondDraft;
    error.clear();
    QVERIFY2(client.createDraft(1920, 1080, &secondDraft, &error), qPrintable(error));
    QVERIFY(secondDraft.draftId != draft.draftId);
    QCOMPARE(secondDraft.draftId, QStringLiteral("mock-draft-0002"));

    // addVideos：时间轴、转场、变速 scene_timelines 与缩放参数。
    QVector<CapCutVideoInfo> videos;
    CapCutVideoInfo v1;
    v1.url = QStringLiteral("https://capcut-mate.jcaigc.cn/mockfiles/v1.mp4");
    v1.startUs = 0;
    v1.endUs = 5000000;
    v1.sceneStartUs = 0;
    v1.sceneEndUs = 4500000;
    v1.transition = QStringLiteral("叠化");
    v1.transitionDurationUs = 300000;
    videos.append(v1);
    CapCutVideoInfo v2;
    v2.url = QStringLiteral("https://capcut-mate.jcaigc.cn/mockfiles/v2.mp4");
    v2.startUs = 5000000;
    v2.endUs = 9000000;
    v2.sceneStartUs = 5000000;
    v2.sceneEndUs = 8600000;
    videos.append(v2);
    error.clear();
    QVERIFY2(client.addVideos(draft.draftUrl, videos, 1.05, 1.05, &error),
             qPrintable(error));
    const QJsonArray videoRecords =
        ledgerFor(QStringLiteral("POST"), QStringLiteral("/openapi/capcut-mate/v1/add_videos"));
    QCOMPARE(videoRecords.size(), 1);
    const QJsonObject videoBody = QJsonDocument::fromJson(
        videoRecords.first().toObject().value(QStringLiteral("body")).toString().toUtf8())
                                      .object();
    QCOMPARE(videoBody.value(QStringLiteral("draft_url")).toString(), draft.draftUrl);
    QVERIFY(qAbs(videoBody.value(QStringLiteral("scale_x")).toDouble() - 1.05) < 0.001);
    const QJsonArray sceneTimelines =
        videoBody.value(QStringLiteral("scene_timelines")).toArray();
    QCOMPARE(sceneTimelines.size(), 2);
    const QJsonArray videoInfos = QJsonDocument::fromJson(
        videoBody.value(QStringLiteral("video_infos")).toString().toUtf8()).array();
    QCOMPARE(videoInfos.size(), 2);
    QCOMPARE(videoInfos.at(0).toObject().value(QStringLiteral("transition")).toString(),
             QStringLiteral("叠化"));
    QCOMPARE(videoInfos.at(0).toObject().value(QStringLiteral("transition_duration")).toInteger(),
             qint64(300000));
    // 任一段缺变速信息时不提交 scene_timelines。
    QVector<CapCutVideoInfo> plainVideos = {v1};
    plainVideos[0].sceneStartUs = -1;
    plainVideos[0].sceneEndUs = -1;
    error.clear();
    QVERIFY2(client.addVideos(draft.draftUrl, plainVideos, 1.0, 1.0, &error),
             qPrintable(error));
    const QJsonArray plainRecords =
        ledgerFor(QStringLiteral("POST"), QStringLiteral("/openapi/capcut-mate/v1/add_videos"));
    const QJsonObject plainBody = QJsonDocument::fromJson(
        plainRecords.last().toObject().value(QStringLiteral("body")).toString().toUtf8())
                                      .object();
    QVERIFY(!plainBody.contains(QStringLiteral("scene_timelines")));

    // addCaptions / addAudios / addImages 请求体格式。
    QVector<CapCutCaption> captions;
    CapCutCaption caption;
    caption.startUs = 0;
    caption.endUs = 2000000;
    caption.text = QStringLiteral("第一条字幕");
    captions.append(caption);
    CapCutCaptionStyle style;
    style.font = QStringLiteral("黑体");
    style.fontSize = 15;
    style.textColor = QStringLiteral("#ffffff");
    style.inAnimation = QStringLiteral("渐显");
    style.transformX = 12;
    style.transformY = -800;
    error.clear();
    QVERIFY2(client.addCaptions(draft.draftUrl, captions, style, &error), qPrintable(error));
    const QJsonArray captionRecords =
        ledgerFor(QStringLiteral("POST"), QStringLiteral("/openapi/capcut-mate/v1/add_captions"));
    const QJsonObject captionBody = QJsonDocument::fromJson(
        captionRecords.last().toObject().value(QStringLiteral("body")).toString().toUtf8())
                                       .object();
    QCOMPARE(captionBody.value(QStringLiteral("font")).toString(), QStringLiteral("黑体"));
    QCOMPARE(captionBody.value(QStringLiteral("font_size")).toInt(), 15);
    QCOMPARE(captionBody.value(QStringLiteral("text_color")).toString(),
             QStringLiteral("#ffffff"));
    QCOMPARE(captionBody.value(QStringLiteral("transform_x")).toDouble(), 12.0);
    const QJsonArray captionArray = QJsonDocument::fromJson(
        captionBody.value(QStringLiteral("captions")).toString().toUtf8()).array();
    QCOMPARE(captionArray.size(), 1);
    QCOMPARE(captionArray.at(0).toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("第一条字幕"));

    QVector<CapCutAudioInfo> audios;
    CapCutAudioInfo audio;
    audio.url = QStringLiteral("https://assets.gogoshine.com/mockfiles/assets/audio1.mp3");
    audio.startUs = 0;
    audio.endUs = 9000000;
    audio.volume = 0.1;
    audio.durationUs = 120000000;
    audios.append(audio);
    error.clear();
    QVERIFY2(client.addAudios(draft.draftUrl, audios, &error), qPrintable(error));
    const QJsonArray audioRecords =
        ledgerFor(QStringLiteral("POST"), QStringLiteral("/openapi/capcut-mate/v1/add_audios"));
    const QJsonObject audioBody = QJsonDocument::fromJson(
        audioRecords.last().toObject().value(QStringLiteral("body")).toString().toUtf8())
                                    .object();
    const QJsonArray audioArray = QJsonDocument::fromJson(
        audioBody.value(QStringLiteral("audio_infos")).toString().toUtf8()).array();
    QCOMPARE(audioArray.size(), 1);
    QCOMPARE(audioArray.at(0).toObject().value(QStringLiteral("duration")).toInteger(),
             qint64(120000000));

    QVector<CapCutImageInfo> images;
    CapCutImageInfo image;
    image.url = QStringLiteral("https://assets.gogoshine.com/mockfiles/assets/img.png");
    image.startUs = 0;
    image.endUs = 3000000;
    images.append(image);
    error.clear();
    QVERIFY2(client.addImages(draft.draftUrl, images, 1.0, 1.0, 0, 200, 0.2, &error),
             qPrintable(error));
    const QJsonArray imageRecords =
        ledgerFor(QStringLiteral("POST"), QStringLiteral("/openapi/capcut-mate/v1/add_images"));
    const QJsonObject imageBody = QJsonDocument::fromJson(
        imageRecords.last().toObject().value(QStringLiteral("body")).toString().toUtf8())
                                    .object();
    QCOMPARE(imageBody.value(QStringLiteral("transform_y")).toInt(), 200);
    QVERIFY(qAbs(imageBody.value(QStringLiteral("alpha")).toDouble() - 0.2) < 0.001);

    // genVideo / genVideoStatus completed，视频地址指向 mock 文件。
    setConfig(QJsonObject{
        {QStringLiteral("mock_files"),
         QJsonObject{{QStringLiteral("exports/mock-draft-0001.mp4"),
                      QString(2048, QLatin1Char('E'))}}},
        {QStringLiteral("capcut_video_mode"), QStringLiteral("completed")},
    });
    error.clear();
    QVERIFY2(client.genVideo(draft.draftUrl, QStringLiteral("test-key"), &error),
             qPrintable(error));
    CapCutVideoStatus status;
    error.clear();
    QVERIFY2(client.genVideoStatus(draft.draftUrl, &status, &error), qPrintable(error));
    QCOMPARE(status.status, QStringLiteral("completed"));
    QCOMPARE(status.progress, 100);
    QCOMPARE(status.videoUrl,
             QStringLiteral("https://capcut-mate.jcaigc.cn/mockfiles/exports/mock-draft-0001.mp4"));
    QCOMPARE(ledgerCount(QStringLiteral("POST"), QStringLiteral("/openapi/capcut-mate/v1/gen_video")),
             1);

    // 200 响应里的业务错误码不能被当成成功。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("capcut-bad-size")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/openapi/capcut-mate/v1/create_draft")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 200},
        {QStringLiteral("body"), QStringLiteral("{\"code\":40001,\"message\":\"bad size\"}")},
    });
    const int createBefore = ledgerCount(QStringLiteral("POST"),
                                         QStringLiteral("/openapi/capcut-mate/v1/create_draft"));
    error.clear();
    QVERIFY(!client.createDraft(1, 1, &draft, &error));
    QVERIFY2(error.contains(QStringLiteral("bad size")), qPrintable(error));
    QCOMPARE(ledgerCount(QStringLiteral("POST"),
                         QStringLiteral("/openapi/capcut-mate/v1/create_draft")),
             createBefore + 1);

    // 429 + Retry-After 自动重试一次后成功。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("capcut-429")},
        {QStringLiteral("method"), QStringLiteral("POST")},
        {QStringLiteral("path"), QStringLiteral("/openapi/capcut-mate/v1/create_draft")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 429},
        {QStringLiteral("headers"), QJsonObject{{QStringLiteral("Retry-After"), QStringLiteral("1")}}},
        {QStringLiteral("body"), QStringLiteral("{\"code\":429,\"message\":\"rate limited\"}")},
    });
    const int beforeRetry = ledgerCount(QStringLiteral("POST"),
                                        QStringLiteral("/openapi/capcut-mate/v1/create_draft"));
    error.clear();
    QElapsedTimer timer;
    timer.start();
    QVERIFY2(client.createDraft(1080, 1920, &draft, &error), qPrintable(error));
    QVERIFY2(timer.elapsed() >= 800, qPrintable(QString::number(timer.elapsed())));
    QCOMPARE(ledgerCount(QStringLiteral("POST"),
                         QStringLiteral("/openapi/capcut-mate/v1/create_draft")),
             beforeRetry + 2);
}

void TestLiveMixRemoteServices::capCutMateClientRetriesAndDraftFiles()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    HttpClient http;
    CapCutMateClient client(&http);
    QString error;
    configureUrlSession();

    QStringList files;
    QVERIFY2(client.fetchDraftFiles(QStringLiteral("d1"), &files, &error), qPrintable(error));
    QCOMPARE(files.size(), 1);
    QVERIFY(files.first().endsWith(QStringLiteral("/mockfiles/draft_content.json")));
    const QJsonArray getRecords =
        ledgerFor(QStringLiteral("GET"), QStringLiteral("/openapi/capcut-mate/v1/get_draft"));
    QVERIFY(getRecords.first().toObject().value(QStringLiteral("query")).toString()
                .contains(QStringLiteral("draft_id=d1")));

    // 空文件列表必须失败。
    setConfig(QJsonObject{{QStringLiteral("capcut_get_draft_files"), QJsonArray()}});
    error.clear();
    QVERIFY(!client.fetchDraftFiles(QStringLiteral("d2"), &files, &error));
    QVERIFY2(error.contains(QStringLiteral("文件列表为空")), qPrintable(error));

    // 业务错误码（mock 按草稿 ID 注入失败）。
    configureUrlSession();
    setConfig(QJsonObject{{QStringLiteral("capcut_fail_drafts"),
                           QJsonArray{QStringLiteral("bad-draft")}}});
    error.clear();
    QVERIFY(!client.fetchDraftFiles(QStringLiteral("bad-draft"), &files, &error));
    QVERIFY2(error.contains(QStringLiteral("mock draft failure")), qPrintable(error));

    // 瞬时 503 在 fetchDraftFiles（retryTransient=true）上重试后成功。
    addFault(QJsonObject{
        {QStringLiteral("id"), QStringLiteral("get-draft-503")},
        {QStringLiteral("method"), QStringLiteral("GET")},
        {QStringLiteral("path"), QStringLiteral("/openapi/capcut-mate/v1/get_draft")},
        {QStringLiteral("times"), 1},
        {QStringLiteral("action"), QStringLiteral("status")},
        {QStringLiteral("status"), 503},
        {QStringLiteral("body"), QStringLiteral("{\"code\":503,\"message\":\"busy\"}")},
    });
    const int before = ledgerCount(QStringLiteral("GET"),
                                   QStringLiteral("/openapi/capcut-mate/v1/get_draft"));
    error.clear();
    QElapsedTimer timer;
    timer.start();
    QVERIFY2(client.fetchDraftFiles(QStringLiteral("d1"), &files, &error), qPrintable(error));
    // retryDelayMs 的瞬时错误退避区间为 1000ms ± 25%（最小约 750ms），
    // 这里留出计时抖动余量，验证确实等待后重试而不是立即重发。
    QVERIFY2(timer.elapsed() >= 700, qPrintable(QString::number(timer.elapsed())));
    QCOMPARE(ledgerCount(QStringLiteral("GET"),
                         QStringLiteral("/openapi/capcut-mate/v1/get_draft")),
             before + 2);
}

void TestLiveMixRemoteServices::draftDownloaderSuccessReuseAndMigration()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    const QByteArray videoContent(2048, 'V');
    const QByteArray audioContent(1024, 'A');
    configureUrlSession(videoContent, audioContent, 0);
    const QString dbPath = m_dir->filePath(QStringLiteral("draft-download.db"));
    const QString draftRoot = m_dir->filePath(QStringLiteral("draft-root"));
    MediaRepository repo(dbPath);
    QString dbError;
    QVERIFY2(repo.open(&dbError), qPrintable(dbError));
    const qint64 sourceId = repo.importLocalSource(
        QStringLiteral("源"), m_dir->filePath(QStringLiteral("src.mp4")), QString(), ProbeInfo(),
        &dbError);
    ClipDraft draft = makeDraft(0, QStringLiteral("d1"), QStringLiteral("测试切片"));
    draft.sourceId = sourceId;
    const qint64 rowId = repo.addClipDraft(draft, &dbError);
    QVERIFY(rowId > 0);
    draft.id = rowId;

    DraftDownloader downloader(dbPath, draftRoot, rowId);
    bool finishedCalled = false;
    bool finishedSuccess = false;
    QString finishedMessage;
    QString finishedPath;
    bool cancelledCalled = false;
    DraftDownloadJob lastJob;
    QObject::connect(&downloader, &DraftDownloader::finished,
                     [&](bool success, const QString &message, const QString &path) {
                         finishedCalled = true;
                         finishedSuccess = success;
                         finishedMessage = message;
                         finishedPath = path;
                     });
    QObject::connect(&downloader, &DraftDownloader::cancelled,
                     [&] { cancelledCalled = true; });
    QObject::connect(&downloader, &DraftDownloader::jobChanged,
                     [&](const DraftDownloadJob &job) { lastJob = job; });
    downloader.download();
    QVERIFY(finishedCalled);
    QVERIFY2(finishedSuccess, qPrintable(finishedMessage));
    QVERIFY(!cancelledCalled);
    QVERIFY(QFileInfo::exists(finishedPath));
    QVERIFY(finishedPath.startsWith(QDir(draftRoot).absolutePath()));
    QVERIFY(finishedPath.contains(QStringLiteral("测试切片_d1")));
    QCOMPARE(lastJob.status, DraftDownloadStatus::Done);
    QCOMPARE(lastJob.progress, 100.0);
    QCOMPARE(lastJob.doneFiles, 3);
    QCOMPARE(lastJob.totalFiles, 3);
    QCOMPARE(lastJob.localPath, finishedPath);

    // 草稿 JSON 已改写为剪映占位符路径，素材按类型落入子目录。
    const QString contentPath = QDir(finishedPath).filePath(QStringLiteral("draft_content.json"));
    const QJsonObject content =
        QJsonDocument::fromJson(readFile(contentPath)).object();
    const QJsonObject materials = content.value(QStringLiteral("materials")).toObject();
    const QString videoPath =
        materials.value(QStringLiteral("videos")).toArray().first().toObject()
            .value(QStringLiteral("path")).toString();
    QVERIFY2(videoPath.startsWith(
                 QStringLiteral("##_draftpath_placeholder_0E685133-18CE-45ED-8CB8-2904A212EC80_##/assets/videos/")),
             qPrintable(videoPath));
    QVERIFY(videoPath.endsWith(QStringLiteral(".mp4")));
    const QString audioPath =
        materials.value(QStringLiteral("audios")).toArray().first().toObject()
            .value(QStringLiteral("path")).toString();
    QVERIFY(audioPath.contains(QStringLiteral("/assets/audios/")));
    QCOMPARE(content.value(QStringLiteral("config")).toObject()
                 .value(QStringLiteral("material_save_mode")).toInt(),
             1);
    const QStringList files = listFilesRecursive(finishedPath);
    QVERIFY2(files.contains(QStringLiteral("draft_content.json")), qPrintable(files.join(',')));
    int videoCount = 0;
    int audioCount = 0;
    for (const QString &relative : files) {
        if (relative.startsWith(QStringLiteral("assets/videos/"))
            && relative.endsWith(QStringLiteral(".mp4"))) {
            QCOMPARE(readFile(QDir(finishedPath).filePath(relative)), videoContent);
            ++videoCount;
        } else if (relative.startsWith(QStringLiteral("assets/audios/"))
                   && relative.endsWith(QStringLiteral(".mp3"))) {
            QCOMPARE(readFile(QDir(finishedPath).filePath(relative)), audioContent);
            ++audioCount;
        }
    }
    QCOMPARE(videoCount, 1);
    QCOMPARE(audioCount, 1);
    QVERIFY2(QFileInfo::exists(QDir(finishedPath).filePath(
                 QStringLiteral("【剪映草稿】请用剪映打开查看成片.txt"))),
             qPrintable(files.join(',')));
    QVERIFY(!QFileInfo::exists(QDir(draftRoot).filePath(QStringLiteral(".livemix-staging"))));
    const ClipDraft persisted = repo.clipDraft(rowId, &dbError);
    QCOMPARE(persisted.downloadedPath, finishedPath);

    // 已下载且目录存在：再次下载直接复用，不发起网络请求。
    const int getBefore = ledgerCount(QStringLiteral("GET"),
                                      QStringLiteral("/openapi/capcut-mate/v1/get_draft"));
    DraftDownloader reuse(dbPath, draftRoot, rowId);
    QString reuseMessage;
    QString reusePath;
    bool reuseSuccess = false;
    QObject::connect(&reuse, &DraftDownloader::finished,
                     [&](bool success, const QString &message, const QString &path) {
                         reuseSuccess = success;
                         reuseMessage = message;
                         reusePath = path;
                     });
    reuse.download();
    QVERIFY(reuseSuccess);
    QVERIFY2(reuseMessage.contains(QStringLiteral("已下载")), qPrintable(reuseMessage));
    QCOMPARE(reusePath, finishedPath);
    QCOMPARE(ledgerCount(QStringLiteral("GET"),
                         QStringLiteral("/openapi/capcut-mate/v1/get_draft")),
             getBefore);

    // 用户修改草稿根目录后，旧目录整体迁移到新根目录。
    const QString movedFrom = m_dir->filePath(QStringLiteral("old-root/旧草稿目录"));
    QVERIFY(writeTextFile(movedFrom + QStringLiteral("/existing.txt"), "keep"));
    QVERIFY(repo.markDraftDownloaded(rowId, movedFrom, &dbError));
    const QString newRoot = m_dir->filePath(QStringLiteral("new-root"));
    DraftDownloader migrate(dbPath, newRoot, rowId);
    bool migrateSuccess = false;
    QString migrateMessage;
    QString migratePath;
    QObject::connect(&migrate, &DraftDownloader::finished,
                     [&](bool success, const QString &message, const QString &path) {
                         migrateSuccess = success;
                         migrateMessage = message;
                         migratePath = path;
                     });
    migrate.download();
    QVERIFY2(migrateSuccess, qPrintable(migrateMessage));
    QVERIFY2(migrateMessage.contains(QStringLiteral("移动")), qPrintable(migrateMessage));
    const QString expectedMoved = QDir(newRoot).filePath(QStringLiteral("旧草稿目录"));
    QCOMPARE(migratePath, expectedMoved);
    QVERIFY(!QFileInfo::exists(movedFrom));
    QVERIFY(QFileInfo::exists(expectedMoved + QStringLiteral("/existing.txt")));
    QCOMPARE(repo.clipDraft(rowId, &dbError).downloadedPath, expectedMoved);
    QCOMPARE(ledgerCount(QStringLiteral("GET"),
                         QStringLiteral("/openapi/capcut-mate/v1/get_draft")),
             getBefore);
}

void TestLiveMixRemoteServices::draftDownloaderFailureModes()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    const QString dbPath = m_dir->filePath(QStringLiteral("draft-failures.db"));
    const QString draftRoot = m_dir->filePath(QStringLiteral("draft-failure-root"));
    MediaRepository repo(dbPath);
    QString dbError;
    QVERIFY2(repo.open(&dbError), qPrintable(dbError));
    const qint64 sourceId = repo.importLocalSource(
        QStringLiteral("源"), m_dir->filePath(QStringLiteral("src2.mp4")), QString(), ProbeInfo(),
        &dbError);

    // 1. 记录不存在。
    {
        DraftDownloader downloader(dbPath, draftRoot, 99999);
        bool completed = false;
        bool success = true;
        QString message;
        QObject::connect(&downloader, &DraftDownloader::finished,
                         [&](bool ok, const QString &msg, const QString &) {
                             completed = true;
                             success = ok;
                             message = msg;
                         });
        downloader.download();
        QVERIFY(completed);
        QVERIFY(!success);
        QVERIFY(!message.isEmpty());
    }

    // 2. draft_id 为空。
    ClipDraft emptyId = makeDraft(0, QString(), QStringLiteral("空ID"));
    emptyId.sourceId = sourceId;
    emptyId.draftId.clear();
    const qint64 emptyRow = repo.addClipDraft(emptyId, &dbError);
    QVERIFY(emptyRow > 0);
    {
        DraftDownloader downloader(dbPath, draftRoot, emptyRow);
        bool completed = false;
        bool success = true;
        QString message;
        QObject::connect(&downloader, &DraftDownloader::finished,
                         [&](bool ok, const QString &msg, const QString &) {
                             completed = true;
                             success = ok;
                             message = msg;
                         });
        downloader.download();
        QVERIFY(completed);
        QVERIFY(!success);
        QVERIFY2(message.contains(QStringLiteral("draft_id")), qPrintable(message));
    }

    // 3. get_draft 返回空文件列表。
    configureUrlSession();
    setConfig(QJsonObject{{QStringLiteral("capcut_get_draft_files"), QJsonArray()}});
    ClipDraft normal = makeDraft(0, QStringLiteral("d-empty"));
    normal.sourceId = sourceId;
    const qint64 normalRow = repo.addClipDraft(normal, &dbError);
    QVERIFY(normalRow > 0);
    {
        DraftDownloader downloader(dbPath, draftRoot, normalRow);
        bool completed = false;
        bool success = true;
        QString message;
        QObject::connect(&downloader, &DraftDownloader::finished,
                         [&](bool ok, const QString &msg, const QString &) {
                             completed = true;
                             success = ok;
                             message = msg;
                         });
        downloader.download();
        QVERIFY(completed);
        QVERIFY(!success);
        QVERIFY2(message.contains(QStringLiteral("文件列表为空")), qPrintable(message));
    }

    // 4. 素材文件 404：下载失败且不产出正式目录。
    configureUrlSession();
    QJsonObject files = adminCall(QStringLiteral("GET"),
                                  QStringLiteral("/__admin/config"))
                            .json.value(QStringLiteral("mock_files")).toObject();
    files.remove(QStringLiteral("audio1.mp3"));
    setConfig(QJsonObject{{QStringLiteral("mock_files"), files}});
    ClipDraft missingAsset = makeDraft(0, QStringLiteral("d-404"));
    missingAsset.sourceId = sourceId;
    const qint64 missingRow = repo.addClipDraft(missingAsset, &dbError);
    QVERIFY(missingRow > 0);
    {
        DraftDownloader downloader(dbPath, draftRoot, missingRow);
        bool completed = false;
        bool success = true;
        QString message;
        QObject::connect(&downloader, &DraftDownloader::finished,
                         [&](bool ok, const QString &msg, const QString &) {
                             completed = true;
                             success = ok;
                             message = msg;
                         });
        downloader.download();
        QVERIFY(completed);
        QVERIFY(!success);
        QVERIFY2(message.contains(QStringLiteral("404")) || message.contains(QStringLiteral("下载草稿文件失败")),
                 qPrintable(message));
        const QStringList dirs = QDir(draftRoot).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
        for (const QString &dirName : dirs) {
            QVERIFY2(!dirName.endsWith(QStringLiteral("_d-404")), qPrintable(dirName));
        }
    }
}

void TestLiveMixRemoteServices::draftDownloadManagerSingleRetryAndCancel()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    const QString dbPath = m_dir->filePath(QStringLiteral("draft-manager.db"));
    const QString draftRoot = m_dir->filePath(QStringLiteral("draft-manager-root"));
    MediaRepository repo(dbPath);
    QString dbError;
    QVERIFY2(repo.open(&dbError), qPrintable(dbError));
    const qint64 sourceId = repo.importLocalSource(
        QStringLiteral("源"), m_dir->filePath(QStringLiteral("src3.mp4")), QString(), ProbeInfo(),
        &dbError);
    configureUrlSession();

    ClipDraft first = makeDraft(0, QStringLiteral("m1"), QStringLiteral("管理单条"));
    first.sourceId = sourceId;
    first.id = repo.addClipDraft(first, &dbError);
    QVERIFY(first.id > 0);

    DraftDownloadManager manager;
    int finishedCount = 0;
    QObject::connect(&manager, &DraftDownloadManager::jobFinished,
                     [&](const DraftDownloadJob &) { ++finishedCount; });
    manager.start(first, dbPath, draftRoot);
    QVERIFY(waitForCondition([&] { return manager.job(first.id).status == DraftDownloadStatus::Done; },
                             6000));
    QVERIFY(finishedCount >= 1);
    QVERIFY(QFileInfo::exists(manager.job(first.id).localPath));
    QCOMPARE(manager.job(first.id).progress, 100.0);

    // 失败后重试：先注入草稿级失败，再清除注入并重试成功。
    ClipDraft retryDraft = makeDraft(0, QStringLiteral("m-retry"), QStringLiteral("重试条目"));
    retryDraft.sourceId = sourceId;
    retryDraft.id = repo.addClipDraft(retryDraft, &dbError);
    QVERIFY(retryDraft.id > 0);
    setConfig(QJsonObject{{QStringLiteral("capcut_fail_drafts"),
                           QJsonArray{QStringLiteral("m-retry")}}});
    manager.start(retryDraft, dbPath, draftRoot);
    QVERIFY(waitForCondition([&] { return manager.job(retryDraft.id).status == DraftDownloadStatus::Error; },
                             6000));
    QVERIFY(manager.job(retryDraft.id).error.contains(QStringLiteral("mock draft failure")));
    setConfig(QJsonObject{{QStringLiteral("capcut_fail_drafts"), QJsonArray()}});
    manager.retry(retryDraft.id);
    QVERIFY(waitForCondition([&] { return manager.job(retryDraft.id).status == DraftDownloadStatus::Done; },
                             6000));
    QVERIFY(QFileInfo::exists(manager.job(retryDraft.id).localPath));

    // 下载过程中取消：立即移除任务，不产出正式目录。
    configureUrlSession(QByteArray(2048, 'V'), QByteArray(1024, 'A'), 600);
    ClipDraft cancelDraft = makeDraft(0, QStringLiteral("m-cancel"), QStringLiteral("取消条目"));
    cancelDraft.sourceId = sourceId;
    cancelDraft.id = repo.addClipDraft(cancelDraft, &dbError);
    QVERIFY(cancelDraft.id > 0);
    int removedCount = 0;
    QObject::connect(&manager, &DraftDownloadManager::jobRemoved,
                     [&](qint64 id) {
                         if (id == cancelDraft.id) {
                             ++removedCount;
                         }
                     });
    manager.start(cancelDraft, dbPath, draftRoot);
    QVERIFY(waitForCondition([&] { return manager.hasJob(cancelDraft.id); }, 1000));
    QTest::qWait(120);
    manager.cancel(cancelDraft.id);
    QVERIFY(waitForCondition([&] { return !manager.hasJob(cancelDraft.id); }, 4000));
    QVERIFY(removedCount >= 1);
    QVERIFY(!QFileInfo::exists(QDir(draftRoot).filePath(
        QStringLiteral("取消条目_m-cancel"))));
}

void TestLiveMixRemoteServices::draftDownloadManagerBatchConcurrency()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    const QString dbPath = m_dir->filePath(QStringLiteral("draft-batch.db"));
    const QString draftRoot = m_dir->filePath(QStringLiteral("draft-batch-root"));
    MediaRepository repo(dbPath);
    QString dbError;
    QVERIFY2(repo.open(&dbError), qPrintable(dbError));
    const qint64 sourceId = repo.importLocalSource(
        QStringLiteral("源"), m_dir->filePath(QStringLiteral("src4.mp4")), QString(), ProbeInfo(),
        &dbError);
    configureUrlSession(QByteArray(2048, 'V'), QByteArray(1024, 'A'), 180);

    QVector<ClipDraft> drafts;
    for (int i = 0; i < 8; ++i) {
        ClipDraft draft = makeDraft(0, QStringLiteral("batch-%1").arg(i),
                                    QStringLiteral("批量%1").arg(i));
        draft.sourceId = sourceId;
        draft.id = repo.addClipDraft(draft, &dbError);
        QVERIFY(draft.id > 0);
        drafts.append(draft);
    }

    DraftDownloadManager manager;
    int maxActive = 0;
    int maxQueued = 0;
    bool finished = false;
    QObject::connect(&manager, &DraftDownloadManager::batchChanged,
                     [&](const DraftBatchSnapshot &snapshot) {
                         maxActive = qMax(maxActive, snapshot.activeCount);
                         maxQueued = qMax(maxQueued, snapshot.queuedCount);
                     });
    QObject::connect(&manager, &DraftDownloadManager::batchFinished,
                     [&](const DraftBatchSnapshot &) { finished = true; });
    manager.startBatch(drafts, dbPath, draftRoot);
    QVERIFY(waitForCondition([&] {
        maxActive = qMax(maxActive, manager.batch().activeCount);
        maxQueued = qMax(maxQueued, manager.batch().queuedCount);
        return finished && !manager.batchRunning();
    }, 15000));
    const DraftBatchSnapshot snapshot = manager.batch();
    QCOMPARE(snapshot.doneCount, 8);
    QCOMPARE(snapshot.failedCount, 0);
    QCOMPARE(snapshot.activeCount, 0);
    QCOMPARE(snapshot.queuedCount, 0);
    QVERIFY2(maxActive <= 6, qPrintable(QString::number(maxActive)));
    QVERIFY2(maxActive >= 4, qPrintable(QString::number(maxActive)));
    QVERIFY2(maxQueued >= 1, qPrintable(QString::number(maxQueued)));
    QCOMPARE(snapshot.running, false);
    for (const DraftBatchItem &item : snapshot.items) {
        QCOMPARE(item.status, DraftBatchItemStatus::Done);
        QVERIFY(QFileInfo::exists(manager.job(item.draftRowId).localPath));
    }
}

void TestLiveMixRemoteServices::draftDownloadManagerBatchFailureIsolationAndRetry()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    const QString dbPath = m_dir->filePath(QStringLiteral("draft-batch-retry.db"));
    const QString draftRoot = m_dir->filePath(QStringLiteral("draft-batch-retry-root"));
    MediaRepository repo(dbPath);
    QString dbError;
    QVERIFY2(repo.open(&dbError), qPrintable(dbError));
    const qint64 sourceId = repo.importLocalSource(
        QStringLiteral("源"), m_dir->filePath(QStringLiteral("src5.mp4")), QString(), ProbeInfo(),
        &dbError);
    configureUrlSession();
    setConfig(QJsonObject{{QStringLiteral("capcut_fail_drafts"),
                           QJsonArray{QStringLiteral("d-bad")}}});

    QVector<ClipDraft> drafts;
    for (const QString &suffix : {QStringLiteral("good1"), QStringLiteral("bad"),
                                  QStringLiteral("good2")}) {
        ClipDraft draft = makeDraft(0, QStringLiteral("d-%1").arg(suffix),
                                    QStringLiteral("隔离%1").arg(suffix));
        draft.sourceId = sourceId;
        draft.id = repo.addClipDraft(draft, &dbError);
        QVERIFY(draft.id > 0);
        drafts.append(draft);
    }

    DraftDownloadManager manager;
    int finishedCount = 0;
    QObject::connect(&manager, &DraftDownloadManager::batchFinished,
                     [&](const DraftBatchSnapshot &) { ++finishedCount; });
    manager.startBatch(drafts, dbPath, draftRoot);
    QVERIFY(waitForCondition([&] { return finishedCount >= 1 && !manager.batchRunning(); }, 10000));
    DraftBatchSnapshot snapshot = manager.batch();
    QCOMPARE(snapshot.doneCount, 2);
    QCOMPARE(snapshot.failedCount, 1);
    qint64 failedId = -1;
    for (const DraftBatchItem &item : snapshot.items) {
        if (item.status == DraftBatchItemStatus::Error) {
            failedId = item.draftRowId;
            QVERIFY(!item.error.isEmpty());
        } else {
            QCOMPARE(item.status, DraftBatchItemStatus::Done);
        }
    }
    QVERIFY(failedId > 0);

    // 清除失败注入后仅重试失败项，成功的两条不再重复请求。
    setConfig(QJsonObject{{QStringLiteral("capcut_fail_drafts"), QJsonArray()}});
    const int getBefore = ledgerCount(QStringLiteral("GET"),
                                      QStringLiteral("/openapi/capcut-mate/v1/get_draft"));
    manager.retryBatchFailed();
    QVERIFY(waitForCondition([&] { return finishedCount >= 2 && !manager.batchRunning(); }, 10000));
    snapshot = manager.batch();
    QCOMPARE(snapshot.items.size(), 1);
    QCOMPARE(snapshot.doneCount, 1);
    QCOMPARE(snapshot.failedCount, 0);
    QCOMPARE(snapshot.items.first().draftRowId, failedId);
    QCOMPARE(snapshot.items.first().status, DraftBatchItemStatus::Done);
    QCOMPARE(ledgerCount(QStringLiteral("GET"),
                         QStringLiteral("/openapi/capcut-mate/v1/get_draft"))
                 - getBefore,
             1);
    for (const ClipDraft &draft : drafts) {
        QVERIFY2(QFileInfo::exists(manager.job(draft.id).localPath),
                 qPrintable(draft.draftId));
    }
}

void TestLiveMixRemoteServices::draftDownloadManagerCancelBatch()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    const QString dbPath = m_dir->filePath(QStringLiteral("draft-batch-cancel.db"));
    const QString draftRoot = m_dir->filePath(QStringLiteral("draft-batch-cancel-root"));
    MediaRepository repo(dbPath);
    QString dbError;
    QVERIFY2(repo.open(&dbError), qPrintable(dbError));
    const qint64 sourceId = repo.importLocalSource(
        QStringLiteral("源"), m_dir->filePath(QStringLiteral("src6.mp4")), QString(), ProbeInfo(),
        &dbError);
    configureUrlSession(QByteArray(2048, 'V'), QByteArray(1024, 'A'), 500);

    QVector<ClipDraft> drafts;
    for (int i = 0; i < 6; ++i) {
        ClipDraft draft = makeDraft(0, QStringLiteral("can-%1").arg(i),
                                    QStringLiteral("取批%1").arg(i));
        draft.sourceId = sourceId;
        draft.id = repo.addClipDraft(draft, &dbError);
        QVERIFY(draft.id > 0);
        drafts.append(draft);
    }
    DraftDownloadManager manager;
    bool cleared = false;
    QStringList toasts;
    QObject::connect(&manager, &DraftDownloadManager::batchCleared,
                     [&] { cleared = true; });
    QObject::connect(&manager, &DraftDownloadManager::toastRequested,
                     [&](const QString &text) { toasts.append(text); });
    manager.startBatch(drafts, dbPath, draftRoot);
    QVERIFY(waitForCondition([&] { return manager.batchRunning() && !manager.jobs().isEmpty(); },
                             2000));
    QTest::qWait(100);
    manager.cancelBatch();
    QVERIFY(cleared);
    QVERIFY(!manager.batchRunning());
    QCOMPARE(manager.batch().running, false);
    QVERIFY(toasts.join(QLatin1Char(' ')).contains(QStringLiteral("已停止批量导出")));
    QVERIFY2(waitForCondition([&] { return manager.jobs().isEmpty(); }, 5000),
             "取消后仍有下载任务未清理");
    const QStringList remainingDirs =
        QDir(draftRoot).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
    for (const QString &dirName : remainingDirs) {
        QVERIFY2(!dirName.contains(QStringLiteral("_can-")), qPrintable(dirName));
    }
}

void TestLiveMixRemoteServices::videoExporterSuccessResumeAndFailures()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    const QByteArray exportContent(4096, 'E');
    setConfig(QJsonObject{
        {QStringLiteral("mock_files"),
         QJsonObject{
             {QStringLiteral("exports/draft-v1.mp4"), QString::fromLatin1(exportContent)},
             {QStringLiteral("exports/draft-v2.mp4"), QStringLiteral("RESUME-CONTENT")},
             {QStringLiteral("exports/draft-v3.mp4"), QStringLiteral("THIRD")},
         }},
        {QStringLiteral("capcut_video_mode"), QStringLiteral("completed")},
    });
    const QString exportDir = m_dir->filePath(QStringLiteral("exports"));

    // 完整云端合成 → 轮询完成 → 下载成功。
    {
        VideoExporter exporter(1, QStringLiteral("成片"), QStringLiteral("draft-v1"),
                               QStringLiteral("60s"),
                               QString::fromLatin1(kDraftUrlBase) + QStringLiteral("draft-v1"),
                               60000, QStringLiteral("test-key"), exportDir);
        bool completed = false;
        bool success = false;
        QString message;
        QString output;
        VideoExportJob lastJob;
        QObject::connect(&exporter, &VideoExporter::finished,
                         [&](bool ok, const QString &msg, const QString &path) {
                             completed = true;
                             success = ok;
                             message = msg;
                             output = path;
                         });
        QObject::connect(&exporter, &VideoExporter::jobChanged,
                         [&](const VideoExportJob &job) { lastJob = job; });
        exporter.run();
        QVERIFY(completed);
        QVERIFY2(success, qPrintable(message));
        QVERIFY(output.endsWith(QStringLiteral("成片_draft-v1.mp4")));
        QCOMPARE(readFile(output), exportContent);
        QCOMPARE(lastJob.status, VideoExportStatus::Done);
        QCOMPARE(lastJob.stage, VideoExportStage::Done);
        QCOMPARE(lastJob.progress, 100.0);
        QCOMPARE(lastJob.fileSizeBytes, qint64(exportContent.size()));
        QCOMPARE(lastJob.downloadedBytes, qint64(exportContent.size()));
        QCOMPARE(ledgerCount(QStringLiteral("POST"),
                             QStringLiteral("/openapi/capcut-mate/v1/gen_video")),
                 1);
        QVERIFY(ledgerCount(QStringLiteral("POST"),
                            QStringLiteral("/openapi/capcut-mate/v1/gen_video_status")) >= 1);
        const QJsonObject genBody = QJsonDocument::fromJson(
            ledgerFor(QStringLiteral("POST"), QStringLiteral("/openapi/capcut-mate/v1/gen_video"))
                .first().toObject().value(QStringLiteral("body")).toString().toUtf8())
                                        .object();
        QCOMPARE(genBody.value(QStringLiteral("apiKey")).toString(), QStringLiteral("test-key"));
        QVERIFY(genBody.value(QStringLiteral("draft_url")).toString()
                    .contains(QStringLiteral("draft_id=draft-v1")));
    }

    // 续传：已有 videoUrl 时跳过合成，直接下载并保留已用时间。
    {
        const int genBefore = ledgerCount(QStringLiteral("POST"),
                                          QStringLiteral("/openapi/capcut-mate/v1/gen_video"));
        VideoExporter exporter(2, QStringLiteral("成片2"), QStringLiteral("draft-v2"),
                               QStringLiteral("30s"),
                               QString::fromLatin1(kDraftUrlBase) + QStringLiteral("draft-v2"),
                               30000, QStringLiteral("test-key"), exportDir);
        exporter.setResume(QStringLiteral("https://capcut-mate.jcaigc.cn/mockfiles/exports/draft-v2.mp4"),
                           5000);
        bool completed = false;
        bool success = false;
        QString message;
        QString output;
        VideoExportJob lastJob;
        QObject::connect(&exporter, &VideoExporter::finished,
                         [&](bool ok, const QString &msg, const QString &path) {
                             completed = true;
                             success = ok;
                             message = msg;
                             output = path;
                         });
        QObject::connect(&exporter, &VideoExporter::jobChanged,
                         [&](const VideoExportJob &job) { lastJob = job; });
        exporter.run();
        QVERIFY(completed);
        QVERIFY2(success, qPrintable(message));
        QCOMPARE(readFile(output), QByteArray("RESUME-CONTENT"));
        QCOMPARE(ledgerCount(QStringLiteral("POST"),
                             QStringLiteral("/openapi/capcut-mate/v1/gen_video")),
                 genBefore);
        QVERIFY(lastJob.elapsedMs >= 5000);
        QCOMPARE(lastJob.status, VideoExportStatus::Done);
    }

    // 云端失败状态。
    {
        setConfig(QJsonObject{
            {QStringLiteral("mock_files"),
             QJsonObject{{QStringLiteral("exports/draft-v3.mp4"), QStringLiteral("THIRD")}}},
            {QStringLiteral("capcut_video_mode"), QStringLiteral("failed")},
            {QStringLiteral("capcut_video_error"), QStringLiteral("render exploded")},
        });
        VideoExporter exporter(3, QStringLiteral("成片3"), QStringLiteral("draft-v3"),
                               QStringLiteral("30s"),
                               QString::fromLatin1(kDraftUrlBase) + QStringLiteral("draft-v3"),
                               30000, QStringLiteral("test-key"), exportDir);
        bool completed = false;
        bool success = true;
        QString message;
        VideoExportJob lastJob;
        QObject::connect(&exporter, &VideoExporter::finished,
                         [&](bool ok, const QString &msg, const QString &) {
                             completed = true;
                             success = ok;
                             message = msg;
                         });
        QObject::connect(&exporter, &VideoExporter::jobChanged,
                         [&](const VideoExportJob &job) { lastJob = job; });
        exporter.run();
        QVERIFY(completed);
        QVERIFY(!success);
        QVERIFY2(message.contains(QStringLiteral("render exploded")), qPrintable(message));
        QCOMPARE(lastJob.status, VideoExportStatus::Error);
    }

    // 下载 404：失败且不留半成品成片文件。
    {
        VideoExporter exporter(4, QStringLiteral("成片4"), QStringLiteral("draft-v4"),
                               QStringLiteral("30s"),
                               QString::fromLatin1(kDraftUrlBase) + QStringLiteral("draft-v4"),
                               30000, QStringLiteral("test-key"), exportDir);
        exporter.setResume(QStringLiteral("https://capcut-mate.jcaigc.cn/mockfiles/exports/missing.mp4"),
                           0);
        bool completed = false;
        bool success = true;
        QString message;
        QObject::connect(&exporter, &VideoExporter::finished,
                         [&](bool ok, const QString &msg, const QString &) {
                             completed = true;
                             success = ok;
                             message = msg;
                         });
        exporter.run();
        QVERIFY(completed);
        QVERIFY(!success);
        QVERIFY2(message.contains(QStringLiteral("404")), qPrintable(message));
        QVERIFY(!QFileInfo::exists(QDir(exportDir).filePath(
            QStringLiteral("成片4_draft-v4.mp4"))));
    }

    // 取消：合成等待阶段直接退出，不产出文件。
    {
        setConfig(QJsonObject{
            {QStringLiteral("capcut_video_mode"), QStringLiteral("processing")},
        });
        VideoExporter exporter(5, QStringLiteral("成片5"), QStringLiteral("draft-v5"),
                               QStringLiteral("30s"),
                               QString::fromLatin1(kDraftUrlBase) + QStringLiteral("draft-v5"),
                               30000, QStringLiteral("test-key"), exportDir);
        bool cancelled = false;
        bool completed = false;
        QObject::connect(&exporter, &VideoExporter::cancelled,
                         [&] { cancelled = true; });
        QObject::connect(&exporter, &VideoExporter::finished,
                         [&](bool, const QString &, const QString &) { completed = true; });
        exporter.cancel();
        QElapsedTimer timer;
        timer.start();
        exporter.run();
        QVERIFY(cancelled);
        QVERIFY(!completed);
        QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(!QFileInfo::exists(QDir(exportDir).filePath(
            QStringLiteral("成片5_draft-v5.mp4"))));
    }
}

void TestLiveMixRemoteServices::videoExportManagerBatchConcurrency()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    QJsonObject files;
    QVector<ClipDraft> drafts;
    for (int i = 0; i < 3; ++i) {
        const QString draftId = QStringLiteral("ec-%1").arg(i);
        files.insert(QStringLiteral("exports/%1.mp4").arg(draftId),
                     QStringLiteral("content-%1").arg(i));
        drafts.append(makeDraft(i + 1, draftId, QStringLiteral("并发%1").arg(i)));
    }
    setConfig(QJsonObject{
        {QStringLiteral("mock_files"), files},
        {QStringLiteral("capcut_video_mode"), QStringLiteral("completed")},
    });
    const QString exportDir = m_dir->filePath(QStringLiteral("batch-exports"));

    VideoExportManager manager;
    int maxActive = 0;
    int maxQueued = 0;
    bool finished = false;
    QObject::connect(&manager, &VideoExportManager::batchChanged,
                     [&](const VideoBatchSnapshot &snapshot) {
                         maxActive = qMax(maxActive, snapshot.activeCount);
                         maxQueued = qMax(maxQueued, snapshot.queuedCount);
                     });
    QObject::connect(&manager, &VideoExportManager::batchFinished,
                     [&](const VideoBatchSnapshot &) { finished = true; });
    manager.startBatch(drafts, QStringLiteral("test-key"), exportDir);
    QVERIFY(waitForCondition([&] {
        maxActive = qMax(maxActive, manager.batch().activeCount);
        maxQueued = qMax(maxQueued, manager.batch().queuedCount);
        return finished && !manager.batchRunning();
    }, 15000));
    const VideoBatchSnapshot snapshot = manager.batch();
    QCOMPARE(snapshot.doneCount, 3);
    QCOMPARE(snapshot.failedCount, 0);
    QCOMPARE(snapshot.activeCount, 0);
    QCOMPARE(snapshot.queuedCount, 0);
    QCOMPARE(snapshot.running, false);
    QVERIFY2(maxActive <= 3, qPrintable(QString::number(maxActive)));
    QVERIFY2(maxActive >= 1, qPrintable(QString::number(maxActive)));
    Q_UNUSED(maxQueued);
    for (const ClipDraft &draft : drafts) {
        const VideoExportJob job = manager.job(draft.id);
        QCOMPARE(job.status, VideoExportStatus::Done);
        QVERIFY(QFileInfo::exists(job.outputPath));
    }
    // 再发起一次批量：已完成任务应被跳过并提示。
    QStringList toasts;
    QObject::connect(&manager, &VideoExportManager::toastRequested,
                     [&](const QString &text) { toasts.append(text); });
    manager.startBatch(drafts, QStringLiteral("test-key"), exportDir);
    QVERIFY(toasts.join(QLatin1Char(' ')).contains(QStringLiteral("均已导出"))
            || toasts.join(QLatin1Char(' ')).contains(QStringLiteral("跳过")));
    QVERIFY(!manager.batchRunning());
}

void TestLiveMixRemoteServices::videoExportManagerBatchFailureRetryAndCancel()
{
    if (!ready()) {
        QSKIP("需要 MOCK_URL / MOCK_HTTPS_PROXY / MOCK_CA_CERT");
    }
    QJsonObject files;
    QVector<ClipDraft> drafts;
    for (const QString &id : {QStringLiteral("r-good1"), QStringLiteral("r-bad"),
                              QStringLiteral("r-good2")}) {
        files.insert(QStringLiteral("exports/%1.mp4").arg(id),
                     QStringLiteral("export-%1").arg(id));
        drafts.append(makeDraft(drafts.size() + 1, id, QStringLiteral("重试%1").arg(drafts.size())));
    }
    setConfig(QJsonObject{
        {QStringLiteral("mock_files"), files},
        {QStringLiteral("capcut_video_mode"), QStringLiteral("completed")},
        {QStringLiteral("capcut_fail_drafts"), QJsonArray{QStringLiteral("r-bad")}},
    });
    const QString exportDir = m_dir->filePath(QStringLiteral("batch-retry-exports"));
    VideoExportManager manager;
    int finishedCount = 0;
    QObject::connect(&manager, &VideoExportManager::batchFinished,
                     [&](const VideoBatchSnapshot &) { ++finishedCount; });
    manager.startBatch(drafts, QStringLiteral("test-key"), exportDir);
    QVERIFY(waitForCondition([&] { return finishedCount >= 1 && !manager.batchRunning(); }, 15000));
    VideoBatchSnapshot snapshot = manager.batch();
    QCOMPARE(snapshot.doneCount, 2);
    QCOMPARE(snapshot.failedCount, 1);
    qint64 failedId = -1;
    for (const VideoBatchItem &item : snapshot.items) {
        if (item.status == VideoBatchItemStatus::Error) {
            failedId = item.draftRowId;
            QVERIFY(!item.error.isEmpty());
        } else {
            QCOMPARE(item.status, VideoBatchItemStatus::Done);
        }
    }
    QVERIFY(failedId > 0);

    setConfig(QJsonObject{{QStringLiteral("capcut_fail_drafts"), QJsonArray()}});
    manager.retryBatchFailed();
    QVERIFY(waitForCondition([&] { return finishedCount >= 2 && !manager.batchRunning(); }, 15000));
    snapshot = manager.batch();
    QCOMPARE(snapshot.items.size(), 1);
    QCOMPARE(snapshot.doneCount, 1);
    QCOMPARE(snapshot.failedCount, 0);
    QCOMPARE(snapshot.items.first().draftRowId, failedId);
    QCOMPARE(snapshot.items.first().status, VideoBatchItemStatus::Done);
    for (const ClipDraft &draft : drafts) {
        QVERIFY(QFileInfo::exists(manager.job(draft.id).outputPath));
    }

    // 批量取消：processing 模式下任务停留在等待轮询，取消后清理任务。
    setConfig(QJsonObject{
        {QStringLiteral("mock_files"), files},
        {QStringLiteral("capcut_video_mode"), QStringLiteral("processing")},
    });
    QVector<ClipDraft> cancelDrafts;
    for (int i = 0; i < 4; ++i) {
        cancelDrafts.append(makeDraft(100 + i, QStringLiteral("r-good1"),
                                      QStringLiteral("取消成片%1").arg(i)));
    }
    VideoExportManager cancelManager;
    bool cleared = false;
    QStringList toasts;
    QObject::connect(&cancelManager, &VideoExportManager::batchCleared,
                     [&] { cleared = true; });
    QObject::connect(&cancelManager, &VideoExportManager::toastRequested,
                     [&](const QString &text) { toasts.append(text); });
    cancelManager.startBatch(cancelDrafts, QStringLiteral("test-key"), exportDir);
    QVERIFY(waitForCondition([&] { return cancelManager.batchRunning() && !cancelManager.jobs().isEmpty(); },
                             2000));
    QTest::qWait(150);
    cancelManager.cancelBatch();
    QVERIFY(cleared);
    QVERIFY(!cancelManager.batchRunning());
    QCOMPARE(cancelManager.batch().running, false);
    QVERIFY(toasts.join(QLatin1Char(' ')).contains(QStringLiteral("已停止批量导出")));
    QVERIFY2(waitForCondition([&] { return cancelManager.jobs().isEmpty(); }, 5000),
             "取消后仍有导出任务未清理");
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    app.setApplicationVersion(QStringLiteral("2.1.7"));
    TestLiveMixRemoteServices tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "tst_livemix_remote_services.moc"

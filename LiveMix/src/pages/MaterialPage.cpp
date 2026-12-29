// 文件作用：源视频库页面，展示本地导入/在线下载/直播录制视频，
// 并发出开始一键成片的源视频 ID。
#include "MaterialPage.h"

#include "../core/MediaUtils.h"
#include "../media/FfmpegLocator.h"
#include "../media/FfmpegUtils.h"
#include "../ui/Controls.h"
#include "../ui/Icons.h"
#include "../services/TelemetryService.h"
#include "../ui/StudioWidgets.h"

#include <QApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProcess>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>
#include <functional>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

class SearchBox : public QWidget
{
public:
    explicit SearchBox(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setFixedSize(280, 33);
        m_edit = new QLineEdit(this);
        m_edit->setPlaceholderText(QStringLiteral("搜索视频名称"));
        m_edit->setFont(Theme::font(12));
        m_edit->setStyleSheet(QStringLiteral(
            "QLineEdit { background: transparent; border: none; padding: 0; color: #E9ECF4;"
            " selection-background-color:#4A63BC; selection-color:#FFFFFF; }"));
        m_edit->setAttribute(Qt::WA_MacShowFocusRect, false);
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(30, 1, 11, 1);
        layout->setSpacing(0);
        layout->addWidget(m_edit);
    }

    QLineEdit *lineEdit() const { return m_edit; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setBrush(Theme::Surface2);
        painter.setPen(QPen(Theme::Border, 1.0));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
        Icons::paint(&painter, QRectF(11, (height() - 13) / 2.0, 13, 13),
                     Icons::Glyph::Search, Theme::Text3, 2.0);
    }

private:
    QLineEdit *m_edit = nullptr;
};

QString sourceChipLabel(const MediaSource &source)
{
    if (source.isMerged()) {
        return QStringLiteral("合并 · %1 段").arg(source.mergedFrom.size());
    }
    if (source.kind == SourceKind::Local) {
        return QStringLiteral("本地导入");
    }
    return source.isOnlineDownload() ? QStringLiteral("在线下载")
                                     : QStringLiteral("直播录制");
}

bool matchesFilter(const MediaSource &source, const QString &filter)
{
    return filter.isEmpty()
        || source.title.contains(filter, Qt::CaseInsensitive)
        || source.note.contains(filter, Qt::CaseInsensitive);
}

// 决定卡片结构的字段；草稿数与活跃任务可原地更新，不参与签名。
QString sourceCardSignature(const MediaSource &source)
{
    QString mergeKey;
    for (qint64 childId : source.mergedFrom) {
        mergeKey += QString::number(childId) + QLatin1Char(',');
    }
    return QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8")
        .arg(static_cast<int>(source.kind))
        .arg(static_cast<int>(source.status))
        .arg(source.title)
        .arg(source.sourceUri)
        .arg(source.localPath)
        .arg(source.durationMs)
        .arg(source.errorMessage)
        .arg(mergeKey);
}

// 删除卡片前先清掉其内部焦点：焦点控件被销毁时 QScrollArea 会自动滚动到
// 焦点链末尾的控件，导致视频库莫名跳到底部。
void clearFocusInside(QWidget *widget)
{
    if (!widget) {
        return;
    }
    QWidget *focus = QApplication::focusWidget();
    if (focus && (focus == widget || widget->isAncestorOf(focus))) {
        focus->clearFocus();
    }
}

// 判断全局坐标是否落在某个可见素材卡片内（选择态点击空白退出时使用）。
bool globalPointInsideSourceCard(const QHash<qint64, QWidget *> &cards,
                                 const QPoint &globalPos)
{
    for (QWidget *widget : cards) {
        if (!widget || !widget->isVisible()) {
            continue;
        }
        if (widget->rect().contains(widget->mapFromGlobal(globalPos))) {
            return true;
        }
    }
    return false;
}

QStringList localFilePaths(const QMimeData *mimeData)
{
    QStringList paths;
    if (!mimeData || !mimeData->hasUrls()) {
        return paths;
    }
    QSet<QString> seen;
    for (const QUrl &url : mimeData->urls()) {
        if (!url.isLocalFile()) {
            continue;
        }
        const QString path = url.toLocalFile();
        if (path.isEmpty() || seen.contains(path)) {
            continue;
        }
        seen.insert(path);
        paths.append(path);
    }
    return paths;
}

// 页面级拖放/导入进度遮罩：拖入文件时提示松开以批量导入，导入过程中显示进度。
class MaterialDropOverlay : public QWidget
{
public:
    explicit MaterialDropOverlay(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setFocusPolicy(Qt::NoFocus);
        hide();
    }

    void showDropPrompt(int videoCount, int ignoredCount)
    {
        m_mode = Mode::DropPrompt;
        m_videoCount = videoCount;
        m_ignoredCount = ignoredCount;
        show();
        raise();
        update();
    }

    void showImportProgress(int finished, int total)
    {
        m_mode = Mode::Progress;
        m_finished = finished;
        m_total = total;
        show();
        raise();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillRect(rect(), Theme::alpha(Theme::Bg0, 0.86));

        const int panelW = qMin(width() - 48, 480);
        const int panelH = 204;
        const QRectF panel((width() - panelW) / 2.0, (height() - panelH) / 2.0,
                           panelW, panelH);
        painter.setBrush(Theme::alpha(Theme::Surface1, 0.98));
        if (m_mode == Mode::DropPrompt) {
            QPen pen(Theme::alpha(Theme::Primary, 0.85), 1.5, Qt::DashLine);
            pen.setDashPattern({5, 4});
            painter.setPen(pen);
        } else {
            painter.setPen(QPen(Theme::BorderStrong, 1.0));
        }
        painter.drawRoundedRect(panel.adjusted(0.75, 0.75, -0.75, -0.75), 14, 14);

        const QRectF iconRect(panel.center().x() - 16, panel.top() + 26, 32, 32);
        if (m_mode == Mode::DropPrompt) {
            Icons::paint(&painter, iconRect, Icons::Glyph::Upload, Theme::Primary, 2.0);
        } else {
            Icons::paint(&painter, iconRect, Icons::Glyph::Video, Theme::Primary, 2.0);
        }

        const QRectF titleRect(panel.left() + 24, panel.top() + 70,
                               panel.width() - 48, 28);
        painter.setFont(Theme::font(16, 600));
        painter.setPen(Theme::Text1);
        QString title;
        if (m_mode == Mode::DropPrompt) {
            title = m_videoCount > 0
                ? QStringLiteral("松开以导入 %1 个视频").arg(m_videoCount)
                : QStringLiteral("仅支持视频文件");
        } else {
            title = QStringLiteral("正在导入 %1 / %2").arg(m_finished).arg(m_total);
        }
        painter.drawText(titleRect, Qt::AlignHCenter | Qt::AlignVCenter, title);

        painter.setFont(Theme::font(12));
        painter.setPen(Theme::Text2);
        if (m_mode == Mode::DropPrompt) {
            QString hint;
            if (m_videoCount > 0) {
                hint = m_ignoredCount > 0
                    ? QStringLiteral("另有 %1 个文件将被忽略（仅支持 %2，单文件 ≤ 10 GB）")
                          .arg(m_ignoredCount)
                          .arg(MediaUtils::videoFormatHint())
                    : QStringLiteral("仅支持 %1，单文件 ≤ 10 GB")
                          .arg(MediaUtils::videoFormatHint());
            } else {
                hint = QStringLiteral("请拖入本地视频文件：%1，单文件 ≤ 10 GB")
                           .arg(MediaUtils::videoFormatHint());
            }
            painter.drawText(QRectF(panel.left() + 24, panel.top() + 104,
                                    panel.width() - 48, 44),
                             Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, hint);
            painter.setPen(Theme::Text3);
            painter.drawText(QRectF(panel.left() + 24, panel.bottom() - 44,
                                    panel.width() - 48, 22),
                             Qt::AlignHCenter | Qt::AlignVCenter,
                             QStringLiteral("将添加到「我的视频」并自动生成封面"));
            return;
        }

        painter.drawText(QRectF(panel.left() + 24, panel.top() + 102,
                                panel.width() - 48, 22),
                         Qt::AlignHCenter | Qt::AlignVCenter,
                         QStringLiteral("正在读取视频信息，完成后会自动添加到视频库"));
        const QRectF track(panel.center().x() - panelW * 0.32, panel.top() + 144,
                           panelW * 0.64, 5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Theme::Surface3);
        painter.drawRoundedRect(track, 2.5, 2.5);
        const qreal ratio =
            m_total > 0 ? qBound<qreal>(0.0, qreal(m_finished) / m_total, 1.0) : 0.0;
        if (ratio > 0.0) {
            const qreal fillW = qMin(track.width(), qMax<qreal>(5.0, track.width() * ratio));
            painter.setBrush(Theme::Primary);
            painter.drawRoundedRect(QRectF(track.left(), track.top(), fillW,
                                           track.height()),
                                    2.5, 2.5);
        }
        painter.setFont(Theme::font(11));
        painter.setPen(Theme::Text3);
        painter.drawText(QRectF(panel.left() + 24, panel.bottom() - 40,
                                panel.width() - 48, 22),
                         Qt::AlignHCenter | Qt::AlignVCenter,
                         QStringLiteral("请稍候，导入过程中可随时切换到其他页面"));
    }

private:
    enum class Mode { DropPrompt, Progress };

    Mode m_mode = Mode::DropPrompt;
    int m_videoCount = 0;
    int m_ignoredCount = 0;
    int m_finished = 0;
    int m_total = 0;
};

// 异步生成视频库卡片封面：命中缓存直接回调，否则后台调用 ffmpeg 截帧。
class PosterLoader : public QObject
{
public:
    using ErrorCallback = std::function<void(bool permissionDenied)>;

    PosterLoader(const QString &videoPath, qint64 positionMs,
                 std::function<void(const QImage &)> onReady, ErrorCallback onError,
                 QObject *parent)
        : QObject(parent)
        , m_videoPath(videoPath)
        , m_positionMs(positionMs)
        , m_onReady(std::move(onReady))
        , m_onError(std::move(onError))
    {
        m_cachePath = FfmpegUtils::thumbnailCachePath(videoPath);
        if (QFileInfo::exists(m_cachePath)) {
            const QImage cached(m_cachePath);
            if (!cached.isNull()) {
                QTimer::singleShot(0, this, [this, cached] {
                    if (m_onReady) {
                        m_onReady(cached);
                    }
                });
                return;
            }
        }
        requestSlot();
    }

    ~PosterLoader() override
    {
        waitingQueue().removeAll(this);
        m_slotRequested = false;
        if (m_process) {
            QProcess *process = m_process;
            m_process = nullptr;
            process->disconnect(this);
            if (process->state() != QProcess::NotRunning) {
                process->kill();
                process->waitForFinished(1000);
            }
        }
        releaseSlot();
    }

private:
    // 批量导入几十个视频后网格会一次性创建大量卡片：限制同时运行的 ffmpeg 截帧数量。
    static constexpr int kMaxConcurrentLoads = 3;

    static QList<PosterLoader *> &waitingQueue()
    {
        static QList<PosterLoader *> queue;
        return queue;
    }

    static int &activeLoads()
    {
        static int count = 0;
        return count;
    }

    void requestSlot()
    {
        if (activeLoads() < kMaxConcurrentLoads) {
            ++activeLoads();
            m_holdingSlot = true;
            start();
            return;
        }
        m_slotRequested = true;
        waitingQueue().append(this);
    }

    void releaseSlot()
    {
        if (!m_holdingSlot) {
            return;
        }
        m_holdingSlot = false;
        if (activeLoads() > 0) {
            --activeLoads();
        }
        scheduleNext();
    }

    static void scheduleNext()
    {
        auto &queue = waitingQueue();
        while (!queue.isEmpty() && activeLoads() < kMaxConcurrentLoads) {
            PosterLoader *next = queue.takeFirst();
            next->m_slotRequested = false;
            ++activeLoads();
            next->m_holdingSlot = true;
            // 延迟到下一轮事件循环启动，避免连续失败时递归启动下一张封面。
            QTimer::singleShot(0, next, [next] {
                if (next->m_holdingSlot) {
                    next->start();
                }
            });
        }
    }

    void start()
    {
        const QString ffmpeg = FfmpegLocator::ffmpegPath();
        if (ffmpeg.isEmpty() || !QDir().mkpath(QFileInfo(m_cachePath).absolutePath())) {
            Telemetry::reportDegraded(
                QStringLiteral("preview"), QStringLiteral("无法生成素材封面：环境准备失败"),
                QStringLiteral("video=%1; cache=%2; ffmpeg=%3")
                    .arg(m_videoPath, m_cachePath, ffmpeg),
                QString(), QStringLiteral("poster"));
            releaseSlot();
            return;
        }

        auto *process = new QProcess(this);
        m_process = process;
        connect(process, &QProcess::readyReadStandardError, this, [this, process] {
            m_errorOutput += process->readAllStandardError();
        });
        connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                this, [this, process](int exitCode, QProcess::ExitStatus) {
                    m_errorOutput += process->readAllStandardError();
                    bool ready = false;
                    if (exitCode == 0 && QFileInfo::exists(m_cachePath)) {
                        const QImage image(m_cachePath);
                        if (!image.isNull()) {
                            ready = true;
                            if (m_onReady) {
                                m_onReady(image);
                            }
                        }
                    }
                    if (!ready && m_onError) {
                        const QString errorText = QString::fromLocal8Bit(m_errorOutput);
                        if (MediaUtils::isPermissionErrorMessage(errorText)) {
                            m_onError(true);
                        } else {
                            qWarning() << "[preview] poster ffmpeg failed:" << m_videoPath
                                       << exitCode << errorText;
                            Telemetry::reportDegraded(
                                QStringLiteral("preview"),
                                QStringLiteral("素材封面生成失败"),
                                QStringLiteral("video=%1; cache=%2; exitCode=%3; stderr=%4")
                                    .arg(m_videoPath, m_cachePath)
                                    .arg(exitCode)
                                    .arg(errorText.right(600)),
                                QString(), QStringLiteral("poster"));
                        }
                    }
                    process->deleteLater();
                    if (m_process == process) {
                        m_process = nullptr;
                    }
                    releaseSlot();
                });
        connect(process, &QProcess::errorOccurred, this,
                [this, process](QProcess::ProcessError error) {
                    if (error != QProcess::FailedToStart) {
                        return;
                    }
                    qWarning() << "[preview] poster ffmpeg failed to start:" << m_videoPath
                               << process->errorString();
                    Telemetry::reportDegraded(
                        QStringLiteral("preview"), QStringLiteral("素材封面生成失败"),
                        QStringLiteral("video=%1; cache=%2; error=%3")
                            .arg(m_videoPath, m_cachePath, process->errorString()),
                        QString(), QStringLiteral("poster"));
                    process->deleteLater();
                    if (m_process == process) {
                        m_process = nullptr;
                    }
                    releaseSlot();
                });
#ifdef Q_OS_WIN
        process->setCreateProcessArgumentsModifier(
            [](QProcess::CreateProcessArguments *args) {
                args->flags |= CREATE_NO_WINDOW;
            });
#endif
        const double seconds = qMax<qint64>(0, m_positionMs) / 1000.0;
        const QStringList args = {
            QStringLiteral("-y"),
            QStringLiteral("-nostdin"),
            QStringLiteral("-hide_banner"),
            QStringLiteral("-loglevel"),
            QStringLiteral("error"),
            QStringLiteral("-ss"),
            QString::number(seconds, 'f', 3),
            QStringLiteral("-i"),
            m_videoPath,
            QStringLiteral("-frames:v"),
            QStringLiteral("1"),
            QStringLiteral("-vf"),
            QStringLiteral("scale=640:-2"),
            m_cachePath,
        };
        process->start(ffmpeg, args);
    }

    QString m_videoPath;
    QString m_cachePath;
    qint64 m_positionMs = 0;
    QByteArray m_errorOutput;
    std::function<void(const QImage &)> m_onReady;
    ErrorCallback m_onError;
    QPointer<QProcess> m_process;
    bool m_holdingSlot = false;
    bool m_slotRequested = false;
};

// 卡片定位高亮蒙层：作为子控件盖在封面与按钮之上，动画期间描边+光晕渐隐。
class MaterialHighlightOverlay : public QWidget
{
public:
    explicit MaterialHighlightOverlay(QWidget *parent)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("materialHighlightOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_TranslucentBackground, true);
        hide();
    }

    void setLevel(qreal level)
    {
        if (qFuzzyCompare(m_level, level)) {
            return;
        }
        m_level = level;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (m_level <= 0.001) {
            return;
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const qreal alpha = qBound<qreal>(0.0, m_level, 1.0);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Theme::alpha(Theme::Primary, 0.35 * alpha), 6.0));
        painter.drawRoundedRect(QRectF(rect()).adjusted(3.0, 3.0, -3.0, -3.0), 8.0, 8.0);
        painter.setPen(QPen(Theme::alpha(Theme::Primary, 0.95 * alpha), 2.0));
        painter.drawRoundedRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0), 9.0, 9.0);
    }

private:
    qreal m_level = 0.0;
};

// 卡片左上角的多选勾选框：hover 或选择态显示。
class SelectCheckBox : public QAbstractButton
{
public:
    explicit SelectCheckBox(QWidget *parent = nullptr)
        : QAbstractButton(parent)
    {
        setFixedSize(22, 22);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setCheckable(true);
        connect(this, &QAbstractButton::toggled, this, [this](bool) { update(); });
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF circle = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
        const qreal alpha = isEnabled() ? 1.0 : 0.45;
        if (isChecked()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(Theme::alpha(Theme::Primary, alpha));
            painter.drawEllipse(circle);
            const QRectF glyph(circle.center().x() - 6.0, circle.center().y() - 6.0, 12.0,
                               12.0);
            Icons::paint(&painter, glyph, Icons::Glyph::Check,
                         QColor(255, 255, 255, int(255 * alpha)), 2.2);
        } else {
            painter.setPen(QPen(QColor(255, 255, 255, int(205 * alpha)), 1.5));
            painter.setBrush(QColor(0, 0, 0, int(135 * alpha)));
            painter.drawEllipse(circle);
        }
    }
};

struct MaterialCardCallbacks
{
    std::function<void()> openResults;
    std::function<void()> startPipeline;
    std::function<void(qint64)> openTask;
    std::function<void()> previewVideo;
    std::function<void()> stopRecording;
    std::function<void()> remove;
    std::function<void()> toggleSelect;
    std::function<void()> cancelMerge;
    std::function<void()> retryMerge;
    std::function<void()> viewMergedSources;
};

class MaterialCard : public Card
{
public:
    using Callback = std::function<void()>;
    using TaskCallback = std::function<void(qint64)>;

    MaterialCard(const MediaSource &source, const SourceActiveTask *activeTask,
                 QWidget *parent, MaterialCardCallbacks callbacks, bool pending = false)
        : Card(Theme::Surface1, Theme::Border, 10, parent)
        , m_recording(source.isRecording() && !source.isMerging())
        , m_merging(source.isMerging())
        , m_mergeFailed(source.isMergeFailed())
        , m_merged(source.isMerged())
        , m_selectable(source.isReady())
        , m_download(source.isOnlineDownload())
        , m_pending(pending)
        , m_canDelete(!source.isRecording() && !pending)
        , m_hasDrafts(source.draftCount > 0)
        , m_draftCount(source.draftCount)
        , m_openResults(std::move(callbacks.openResults))
        , m_startPipeline(std::move(callbacks.startPipeline))
        , m_openTask(std::move(callbacks.openTask))
        , m_previewVideo(std::move(callbacks.previewVideo))
        , m_stopRecording(std::move(callbacks.stopRecording))
        , m_remove(std::move(callbacks.remove))
        , m_toggleSelect(std::move(callbacks.toggleSelect))
        , m_cancelMerge(std::move(callbacks.cancelMerge))
        , m_retryMerge(std::move(callbacks.retryMerge))
        , m_viewMergedSources(std::move(callbacks.viewMergedSources))
    {
        if (activeTask && activeTask->isValid()
            && (activeTask->status == ClipTaskStatus::Running
                || activeTask->status == ClipTaskStatus::Queued)) {
            m_hasActiveTask = true;
            m_activeTask = *activeTask;
        }
        setHoverColors(Theme::Surface1, Theme::BorderStrong);
        setClickable(source.isReady());
        contentLayout()->setContentsMargins(1, 1, 1, 1);
        contentLayout()->setSpacing(0);
        m_highlightOverlay = new MaterialHighlightOverlay(this);

        const MediaThumbnail::Mode thumbMode =
            (m_recording || m_merging) ? MediaThumbnail::Recording
                                       : MediaThumbnail::Cool;
        m_thumb = new MediaThumbnail(thumbMode, this);
        m_thumb->setTopRadius(9);
        if (m_merging) {
            m_thumb->setRecordingLabel(QStringLiteral("合并中 · 0%"));
        } else if (m_recording) {
            m_thumb->setRecordingLabel(
                m_pending
                    ? QStringLiteral("REC · 连接中")
                    : (m_download ? QStringLiteral("DL · 0%")
                                  : QStringLiteral("REC · 00:00")));
        } else if (!m_mergeFailed) {
            m_thumb->setDuration(MediaUtils::formatDuration(source.durationMs));
        }
        m_thumb->installEventFilter(this);
        contentLayout()->addWidget(m_thumb);

        auto *body = new QWidget(this);
        auto *bodyLayout = new QVBoxLayout(body);
        bodyLayout->setContentsMargins(12, 10, 12, 12);
        bodyLayout->setSpacing(0);

        auto *name = new ElidedLabel(source.title, body);
        name->setPixelSize(13);
        name->setFontWeight(600);
        name->setTextColor(Theme::Text1);
        bodyLayout->addWidget(name);
        bodyLayout->addSpacing(6);

        auto *metaRow = new QWidget(body);
        auto *metaLayout = new QHBoxLayout(metaRow);
        metaLayout->setContentsMargins(0, 0, 0, 0);
        metaLayout->setSpacing(6);
        if (m_merging) {
            auto *mergingChip = new Chip(QStringLiteral("合并中"), Chip::Run, metaRow);
            mergingChip->setBlinking(true);
            metaLayout->addWidget(mergingChip);
        } else if (m_recording) {
            auto *live = new Chip(
                m_pending ? QStringLiteral("正在连接直播")
                          : (m_download ? QStringLiteral("在线下载中")
                                        : QStringLiteral("直播录制中")),
                Chip::Live, metaRow);
            live->setBlinking(true);
            metaLayout->addWidget(live);
        } else if (source.isFailed()) {
            metaLayout->addWidget(new Chip(
                m_mergeFailed ? QStringLiteral("合并失败")
                              : (m_download ? QStringLiteral("下载失败")
                                            : QStringLiteral("录制失败")),
                Chip::Error, metaRow));
        } else {
            metaLayout->addWidget(new Chip(sourceChipLabel(source), Chip::Neutral, metaRow));
        }
        metaLayout->addStretch(1);
        bodyLayout->addWidget(metaRow);
        bodyLayout->addSpacing(8);

        if (source.isReady() && !source.errorMessage.isEmpty()) {
            auto *warning = Ui::label(source.errorMessage, 11, 400, Theme::Warn, body);
            warning->setWordWrap(true);
            bodyLayout->addWidget(warning);
            bodyLayout->addSpacing(6);
        }

        if (m_pending) {
            // 链接还在探测/解析：先显示占位卡片，素材落库后再换成真实卡片。
            auto *hint = Ui::label(
                QStringLiteral("正在解析直播地址，连接成功后自动开始录制。"),
                11, 400, Theme::Text3, body);
            hint->setWordWrap(true);
            bodyLayout->addWidget(hint);
            bodyLayout->addStretch(1);
        } else if (m_merging) {
            auto *hint = Ui::label(
                QStringLiteral("正在合并 %1 段素材，完成后可一键成片。")
                    .arg(source.mergedFrom.size()),
                11, 400, Theme::Text3, body);
            hint->setWordWrap(true);
            bodyLayout->addWidget(hint);
            bodyLayout->addStretch(1);

            auto *statusRow = new QWidget(body);
            auto *statusLayout = new QHBoxLayout(statusRow);
            statusLayout->setContentsMargins(0, 0, 0, 0);
            statusLayout->setSpacing(6);
            m_progressBar = new ProgressBar(statusRow);
            m_progressBar->setValue(0);
            m_progressBar->setBarColor(Theme::Primary);
            statusLayout->addWidget(m_progressBar, 1);
            m_statusLabel = Ui::label(QStringLiteral("合并中 · 0%"), 11, 400, Theme::Text3,
                                      statusRow);
            statusLayout->addWidget(m_statusLabel, 0, Qt::AlignVCenter);
            bodyLayout->addWidget(statusRow);

            m_stopButton = new Button(QStringLiteral("取消合并"), Button::Danger, this);
            m_stopButton->setCompact(true);
            m_stopButton->setCornerRadius(5);
            m_stopButton->raise();
            connect(m_stopButton, &QAbstractButton::clicked, this, [this] {
                if (m_cancelMerge) {
                    m_cancelMerge();
                }
            });
        } else if (m_recording) {
            auto *hint = Ui::label(
                m_download
                    ? QStringLiteral("正在下载源视频；完成后到视频库点「一键成片」开始 AI 切片")
                    : QStringLiteral(
                          "录制仅保存到本地；停止后到视频库点「一键成片」开始 AI 切片"),
                11, 400, Theme::Text3, body);
            hint->setWordWrap(true);
            bodyLayout->addWidget(hint);
            bodyLayout->addStretch(1);

            m_stopButton = new Button(m_download ? QStringLiteral("取消下载")
                                                 : QStringLiteral("停止录制"),
                                      Button::Danger, this);
            m_stopButton->setCompact(true);
            m_stopButton->setCornerRadius(5);
            m_stopButton->raise();
            connect(m_stopButton, &QAbstractButton::clicked, this, [this] {
                if (m_stopRecording) {
                    m_stopRecording();
                }
            });
        } else if (source.isFailed()) {
            const QString message = source.errorMessage.isEmpty()
                ? (m_mergeFailed ? QStringLiteral("合并未完成。")
                                 : QStringLiteral("未生成有效文件。"))
                : source.errorMessage;
            auto *hint = Ui::label(message, 11, 400, Theme::Warn, body);
            hint->setWordWrap(true);
            bodyLayout->addWidget(hint);
            bodyLayout->addStretch(1);
            if (m_mergeFailed) {
                auto *retry = new Button(QStringLiteral("重试合并"), Button::Default, body);
                retry->setLeadingGlyph(Icons::Glyph::Reset);
                retry->setCompact(true);
                connect(retry, &QAbstractButton::clicked, this, [this] {
                    if (m_retryMerge) {
                        m_retryMerge();
                    }
                });
                bodyLayout->addWidget(retry);
            }
        } else {
            if (m_merged) {
                auto *sourceLink = new LinkLabel(
                    QStringLiteral("由 %1 段素材组成").arg(source.mergedFrom.size()), body);
                sourceLink->setPixelSize(11);
                sourceLink->setTextColor(Theme::Text2);
                sourceLink->setTrailingGlyph(Icons::Glyph::ChevronRight, 9);
                sourceLink->setToolTip(QStringLiteral("查看并播放原素材"));
                connect(sourceLink, &QAbstractButton::clicked, this, [this] {
                    if (m_viewMergedSources) {
                        m_viewMergedSources();
                    }
                });
                bodyLayout->addWidget(sourceLink, 0, Qt::AlignLeft);
                bodyLayout->addSpacing(8);
            }
            auto *statusRow = new QWidget(body);
            m_statusRow = statusRow;
            auto *statusLayout = new QHBoxLayout(statusRow);
            statusLayout->setContentsMargins(0, 0, 0, 0);
            statusLayout->setSpacing(6);
            m_progressBar = new ProgressBar(statusRow);
            m_progressBar->setValue(0);
            m_progressBar->setBarColor(Theme::Primary);
            statusLayout->addWidget(m_progressBar, 1);
            m_statusLabel = Ui::label(QString(), 11, 400, Theme::Text3, statusRow);
            statusLayout->addWidget(m_statusLabel, 0, Qt::AlignVCenter);
            bodyLayout->addWidget(statusRow);
            bodyLayout->addSpacing(10);

            // 主操作区：按钮随任务状态变化；仅空闲且未生成草稿时显示 AI 标识。
            auto *actionWrap = new QWidget(body);
            actionWrap->setFixedHeight(37);
            auto *wrapLayout = new QVBoxLayout(actionWrap);
            wrapLayout->setContentsMargins(0, 7, 0, 0);
            wrapLayout->setSpacing(0);
            m_actionButton = new Button(QStringLiteral("一键成片"), Button::Primary,
                                        actionWrap);
            m_actionButton->setFixedHeight(30);
            wrapLayout->addWidget(m_actionButton);
            m_actionBadge = new Studio::AiBadge(actionWrap);
            m_actionBadge->move(8, 0);
            m_actionBadge->raise();
            bodyLayout->addWidget(actionWrap);
            connect(m_actionButton, &QAbstractButton::clicked, this,
                    [this] { handlePrimaryAction(); });

            // 任务进行中且已有历史草稿时，主操作仍是查看进度，草稿降为次要入口。
            m_draftLinkRow = new QWidget(body);
            auto *draftLinkLayout = new QVBoxLayout(m_draftLinkRow);
            draftLinkLayout->setContentsMargins(0, 8, 0, 0);
            draftLinkLayout->setSpacing(0);
            m_draftLink = new LinkLabel(QStringLiteral("查看已有草稿"), m_draftLinkRow);
            m_draftLink->setPixelSize(11);
            m_draftLink->setTextColor(Theme::Text2);
            draftLinkLayout->addWidget(m_draftLink, 0, Qt::AlignLeft);
            connect(m_draftLink, &QAbstractButton::clicked, this, [this] {
                if (m_openResults) {
                    m_openResults();
                }
            });
            bodyLayout->addWidget(m_draftLinkRow);
            m_draftLinkRow->setVisible(false);
            applyTaskState();

            // 封面 + 播放按钮：点击后在应用内播放该源视频。
            if (!source.localPath.isEmpty() && QFileInfo::exists(source.localPath)) {
                m_playButton = new GlyphButton(Icons::Glyph::Play, 40, this);
                m_playButton->setGlyphSize(18);
                m_playButton->setColors(Qt::white, Qt::white);
                m_playButton->setBackgroundColors(QColor(0, 0, 0, 150),
                                                  Theme::alpha(Theme::Primary, 0.95));
                m_playButton->setToolTipText(QStringLiteral("播放视频预览"));
                // 供开发预览按文本触发；按钮本身仍只绘制图标。
                m_playButton->setText(QStringLiteral("播放预览"));
                m_playButton->setAccessibleName(QStringLiteral("播放视频预览"));
                connect(m_playButton, &QAbstractButton::clicked, this, [this] {
                    if (m_previewVideo) {
                        m_previewVideo();
                    }
                });

                const qint64 positionMs =
                    source.durationMs > 3000 ? 1000
                                             : qMax<qint64>(0, source.durationMs / 3);
                new PosterLoader(
                    source.localPath, positionMs,
                    [this](const QImage &image) {
                        if (m_thumb) {
                            m_thumb->setPreviewImage(image);
                        }
                    },
                    [this](bool permissionDenied) {
                        if (!permissionDenied) {
                            return;
                        }
                        if (m_thumb) {
                            m_thumb->setReadyBadge(QStringLiteral("需要访问权限"));
                            m_thumb->setReadyBadgeTone(MediaThumbnail::BadgeError);
                            m_thumb->setToolTip(QStringLiteral(
                                "无法生成封面：缺少文件访问权限，点击播放可重新授权"));
                        }
                        if (m_playButton) {
                            m_playButton->setToolTipText(QStringLiteral(
                                "无法读取视频：需要授权访问该文件，点击播放可重新授权"));
                        }
                    },
                    this);
            }
        }
        contentLayout()->addWidget(body);

        m_deleteButton = new GlyphButton(Icons::Glyph::Trash, 24, this);
        m_deleteButton->setGlyphSize(12);
        m_deleteButton->setColors(Qt::white, Qt::white);
        m_deleteButton->setBackgroundColors(QColor(0, 0, 0, 153), Theme::Danger);
        m_deleteButton->setToolTipText(
            m_merged ? QStringLiteral("从视频库移除（原素材将恢复）")
                     : QStringLiteral("从视频库移除（保留本地文件）"));
        m_deleteButton->hide();
        connect(m_deleteButton, &QAbstractButton::clicked, this, [this] {
            if (m_remove) {
                m_remove();
            }
        });

        if (!m_pending && !m_merging) {
            m_checkBox = new SelectCheckBox(this);
            m_checkBox->setText(QStringLiteral("选择 %1").arg(source.title));
            m_checkBox->setAccessibleName(QStringLiteral("选择 %1").arg(source.title));
            QString checkTip;
            if (!m_selectable) {
                if (source.isFailed()) {
                    checkTip = QStringLiteral("未完成的素材不可合并");
                } else if (m_download) {
                    checkTip = QStringLiteral("下载完成后可合并");
                } else {
                    checkTip = QStringLiteral("录制完成后可合并");
                }
            } else {
                checkTip = QStringLiteral("选择用于合并");
            }
            m_checkBox->setToolTip(checkTip);
            m_checkBox->setEnabled(m_selectable);
            m_checkBox->hide();
            connect(m_checkBox, &QAbstractButton::clicked, this, [this] {
                if (m_toggleSelect) {
                    m_toggleSelect();
                }
            });
        }

        connect(this, &Card::clicked, this, [this] {
            if (m_selectionMode) {
                if (m_selectable && m_toggleSelect) {
                    m_toggleSelect();
                }
                return;
            }
            if (m_hasActiveTask) {
                if (m_openTask) {
                    m_openTask(m_activeTask.taskId);
                }
            } else if (m_openResults) {
                m_openResults();
            }
        });
    }

    // 原地更新活跃任务状态；传入 nullptr 表示该源视频没有进行中/排队中的任务。
    void setTaskState(const SourceActiveTask *task)
    {
        const bool active = task && task->isValid()
            && (task->status == ClipTaskStatus::Running
                || task->status == ClipTaskStatus::Queued);
        m_hasActiveTask = active;
        m_activeTask = active ? *task : SourceActiveTask();
        applyTaskState();
    }

    // 草稿数量变化时原地刷新卡片，不重建卡片以保留封面与焦点。
    void setDraftCount(int count)
    {
        count = qMax(0, count);
        if (m_draftCount == count) {
            return;
        }
        m_draftCount = count;
        m_hasDrafts = count > 0;
        applyTaskState();
    }

    // 多选态：勾选框在 hover 或选择态显示；选择态下整卡点击切换勾选。
    void setSelectionMode(bool active)
    {
        if (m_selectionMode == active) {
            return;
        }
        m_selectionMode = active;
        if (!m_checkBox) {
            return;
        }
        if (active) {
            m_checkBox->show();
            m_checkBox->raise();
        } else if (!m_hovered) {
            m_checkBox->hide();
        }
    }

    void setChecked(bool checked)
    {
        checked = checked && m_selectable;
        if (m_checked == checked) {
            return;
        }
        m_checked = checked;
        if (m_checkBox) {
            m_checkBox->setChecked(checked);
        }
        if (!m_highlightOverlay) {
            return;
        }
        if (checked) {
            applyPersistentHighlight();
        } else if (!m_selected) {
            clearHighlightAnimation();
            m_highlightOverlay->setLevel(0.0);
            m_highlightOverlay->hide();
        }
    }

    void setMergeProgress(int percent)
    {
        if (!m_merging) {
            return;
        }
        percent = qBound(0, percent, 100);
        if (m_thumb) {
            m_thumb->setRecordingLabel(QStringLiteral("合并中 · %1%").arg(percent));
        }
        if (m_progressBar) {
            m_progressBar->setValue(percent);
        }
        if (m_statusLabel) {
            m_statusLabel->setText(QStringLiteral("合并中 · %1%").arg(percent));
        }
    }

    // 选中态：淡入描边高亮后持续保留，直到切换到其它卡片或重置视图。
    void setSelected(bool selected)
    {
        if (m_selected == selected) {
            return;
        }
        m_selected = selected;
        if (!m_highlightOverlay) {
            return;
        }
        if (!selected) {
            if (m_checked) {
                applyPersistentHighlight();
            } else {
                clearHighlightAnimation();
                m_highlightOverlay->setLevel(0.0);
                m_highlightOverlay->hide();
            }
            return;
        }
        clearHighlightAnimation();
        m_highlightOverlay->setGeometry(rect());
        m_highlightOverlay->setLevel(0.0);
        m_highlightOverlay->raise();
        m_highlightOverlay->show();
        auto *animation = new QVariantAnimation(this);
        animation->setDuration(220);
        animation->setStartValue(0.0);
        animation->setEndValue(1.0);
        animation->setEasingCurve(QEasingCurve::OutCubic);
        connect(animation, &QVariantAnimation::valueChanged, this,
                [this](const QVariant &value) {
                    if (m_highlightOverlay) {
                        m_highlightOverlay->setLevel(value.toReal());
                    }
                });
        connect(animation, &QVariantAnimation::finished, this, [this, animation] {
            if (m_highlightOverlay) {
                m_highlightOverlay->setLevel(1.0);
            }
            if (m_highlightAnimation == animation) {
                m_highlightAnimation = nullptr;
            }
            animation->deleteLater();
        });
        m_highlightAnimation = animation;
        animation->start();
    }

    void setRecordingDuration(qint64 durationMs)
    {
        if (m_thumb && m_recording && !m_download) {
            m_thumb->setRecordingLabel(
                QStringLiteral("REC · %1").arg(MediaUtils::formatDuration(durationMs)));
        }
    }

    void setDownloadProgress(qint64 receivedBytes, qint64 totalBytes)
    {
        if (!m_thumb || !m_recording || !m_download) {
            return;
        }
        QString label;
        if (totalBytes > 0) {
            const int percent = static_cast<int>(
                qMin<qint64>(100, qMax<qint64>(0, receivedBytes * 100 / totalBytes)));
            label = QStringLiteral("DL · %1%").arg(percent);
        } else {
            label = QStringLiteral("DL · %1")
                        .arg(MediaUtils::formatByteSize(receivedBytes));
        }
        m_thumb->setRecordingLabel(label);
    }

    void setDownloadStatus(const QString &text)
    {
        if (m_thumb && m_recording && m_download && !text.isEmpty()) {
            m_thumb->setRecordingLabel(text);
        }
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        Card::enterEvent(event);
        m_hovered = true;
        if (m_canDelete) {
            m_deleteButton->show();
            m_deleteButton->raise();
        }
        if (m_checkBox) {
            m_checkBox->show();
            m_checkBox->raise();
        }
        positionOverlays();
    }

    void leaveEvent(QEvent *event) override
    {
        Card::leaveEvent(event);
        m_hovered = false;
        m_deleteButton->hide();
        if (m_checkBox && !m_selectionMode) {
            m_checkBox->hide();
        }
    }

    void resizeEvent(QResizeEvent *event) override
    {
        Card::resizeEvent(event);
        if (m_highlightOverlay) {
            m_highlightOverlay->setGeometry(rect());
            if (m_highlightOverlay->isVisible()) {
                m_highlightOverlay->raise();
            }
        }
        positionOverlays();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        const bool modifierSelect =
            event->button() == Qt::LeftButton && m_selectable && m_toggleSelect
            && (event->modifiers().testFlag(Qt::ControlModifier)
                || event->modifiers().testFlag(Qt::MetaModifier));
        if (modifierSelect) {
            m_modifierSelectPending = true;
            event->accept();
            return;
        }
        m_modifierSelectPending = false;
        Card::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (m_modifierSelectPending) {
            m_modifierSelectPending = false;
            if (event->button() == Qt::LeftButton && rect().contains(event->pos())
                && m_selectable && m_toggleSelect) {
                m_toggleSelect();
            }
            event->accept();
            return;
        }
        Card::mouseReleaseEvent(event);
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_thumb && event->type() == QEvent::Resize) {
            positionOverlays();
        }
        return Card::eventFilter(watched, event);
    }

private:
    void clearHighlightAnimation()
    {
        if (m_highlightAnimation) {
            m_highlightAnimation->stop();
            m_highlightAnimation->deleteLater();
            m_highlightAnimation = nullptr;
        }
    }

    void applyPersistentHighlight()
    {
        if (!m_highlightOverlay) {
            return;
        }
        clearHighlightAnimation();
        m_highlightOverlay->setGeometry(rect());
        m_highlightOverlay->setLevel(1.0);
        m_highlightOverlay->show();
        m_highlightOverlay->raise();
        if (m_deleteButton) {
            m_deleteButton->raise();
        }
        if (m_stopButton) {
            m_stopButton->raise();
        }
        if (m_playButton) {
            m_playButton->raise();
        }
        if (m_checkBox) {
            m_checkBox->raise();
        }
    }

    void handlePrimaryAction()
    {
        if (m_hasActiveTask) {
            if (m_openTask) {
                m_openTask(m_activeTask.taskId);
            }
            return;
        }
        if (m_hasDrafts) {
            if (m_openResults) {
                m_openResults();
            }
            return;
        }
        if (m_startPipeline) {
            m_startPipeline();
        }
    }

    static QString labelStyle(const QColor &color)
    {
        return QStringLiteral("color:%1; background:transparent;").arg(color.name());
    }

    void applyTaskState()
    {
        if (!m_actionButton || !m_statusLabel || !m_progressBar || !m_statusRow) {
            return;
        }
        const bool active = m_hasActiveTask;
        const bool running = active && m_activeTask.status == ClipTaskStatus::Running;
        const bool queued = active && m_activeTask.status == ClipTaskStatus::Queued;
        QString tooltip = m_activeTask.message;

        if (running) {
            const int step = qBound(0, m_activeTask.step, 2);
            const int progress = qBound(0, m_activeTask.progress, 100);
            const int overall = qBound(0, (step * 100 + progress) / 3, 100);
            m_progressBar->setVisible(true);
            m_progressBar->setValue(overall);
            m_progressBar->setBarColor(step == 1 ? Theme::Ai : Theme::Primary);
            m_statusLabel->setText(QStringLiteral("%1 · %2%")
                                       .arg(clipTaskStepName(step))
                                       .arg(progress));
            m_statusLabel->setStyleSheet(labelStyle(Theme::Text2));
            m_actionButton->setText(QStringLiteral("查看进度"));
            m_actionButton->setVariant(Button::Primary);
            m_actionBadge->setVisible(false);
        } else if (queued) {
            m_progressBar->setVisible(false);
            m_statusLabel->setText(
                m_activeTask.queuedPosition > 0
                    ? QStringLiteral("排队中 · 第 %1 位").arg(m_activeTask.queuedPosition)
                    : QStringLiteral("排队中"));
            m_statusLabel->setStyleSheet(labelStyle(Theme::Text3));
            m_actionButton->setText(QStringLiteral("查看排队"));
            m_actionButton->setVariant(Button::Primary);
            m_actionBadge->setVisible(false);
        } else {
            m_progressBar->setVisible(false);
            m_statusLabel->setText(m_hasDrafts
                                       ? QStringLiteral("已生成 %1 条成片").arg(m_draftCount)
                                       : QStringLiteral("未生成成片"));
            m_statusLabel->setStyleSheet(labelStyle(Theme::Text3));
            m_actionButton->setText(m_hasDrafts ? QStringLiteral("查看草稿")
                                                : QStringLiteral("一键成片"));
            m_actionButton->setVariant(m_hasDrafts ? Button::Default : Button::Primary);
            m_actionBadge->setVisible(!m_hasDrafts);
            tooltip.clear();
        }

        m_draftLinkRow->setVisible(active && m_hasDrafts);
        if (m_draftLinkRow->isVisible()) {
            m_draftLink->setText(
                QStringLiteral("查看已有草稿 (%1)").arg(m_draftCount));
        }
        if (active && m_activeTask.extraActiveCount > 0) {
            const QString extra = QStringLiteral("另有 %1 个同视频任务在排队")
                                      .arg(m_activeTask.extraActiveCount);
            tooltip = tooltip.isEmpty() ? extra
                                        : QStringLiteral("%1\n%2").arg(tooltip, extra);
        }
        m_statusRow->setToolTip(tooltip);
    }

    void positionOverlays()
    {
        m_deleteButton->move(width() - 6 - m_deleteButton->width(), 6);
        m_deleteButton->raise();
        if (m_checkBox) {
            m_checkBox->move(8, 8);
            m_checkBox->raise();
        }
        if (m_stopButton) {
            const QRect thumb = m_thumb->geometry();
            m_stopButton->adjustSize();
            const int x = thumb.right() - 8 - m_stopButton->width();
            const int y = thumb.bottom() - 8 - m_stopButton->height();
            m_stopButton->move(x, y);
            m_stopButton->raise();
        }
        if (m_playButton) {
            const QRect thumb = m_thumb->geometry();
            m_playButton->move(thumb.center().x() - m_playButton->width() / 2,
                               thumb.center().y() - m_playButton->height() / 2);
            m_playButton->raise();
        }
    }

    bool m_recording = false;
    bool m_merging = false;
    bool m_mergeFailed = false;
    bool m_merged = false;
    bool m_selectable = false;
    bool m_download = false;
    bool m_pending = false;
    bool m_canDelete = false;
    bool m_hasDrafts = false;
    int m_draftCount = 0;
    Callback m_openResults;
    Callback m_startPipeline;
    TaskCallback m_openTask;
    Callback m_previewVideo;
    Callback m_stopRecording;
    Callback m_remove;
    Callback m_toggleSelect;
    Callback m_cancelMerge;
    Callback m_retryMerge;
    Callback m_viewMergedSources;
    bool m_hasActiveTask = false;
    SourceActiveTask m_activeTask;
    MediaThumbnail *m_thumb = nullptr;
    GlyphButton *m_deleteButton = nullptr;
    GlyphButton *m_playButton = nullptr;
    Button *m_stopButton = nullptr;
    SelectCheckBox *m_checkBox = nullptr;
    QWidget *m_statusRow = nullptr;
    ProgressBar *m_progressBar = nullptr;
    QLabel *m_statusLabel = nullptr;
    Button *m_actionButton = nullptr;
    Studio::AiBadge *m_actionBadge = nullptr;
    QWidget *m_draftLinkRow = nullptr;
    LinkLabel *m_draftLink = nullptr;
    MaterialHighlightOverlay *m_highlightOverlay = nullptr;
    QPointer<QVariantAnimation> m_highlightAnimation;
    bool m_selected = false;
    bool m_checked = false;
    bool m_selectionMode = false;
    bool m_hovered = false;
    bool m_modifierSelectPending = false;
};

} // namespace

MaterialPage::MaterialPage(QWidget *parent)
    : Page(parent)
{
    auto *header = new PageHeader(
        QStringLiteral("我的视频"),
        QStringLiteral("录制直播或导入本地视频，AI 自动转写、切片、成片。"), this);
    m_header = header;

    auto *search = new SearchBox(this);
    m_searchWidget = search;
    m_searchEdit = search->lineEdit();
    // 搜索框默认接收文本拖放，会拦住文件拖入；关闭后拖放事件交给页面统一处理。
    m_searchEdit->setAcceptDrops(false);
    header->addAction(search);

    m_mergeEntryButton = new Button(QStringLiteral("合并素材"), Button::Default, this);
    m_mergeEntryButton->setToolTip(
        QStringLiteral("选择 2 段及以上已完成的素材，按顺序合并为一条视频"));
    connect(m_mergeEntryButton, &QAbstractButton::clicked, this,
            [this] { enterSelectionMode(); });
    header->addAction(m_mergeEntryButton);

    m_selectionLabel = Ui::label(QString(), 12, 400, Theme::Text2, this);
    m_selectionLabel->hide();
    header->addAction(m_selectionLabel);

    m_mergeConfirmButton =
        new Button(QStringLiteral("合并为 1 条视频"), Button::Primary, this);
    m_mergeConfirmButton->hide();
    connect(m_mergeConfirmButton, &QAbstractButton::clicked, this, [this] {
        if (m_checkedSources.size() < 2) {
            return;
        }
        emit mergeRequested(orderedCheckedSourceIds());
    });
    header->addAction(m_mergeConfirmButton);

    m_mergeCancelButton = new Button(QStringLiteral("取消"), Button::Default, this);
    m_mergeCancelButton->hide();
    connect(m_mergeCancelButton, &QAbstractButton::clicked, this,
            [this] { exitSelectionMode(); });
    header->addAction(m_mergeCancelButton);

    auto *record = new Button(QStringLiteral("录制直播"), Button::DangerSoft, this);
    m_recordButton = record;
    record->setLeadingGlyph(Icons::Glyph::Record);
    connect(record, &QAbstractButton::clicked, this,
            [this] { emit addSourceRequested(QStringLiteral("link")); });
    header->addAction(record);

    auto *import = new Button(QStringLiteral("导入本地视频"), Button::Primary, this);
    m_importButton = import;
    import->setLeadingGlyph(Icons::Glyph::Plus);
    connect(import, &QAbstractButton::clicked, this,
            [this] { emit addSourceRequested(QStringLiteral("local")); });
    header->addAction(import);

    // 标题与操作固定，不随下方素材卡片一起滚动。
    setFixedHeader(header);

    auto *emptyCard = new Card(Theme::Surface1, Theme::Border, 10, this);
    m_emptyState = emptyCard;
    auto *emptyLayout = emptyCard->contentLayout();
    emptyLayout->setContentsMargins(24, 38, 24, 38);
    emptyLayout->setSpacing(8);
    auto *emptyTitle = Ui::label(QStringLiteral("还没有源视频"), 15, 600, Theme::Text1,
                                 m_emptyState);
    emptyTitle->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(emptyTitle);
    auto *emptyHint = Ui::label(
        QStringLiteral("点击右上角「录制直播」或「导入本地视频」开始，"
                       "也可以把本地视频直接拖到这里。"),
        12, 400, Theme::Text3, m_emptyState);
    emptyHint->setAlignment(Qt::AlignCenter);
    emptyHint->setWordWrap(true);
    emptyLayout->addWidget(emptyHint);
    bodyLayout()->addWidget(m_emptyState);

    m_gridHost = new QWidget(this);
    m_grid = new QGridLayout(m_gridHost);
    m_grid->setContentsMargins(0, 0, 0, 0);
    m_grid->setHorizontalSpacing(14);
    m_grid->setVerticalSpacing(14);
    m_gridHost->setVisible(false);
    bodyLayout()->addWidget(m_gridHost);
    bodyLayout()->addStretch(1);
    m_gridHost->installEventFilter(this);
    if (QWidget *content = contentWidget()) {
        content->installEventFilter(this);
    }

    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_filter = text.trimmed();
        applyFilter();
    });

    // 页面级拖放：卡片、页头和空白区域都不接收拖放，事件会冒泡到这里。
    setAcceptDrops(true);
    m_dropOverlay = new MaterialDropOverlay(this);
    m_dropOverlay->setGeometry(rect());
    m_dropOverlay->hide();

    // Esc 退出合并选择态（焦点在页面内任意子控件时生效）。
    auto *escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escShortcut, &QShortcut::activated, this, [this] {
        if (m_selectionMode) {
            exitSelectionMode();
        }
    });

    updateSelectionUi();
}

void MaterialPage::resizeEvent(QResizeEvent *event)
{
    Page::resizeEvent(event);
    if (m_dropOverlay) {
        m_dropOverlay->setGeometry(rect());
        if (m_dropOverlay->isVisible()) {
            m_dropOverlay->raise();
        }
    }
}

void MaterialPage::dragEnterEvent(QDragEnterEvent *event)
{
    const QStringList paths = localFilePaths(event->mimeData());
    if (paths.isEmpty() || m_importInProgress) {
        event->ignore();
        return;
    }
    updateDropPrompt(paths);
    event->acceptProposedAction();
}

void MaterialPage::dragMoveEvent(QDragMoveEvent *event)
{
    const QStringList paths = localFilePaths(event->mimeData());
    if (paths.isEmpty() || m_importInProgress) {
        event->ignore();
        return;
    }
    if (m_dropOverlay && !m_dropOverlay->isVisible()) {
        updateDropPrompt(paths);
    }
    event->acceptProposedAction();
}

void MaterialPage::dragLeaveEvent(QDragLeaveEvent *event)
{
    if (!m_importInProgress && m_dropOverlay) {
        m_dropOverlay->hide();
    }
    QWidget::dragLeaveEvent(event);
}

void MaterialPage::dropEvent(QDropEvent *event)
{
    if (m_importInProgress) {
        event->ignore();
        return;
    }
    if (m_dropOverlay) {
        m_dropOverlay->hide();
    }
    const QStringList paths = localFilePaths(event->mimeData());
    if (paths.isEmpty()) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
    emit localVideosDropped(paths);
}

void MaterialPage::setImportProgress(int finished, int total)
{
    if (!m_dropOverlay) {
        return;
    }
    if (total <= 0) {
        m_importInProgress = false;
        m_dropOverlay->hide();
        return;
    }
    m_importInProgress = true;
    auto *overlay = static_cast<MaterialDropOverlay *>(m_dropOverlay);
    overlay->showImportProgress(qBound(0, finished, total), total);
    overlay->setGeometry(rect());
}

void MaterialPage::updateDropPrompt(const QStringList &paths)
{
    if (!m_dropOverlay || m_importInProgress) {
        return;
    }
    int supported = 0;
    for (const QString &path : paths) {
        if (MediaUtils::checkLocalVideoFile(path) == MediaUtils::LocalVideoCheck::Ok) {
            ++supported;
        }
    }
    auto *overlay = static_cast<MaterialDropOverlay *>(m_dropOverlay);
    overlay->showDropPrompt(supported, paths.size() - supported);
    overlay->setGeometry(rect());
}

void MaterialPage::setSources(const QVector<MediaSource> &sources, bool preserveScroll)
{
    m_sources = sources;
    if (!m_checkedSources.isEmpty()) {
        QSet<qint64> valid;
        for (const MediaSource &source : m_sources) {
            if (source.isReady() && m_checkedSources.contains(source.id)) {
                valid.insert(source.id);
            }
        }
        m_checkedSources = valid;
    }
    if (m_selectionMode && readySourceCount() < 2) {
        m_selectionMode = false;
        m_checkedSources.clear();
    }
    syncCards(preserveScroll);
    updateSelectionUi();
}

void MaterialPage::setActiveTasks(const QVector<SourceActiveTask> &tasks)
{
    QHash<qint64, SourceActiveTask> next;
    for (const SourceActiveTask &task : tasks) {
        if (task.isValid()) {
            next.insert(task.sourceId, task);
        }
    }
    m_activeTasks = next;
    for (auto it = m_cards.begin(); it != m_cards.end(); ++it) {
        auto *card = dynamic_cast<MaterialCard *>(it.value());
        if (!card) {
            continue;
        }
        const auto found = m_activeTasks.constFind(it.key());
        card->setTaskState(found != m_activeTasks.constEnd() ? &found.value()
                                                             : nullptr);
    }
}

void MaterialPage::addPendingSource(qint64 pendingId, const QString &title)
{
    if (pendingId < 0) {
        return;
    }
    for (PendingSource &pending : m_pendingSources) {
        if (pending.pendingId == pendingId) {
            pending.title = title;
            syncCards(true);
            return;
        }
    }
    m_pendingSources.append({pendingId, title});
    syncCards(true);
}

void MaterialPage::removePendingSource(qint64 pendingId)
{
    for (int i = 0; i < m_pendingSources.size(); ++i) {
        if (m_pendingSources.at(i).pendingId != pendingId) {
            continue;
        }
        m_pendingSources.removeAt(i);
        syncCards(true);
        return;
    }
}

void MaterialPage::updateRecordingProgress(qint64 sourceId, qint64 durationMs)
{
    QWidget *widget = m_cards.value(sourceId, nullptr);
    if (auto *card = dynamic_cast<MaterialCard *>(widget)) {
        card->setRecordingDuration(durationMs);
    }
}

void MaterialPage::updateDownloadProgress(qint64 sourceId, qint64 receivedBytes,
                                          qint64 totalBytes)
{
    QWidget *widget = m_cards.value(sourceId, nullptr);
    if (auto *card = dynamic_cast<MaterialCard *>(widget)) {
        card->setDownloadProgress(receivedBytes, totalBytes);
    }
}

void MaterialPage::updateDownloadStatus(qint64 sourceId, const QString &text)
{
    QWidget *widget = m_cards.value(sourceId, nullptr);
    if (auto *card = dynamic_cast<MaterialCard *>(widget)) {
        card->setDownloadStatus(text);
    }
}

void MaterialPage::updateMergeProgress(qint64 sourceId, int percent)
{
    QWidget *widget = m_cards.value(sourceId, nullptr);
    if (auto *card = dynamic_cast<MaterialCard *>(widget)) {
        card->setMergeProgress(percent);
    }
}

void MaterialPage::exitSelectionMode()
{
    if (!m_selectionMode && m_checkedSources.isEmpty()) {
        return;
    }
    m_selectionMode = false;
    m_checkedSources.clear();
    updateSelectionUi();
}

void MaterialPage::enterSelectionMode()
{
    if (m_selectionMode) {
        return;
    }
    if (readySourceCount() < 2) {
        emit toastRequested(QStringLiteral("至少需要 2 段已完成的素材才能合并"));
        return;
    }
    m_selectionMode = true;
    m_checkedSources.clear();
    // 选择态隐藏搜索框，同时清空过滤条件，避免被搜索隐藏的卡片无法勾选。
    if (!m_filter.isEmpty()) {
        m_filter.clear();
        if (m_searchEdit) {
            QSignalBlocker blocker(m_searchEdit);
            m_searchEdit->clear();
        }
        applyFilter();
    }
    updateSelectionUi();
    emit toastRequested(QStringLiteral("请选择要合并的视频（至少 2 段），确认时可调整顺序"));
}

int MaterialPage::readySourceCount() const
{
    int count = 0;
    for (const MediaSource &source : m_sources) {
        if (source.isReady()) {
            ++count;
        }
    }
    return count;
}

QVector<qint64> MaterialPage::orderedCheckedSourceIds() const
{
    QVector<const MediaSource *> picked;
    picked.reserve(m_checkedSources.size());
    for (const MediaSource &source : m_sources) {
        if (source.isReady() && m_checkedSources.contains(source.id)) {
            picked.append(&source);
        }
    }
    // 按录制/导入时间正序，先录制的素材排在前面；时间相同按 ID 兜底。
    std::sort(picked.begin(), picked.end(),
              [](const MediaSource *left, const MediaSource *right) {
                  if (left->createdAtMs != right->createdAtMs) {
                      return left->createdAtMs < right->createdAtMs;
                  }
                  return left->id < right->id;
              });
    QVector<qint64> ids;
    ids.reserve(picked.size());
    for (const MediaSource *source : picked) {
        ids.append(source->id);
    }
    return ids;
}

void MaterialPage::toggleSourceChecked(qint64 sourceId)
{
    const MediaSource *target = nullptr;
    for (const MediaSource &source : m_sources) {
        if (source.id == sourceId) {
            target = &source;
            break;
        }
    }
    if (!target || !target->isReady()) {
        return;
    }
    if (!m_selectionMode) {
        m_selectionMode = true;
    }
    if (m_checkedSources.contains(sourceId)) {
        m_checkedSources.remove(sourceId);
    } else {
        m_checkedSources.insert(sourceId);
    }
    updateSelectionUi();
}

void MaterialPage::updateSelectionUi()
{
    const int readyCount = readySourceCount();
    const bool active = m_selectionMode;
    if (m_searchWidget) {
        m_searchWidget->setVisible(!active);
    }
    if (m_recordButton) {
        m_recordButton->setVisible(!active);
    }
    if (m_importButton) {
        m_importButton->setVisible(!active);
    }
    if (m_mergeEntryButton) {
        m_mergeEntryButton->setVisible(!active && readyCount >= 2);
    }
    if (m_selectionLabel) {
        m_selectionLabel->setVisible(active);
        m_selectionLabel->setText(QStringLiteral("已选 %1 项").arg(m_checkedSources.size()));
    }
    if (m_mergeConfirmButton) {
        m_mergeConfirmButton->setVisible(active);
        const bool enough = m_checkedSources.size() >= 2;
        m_mergeConfirmButton->setEnabled(enough);
        m_mergeConfirmButton->setToolTip(
            enough ? QString() : QStringLiteral("至少选择 2 段素材"));
    }
    if (m_mergeCancelButton) {
        m_mergeCancelButton->setVisible(active);
    }
    if (m_header && m_header->actionsLayout()) {
        m_header->actionsLayout()->activate();
    }
    for (auto it = m_cards.cbegin(); it != m_cards.cend(); ++it) {
        auto *card = dynamic_cast<MaterialCard *>(it.value());
        if (!card) {
            continue;
        }
        card->setSelectionMode(active);
        card->setChecked(active && m_checkedSources.contains(it.key()));
    }
}

void MaterialPage::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && m_selectionMode) {
        exitSelectionMode();
        event->accept();
        return;
    }
    Page::keyPressEvent(event);
}

void MaterialPage::mousePressEvent(QMouseEvent *event)
{
    if (m_selectionMode
        && !globalPointInsideSourceCard(m_cards, event->globalPosition().toPoint())) {
        exitSelectionMode();
    }
    Page::mousePressEvent(event);
}

bool MaterialPage::eventFilter(QObject *watched, QEvent *event)
{
    if (m_selectionMode && event->type() == QEvent::MouseButtonPress
        && (watched == m_gridHost || watched == contentWidget())) {
        // 点击网格空白处退出选择态；事件若来自卡片内部（不可点击卡片冒泡）则忽略。
        const auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (!globalPointInsideSourceCard(m_cards,
                                         mouseEvent->globalPosition().toPoint())) {
            exitSelectionMode();
        }
    }
    return Page::eventFilter(watched, event);
}

void MaterialPage::revealSource(qint64 sourceId, bool highlight)
{
    // 搜索过滤可能把新素材藏起来；定位前清空过滤，确保目标卡片可见。
    for (const MediaSource &source : m_sources) {
        if (source.id != sourceId) {
            continue;
        }
        if (!m_filter.isEmpty() && !matchesFilter(source, m_filter)) {
            m_filter.clear();
            if (m_searchEdit) {
                QSignalBlocker blocker(m_searchEdit);
                m_searchEdit->clear();
            }
            applyFilter();
        }
        break;
    }
    m_pendingRevealSourceId = sourceId;
    m_pendingRevealHighlight = highlight;
    schedulePositionRestore();
}

void MaterialPage::resetView()
{
    m_pendingRevealSourceId = -1;
    m_pendingRevealHighlight = false;
    m_restoreSourceId = -1;
    m_restoreOffset = 0;
    m_restoreScrollValue = 0;
    if (m_selectionMode || !m_checkedSources.isEmpty()) {
        exitSelectionMode();
    }
    setSelectedSource(-1);
    schedulePositionRestore();
}

MaterialPage::ViewAnchor MaterialPage::captureViewAnchor() const
{
    ViewAnchor anchor;
    QScrollArea *area = scrollArea();
    if (!area || !area->verticalScrollBar()) {
        return anchor;
    }
    anchor.scrollValue = area->verticalScrollBar()->value();
    QWidget *content = area->widget();
    if (!content) {
        return anchor;
    }
    int bestTop = 0;
    int bestLeft = 0;
    for (auto it = m_cards.cbegin(); it != m_cards.cend(); ++it) {
        QWidget *card = it.value();
        // 搜索过滤隐藏的卡片不参与锚定；页面被切走时仍按几何位置记录，
        // 便于后台刷新完成后恢复原视图。
        if (!card || card->isHidden()) {
            continue;
        }
        const QPoint pos = card->mapTo(content, QPoint(0, 0));
        const int top = pos.y();
        const int bottom = top + card->height();
        if (bottom <= anchor.scrollValue) {
            continue;
        }
        if (anchor.sourceId < 0 || top < bestTop
            || (top == bestTop && pos.x() < bestLeft)) {
            anchor.sourceId = it.key();
            bestTop = top;
            bestLeft = pos.x();
        }
    }
    if (anchor.sourceId >= 0) {
        anchor.offset = bestTop - anchor.scrollValue;
    }
    return anchor;
}

void MaterialPage::syncCards(bool preserveScroll)
{
    const ViewAnchor anchor = preserveScroll ? captureViewAnchor() : ViewAnchor();

    QVector<QPair<bool, qint64>> desiredOrder;
    desiredOrder.reserve(m_pendingSources.size() + m_sources.size());
    QHash<qint64, QString> desiredPendingSig;
    QHash<qint64, QString> desiredSourceSig;
    for (const PendingSource &pending : m_pendingSources) {
        desiredOrder.append(qMakePair(true, pending.pendingId));
        desiredPendingSig.insert(pending.pendingId, pending.title);
    }
    for (const MediaSource &source : m_sources) {
        desiredOrder.append(qMakePair(false, source.id));
        desiredSourceSig.insert(source.id, sourceCardSignature(source));
    }

    bool structureChanged = false;

    // 移除已删除或结构变化的卡片；保留的卡片不销毁，避免封面重新加载和焦点丢失。
    auto prune = [&](QHash<qint64, QWidget *> &cards,
                     QHash<qint64, QString> &signatures,
                     const QHash<qint64, QString> &desiredSig) {
        QList<qint64> stale;
        for (auto it = cards.cbegin(); it != cards.cend(); ++it) {
            const auto found = desiredSig.constFind(it.key());
            if (found == desiredSig.constEnd()
                || found.value() != signatures.value(it.key())) {
                stale.append(it.key());
            }
        }
        for (qint64 id : stale) {
            QWidget *widget = cards.take(id);
            signatures.remove(id);
            clearFocusInside(widget);
            if (widget) {
                widget->hide();
                widget->deleteLater();
            }
            structureChanged = true;
        }
    };
    prune(m_pendingCards, m_pendingSignatures, desiredPendingSig);
    prune(m_cards, m_cardSignatures, desiredSourceSig);

    for (const PendingSource &pending : m_pendingSources) {
        if (m_pendingCards.contains(pending.pendingId)) {
            continue;
        }
        // 链接尚未落库：先按“录制中”渲染一张占位卡片。
        MediaSource placeholder;
        placeholder.title = pending.title;
        placeholder.kind = SourceKind::Online;
        placeholder.status = SourceStatus::Recording;
        auto *card = new MaterialCard(placeholder, nullptr, m_gridHost,
                                      MaterialCardCallbacks{}, true);
        m_pendingCards.insert(pending.pendingId, card);
        m_pendingSignatures.insert(pending.pendingId, pending.title);
        structureChanged = true;
    }
    if (m_selectedSourceId >= 0 && !desiredSourceSig.contains(m_selectedSourceId)) {
        m_selectedSourceId = -1;
    }
    for (const MediaSource &source : m_sources) {
        auto existing = m_cards.find(source.id);
        if (existing != m_cards.end()) {
            if (auto *card = dynamic_cast<MaterialCard *>(existing.value())) {
                card->setDraftCount(source.draftCount);
            }
            continue;
        }
        const auto activeIt = m_activeTasks.constFind(source.id);
        const SourceActiveTask *active =
            activeIt != m_activeTasks.constEnd() ? &activeIt.value() : nullptr;
        MaterialCardCallbacks callbacks;
        callbacks.openResults = [this, id = source.id] {
            setSelectedSource(id);
            emit openResultsRequested(id);
        };
        callbacks.startPipeline = [this, id = source.id] {
            setSelectedSource(id);
            emit startPipelineRequested(id);
        };
        callbacks.openTask = [this, id = source.id](qint64 taskId) {
            setSelectedSource(id);
            emit openTaskRequested(taskId);
        };
        callbacks.previewVideo = [this, id = source.id] {
            emit previewVideoRequested(id);
        };
        callbacks.stopRecording = [this, id = source.id] {
            emit stopRecordingRequested(id);
        };
        callbacks.remove = [this, id = source.id] {
            if (m_selectedSourceId == id) {
                setSelectedSource(-1);
            }
            emit deleteSourceRequested(id);
        };
        callbacks.toggleSelect = [this, id = source.id] { toggleSourceChecked(id); };
        callbacks.cancelMerge = [this, id = source.id] { emit mergeCancelRequested(id); };
        callbacks.retryMerge = [this, id = source.id] { emit mergeRetryRequested(id); };
        callbacks.viewMergedSources = [this, id = source.id] {
            emit showMergeSourcesRequested(id);
        };
        auto *card = new MaterialCard(source, active, m_gridHost, callbacks);
        card->setSelectionMode(m_selectionMode);
        card->setChecked(m_selectionMode && m_checkedSources.contains(source.id));
        m_cards.insert(source.id, card);
        m_cardSignatures.insert(source.id, sourceCardSignature(source));
        structureChanged = true;
    }

    if (structureChanged || m_cardOrder != desiredOrder) {
        // 只重排布局，不销毁保留的卡片；滚动位置由延迟恢复统一校正。
        while (QLayoutItem *item = m_grid->takeAt(0)) {
            delete item;
        }
        int index = 0;
        for (const auto &entry : desiredOrder) {
            QWidget *card = entry.first ? m_pendingCards.value(entry.second, nullptr)
                                        : m_cards.value(entry.second, nullptr);
            if (!card) {
                continue;
            }
            m_grid->addWidget(card, index / 4, index % 4);
            ++index;
        }
        for (int column = 0; column < 4; ++column) {
            m_grid->setColumnStretch(column, 1);
        }
        m_cardOrder = desiredOrder;
    }

    for (const MediaSource &source : m_sources) {
        if (QWidget *card = m_cards.value(source.id, nullptr)) {
            card->setVisible(matchesFilter(source, m_filter));
        }
    }
    // 卡片重建后恢复选中态，选中的卡片高亮持续保留。
    for (auto it = m_cards.cbegin(); it != m_cards.cend(); ++it) {
        if (auto *card = dynamic_cast<MaterialCard *>(it.value())) {
            card->setSelected(it.key() == m_selectedSourceId);
        }
    }

    const bool hasCards = !m_sources.isEmpty() || !m_pendingSources.isEmpty();
    m_emptyState->setVisible(!hasCards);
    m_gridHost->setVisible(hasCards);

    if (preserveScroll) {
        m_restoreSourceId = anchor.sourceId;
        m_restoreOffset = anchor.offset;
        m_restoreScrollValue = anchor.scrollValue;
    } else {
        m_pendingRevealSourceId = -1;
        m_pendingRevealHighlight = false;
        m_restoreSourceId = -1;
        m_restoreOffset = 0;
        m_restoreScrollValue = 0;
    }
    schedulePositionRestore();
}

void MaterialPage::schedulePositionRestore()
{
    const int generation = ++m_scrollRestoreGeneration;
    // 卡片更新/布局尚未生效，等下一轮事件循环再定位，避免按旧几何计算滚动值。
    QTimer::singleShot(0, this, [this, generation] {
        if (generation != m_scrollRestoreGeneration) {
            return;
        }
        applyPendingPosition();
    });
}

void MaterialPage::applyPendingPosition()
{
    QScrollArea *area = scrollArea();
    if (!area || !area->verticalScrollBar()) {
        return;
    }
    QWidget *content = area->widget();
    if (content) {
        if (QLayout *layout = content->layout()) {
            layout->activate();
        }
    }
    if (m_grid) {
        m_grid->activate();
    }
    QScrollBar *bar = area->verticalScrollBar();

    auto visibleCardForSource = [this](qint64 sourceId) -> QWidget * {
        if (sourceId < 0) {
            return nullptr;
        }
        QWidget *card = m_cards.value(sourceId, nullptr);
        if (!card || card->isHidden()) {
            return nullptr;
        }
        return card;
    };

    // 1) 恢复离开前的视图锚点：按源视频 ID 定位，列表上方增删条目也不会漂移。
    if (QWidget *anchorCard = visibleCardForSource(m_restoreSourceId)) {
        if (content) {
            const int top = anchorCard->mapTo(content, QPoint(0, 0)).y();
            bar->setValue(top - m_restoreOffset);
        }
    } else {
        bar->setValue(m_restoreScrollValue);
    }

    // 2) 显式定位：目标卡片不在视口内时滚到视口中间，并保持选中高亮。
    const qint64 revealId = m_pendingRevealSourceId;
    const bool highlight = m_pendingRevealHighlight;
    m_pendingRevealSourceId = -1;
    m_pendingRevealHighlight = false;
    if (highlight && revealId >= 0) {
        setSelectedSource(revealId);
    }
    QWidget *revealCard = visibleCardForSource(revealId);
    if (!revealCard) {
        return;
    }
    if (content) {
        const int viewTop = bar->value();
        const int viewBottom = viewTop + area->viewport()->height();
        const int cardTop = revealCard->mapTo(content, QPoint(0, 0)).y();
        const int cardBottom = cardTop + revealCard->height();
        if (cardTop < viewTop || cardBottom > viewBottom) {
            const int centered =
                cardTop - qMax(0, (area->viewport()->height() - revealCard->height()) / 2);
            bar->setValue(centered);
        }
    }
}

void MaterialPage::setSelectedSource(qint64 sourceId)
{
    m_selectedSourceId = sourceId;
    for (auto it = m_cards.cbegin(); it != m_cards.cend(); ++it) {
        if (auto *card = dynamic_cast<MaterialCard *>(it.value())) {
            card->setSelected(it.key() == sourceId);
        }
    }
}

void MaterialPage::applyFilter()
{
    for (const MediaSource &source : m_sources) {
        if (QWidget *widget = m_cards.value(source.id, nullptr)) {
            widget->setVisible(matchesFilter(source, m_filter));
        }
    }
}

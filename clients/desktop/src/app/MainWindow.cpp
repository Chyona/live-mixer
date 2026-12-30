// 文件作用：主窗口与页面编排。负责源视频库、一键成片任务、成片结果与草稿下载的串联。
#include "MainWindow.h"

#include "ApplicationStyle.h"
#include "../core/AppConfig.h"
#include "../core/AutoStart.h"
#include "../core/CacheCleaner.h"
#include "../core/FileManager.h"
#include "../core/MediaUtils.h"
#include "../core/NotificationSound.h"
#include "../data/LlmModels.h"
#include "../data/MediaRepository.h"
#include "../media/FfmpegLocator.h"
#include "../media/FfmpegUtils.h"
#include "../media/MediaProbe.h"
#include "../media/MergeService.h"
#include "../media/RecordingService.h"
#include "../model/PromptCatalog.h"
#include "../services/ClipTaskManager.h"
#include "../services/ClipTaskRunner.h"
#include "../services/DraftDownloadManager.h"
#include "../services/LiveClipService.h"
#include "../services/LiveClipWorkerRunner.h"
#include "../services/SrtExport.h"
#include "../services/TelemetryService.h"
#include "../services/UpdateService.h"
#include "../services/VideoExportManager.h"
#include "../pages/DashboardPage.h"
#include "../pages/MaterialPage.h"
#include "../pages/OralPage.h"
#include "../pages/DigitalPage.h"
#include "../pages/MixcutPage.h"
#include "../pages/PipelinePage.h"
#include "../pages/PromptPage.h"
#include "../pages/ResultsPage.h"
#include "../pages/SettingsPage.h"
#include "../pages/SpecPage.h"
#include "../pages/TasksPage.h"
#include "../ui/BatchExportDialog.h"
#include "../ui/Controls.h"
#include "../ui/DraftDownloadDialog.h"
#include "../ui/Icons.h"
#include "../ui/MergeDialog.h"
#include "../ui/ModelSelect.h"
#include "../ui/VideoExportDialog.h"
#include "../ui/Overlays.h"
#include "../ui/VideoPreview.h"
#include "../ui/WindowChrome.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QLocale>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#ifdef Q_OS_WIN
#include <QOpenGLWidget>
#endif
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScreen>
#include <QSet>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QSystemTrayIcon>
#include <QTextDocument>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>

#include <functional>

namespace {

QString formatFileSize(qint64 bytes)
{
    constexpr double kMb = 1024.0 * 1024.0;
    const double megabytes = bytes / kMb;
    if (megabytes >= 1024.0) {
        return QStringLiteral("%1 GB").arg(megabytes / 1024.0, 0, 'f', 2);
    }
    if (megabytes >= 1.0) {
        return QStringLiteral("%1 MB").arg(megabytes, 0, 'f', 1);
    }
    return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 0);
}

bool isInsideOtherAppContainer(const QString &path)
{
    const QString home = QDir::homePath();
    return path.startsWith(home + QStringLiteral("/Library/Containers/"))
        || path.startsWith(home + QStringLiteral("/Library/Group Containers/"));
}

bool isDouyinRoomNumber(const QString &text)
{
    if (text.size() < 4 || text.size() > 20) {
        return false;
    }
    for (const QChar ch : text) {
        if (ch < QLatin1Char('0') || ch > QLatin1Char('9')) {
            return false;
        }
    }
    return true;
}

bool normalizeStreamUrl(const QString &text, QString *normalized)
{
    const QString trimmed = text.trimmed();
    // 抖音直播间号（如 382915305384）直接按官网房间地址处理。
    if (isDouyinRoomNumber(trimmed)) {
        if (normalized) {
            *normalized = QStringLiteral("https://live.douyin.com/%1").arg(trimmed);
        }
        return true;
    }

    const QUrl url = QUrl::fromUserInput(trimmed);
    const QString scheme = url.scheme().toLower();
    static const QSet<QString> schemes = {
        QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("rtmp"),
        QStringLiteral("rtmps"), QStringLiteral("rtsp"),
    };
    if (!url.isValid() || !schemes.contains(scheme)) {
        return false;
    }
    if (normalized) {
        *normalized = url.toString();
    }
    return true;
}

class ResizeHandle : public QWidget
{
public:
    ResizeHandle(Qt::Edges edges, Qt::CursorShape cursor, QWidget *parent)
        : QWidget(parent)
        , m_edges(edges)
    {
        setCursor(cursor);
        setAttribute(Qt::WA_NoSystemBackground, true);
    }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && window()->windowHandle()) {
            window()->windowHandle()->startSystemResize(m_edges);
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

private:
    Qt::Edges m_edges;
};

class DropZone : public QWidget
{
public:
    explicit DropZone(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setMinimumHeight(108);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setAcceptDrops(true);
    }

    void setFilePath(const QString &path)
    {
        setFilePaths(path.isEmpty() ? QStringList() : QStringList{path});
    }

    void setFilePaths(const QStringList &paths)
    {
        QStringList normalized;
        QSet<QString> seen;
        for (const QString &path : paths) {
            const QString absolute = QFileInfo(path).absoluteFilePath();
            if (absolute.isEmpty() || seen.contains(absolute)) {
                continue;
            }
            seen.insert(absolute);
            normalized.append(absolute);
        }
        m_filePaths = normalized;
        update();
        if (m_onFilesSelected) {
            m_onFilesSelected(m_filePaths);
        }
    }

    QStringList filePaths() const { return m_filePaths; }

    void setRejectHandler(std::function<void(const QString &)> handler)
    {
        m_onReject = std::move(handler);
    }

    void setFilesSelectedHandler(std::function<void(const QStringList &)> handler)
    {
        m_onFilesSelected = std::move(handler);
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        m_hovered = true;
        update();
        QWidget::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        m_hovered = false;
        update();
        QWidget::leaveEvent(event);
    }

    void dragEnterEvent(QDragEnterEvent *event) override
    {
        // Accept URL drags so a drop event can explain why unsupported files
        // are rejected instead of silently ignoring the user's action.
        if (event->mimeData() && event->mimeData()->hasUrls()) {
            m_dropActive = true;
            update();
            event->acceptProposedAction();
        }
    }

    void dragLeaveEvent(QDragLeaveEvent *event) override
    {
        m_dropActive = false;
        update();
        QWidget::dragLeaveEvent(event);
    }

    void dropEvent(QDropEvent *event) override
    {
        const QMimeData *mimeData = event->mimeData();
        const QStringList paths = supportedPaths(mimeData);
        m_dropActive = false;
        if (!paths.isEmpty()) {
            setFilePaths(paths);
            event->acceptProposedAction();
        } else if (mimeData && mimeData->hasUrls()) {
            bool hasLocalFile = false;
            for (const QUrl &url : mimeData->urls()) {
                if (url.isLocalFile()) {
                    hasLocalFile = true;
                    break;
                }
            }
            if (m_onReject) {
                m_onReject(hasLocalFile
                               ? QStringLiteral("仅支持视频文件：%1")
                                     .arg(MediaUtils::videoFormatHint())
                               : QStringLiteral("请拖入本地视频文件"));
            }
            event->ignore();
        }
        update();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton
            && rect().contains(event->position().toPoint())) {
            chooseFile();
        }
        QWidget::mouseReleaseEvent(event);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        penSelected(&painter);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 10, 10);

        if (!m_filePaths.isEmpty()) {
            const bool multiple = m_filePaths.size() > 1;
            const QString title = multiple
                ? QStringLiteral("已选择 %1 个视频文件").arg(m_filePaths.size())
                : QFileInfo(m_filePaths.first()).fileName();
            const QFontMetrics metrics(Theme::font(13, 500));
            const QString name = metrics.elidedText(title, Qt::ElideMiddle, width() - 32);
            painter.setFont(Theme::font(13, 500));
            painter.setPen(m_hovered ? Theme::Primary : Theme::Text1);
            painter.drawText(QRect(16, height() / 2 - 26, width() - 32, 24),
                             Qt::AlignCenter, name);
            painter.setFont(Theme::font(11));
            painter.setPen(Theme::Text3);
            QString hint = QStringLiteral("点击重新选择文件");
            if (multiple) {
                const QFontMetrics smallMetrics(Theme::font(11));
                const QString first = QFileInfo(m_filePaths.first()).fileName();
                hint = smallMetrics.elidedText(
                    QStringLiteral("包含 %1 等 · 点击重新选择").arg(first),
                    Qt::ElideMiddle, width() - 32);
            }
            painter.drawText(QRect(16, height() / 2 + 2, width() - 32, 20),
                             Qt::AlignCenter, hint);
            return;
        }

        painter.setFont(Theme::font(13));
        painter.setPen(m_hovered ? Theme::Text2 : Theme::Text3);
        painter.drawText(QRect(16, height() / 2 - 26, width() - 32, 24),
                         Qt::AlignCenter,
                         QStringLiteral("拖拽一个或多个本地视频到此处，或点击选择"));
        painter.setFont(Theme::font(11));
        painter.setPen(Theme::Text3);
        painter.drawText(
            QRect(16, height() / 2 + 2, width() - 32, 20), Qt::AlignCenter,
            QStringLiteral("仅支持视频文件：%1，单文件 ≤ 10 GB")
                .arg(MediaUtils::videoFormatHint()));
    }

private:
    static QStringList supportedPaths(const QMimeData *mimeData)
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
            if (!MediaUtils::isSupportedVideoFile(path)) {
                continue;
            }
            const QString absolute = QFileInfo(path).absoluteFilePath();
            if (absolute.isEmpty() || seen.contains(absolute)) {
                continue;
            }
            seen.insert(absolute);
            paths.append(path);
        }
        return paths;
    }

    void chooseFile()
    {
        QString start = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
        if (start.isEmpty()) {
            start = QDir::homePath();
        }
        const QStringList selected = QFileDialog::getOpenFileNames(
            this, QStringLiteral("选择本地视频"), start, MediaUtils::videoFileFilter());
        if (selected.isEmpty()) {
            return;
        }
        QStringList supported;
        for (const QString &path : selected) {
            if (MediaUtils::isSupportedVideoFile(path)) {
                supported.append(path);
            }
        }
        if (!supported.isEmpty()) {
            setFilePaths(supported);
        } else if (m_onReject) {
            m_onReject(QStringLiteral("仅支持视频文件：%1")
                           .arg(MediaUtils::videoFormatHint()));
        }
    }

    void penSelected(QPainter *painter)
    {
        QPen pen((m_hovered || m_dropActive) ? Theme::Primary : Theme::BorderStrong, 1.5,
                 Qt::DashLine);
        pen.setDashPattern({4.0, 3.0});
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
    }

    QStringList m_filePaths;
    bool m_hovered = false;
    bool m_dropActive = false;
    std::function<void(const QString &)> m_onReject;
    std::function<void(const QStringList &)> m_onFilesSelected;
};

// 本地视频预览缩略图：按控件尺寸等比裁剪绘制，保持圆角。
class PreviewThumbnail : public QWidget
{
public:
    explicit PreviewThumbnail(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral("点击打开视频预览"));
    }

    std::function<void()> clicked;

    void setImage(const QImage &image)
    {
        m_image = image;
        m_message.clear();
        update();
    }

    void setMessage(const QString &message)
    {
        m_image = QImage();
        m_message = message;
        update();
    }

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && clicked
            && rect().contains(event->position().toPoint())) {
            clicked();
        }
        QWidget::mouseReleaseEvent(event);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(rect()), 8, 8);
        painter.setClipPath(clip);
        painter.fillRect(rect(), Theme::Surface2);

        if (m_image.isNull()) {
            painter.setPen(Theme::Text3);
            painter.setFont(Theme::font(12));
            painter.drawText(rect(), Qt::AlignCenter,
                             m_message.isEmpty() ? QStringLiteral("视频预览")
                                                 : m_message);
            return;
        }

        const QImage scaled = m_image.scaled(size(), Qt::KeepAspectRatioByExpanding,
                                             Qt::SmoothTransformation);
        const QPoint topLeft((width() - scaled.width()) / 2,
                             (height() - scaled.height()) / 2);
        painter.drawImage(topLeft, scaled);

        // 中央播放标记，让用户一眼确认这是已选中的视频。
        const QPointF center(width() / 2.0, height() / 2.0);
        const qreal radius = qBound<qreal>(16.0, height() * 0.18, 24.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 120));
        painter.drawEllipse(center, radius, radius);
        QPolygonF triangle;
        triangle << QPointF(center.x() - radius * 0.35, center.y() - radius * 0.45)
                 << QPointF(center.x() + radius * 0.55, center.y())
                 << QPointF(center.x() - radius * 0.35, center.y() + radius * 0.45);
        painter.setBrush(Qt::white);
        painter.drawPolygon(triangle);
    }

private:
    QImage m_image;
    QString m_message;
};

// 本地导入弹窗中的视频预览：左侧缩略图，右侧文件名与媒体信息。
class LocalVideoPreview : public Card
{
public:
    explicit LocalVideoPreview(QWidget *parent = nullptr)
        : Card(Theme::Surface2, Theme::Border, 10, parent)
    {
        contentLayout()->setContentsMargins(10, 10, 10, 10);
        contentLayout()->setSpacing(0);

        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(12);

        m_thumbnail = new PreviewThumbnail(this);
        m_thumbnail->setFixedSize(176, 99);
        row->addWidget(m_thumbnail, 0, Qt::AlignTop);

        auto *info = new QWidget(this);
        auto *layout = new QVBoxLayout(info);
        layout->setContentsMargins(0, 2, 0, 2);
        layout->setSpacing(4);

        m_name = new ElidedLabel(QString(), info);
        m_name->setPixelSize(13);
        m_name->setFontWeight(600);
        m_name->setTextColor(Theme::Text1);
        layout->addWidget(m_name);

        m_meta = new ElidedLabel(QString(), info);
        m_meta->setPixelSize(11);
        m_meta->setTextColor(Theme::Text3);
        layout->addWidget(m_meta);

        auto *hint = Ui::label(QStringLiteral("点击缩略图打开视频预览"), 11, 400,
                               Theme::Text3, info);
        m_hint = hint;
        layout->addWidget(hint);
        layout->addStretch(1);

        row->addWidget(info, 1);
        contentLayout()->addLayout(row);
    }

    void setFiles(const QStringList &paths)
    {
        if (paths.isEmpty()) {
            return;
        }
        if (paths.size() == 1) {
            setFile(paths.first());
            return;
        }
        // 多选时不逐个阻塞探测/截帧，只给汇总信息，导入阶段再异步读取每个文件。
        qint64 totalBytes = 0;
        for (const QString &path : paths) {
            totalBytes += qMax<qint64>(0, QFileInfo(path).size());
        }
        m_name->setText(QStringLiteral("已选择 %1 个视频文件").arg(paths.size()));
        m_meta->setText(QStringLiteral("共 %1 · 将按选择顺序依次导入")
                            .arg(MediaUtils::formatByteSize(totalBytes)));
        m_thumbnail->setMessage(QStringLiteral("%1 个视频").arg(paths.size()));
        m_thumbnail->clicked = nullptr;
        m_hint->setText(QStringLiteral("点击「添加」开始批量导入"));
    }

    void setFile(const QString &path)
    {
        m_name->setText(QFileInfo(path).fileName());
        m_meta->setText(QStringLiteral("正在读取视频信息…"));
        m_thumbnail->setMessage(QStringLiteral("正在生成预览…"));
        m_hint->setText(QStringLiteral("点击缩略图打开视频预览"));
        // 缩略图只是截帧；点击后交给系统播放器做完整预览。
        m_thumbnail->clicked = [path] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        };

        QApplication::setOverrideCursor(Qt::WaitCursor);
        // 先让“正在读取视频信息/生成预览”的加载状态显示出来，再执行阻塞探测。
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        const ProbeInfo probe = MediaProbe::probe(path);

        int width = 0;
        int height = 0;
        if (probe.ok) {
            const QJsonArray streams =
                QJsonDocument::fromJson(probe.json.toUtf8())
                    .object()
                    .value(QStringLiteral("streams"))
                    .toArray();
            for (const QJsonValue &value : streams) {
                const QJsonObject stream = value.toObject();
                if (stream.value(QStringLiteral("codec_type")).toString()
                    != QLatin1String("video")) {
                    continue;
                }
                if (stream.value(QStringLiteral("disposition"))
                        .toObject()
                        .value(QStringLiteral("attached_pic"))
                        .toInt()
                    == 1) {
                    continue;
                }
                width = stream.value(QStringLiteral("width")).toInt();
                height = stream.value(QStringLiteral("height")).toInt();
                break;
            }
        }

        // 缩略图按“路径 + 修改时间”缓存，重复选择同一文件时无需再次截帧。
        const QString thumbnailPath = FfmpegUtils::thumbnailCachePath(path);
        QImage thumbnail(thumbnailPath);
        if (thumbnail.isNull()) {
            const qint64 positionMs =
                probe.durationMs > 3000 ? 1000 : qMax<qint64>(0, probe.durationMs / 3);
            QString thumbnailError;
            if (FfmpegUtils::extractThumbnail(path, positionMs, thumbnailPath,
                                              &thumbnailError)) {
                thumbnail.load(thumbnailPath);
            } else if (!thumbnailError.isEmpty()) {
                Telemetry::reportDegraded(
                    QStringLiteral("preview"), QStringLiteral("生成视频预览失败"),
                    QStringLiteral("path=%1; positionMs=%2; error=%3")
                        .arg(path).arg(positionMs).arg(thumbnailError),
                    QString(), QStringLiteral("thumbnail"));
            }
        }

        QApplication::restoreOverrideCursor();

        if (thumbnail.isNull()) {
            m_thumbnail->setMessage(QStringLiteral("无法生成视频预览"));
        } else {
            m_thumbnail->setImage(thumbnail);
        }

        if (!probe.ok) {
            Telemetry::reportRuntimeError(
                QStringLiteral("preview"), QStringLiteral("无法读取视频信息"),
                QStringLiteral("path=%1; error=%2").arg(path, probe.error), QString(),
                QStringLiteral("probe"));
            m_meta->setText(QStringLiteral("无法读取视频信息：%1").arg(probe.error));
            return;
        }

        QStringList parts;
        parts.append(MediaUtils::formatDuration(probe.durationMs));
        if (width > 0 && height > 0) {
            parts.append(QStringLiteral("%1×%2").arg(width).arg(height));
        }
        parts.append(formatFileSize(probe.sizeBytes));
        m_meta->setText(parts.join(QStringLiteral(" · ")));
    }

private:
    PreviewThumbnail *m_thumbnail = nullptr;
    ElidedLabel *m_name = nullptr;
    ElidedLabel *m_meta = nullptr;
    QLabel *m_hint = nullptr;
};

// 本地视频批量导入队列：同步校验后在后台异步探测，限制并发并逐个入库，
// 全部完成后一次性回传统计，由主窗口统一刷新素材库。
class LocalVideoImportQueue : public QObject
{
public:
    struct Summary
    {
        int total = 0;
        int imported = 0;
        int unsupported = 0;
        int tooLarge = 0;
        int failed = 0;
        QString firstError;
    };

    using ProgressCallback = std::function<void(int finished, int total)>;
    using FinishedCallback = std::function<void(const Summary &)>;

    LocalVideoImportQueue(MediaRepository *repository, const QStringList &filePaths,
                          const QString &note, ProgressCallback onProgress,
                          FinishedCallback onFinished, QObject *parent = nullptr)
        : QObject(parent)
        , m_repository(repository)
        , m_note(note)
        , m_onProgress(std::move(onProgress))
        , m_onFinished(std::move(onFinished))
    {
        QSet<QString> seen;
        for (const QString &filePath : filePaths) {
            if (filePath.trimmed().isEmpty()) {
                continue;
            }
            const QString path =
                QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
            if (path.isEmpty() || seen.contains(path)) {
                continue;
            }
            seen.insert(path);
            m_candidates.append(path);
        }
        m_summary.total = m_candidates.size();
    }

    void start()
    {
        if (m_started) {
            return;
        }
        m_started = true;
        if (m_candidates.isEmpty()) {
            finish();
            return;
        }
        for (const QString &path : m_candidates) {
            const MediaUtils::LocalVideoCheck check =
                MediaUtils::checkLocalVideoFile(path);
            if (check == MediaUtils::LocalVideoCheck::Unsupported) {
                ++m_summary.unsupported;
                ++m_resolved;
            } else if (check == MediaUtils::LocalVideoCheck::TooLarge) {
                ++m_summary.tooLarge;
                ++m_resolved;
            } else {
                m_pending.append(path);
            }
        }
        if (m_onProgress) {
            m_progressTotal = m_pending.size();
            if (m_progressTotal > 0) {
                m_onProgress(0, m_progressTotal);
            }
        }
        pump();
        if (m_resolved >= m_summary.total) {
            finish();
        }
    }

private:
    static constexpr int kMaxConcurrentProbes = 2;

    void pump()
    {
        while (m_active < kMaxConcurrentProbes && !m_pending.isEmpty()) {
            const QString path = m_pending.takeFirst();
            ++m_active;
            auto *task = new MediaProbe::ProbeTask(
                path, 15000,
                [this, path](const ProbeInfo &probe) { onProbeFinished(path, probe); },
                this);
            task->start();
        }
    }

    void onProbeFinished(const QString &path, const ProbeInfo &probe)
    {
        --m_active;
        if (!probe.ok) {
            ++m_summary.failed;
            if (m_summary.firstError.isEmpty()) {
                m_summary.firstError = probe.error;
            }
            Telemetry::reportRuntimeError(
                QStringLiteral("import"),
                QStringLiteral("导入本地视频失败：无法读取视频信息"),
                QStringLiteral("path=%1; error=%2").arg(path, probe.error), QString(),
                QStringLiteral("probe"));
        } else if (!m_repository || !m_repository->isOpen()) {
            ++m_summary.failed;
            if (m_summary.firstError.isEmpty()) {
                m_summary.firstError = QStringLiteral("本地数据库不可用，无法导入视频");
            }
            Telemetry::reportRuntimeError(
                QStringLiteral("import"),
                QStringLiteral("本地数据库不可用，无法导入视频"),
                QStringLiteral("path=%1").arg(path), QString(),
                QStringLiteral("import_local"));
        } else {
            const QString title = QFileInfo(path).fileName();
            QString error;
            const qint64 sourceId =
                m_repository->importLocalSource(title, path, m_note, probe, &error);
            if (sourceId < 0) {
                ++m_summary.failed;
                if (m_summary.firstError.isEmpty()) {
                    m_summary.firstError = error;
                }
                Telemetry::reportRuntimeError(
                    QStringLiteral("import"),
                    QStringLiteral("导入本地视频失败：写入素材库失败"),
                    QStringLiteral("path=%1; error=%2").arg(path, error), QString(),
                    QStringLiteral("import_local"));
            } else {
                ++m_summary.imported;
            }
        }
        ++m_resolved;
        ++m_progressFinished;
        if (m_onProgress) {
            m_onProgress(m_progressFinished, m_progressTotal);
        }
        pump();
        if (m_resolved >= m_summary.total) {
            finish();
        }
    }

    void finish()
    {
        if (m_finished) {
            return;
        }
        m_finished = true;
        if (m_onFinished) {
            m_onFinished(m_summary);
        }
        deleteLater();
    }

    MediaRepository *m_repository = nullptr;
    QString m_note;
    ProgressCallback m_onProgress;
    FinishedCallback m_onFinished;
    QStringList m_candidates;
    QStringList m_pending;
    Summary m_summary;
    int m_resolved = 0;
    int m_progressFinished = 0;
    int m_progressTotal = 0;
    int m_active = 0;
    bool m_started = false;
    bool m_finished = false;
};

QString localImportSummaryMessage(const LocalVideoImportQueue::Summary &summary)
{
    if (summary.total <= 0) {
        return QString();
    }
    QStringList reasons;
    if (summary.unsupported > 0) {
        reasons << QStringLiteral("格式不支持 %1 个").arg(summary.unsupported);
    }
    if (summary.tooLarge > 0) {
        reasons << QStringLiteral("超过 10 GB %1 个").arg(summary.tooLarge);
    }
    if (summary.failed > 0) {
        reasons << QStringLiteral("读取失败 %1 个").arg(summary.failed);
    }
    if (summary.imported > 0) {
        if (reasons.isEmpty()) {
            return QStringLiteral("已导入 %1 个视频").arg(summary.imported);
        }
        return QStringLiteral("已导入 %1 个视频，跳过 %2 个（%3）")
            .arg(summary.imported)
            .arg(summary.total - summary.imported)
            .arg(reasons.join(QStringLiteral("、")));
    }
    if (summary.failed > 0 && !summary.firstError.isEmpty()) {
        return QStringLiteral("导入失败：%1").arg(summary.firstError);
    }
    if (summary.unsupported == summary.total) {
        return QStringLiteral("仅支持视频文件：%1").arg(MediaUtils::videoFormatHint());
    }
    if (summary.tooLarge == summary.total) {
        return QStringLiteral("单个本地视频不能超过 10 GB。");
    }
    return QStringLiteral("未导入视频（%1）").arg(reasons.join(QStringLiteral("、")));
}

QWidget *makeNotice(const QString &text, QWidget *parent)
{
    auto *card = new Card(Theme::Surface2, Qt::transparent, 8, parent);
    auto *layout = card->contentLayout();
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(0);
    auto *label = Ui::label(text, 11, 400, Theme::Text3, card);
    label->setWordWrap(true);
    layout->addWidget(label);
    return card;
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QWidget(parent)
{
    m_configStore = std::make_unique<ConfigStore>();
    QString configError;
    const bool configLoaded = m_configStore->load(&configError);
    // 尽早上报服务：配置读取/数据库打开等启动期错误也进入错误上报队列。
    Telemetry::start(m_configStore.get());
    if (!configLoaded) {
        Telemetry::reportRuntimeError(
            QStringLiteral("startup"), QStringLiteral("配置读取失败，已使用默认配置"),
            QStringLiteral("configError=%1; path=%2")
                .arg(configError, m_configStore->filePath()),
            QString(), QStringLiteral("config_load"));
    }

    m_repository = std::make_unique<MediaRepository>();
    QString databaseError;
    const bool databaseOpened = m_repository->open(&databaseError);
    if (!databaseOpened) {
        m_databaseError = databaseError;
        Telemetry::reportRuntimeError(
            QStringLiteral("startup"), QStringLiteral("本地数据库不可用"),
            QStringLiteral("databaseError=%1").arg(databaseError), QString(),
            QStringLiteral("database_open"));
    }
    if (databaseOpened) {
        QString recoveryError;
        if (!m_repository->recoverInterrupted(&recoveryError)) {
            qWarning() << "Failed to recover interrupted recordings:" << recoveryError;
            Telemetry::reportRuntimeError(
                QStringLiteral("startup"), QStringLiteral("恢复中断录制记录失败"),
                recoveryError, QString(), QStringLiteral("recover_recordings"));
        }
        QString mergeRecoveryError;
        if (!m_repository->recoverInterruptedMerges(&mergeRecoveryError)) {
            qWarning() << "Failed to recover interrupted merges:" << mergeRecoveryError;
            Telemetry::reportRuntimeError(
                QStringLiteral("startup"), QStringLiteral("恢复中断合并任务失败"),
                mergeRecoveryError, QString(), QStringLiteral("recover_merges"));
        }
    }
    m_recording = std::make_unique<RecordingService>(m_configStore.get(),
                                                     m_repository.get());
    m_merge = std::make_unique<MergeService>(m_configStore.get(), m_repository.get());
    if (databaseOpened) {
        m_merge->cleanupLeftovers();
    }
    m_clipTasks = std::make_unique<ClipTaskManager>(
        m_repository.get(), m_configStore.get(),
        [](const LiveClipRequest &request, QObject *) -> ClipTaskRunner * {
            return new LiveClipWorkerRunner(request, nullptr);
        });

    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setWindowTitle(QStringLiteral("LiveMix Studio · 直播切片工作台"));
    setWindowIcon(Icons::appIcon());
    setMinimumSize(1160, 740);

    buildUi();
    buildPages();
    wireSignals();
    buildOverlays();
#ifdef Q_OS_WIN
    // Windows（Qt 6）在已显示的顶层窗口首次加入 OpenGL 子控件（视频预览的硬件加速
    // 视口）时，会为了切换到 OpenGL 合成模式而销毁并重建原生窗口，表现为第一次
    // 打开视频预览时主窗口先消失再出现（闪现）。在窗口显示前先创建一个隐藏的
    // OpenGL 子控件，让原生窗口从创建起就处于 OpenGL 合成模式，后续加入预览视图
    // 不再重建窗口。
    // 显式要求软件渲染视口（排查兼容问题）时不做预热，保持纯软件路径。
    if (!qEnvironmentVariableIsSet("LIVEMIX_SOFTWARE_VIDEO")) {
        auto *glWarmup = new QOpenGLWidget(this);
        glWarmup->setGeometry(0, 0, 1, 1);
        glWarmup->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        glWarmup->setFocusPolicy(Qt::NoFocus);
        glWarmup->hide();
    }
#endif
    createResizeHandles();
    refreshPrompts();

    // 侧栏与底栏只展示真实状态：数据库是否打开、API 密钥是否配置、ffmpeg 是否可用。
    m_sideBar->setDatabaseReady(databaseOpened, databaseError);
    updateServiceStatus();

    if (!configLoaded) {
        QTimer::singleShot(0, this, [this, configError] {
            showToast(QStringLiteral("配置读取失败，已使用默认配置：%1").arg(configError));
        });
    }
    if (!databaseOpened) {
        QTimer::singleShot(0, this, [this, databaseError] {
            showToast(QStringLiteral("本地数据库不可用：%1").arg(databaseError));
        });
    } else {
        QString taskRecoveryError;
        if (!m_repository->recoverInterruptedClipTasks(&taskRecoveryError)) {
            qWarning() << "Failed to recover interrupted clip tasks:" << taskRecoveryError;
            Telemetry::reportRuntimeError(
                QStringLiteral("startup"), QStringLiteral("恢复中断切片任务失败"),
                taskRecoveryError, QString(), QStringLiteral("recover_clip_tasks"));
        }
        refreshMaterialLibrary();
        refreshResults();
        refreshTasks();
    }
    refreshDashboard();

    const QScreen *screen = QApplication::primaryScreen();
    QSize target(1432, 912);
    if (screen) {
        const QRect available = screen->availableGeometry();
        target.setWidth(qMin(target.width(), available.width() - 24));
        target.setHeight(qMin(target.height(), available.height() - 24));
        resize(target);
        move(available.center() - QPoint(target.width() / 2, target.height() / 2));
    } else {
        resize(target);
    }

    // 走统一导航入口，初始化标题栏的文档名并同步侧栏选中状态。
    navigateTo(QStringLiteral("dash"));

    // 缓存超过上限时自动清理最旧的文件：启动后执行一次，之后每 10 分钟检查。
    auto *cacheTimer = new QTimer(this);
    cacheTimer->setInterval(10 * 60 * 1000);
    connect(cacheTimer, &QTimer::timeout, this, &MainWindow::enforceCacheLimit);
    cacheTimer->start();
    QTimer::singleShot(0, this, &MainWindow::enforceCacheLimit);

    // 点击 macOS Dock 图标（或 Windows 托盘图标）时系统只会激活应用；
    // 若窗口已被隐藏到后台，Qt 不会自动显示它，这里统一恢复。
    connect(qApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state == Qt::ApplicationActive
                    && (isMinimized() || !isVisible())) {
                    showFromTray();
                }
            });

    auto *newShortcut = new QShortcut(QKeySequence::New, this);
    connect(newShortcut, &QShortcut::activated, this, [this] {
        if ((m_modalOverlay && m_modalOverlay->isOpen())
            || (m_fullEditor && m_fullEditor->isVisible())) {
            return;
        }
        openAddSource(QStringLiteral("link"));
    });

    auto *searchShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_K), this);
    connect(searchShortcut, &QShortcut::activated, this, [this] {
        if ((m_modalOverlay && m_modalOverlay->isOpen())
            || (m_fullEditor && m_fullEditor->isVisible())) {
            return;
        }
        showToast(QStringLiteral("全局搜索 · 原型预览"));
    });

    if (Theme::isWindowsWindowStyle()) {
        // Windows 11 的 Alt+Space 打开标题栏系统菜单。
        auto *systemMenuShortcut =
            new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Space), this);
        systemMenuShortcut->setContext(Qt::WindowShortcut);
        connect(systemMenuShortcut, &QShortcut::activated, this, [this] {
            if ((m_modalOverlay && m_modalOverlay->isOpen())
                || (m_fullEditor && m_fullEditor->isVisible())) {
                return;
            }
            m_shell->titleBar()->showSystemMenuAtIcon();
        });
    } else {
        // macOS 使用 ⌘W 关闭窗口；有弹窗时先关闭当前弹窗。
        auto *closeShortcut = new QShortcut(QKeySequence::Close, this);
        connect(closeShortcut, &QShortcut::activated, this, [this] {
            if (m_modalOverlay && m_modalOverlay->isOpen()) {
                m_modalOverlay->closeModal();
                return;
            }
            if (m_fullEditor && m_fullEditor->isVisible()) {
                m_fullEditor->closeEditor();
                return;
            }
            close();
        });
    }
}

MainWindow::~MainWindow()
{
    Telemetry::stop();
    UpdateService::instance().setConfigStore(nullptr);

    // 窗口销毁时后台任务无法继续，任务中心应显示为中断而不是永久运行中。
    if (m_clipTasks) {
        m_clipTasks->shutdown();
    }

    if (m_recording) {
        m_recording->shutdown();
    }

    if (m_merge) {
        m_merge->shutdown();
    }
}

void MainWindow::initializeBackgroundServices(bool enableUpdateCheck)
{
    if (!m_configStore) {
        return;
    }
    Telemetry::start(m_configStore.get());
    UpdateService::instance().setConfigStore(m_configStore.get());
    if (enableUpdateCheck) {
        QTimer::singleShot(4000, this, [this] {
            UpdateService::instance().check(false, this);
        });
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    // 「关闭窗口时最小化到后台」默认关闭：点 X 直接退出应用；
    // 仅当用户明确开启时才隐藏到托盘/菜单栏继续跑任务。
    if (!m_forceQuit && config.general.minimizeToBackground) {
        ensureTray();
        if (m_tray && m_tray->isVisible()) {
            event->ignore();
            hide();
            if (config.general.systemNotifications) {
                m_tray->showMessage(QStringLiteral("LiveMix Studio"),
                                    QStringLiteral("应用仍在后台运行，录制任务会继续。"),
                                    QSystemTrayIcon::Information, 3000);
            }
            return;
        }
    }

    if (m_recording) {
        m_recording->stopAllAndWait(4000);
    }
    if (m_merge) {
        m_merge->shutdown();
    }
    QWidget::closeEvent(event);
}

void MainWindow::applySettings()
{
    if (!m_configStore) {
        return;
    }
    const AppConfig config = m_configStore->config();
    Telemetry::updateConfig(config);

    if (AutoStart::isSupported()) {
        QString error;
        if (!AutoStart::setEnabled(config.general.launchAtLogin, &error)) {
            showToast(QStringLiteral("开机启动设置失败：%1").arg(error));
            Telemetry::reportRuntimeError(
                QStringLiteral("settings"), QStringLiteral("开机启动设置失败"), error,
                QString(), QStringLiteral("autostart"));
        }
    }

    const bool trayNeeded = config.general.minimizeToBackground
        || config.general.systemNotifications;
    if (trayNeeded) {
        ensureTray();
        if (m_tray) {
            m_tray->show();
        }
    } else if (m_tray) {
        m_tray->hide();
    }
    updateServiceStatus();
    // 保存设置后立即按新的上限与开关检查一次。
    enforceCacheLimit();
    // 并发上限调整后，若新增了可用槽位立即启动排队任务。
    if (m_clipTasks) {
        m_clipTasks->pump();
    }
}

void MainWindow::enforceCacheLimit()
{
    if (!m_configStore) {
        return;
    }
    const AppConfig config = m_configStore->config();
    if (!config.storage.autoCleanCache) {
        return;
    }
    constexpr qint64 kBytesPerGb = 1024LL * 1024LL * 1024LL;
    CacheCleaner::enforceLimit(config.storage.cacheDir,
                               qint64(config.storage.cacheLimitGb) * kBytesPerGb);
}

void MainWindow::updateServiceStatus()
{
    if (!m_shell || !m_configStore) {
        return;
    }
    const bool configured = !m_configStore->config().service.apiKey.trimmed().isEmpty();
    m_shell->statusBar()->setServiceStatus(
        configured ? QStringLiteral("服务已配置") : QStringLiteral("服务未配置"), configured,
        configured ? QStringLiteral("API 密钥已配置，可开始一键成片。")
                   : QStringLiteral("请到「设置 → 服务连接」填写 API 密钥。"));
    m_shell->statusBar()->setFfmpegAvailable(!FfmpegLocator::ffmpegPath().isEmpty());
}

void MainWindow::ensureTray()
{
    if (m_tray) {
        if (!m_tray->isVisible()) {
            m_tray->show();
        }
        return;
    }
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        return;
    }

    m_tray = new QSystemTrayIcon(Icons::appIcon(), this);
    m_tray->setToolTip(QStringLiteral("LiveMix Studio"));

    m_trayMenu = new QMenu(this);
    m_trayMenu->setFont(Theme::font(12));
    // 让圆角外的区域透明，Windows 上才会呈现真正的圆角而不是方形底色。
    m_trayMenu->setWindowFlag(Qt::FramelessWindowHint, true);
    m_trayMenu->setAttribute(Qt::WA_TranslucentBackground, true);
    m_trayMenu->setStyleSheet(QStringLiteral(
        "QMenu {"
        "  background-color: %1;"
        "  border: 1px solid %2;"
        "  border-radius: 8px;"
        "  padding: 6px;"
        "}"
        "QMenu::item {"
        "  min-width: 136px;"
        "  padding: 8px 24px 8px 10px;"
        "  border-radius: 6px;"
        "  color: %3;"
        "}"
        "QMenu::item:selected {"
        "  background-color: rgba(110, 139, 255, 38);"
        "  color: %4;"
        "}"
        "QMenu::separator {"
        "  height: 1px;"
        "  background: %5;"
        "  margin: 6px 10px;"
        "}")
        .arg(Theme::Surface2.name(), Theme::BorderStrong.name(),
             Theme::Text1.name(), Theme::Text1.name(), Theme::Border.name()));

    // 托盘菜单使用图标 + 文字：窗口图标突出「显示主窗口」，电源图标标示退出。
    QAction *showAction = m_trayMenu->addAction(
        Icons::glyphIcon(Icons::Glyph::Window, Theme::Primary, 16),
        QStringLiteral("显示主窗口"));
    m_trayMenu->addSeparator();
    QAction *quitAction = m_trayMenu->addAction(
        Icons::glyphIcon(Icons::Glyph::Power, Theme::Danger, 16),
        QStringLiteral("退出 LiveMix"));
    connect(showAction, &QAction::triggered, this, &MainWindow::showFromTray);
    connect(quitAction, &QAction::triggered, this, &MainWindow::quitFromTray);
    m_tray->setContextMenu(m_trayMenu);

    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger
                    || reason == QSystemTrayIcon::DoubleClick) {
                    showFromTray();
                }
            });
    m_tray->show();
}

void MainWindow::bringToFront()
{
    if (m_forceQuit) {
        return;
    }
    // show() 只负责让隐藏的窗口重新可见，不会清除最小化状态；
    // 必须显式去掉 Qt::WindowMinimized，否则从托盘/Dock 恢复时窗口仍留在任务栏。
    if (isMinimized()) {
        setWindowState(windowState() & ~Qt::WindowMinimized);
    }
    show();
    raise();
    activateWindow();
}

void MainWindow::showFromTray()
{
    bringToFront();
}

void MainWindow::quitFromTray()
{
    m_forceQuit = true;
    close();
}

void MainWindow::buildUi()
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(m_shadowMargin, m_shadowMargin, m_shadowMargin, m_shadowMargin);
    outer->setSpacing(0);
    m_shell = new WindowShell(this);
    outer->addWidget(m_shell);

    connect(m_shell->titleBar(), &TitleBar::closeRequested, this, &QWidget::close);
    connect(m_shell->titleBar(), &TitleBar::minimizeRequested, this, &QWidget::showMinimized);
    connect(m_shell->titleBar(), &TitleBar::maximizeRequested, this, &MainWindow::toggleMaximize);

    m_sideBar = new Sidebar(m_shell);
    m_shell->workspaceLayout()->addWidget(m_sideBar);

    m_stack = new QStackedWidget(m_shell);
    m_stack->setStyleSheet(QStringLiteral("QStackedWidget { background: transparent; }"));
    m_shell->workspaceLayout()->addWidget(m_stack, 1);

    connect(m_sideBar, &Sidebar::pageRequested, this, &MainWindow::navigateTo);
}

void MainWindow::buildPages()
{
    auto addPage = [this](const QString &id, QWidget *page) {
        m_pageIndexes.insert(id, m_stack->addWidget(page));
    };

    m_dashboard = new DashboardPage;
    addPage(QStringLiteral("dash"), m_dashboard);
    m_material = new MaterialPage;
    addPage(QStringLiteral("material"), m_material);
    // 智能口播需要读取设置页的 API 地址与密钥；传入配置存储但不修改它。
    m_oral = new OralPage(m_configStore.get());
    addPage(QStringLiteral("oral"), m_oral);
    // 数字人口播按设计稿模拟生成过程；配置用于草稿输出目录。
    m_digital = new DigitalPage(m_configStore.get());
    addPage(QStringLiteral("digital"), m_digital);
    // 智能混剪需要读取设置页的 API 地址、密钥与全局成片设置。
    m_mixcut = new MixcutPage(m_configStore.get());
    addPage(QStringLiteral("mixcut"), m_mixcut);
    m_results = new ResultsPage;
    addPage(QStringLiteral("workspace"), m_results);
    m_pipeline = new PipelinePage;
    addPage(QStringLiteral("pipeline"), m_pipeline);
    m_prompt = new PromptPage;
    addPage(QStringLiteral("prompt"), m_prompt);
    m_tasks = new TasksPage;
    addPage(QStringLiteral("tasks"), m_tasks);
    m_settings = new SettingsPage(m_configStore.get());
    addPage(QStringLiteral("settings"), m_settings);
    m_spec = new SpecPage;
    addPage(QStringLiteral("spec"), m_spec);
}

void MainWindow::wireSignals()
{
    // 一键成片任务队列：进度/事件/草稿与结束信号按 taskId 路由。
    if (m_clipTasks) {
        connect(m_clipTasks.get(), &ClipTaskManager::tasksChanged, this,
                &MainWindow::scheduleTasksRefresh);
        connect(m_clipTasks.get(), &ClipTaskManager::taskEvent, this,
                [this](qint64 taskId, const PipelineUi::Event &event) {
                    if (m_pipeline && taskId == m_pipelineTaskId) {
                        m_pipeline->handleEvent(event);
                    }
                    // 设计稿的「可切到其他页面，完成后通知你」：ASR 完成时
                    // 如果用户不在过程页，补一条 Toast，任务仍在后台继续。
                    if (event.type == PipelineUi::EventType::AsrFinished && m_stack
                        && m_stack->currentWidget() != m_pipeline) {
                        showToast(
                            QStringLiteral("ASR 转写完成 · %1 句，已开始 AI 选片")
                                .arg(QLocale(QLocale::English).toString(event.count)));
                    }
                });
        connect(m_clipTasks.get(), &ClipTaskManager::taskFinished, this,
                [this](qint64 taskId, bool success, const QString &message) {
                    Q_UNUSED(taskId);
                    // 失败前可能已生成部分草稿，结果页与视频库入口统一刷新一次。
                    refreshResults();
                    refreshMaterialLibrary();
                    // 一键成片结束：无论成功失败都提示用户回来处理下一步。
                    NotificationSound::playIfEnabled(m_configStore.get());
                    if (success) {
                        showToast(message);
                    } else if (message.trimmed().contains(QStringLiteral("已取消"))) {
                        showToast(QStringLiteral("已取消一键成片任务"));
                    } else {
                        showToast(QStringLiteral("一键成片失败：%1").arg(message));
                    }
                });
    }

    // 草稿下载任务管理器：结果页、下载弹窗与底部状态栏共享同一份任务状态。
    m_downloads = new DraftDownloadManager(this);
    connect(m_downloads, &DraftDownloadManager::jobChanged, this,
            [this](const DraftDownloadJob &job) {
                if (m_results) {
                    m_results->setDownloadJob(job);
                }
                updateDraftStatusBar();
                if (m_downloadDialog && m_downloadDialogDraftId == job.draftRowId) {
                    m_downloadDialog->setJob(job);
                }
            });
    connect(m_downloads, &DraftDownloadManager::jobRemoved, this,
            [this](qint64 draftRowId) {
                if (m_results) {
                    m_results->removeDownloadJob(draftRowId);
                }
                updateDraftStatusBar();
                // 取消下载后关闭对应弹窗；其它弹窗打开时保持原样。
                if (m_downloadDialog && m_downloadDialogDraftId == draftRowId
                    && m_downloadDialog->isVisible() && m_modalOverlay) {
                    m_modalOverlay->closeModal();
                }
            });
    connect(m_downloads, &DraftDownloadManager::jobFinished, this,
            [this](const DraftDownloadJob &job) {
                if (m_results) {
                    m_results->setDownloadJob(job);
                }
                updateDraftStatusBar();
                // 批量任务由批量弹窗与汇总 Toast 统一收尾，不逐条定位目录。
                const bool inBatch = m_downloads && m_downloads->batchRunning()
                    && m_downloads->isBatchJob(job.draftRowId);
                if (!inBatch) {
                    NotificationSound::playIfEnabled(m_configStore.get());
                }
                if (job.status == DraftDownloadStatus::Done) {
                    if (inBatch) {
                        return;
                    }
                    // 下载路径已落库，刷新卡片徽标与视频库入口。
                    refreshResults();
                    refreshMaterialLibrary();
                    if (!job.localPath.isEmpty()) {
                        openDraftFolder(job.localPath);
                    }
                    const bool dialogOpen = m_downloadDialog
                        && m_downloadDialogDraftId == job.draftRowId
                        && m_downloadDialog->isVisible();
                    if (!dialogOpen) {
                        showToast(
                            QStringLiteral("「%1」草稿已导出，已打开剪映草稿文件夹")
                                .arg(job.title));
                    }
                } else if (!inBatch) {
                    const bool dialogOpen = m_downloadDialog
                        && m_downloadDialogDraftId == job.draftRowId
                        && m_downloadDialog->isVisible();
                    if (!dialogOpen) {
                        showToast(
                            QStringLiteral("草稿下载失败，可在结果卡片上重试"));
                    }
                }
            });
    connect(m_downloads, &DraftDownloadManager::toastRequested, this,
            &MainWindow::showToast);
    connect(m_downloads, &DraftDownloadManager::batchChanged, this,
            [this](const DraftBatchSnapshot &batch) {
                if (m_results) {
                    m_results->setDraftBatch(batch);
                }
                updateDraftStatusBar();
                if (m_batchDialog && m_batchDialog->isVisible()
                    && m_batchDialog->mode() == BatchExportDialog::Mode::Draft) {
                    m_batchDialog->setDraftBatch(batch);
                }
            });
    connect(m_downloads, &DraftDownloadManager::batchFinished, this,
            [this](const DraftBatchSnapshot &batch) {
                if (m_results) {
                    m_results->setDraftBatch(batch);
                }
                refreshResults();
                refreshMaterialLibrary();
                updateDraftStatusBar();
                NotificationSound::playIfEnabled(m_configStore.get());
                const bool dialogOpen = m_batchDialog && m_batchDialog->isVisible()
                    && m_batchDialog->mode() == BatchExportDialog::Mode::Draft;
                if (!dialogOpen) {
                    showToast(batch.failedCount > 0
                                  ? QStringLiteral("批量导出完成：%1 条成功，%2 条失败")
                                        .arg(batch.doneCount)
                                        .arg(batch.failedCount)
                                  : QStringLiteral("批量导出完成：%1 个草稿已写入剪映")
                                        .arg(batch.doneCount));
                }
            });
    connect(m_downloads, &DraftDownloadManager::batchCleared, this, [this] {
        if (m_results) {
            m_results->clearDraftBatch();
        }
        updateDraftStatusBar();
        if (m_batchDialog && m_batchDialog->isVisible()
            && m_batchDialog->mode() == BatchExportDialog::Mode::Draft && m_modalOverlay) {
            m_modalOverlay->closeModal();
        }
    });
    connect(m_shell->statusBar(), &StatusBar::draftDownloadRequested, this,
            &MainWindow::showDraftDownloadDialog);
    connect(m_shell->statusBar(), &StatusBar::draftBatchRequested, this,
            &MainWindow::showDraftBatchDialog);
    if (m_oral) {
        connect(m_oral, &OralPage::toastRequested, this, &MainWindow::showToast);
        connect(m_oral, &OralPage::navigateRequested, this, &MainWindow::navigateTo);
        connect(m_oral, &OralPage::draftDirectoryConfigureRequested, this,
                &MainWindow::showDraftDirectorySettings);
        connect(m_oral, &OralPage::previewRequested, this,
                [this](const QString &title, const QString &filePath, bool video) {
                    if (!m_modalOverlay) {
                        return;
                    }
                    if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
                        showToast(QStringLiteral("素材文件不存在，无法预览"));
                        return;
                    }
                    if (video) {
                        openVideoPreviewPath(title, filePath);
                        return;
                    }
                    m_modalOverlay->showModal(new ImagePreviewCard(title, filePath));
                });
        connect(m_oral, &OralPage::taskStatusChanged, this,
                [this](const QString &text, bool running) {
                    if (running) {
                        m_shell->statusBar()->setOralTaskStatus(text);
                    } else {
                        m_shell->statusBar()->clearOralTaskStatus();
                    }
                });
    }
    if (m_digital) {
        connect(m_digital, &DigitalPage::toastRequested, this,
                &MainWindow::showToast);
        connect(m_digital, &DigitalPage::navigateRequested, this,
                &MainWindow::navigateTo);
        connect(m_digital, &DigitalPage::draftDirectoryConfigureRequested, this,
                &MainWindow::showDraftDirectorySettings);
        connect(m_digital, &DigitalPage::previewRequested, this,
                [this](const QString &title, const QString &filePath,
                       bool video) {
                    if (!m_modalOverlay) {
                        return;
                    }
                    if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
                        showToast(QStringLiteral("素材文件不存在，无法预览"));
                        return;
                    }
                    if (video) {
                        openVideoPreviewPath(title, filePath);
                        return;
                    }
                    m_modalOverlay->showModal(new ImagePreviewCard(title, filePath));
                });
        connect(m_digital, &DigitalPage::taskStatusChanged, this,
                [this](const QString &text, bool running) {
                    if (running) {
                        m_shell->statusBar()->setDigitalTaskStatus(text);
                    } else {
                        m_shell->statusBar()->clearDigitalTaskStatus();
                    }
                });
    }
    if (m_mixcut) {
        connect(m_mixcut, &MixcutPage::toastRequested, this, &MainWindow::showToast);
        connect(m_mixcut, &MixcutPage::navigateRequested, this,
                &MainWindow::navigateTo);
        connect(m_mixcut, &MixcutPage::draftDirectoryConfigureRequested, this,
                &MainWindow::showDraftDirectorySettings);
        connect(m_mixcut, &MixcutPage::taskStatusChanged, this,
                [this](const QString &text, bool running) {
                    if (running) {
                        m_shell->statusBar()->setMixcutTaskStatus(text);
                    } else {
                        m_shell->statusBar()->clearMixcutTaskStatus();
                    }
                });
    }
    connect(m_shell->statusBar(), &StatusBar::oralTaskRequested, this, [this] {
        navigateTo(QStringLiteral("oral"));
    });
    connect(m_shell->statusBar(), &StatusBar::digitalTaskRequested, this, [this] {
        navigateTo(QStringLiteral("digital"));
    });
    connect(m_shell->statusBar(), &StatusBar::mixcutTaskRequested, this, [this] {
        navigateTo(QStringLiteral("mixcut"));
    });

    // 成片导出任务管理器：结果页、导出弹窗与状态栏共享同一份任务状态。
    m_videos = new VideoExportManager(this);
    connect(m_videos, &VideoExportManager::jobChanged, this,
            [this](const VideoExportJob &job) {
                if (m_results) {
                    m_results->setVideoJob(job);
                }
                updateDraftStatusBar();
                if (m_videoDialog && m_videoDialogDraftId == job.draftRowId) {
                    m_videoDialog->setJob(job);
                }
            });
    connect(m_videos, &VideoExportManager::jobRemoved, this,
            [this](qint64 draftRowId) {
                if (m_results) {
                    m_results->removeVideoJob(draftRowId);
                }
                updateDraftStatusBar();
                if (m_videoDialog && m_videoDialogDraftId == draftRowId
                    && m_videoDialog->isVisible() && m_modalOverlay) {
                    m_modalOverlay->closeModal();
                }
            });
    connect(m_videos, &VideoExportManager::jobFinished, this,
            [this](const VideoExportJob &job) {
                if (m_results) {
                    m_results->setVideoJob(job);
                }
                // 记录成片路径：重启后结果页仍能显示首帧并提供预览。
                if (job.status == VideoExportStatus::Done && !job.outputPath.isEmpty()
                    && m_repository && m_repository->isOpen()) {
                    QString markError;
                    if (!m_repository->markDraftExported(job.draftRowId,
                                                         job.outputPath, &markError)) {
                        qWarning() << "Failed to persist exported video path:"
                                   << markError;
                        Telemetry::reportRuntimeError(
                            QStringLiteral("persistence"),
                            QStringLiteral("保存成片导出路径失败"), markError,
                            QString::number(job.draftRowId),
                            QStringLiteral("mark_exported"));
                    }
                }
                updateDraftStatusBar();
                const bool inBatch = m_videos && m_videos->batchRunning()
                    && m_videos->isBatchJob(job.draftRowId);
                if (inBatch) {
                    return;
                }
                NotificationSound::playIfEnabled(m_configStore.get());
                const bool dialogOpen = m_videoDialog
                    && m_videoDialogDraftId == job.draftRowId
                    && m_videoDialog->isVisible();
                if (!dialogOpen) {
                    if (job.status == VideoExportStatus::Done) {
                        showToast(QStringLiteral("「%1」成片已导出到本地")
                                      .arg(job.title));
                    } else if (job.status == VideoExportStatus::Error) {
                        showToast(QStringLiteral("成片导出失败，可在结果卡片上重试"));
                    }
                }
            });
    connect(m_videos, &VideoExportManager::toastRequested, this,
            &MainWindow::showToast);
    connect(m_videos, &VideoExportManager::batchChanged, this,
            [this](const VideoBatchSnapshot &batch) {
                if (m_results) {
                    m_results->setVideoBatch(batch);
                }
                updateDraftStatusBar();
                if (m_batchDialog && m_batchDialog->isVisible()
                    && m_batchDialog->mode() == BatchExportDialog::Mode::Video) {
                    m_batchDialog->setVideoBatch(batch);
                }
            });
    connect(m_videos, &VideoExportManager::batchFinished, this,
            [this](const VideoBatchSnapshot &batch) {
                if (m_results) {
                    m_results->setVideoBatch(batch);
                }
                updateDraftStatusBar();
                NotificationSound::playIfEnabled(m_configStore.get());
                const bool dialogOpen = m_batchDialog && m_batchDialog->isVisible()
                    && m_batchDialog->mode() == BatchExportDialog::Mode::Video;
                if (!dialogOpen) {
                    showToast(batch.failedCount > 0
                                  ? QStringLiteral("批量导出完成：%1 条成功，%2 条失败")
                                        .arg(batch.doneCount)
                                        .arg(batch.failedCount)
                                  : QStringLiteral("批量导出完成：%1 条成片已保存到本地")
                                        .arg(batch.doneCount));
                }
            });
    connect(m_videos, &VideoExportManager::batchCleared, this, [this] {
        if (m_results) {
            m_results->clearVideoBatch();
        }
        updateDraftStatusBar();
        if (m_batchDialog && m_batchDialog->isVisible()
            && m_batchDialog->mode() == BatchExportDialog::Mode::Video && m_modalOverlay) {
            m_modalOverlay->closeModal();
        }
    });
    connect(m_shell->statusBar(), &StatusBar::videoExportRequested, this,
            [this](qint64 draftRowId) {
                if (draftRowId == StatusBar::kBatchIndicator) {
                    showVideoBatchDialog();
                } else {
                    showVideoExportDialog(draftRowId);
                }
            });

    connect(m_dashboard, &DashboardPage::navigateRequested, this,
            [this](const QString &pageId) {
                // 从首页进入结果页时展示全部草稿，不再沿用上次的源视频筛选。
                if (pageId == QStringLiteral("workspace")) {
                    m_resultsSourceId = -1;
                    m_resultsTaskId = -1;
                    refreshResults();
                }
                navigateTo(pageId);
            });
    connect(m_dashboard, &DashboardPage::addSourceRequested, this,
            [this] { openAddSource(QStringLiteral("link")); });
    connect(m_dashboard, &DashboardPage::openDraftDirRequested, this, [this] {
        const QString draftDir = resolveDraftDirectoryForExport();
        if (draftDir.isEmpty()) {
            return;
        }
        if (!QDir().mkpath(draftDir)) {
            showToast(QStringLiteral("无法创建剪映草稿目录：%1").arg(draftDir));
            return;
        }
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(draftDir))) {
            showToast(QStringLiteral("无法打开剪映草稿目录：%1").arg(draftDir));
        }
    });
    connect(m_dashboard, &DashboardPage::openSourceRequested, this,
            [this](qint64 sourceId) {
                if (!m_repository || !m_repository->isOpen()) {
                    showToast(QStringLiteral("本地数据库不可用，无法打开项目。"));
                    return;
                }
                QString error;
                const MediaSource source = m_repository->source(sourceId, &error);
                if (source.id < 0) {
                    showToast(error);
                    return;
                }
                if (source.draftCount > 0) {
                    openResultsForSource(sourceId);
                    return;
                }
                navigateTo(QStringLiteral("material"));
                showToast(source.isRecording()
                              ? (source.isOnlineDownload()
                                     ? QStringLiteral("下载完成后即可开始一键成片。")
                                     : QStringLiteral("录制完成后即可开始一键成片。"))
                              : QStringLiteral("「%1」还没有剪映草稿，可在视频库开始一键成片。")
                                    .arg(source.title));
            });

    connect(m_material, &MaterialPage::addSourceRequested, this,
            [this](const QString &tab) { openAddSource(tab); });
    connect(m_material, &MaterialPage::localVideosDropped, this,
            [this](const QStringList &paths) { importLocalVideos(paths); });
    connect(m_material, &MaterialPage::openResultsRequested, this,
            &MainWindow::openResultsForSource);
    connect(m_material, &MaterialPage::startPipelineRequested, this,
            [this](qint64 sourceId) { openStartPipeline(sourceId); });
    connect(m_material, &MaterialPage::openTaskRequested, this,
            [this](qint64 taskId) { openTask(taskId); });
    connect(m_material, &MaterialPage::previewVideoRequested, this,
            &MainWindow::openVideoPreview);
    connect(m_material, &MaterialPage::stopRecordingRequested, this, [this](qint64 sourceId) {
        if (!m_recording->stopRecording(sourceId)) {
            showToast(QStringLiteral("未找到正在进行的录制任务。"));
        }
    });
    connect(m_material, &MaterialPage::deleteSourceRequested, this,
            &MainWindow::deleteSource);
    connect(m_material, &MaterialPage::mergeRequested, this,
            &MainWindow::openMergeDialog);
    connect(m_material, &MaterialPage::mergeCancelRequested, this,
            [this](qint64 sourceId) {
                if (!m_merge || !m_merge->cancelMerge(sourceId)) {
                    showToast(QStringLiteral("未找到正在进行的合并任务。"));
                }
            });
    connect(m_material, &MaterialPage::mergeRetryRequested, this,
            &MainWindow::retryMerge);
    connect(m_material, &MaterialPage::showMergeSourcesRequested, this,
            &MainWindow::openMergeSourcesDialog);
    connect(m_material, &MaterialPage::toastRequested, this, &MainWindow::showToast);

    if (m_merge) {
        connect(m_merge.get(), &MergeService::mergeProgress, this,
                [this](qint64 sourceId, int percent) {
                    if (m_material) {
                        m_material->updateMergeProgress(sourceId, percent);
                    }
                });
        connect(m_merge.get(), &MergeService::mergeFinished, this,
                [this](qint64 sourceId, bool success, bool cancelled,
                       const QString &message) {
                    if (cancelled) {
                        refreshMaterialLibrary();
                        showToast(QStringLiteral("已取消合并，原素材已恢复。"));
                        return;
                    }
                    refreshMaterialLibrary();
                    if (success) {
                        QString title;
                        if (m_repository && m_repository->isOpen()) {
                            QString error;
                            const MediaSource source = m_repository->source(sourceId, &error);
                            title = source.title;
                        }
                        if (m_stack && m_material && m_stack->currentWidget() == m_material) {
                            m_material->revealSource(sourceId);
                        }
                        showToast(title.isEmpty()
                                      ? QStringLiteral("合并完成")
                                      : QStringLiteral("已合并为「%1」").arg(title));
                        refreshResults();
                        refreshTasks();
                        return;
                    }
                    QString detail = message;
                    if (detail.size() > 120) {
                        detail = detail.left(117) + QStringLiteral("…");
                    }
                    showToast(detail.isEmpty()
                                  ? QStringLiteral("合并失败")
                                  : QStringLiteral("合并失败：%1").arg(detail));
                });
    }

    connect(m_recording.get(), &RecordingService::sourceAdded, this,
            [this](qint64 sourceId, qint64 pendingId) {
                // 素材已落库：移除开始阶段的占位卡片，换成真实卡片。
                if (pendingId >= 0 && m_material) {
                    m_material->removePendingSource(pendingId);
                }
                refreshMaterialLibrary();
                // 素材真正开始录制/下载后定位到对应卡片；用户已切走时不再打扰。
                if (m_stack && m_material
                    && m_stack->currentWidget() == m_material) {
                    m_material->revealSource(sourceId);
                }
            });
    connect(m_recording.get(), &RecordingService::recordingProgress, this,
            [this](qint64 sourceId, qint64 durationMs) {
                m_material->updateRecordingProgress(sourceId, durationMs);
            });
    connect(m_recording.get(), &RecordingService::downloadProgress, this,
            [this](qint64 sourceId, qint64 receivedBytes, qint64 totalBytes) {
                m_material->updateDownloadProgress(sourceId, receivedBytes, totalBytes);
            });
    connect(m_recording.get(), &RecordingService::downloadStatus, this,
            [this](qint64 sourceId, const QString &text) {
                m_material->updateDownloadStatus(sourceId, text);
            });
    connect(m_recording.get(), &RecordingService::recordingFinished, this,
            [this](qint64, qint64 pendingId, bool success, const QString &message) {
                // 连接/解析失败时清掉对应的占位卡片。
                if (pendingId >= 0 && m_material) {
                    m_material->removePendingSource(pendingId);
                }
                refreshMaterialLibrary();
                QString toastText = message;
                if (toastText.isEmpty()) {
                    toastText = success ? QStringLiteral("处理完成")
                                        : QStringLiteral("处理失败");
                }
                if (toastText.size() > 120) {
                    toastText = toastText.left(117) + QStringLiteral("…");
                }

                const AppConfig config =
                    m_configStore ? m_configStore->config() : AppConfig();
                NotificationSound::playIfEnabled(m_configStore.get());
                if (config.general.systemNotifications) {
                    ensureTray();
                    if (m_tray) {
                        m_tray->show();
                        m_tray->showMessage(QStringLiteral("LiveMix Studio"), toastText,
                                            QSystemTrayIcon::Information, 4000);
                    }
                }
                showToast(toastText);
            });

    connect(m_results, &ResultsPage::backRequested, this, [this] {
        // 与侧栏「源视频库」入口保持一致：恢复离开前的视图并定位到当前源视频卡片。
        navigateTo(QStringLiteral("material"));
    });
    connect(m_results, &ResultsPage::restartRequested, this, [this] {
        openStartPipeline(m_resultsSourceId >= 0 ? m_resultsSourceId : m_lastSourceId);
    });
    connect(m_results, &ResultsPage::openDraftRequested, this,
            &MainWindow::requestDraftDownload);
    connect(m_results, &ResultsPage::videoExportRequested, this,
            &MainWindow::requestVideoExport);
    connect(m_results, &ResultsPage::videoPreviewRequested, this,
            &MainWindow::previewExportedVideo);
    connect(m_results, &ResultsPage::videoExportConfirmRequested, this,
            &MainWindow::confirmVideoExport);
    connect(m_results, &ResultsPage::openDraftBatchRequested, this,
            &MainWindow::showDraftBatchDialog);
    connect(m_results, &ResultsPage::openVideoBatchRequested, this,
            &MainWindow::showVideoBatchDialog);
    connect(m_results, &ResultsPage::srtExportRequested, this,
            &MainWindow::exportResultsSrt);
    connect(m_results, &ResultsPage::batchDraftRequested, this,
            &MainWindow::requestDraftBatch);
    connect(m_results, &ResultsPage::batchVideoRequested, this,
            &MainWindow::requestVideoBatch);
    connect(m_results, &ResultsPage::toastRequested, this, &MainWindow::showToast);

    connect(m_pipeline, &PipelinePage::toastRequested, this, &MainWindow::showToast);
    connect(m_pipeline, &PipelinePage::backgroundRequested, this, [this] {
        showToast(QStringLiteral("已转后台运行，完成后通知你"));
        navigateTo(QStringLiteral("dash"));
    });
    connect(m_pipeline, &PipelinePage::viewResultsRequested, this, [this] {
        // 过程页查看成片：只展示当前过程页对应任务生成的草稿。
        if (m_pipelineTaskId >= 0 && m_repository && m_repository->isOpen()) {
            const ClipTask task = m_repository->clipTask(m_pipelineTaskId);
            if (task.id >= 0) {
                m_resultsSourceId = task.sourceId;
                // 旧版本无任务归属时退回源视频维度。
                m_resultsTaskId =
                    task.optionsJson.trimmed().isEmpty() ? -1 : task.id;
            }
        }
        refreshResults();
        navigateTo(QStringLiteral("workspace"));
    });
    connect(m_pipeline, &PipelinePage::rerunRequested, this, [this] {
        if (m_lastSourceId < 0 || m_lastPromptText.trimmed().isEmpty()) {
            openStartPipeline(m_lastSourceId);
            return;
        }
        startClipPipeline(m_lastSourceId, m_lastPromptText, m_lastPromptLabel,
                          m_lastClipTarget, m_lastLlmModel);
    });
    connect(m_pipeline, &PipelinePage::startRunRequested, this,
            [this] { openStartPipeline(); });
    connect(m_pipeline, &PipelinePage::materialRequested, this,
            [this] { navigateTo(QStringLiteral("material")); });

    connect(m_prompt, &PromptPage::newPromptRequested, this,
            [this] { openPromptEditor(-1); });
    connect(m_prompt, &PromptPage::editPromptRequested, this, &MainWindow::openPromptEditor);
    connect(m_prompt, &PromptPage::viewPromptRequested, this, &MainWindow::openPromptViewer);
    connect(m_prompt, &PromptPage::deletePromptRequested, this, [this](int index) {
        if (index < 0 || index >= m_prompts.size()) {
            return;
        }
        const PromptEntry entry = m_prompts[index];
        if (entry.builtIn || entry.id < 0) {
            return;
        }
        if (!m_repository || !m_repository->isOpen()) {
            showToast(QStringLiteral("本地数据库不可用，无法删除提示词"));
            return;
        }
        QString error;
        if (!m_repository->removePrompt(entry.id, &error)) {
            Telemetry::reportRuntimeError(
                QStringLiteral("persistence"), QStringLiteral("删除提示词失败"), error,
                QString::number(entry.id), QStringLiteral("delete_prompt"));
            showToast(QStringLiteral("删除提示词失败：%1").arg(error));
            return;
        }
        refreshPrompts();
        showToast(QStringLiteral("已删除提示词 %1").arg(entry.name));
    });

    connect(m_tasks, &TasksPage::viewTaskRequested, this, &MainWindow::openTask);
    connect(m_tasks, &TasksPage::retryTaskRequested, this, &MainWindow::retryTask);
    connect(m_tasks, &TasksPage::cancelTaskRequested, this, &MainWindow::cancelTask);
    connect(m_tasks, &TasksPage::refreshRequested, this, &MainWindow::refreshTasks);
    connect(m_tasks, &TasksPage::toastRequested, this, &MainWindow::showToast);

    connect(m_settings, &SettingsPage::toastRequested, this, &MainWindow::showToast);
    connect(m_settings, &SettingsPage::settingsSaved, this, &MainWindow::applySettings);
}

void MainWindow::buildOverlays()
{
    m_modalOverlay = new ModalOverlay(m_shell);
    m_fullEditor = new FullscreenEditor(m_shell);
    m_toast = new Toast(m_shell);

    connect(m_modalOverlay, &ModalOverlay::closed, this, [this] {
        m_downloadDialog = nullptr;
        m_downloadDialogDraftId = -1;
    });
    connect(m_fullEditor, &FullscreenEditor::saveRequested, this, [this] {
        const QString name = m_fullEditor->promptName().trimmed();
        const QString content = m_fullEditor->promptContent();
        if (name.isEmpty()) {
            showToast(QStringLiteral("请填写提示词名称"));
            return;
        }
        if (content.trimmed().isEmpty()) {
            showToast(QStringLiteral("请填写提示词正文"));
            return;
        }
        if (!m_repository || !m_repository->isOpen()) {
            showToast(QStringLiteral("本地数据库不可用，无法保存提示词"));
            return;
        }

        QString error;
        const bool editing = m_editingPromptId >= 0;
        const bool saved = editing
            ? m_repository->updatePrompt(m_editingPromptId, name,
                                         m_fullEditor->promptNote(), content, &error)
            : m_repository->addPrompt(name, m_fullEditor->promptNote(), content,
                                      &error)
                >= 0;
        if (!saved) {
            Telemetry::reportRuntimeError(
                QStringLiteral("persistence"), QStringLiteral("保存提示词失败"), error,
                editing ? QString::number(m_editingPromptId) : QString(),
                editing ? QStringLiteral("update_prompt")
                        : QStringLiteral("add_prompt"));
            showToast(QStringLiteral("保存提示词失败：%1").arg(error));
            return;
        }
        refreshPrompts();
        showToast(editing ? QStringLiteral("提示词已更新")
                          : QStringLiteral("提示词已保存"));
        m_fullEditor->closeEditor();
    });
}

void MainWindow::navigateTo(const QString &pageId)
{
    if (pageId == QLatin1String("material") && m_stack && m_material) {
        if (m_stack->currentWidget() == m_material) {
            // 已停留在源视频库时再次点侧栏入口：回到顶部并取消待执行的定位。
            m_material->resetView();
            return;
        }
        const bool fromResults = m_results && m_stack->currentWidget() == m_results;
        const qint64 focusSourceId =
            fromResults && m_resultsSourceId >= 0 ? m_resultsSourceId : -1;
        // 视频库按离开前的锚点卡片恢复浏览位置；从成片结果页返回时（无论点
        // 「返回视频库」还是侧栏「源视频库」）再定位并高亮当前源视频卡片。
        navigateToPage(QStringLiteral("material"), true);
        if (focusSourceId >= 0) {
            m_material->revealSource(focusSourceId);
        }
        return;
    }
    navigateToPage(pageId, false);
}

void MainWindow::navigateToPage(const QString &pageId, bool preserveScroll)
{
    if (!m_pageIndexes.contains(pageId)) {
        return;
    }
    const int index = m_pageIndexes.value(pageId);
    m_stack->setCurrentIndex(index);
    if (!preserveScroll) {
        if (auto *page = qobject_cast<Page *>(m_stack->widget(index))) {
            page->scrollToTop();
        }
    }
    if (pageId == QLatin1String("tasks")) {
        refreshTasks();
    } else if (pageId == QLatin1String("material")) {
        // 草稿数量会随成片任务变化，进入视频库时重新读取以更新卡片入口。
        // 保留浏览位置时按锚点卡片恢复；需要重置时回到顶部。
        refreshMaterialLibrary(preserveScroll);
    }

    static const QSet<QString> primaryPages = {
        QStringLiteral("dash"), QStringLiteral("material"), QStringLiteral("prompt"),
        QStringLiteral("tasks"), QStringLiteral("oral"),
        QStringLiteral("digital"), QStringLiteral("mixcut"),
        QStringLiteral("settings"), QStringLiteral("spec"),
    };
    m_sideBar->setActivePage(primaryPages.contains(pageId) ? pageId : QString());

    // macOS 用品牌后的短后缀；Windows 用「文档名 - LiveMix Studio」。
    QString documentName;
    QString projectLabel;
    if (pageId == QLatin1String("workspace")) {
        // 标题栏展示当前结果页对应的源视频，避免沿用界面演示时的固定项目名。
        QString projectName;
        if (m_resultsSourceId >= 0 && m_repository && m_repository->isOpen()) {
            QString error;
            projectName = m_repository->source(m_resultsSourceId, &error).title.trimmed();
        }
        if (projectName.isEmpty()) {
            documentName = QStringLiteral("全部剪映草稿");
            projectLabel = QStringLiteral("· 全部剪映草稿");
        } else {
            documentName = projectName;
            const QString elided =
                QFontMetrics(Theme::font(12)).elidedText(projectName, Qt::ElideRight, 320);
            projectLabel = QStringLiteral("· %1").arg(elided);
        }
    } else if (pageId == QLatin1String("material")) {
        documentName = QStringLiteral("源视频库");
        projectLabel = QStringLiteral("· 源视频库");
    } else if (pageId == QLatin1String("oral")) {
        documentName = QStringLiteral("智能口播");
        projectLabel = QStringLiteral("· 智能口播");
    } else if (pageId == QLatin1String("digital")) {
        documentName = QStringLiteral("数字人口播");
        projectLabel = QStringLiteral("· 数字人口播");
    } else if (pageId == QLatin1String("mixcut")) {
        documentName = QStringLiteral("智能混剪");
        projectLabel = QStringLiteral("· 智能混剪");
    } else if (pageId == QLatin1String("pipeline")) {
        documentName = QStringLiteral("一键成片");
        projectLabel = QStringLiteral("· 一键成片");
    } else if (pageId == QLatin1String("prompt")) {
        documentName = QStringLiteral("提示词管理");
    } else if (pageId == QLatin1String("tasks")) {
        documentName = QStringLiteral("任务中心");
        projectLabel = QStringLiteral("· 任务中心");
    } else if (pageId == QLatin1String("settings")) {
        documentName = QStringLiteral("设置");
        projectLabel = QStringLiteral("· 设置");
    } else if (pageId == QLatin1String("spec")) {
        documentName = QStringLiteral("设计说明");
        projectLabel = QStringLiteral("· 设计说明");
    } else {
        documentName = QStringLiteral("工作台");
    }
    m_shell->titleBar()->setDocumentTitle(documentName, projectLabel);
    if (Theme::isWindowsWindowStyle()) {
        setWindowTitle(QStringLiteral("%1 - LiveMix Studio").arg(documentName));
    } else {
        setWindowTitle(QStringLiteral("LiveMix Studio · 直播切片工作台"));
    }
}

void MainWindow::showPageForPreview(const QString &pageId)
{
    navigateTo(pageId);
}

void MainWindow::setPreviewLocalFile(const QString &path)
{
    m_previewLocalFile = path;
}

void MainWindow::showModalForPreview(const QString &modalId)
{
    if (modalId == QLatin1String("add")) {
        openAddSource(QStringLiteral("link"));
    } else if (modalId == QLatin1String("add-local")) {
        openAddSource(QStringLiteral("local"), m_previewLocalFile);
    } else if (modalId == QLatin1String("start")) {
        openStartPipeline();
    } else if (modalId == QLatin1String("prompt")) {
        openPromptEditor(-1);
    } else if (modalId == QLatin1String("viewer")) {
        openPromptViewer(1);
    } else if (modalId.startsWith(QLatin1String("download"))) {
        showDraftDownloadPreview(modalId);
    } else if (modalId.startsWith(QLatin1String("export-video"))) {
        showVideoExportPreview(modalId);
    } else if (modalId.startsWith(QLatin1String("batch-draft"))
               || modalId.startsWith(QLatin1String("batch-video"))) {
        showBatchExportPreview(modalId);
    } else if (modalId == QLatin1String("export-confirm")) {
        // 开发预览：模拟点击未导出成片的封面，展示导出确认弹窗。
        if (m_repository && m_repository->isOpen()) {
            const QVector<ClipDraft> drafts = m_repository->clipDrafts(-1);
            for (const ClipDraft &draft : drafts) {
                if (draft.exportedPath.isEmpty()
                    || !QFileInfo::exists(draft.exportedPath)) {
                    confirmVideoExport(draft.id);
                    return;
                }
            }
        }
    } else if (modalId == QLatin1String("export-preview")) {
        // 开发预览：打开第一条已导出成片的封面视频预览。
        if (m_repository && m_repository->isOpen()) {
            const QVector<ClipDraft> drafts = m_repository->clipDrafts(-1);
            for (const ClipDraft &draft : drafts) {
                if (!draft.exportedPath.isEmpty()
                    && QFileInfo::exists(draft.exportedPath)) {
                    previewExportedVideo(draft.id);
                    return;
                }
            }
        }
    }
}

void MainWindow::showFullscreenForPreview(bool readOnly)
{
    const QVector<PromptEntry> prompts =
        m_prompts.isEmpty() ? PromptCatalog::builtIns() : m_prompts;
    if (!prompts.isEmpty()) {
        const PromptEntry &entry = prompts.at(prompts.size() > 1 ? 1 : 0);
        openFullscreenPrompt(entry.name, entry.note, entry.content, readOnly);
    }
}

void MainWindow::showPipelineStepForPreview(int step)
{
    navigateTo(QStringLiteral("pipeline"));
    m_pipeline->showStep(step);
}

void MainWindow::openAddSource(const QString &initialTab, const QString &localFilePath)
{
    auto *card = new ModalCard(QStringLiteral("添加源视频"), 540);

    auto *tabs = new SegmentTabs({QStringLiteral("线上链接"), QStringLiteral("本地文件")},
                                 SegmentTabs::SoftTabs, card);
    // 用普通容器切换可见性，而不是 QStackedWidget：堆叠控件会按所有页面的
    // sizeHint 取最大值，隐藏页里的自动换行提示在窄宽度下会被算成极高，
    // 导致本地文件页被撑出大片空白。
    auto *pages = new QWidget(card);
    auto *pagesLayout = new QVBoxLayout(pages);
    pagesLayout->setContentsMargins(0, 0, 0, 0);
    pagesLayout->setSpacing(0);

    auto *linkPane = new QWidget(pages);
    auto *linkLayout = new QVBoxLayout(linkPane);
    linkLayout->setContentsMargins(0, 0, 0, 0);
    linkLayout->setSpacing(16);
    auto *urlInput = new InputField(linkPane);
    urlInput->setPlaceholder(
        QStringLiteral("粘贴 m3u8 / mp4 链接，或抖音 / 视频号 / 快手 / B站直播间链接"));
    auto *urlField = new FormField(
        QStringLiteral("视频地址"), urlInput,
        QStringLiteral("mp4 直链直接下载原文件；m3u8 / 直播流会录制为本地 HLS；"
                       "抖音直播间支持 https://live.douyin.com/<房间号> 或直接输入房间号；"
                       "视频号支持 channels.weixin.qq.com 的直播分享链接；"
                       "快手直播间支持 https://live.kuaishou.com/u/<账号> 或 v.kuaishou.com 分享链接；"
                       "B站直播间支持 https://live.bilibili.com/<房间号> 或 b23.tv 分享短链。"),
        true, linkPane);
    linkLayout->addWidget(urlField);
    auto *nameInput = new InputField(linkPane);
    nameInput->setPlaceholder(QStringLiteral("不填则自动取流标题"));
    auto *nameField = new FormField(QStringLiteral("名称（选填）"), nameInput, QString(), false,
                                    linkPane);
    linkLayout->addWidget(nameField);
    linkLayout->addStretch(1);
    pagesLayout->addWidget(linkPane);

    auto *localPane = new QWidget(pages);
    auto *localLayout = new QVBoxLayout(localPane);
    localLayout->setContentsMargins(0, 0, 0, 0);
    localLayout->setSpacing(16);
    auto *dropZone = new DropZone(localPane);
    dropZone->setRejectHandler([this](const QString &message) { showToast(message); });
    localLayout->addWidget(dropZone);

    // 选中文件后展示视频缩略图与时长/分辨率/体积，让用户确认当前选择。
    auto *preview = new LocalVideoPreview(localPane);
    preview->setVisible(false);
    localLayout->addWidget(preview);
    dropZone->setFilesSelectedHandler([this, preview](const QStringList &paths) {
        preview->setFiles(paths);
        preview->setVisible(!paths.isEmpty());
        // 弹窗已经显示时，预览出现后需要重新计算高度并居中，避免内容重叠。
        if (m_modalOverlay) {
            m_modalOverlay->relayout();
        }
    });

    auto *noteInput = new InputField(localPane);
    noteInput->setPlaceholder(QStringLiteral("选填，便于后续搜索识别"));
    auto *noteField = new FormField(QStringLiteral("备注"), noteInput, QString(), false,
                                    localPane);
    localLayout->addWidget(noteField);
    localLayout->addStretch(1);
    pagesLayout->addWidget(localPane);

    auto showTab = [this, linkPane, localPane](int index) {
        linkPane->setVisible(index == 0);
        localPane->setVisible(index != 0);
        // 与设计稿一致：弹窗高度跟随当前页内容，切页后重新居中。
        if (m_modalOverlay && m_modalOverlay->isOpen()) {
            m_modalOverlay->relayout();
            // 刚显示的页面要先按真实宽度重排换行提示，布局稳定后再校正一次高度。
            QTimer::singleShot(0, this, [this] {
                if (m_modalOverlay && m_modalOverlay->isOpen()) {
                    m_modalOverlay->relayout();
                }
            });
        }
    };
    connect(tabs, &SegmentTabs::currentChanged, this,
            [showTab](int index) { showTab(index); });
    if (initialTab == QLatin1String("local")) {
        tabs->setCurrentIndex(1);
    }
    showTab(initialTab == QLatin1String("local") ? 1 : 0);

    card->contentLayout()->setSpacing(14);
    card->contentLayout()->addWidget(tabs, 0, Qt::AlignLeft);
    card->contentLayout()->addWidget(pages);

    auto *cancel = new Button(QStringLiteral("取消"), Button::Default, card);
    auto *add = new Button(QStringLiteral("添加"), Button::Primary, card);
    connect(cancel, &QAbstractButton::clicked, this, [this] { m_modalOverlay->closeModal(); });
    connect(add, &QAbstractButton::clicked, this,
            [this, tabs, urlInput, nameInput, dropZone, noteInput] {
                if (tabs->currentIndex() == 0) {
                    const QString input = urlInput->text().trimmed();
                    if (input.isEmpty()) {
                        showToast(QStringLiteral("请输入视频地址"));
                        return;
                    }
                    QString url;
                    if (!normalizeStreamUrl(input, &url)) {
                        showToast(QStringLiteral(
                            "仅支持 http / https / rtmp / rtsp 视频地址，"
                            "或抖音 / 视频号 / 快手 / B站直播间链接"));
                        return;
                    }
                    if (startOnlineRecording(url, nameInput->text().trimmed())) {
                        m_modalOverlay->closeModal();
                    }
                } else {
                    const QStringList paths = dropZone->filePaths();
                    if (paths.isEmpty()) {
                        showToast(QStringLiteral("请选择本地视频文件"));
                        return;
                    }
                    const QString note = noteInput->text().trimmed();
                    if (paths.size() == 1) {
                        if (importLocalVideo(paths.first(), note)) {
                            m_modalOverlay->closeModal();
                        }
                        return;
                    }
                    m_modalOverlay->closeModal();
                    importLocalVideos(paths, note);
                }
            });
    card->addFooterButton(cancel);
    card->addFooterButton(add);

    m_modalOverlay->showModal(card);

    if (!localFilePath.isEmpty() && QFileInfo::exists(localFilePath)) {
        // 开发预览：等弹窗完成布局后再选中文件，同时验证动态展开逻辑。
        QTimer::singleShot(250, dropZone, [dropZone, localFilePath] {
            dropZone->setFilePath(localFilePath);
        });
    }
}

bool MainWindow::startOnlineRecording(const QString &uri, const QString &title)
{
    if (!m_recording) {
        showToast(QStringLiteral("录制服务不可用。"));
        return false;
    }
    const RecordingService::StartResult result = m_recording->startOnlineRecording(uri, title);
    if (result.duplicate) {
        // 同地址任务已在进行中：不重复录制，保留弹窗让用户修改或取消。
        showToast(result.error);
        return false;
    }
    if (!result.ok) {
        const QUrl parsed(uri);
        const QString safeUri = parsed.isValid()
            ? parsed.adjusted(QUrl::RemoveQuery | QUrl::RemoveUserInfo).toString()
            : uri.left(200);
        Telemetry::reportRuntimeError(
            QStringLiteral("recording"), result.error,
            QStringLiteral("uri=%1; title=%2").arg(safeUri, title), QString(),
            QStringLiteral("start"));
        showToast(QStringLiteral("无法开始录制：%1").arg(result.error));
        return false;
    }
    // 确定后切回视频库并定位到新素材，方便用户查看录制状态。
    navigateTo(QStringLiteral("material"));
    if (result.sourceId >= 0) {
        m_material->revealSource(result.sourceId);
    } else if (result.pendingId >= 0) {
        // 链接探测/直播间解析要等后台完成才落库；先显示占位卡片给出即时反馈，
        // sourceAdded / recordingFinished 再替换或移除它。
        m_material->addPendingSource(
            result.pendingId, RecordingService::deriveTitle(uri, title));
    }
    showToast(QStringLiteral("已开始获取视频，完成后保存到本地。"));
    return true;
}

bool MainWindow::importLocalVideo(const QString &filePath, const QString &note)
{
    const MediaUtils::LocalVideoCheck check = MediaUtils::checkLocalVideoFile(filePath);
    if (check == MediaUtils::LocalVideoCheck::Unsupported) {
        const QString message =
            QStringLiteral("仅支持视频文件：%1").arg(MediaUtils::videoFormatHint());
        Telemetry::reportRuntimeError(
            QStringLiteral("import"), QStringLiteral("导入本地视频失败：格式不支持"),
            QStringLiteral("path=%1; %2").arg(filePath, message), QString(),
            QStringLiteral("import_local"));
        showToast(message);
        return false;
    }
    if (check == MediaUtils::LocalVideoCheck::TooLarge) {
        Telemetry::reportRuntimeError(
            QStringLiteral("import"), QStringLiteral("导入本地视频失败：文件过大"),
            QStringLiteral("path=%1; size=%2").arg(filePath).arg(QFileInfo(filePath).size()),
            QString(), QStringLiteral("import_local"));
        showToast(QStringLiteral("单个本地视频不能超过 10 GB。"));
        return false;
    }
    if (!m_repository || !m_repository->isOpen()) {
        Telemetry::reportRuntimeError(
            QStringLiteral("import"), QStringLiteral("本地数据库不可用，无法导入视频"),
            QStringLiteral("path=%1").arg(filePath), QString(),
            QStringLiteral("import_local"));
        showToast(QStringLiteral("本地数据库不可用，无法导入视频。"));
        return false;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const ProbeInfo probe = MediaProbe::probe(filePath);
    QApplication::restoreOverrideCursor();

    if (!probe.ok) {
        Telemetry::reportRuntimeError(
            QStringLiteral("import"), QStringLiteral("导入本地视频失败：无法读取视频信息"),
            QStringLiteral("path=%1; error=%2").arg(filePath, probe.error), QString(),
            QStringLiteral("probe"));
        showToast(QStringLiteral("导入失败：%1").arg(probe.error));
        return false;
    }

    const QString title = QFileInfo(filePath).fileName();
    QString error;
    const qint64 sourceId =
        m_repository->importLocalSource(title, filePath, note, probe, &error);
    if (sourceId < 0) {
        Telemetry::reportRuntimeError(
            QStringLiteral("import"), QStringLiteral("导入本地视频失败：写入素材库失败"),
            QStringLiteral("path=%1; error=%2").arg(filePath, error), QString(),
            QStringLiteral("import_local"));
        showToast(QStringLiteral("导入失败：%1").arg(error));
        return false;
    }
    refreshMaterialLibrary();
    showToast(QStringLiteral("已导入 %1").arg(title));
    return true;
}

void MainWindow::importLocalVideos(const QStringList &filePaths, const QString &note)
{
    if (filePaths.isEmpty()) {
        return;
    }
    if (m_localImportQueue) {
        showToast(QStringLiteral("正在导入视频，请稍候…"));
        return;
    }
    if (!m_repository || !m_repository->isOpen()) {
        Telemetry::reportRuntimeError(
            QStringLiteral("import"), QStringLiteral("本地数据库不可用，无法导入视频"),
            QStringLiteral("count=%1").arg(filePaths.size()), QString(),
            QStringLiteral("import_local"));
        showToast(QStringLiteral("本地数据库不可用，无法导入视频。"));
        return;
    }
    // 从首页等页面拖入/多选导入时切到视频库，便于看到进度与新卡片。
    if (m_stack && m_material && m_stack->currentWidget() != m_material) {
        navigateTo(QStringLiteral("material"));
    }

    auto *queue = new LocalVideoImportQueue(
        m_repository.get(), filePaths, note,
        [this](int finished, int total) {
            if (m_material) {
                m_material->setImportProgress(finished, total);
            }
        },
        [this](const LocalVideoImportQueue::Summary &summary) {
            m_localImportQueue = nullptr;
            if (m_material) {
                m_material->setImportProgress(0, 0);
            }
            if (summary.imported > 0) {
                refreshMaterialLibrary(true);
            }
            const QString message = localImportSummaryMessage(summary);
            if (!message.isEmpty()) {
                showToast(message);
            }
        },
        this);
    m_localImportQueue = queue;
    queue->start();
}

void MainWindow::refreshMaterialLibrary(bool preserveScroll)
{
    if (!m_material || !m_repository || !m_repository->isOpen()) {
        return;
    }
    QString error;
    const QVector<MediaSource> sources = m_repository->sources(&error);
    if (!error.isEmpty()) {
        Telemetry::reportRuntimeError(QStringLiteral("persistence"),
                                      QStringLiteral("读取素材库失败"), error,
                                      QString(), QStringLiteral("refresh_materials"));
        showToast(error);
    }
    QString taskError;
    const QVector<ClipTask> tasks = m_repository->clipTasks(&taskError);
    if (!taskError.isEmpty()) {
        qWarning() << "Failed to load active clip tasks for material page:" << taskError;
    } else {
        m_material->setActiveTasks(activeTasksBySource(tasks));
    }
    m_material->setSources(sources, preserveScroll);
    if (m_sideBar) {
        m_sideBar->setBadge(QStringLiteral("material"),
                            sources.isEmpty() ? QString()
                                              : QString::number(sources.size()));
    }
    scheduleDashboardRefresh();
}

void MainWindow::openResultsForSource(qint64 sourceId)
{
    m_resultsSourceId = sourceId;
    m_resultsTaskId = -1;
    if (sourceId >= 0) {
        m_lastSourceId = sourceId;
    }
    refreshResults();
    navigateTo(QStringLiteral("workspace"));
}

void MainWindow::refreshResults()
{
    if (!m_results || !m_repository || !m_repository->isOpen()) {
        return;
    }
    QString error;
    const QVector<ClipDraft> drafts =
        m_resultsTaskId >= 0
            ? m_repository->clipDraftsForTask(m_resultsTaskId, &error)
            : m_repository->clipDrafts(m_resultsSourceId, &error);
    if (!error.isEmpty()) {
        qWarning() << "Failed to load clip drafts:" << error;
        Telemetry::reportRuntimeError(QStringLiteral("persistence"),
                                      QStringLiteral("读取成片草稿失败"), error,
                                      QString::number(m_resultsSourceId),
                                      QStringLiteral("refresh_drafts"));
    }
    // SRT 字幕导出针对单个源视频的直播全文：从视频库进入结果页时直接用该视频；
    // 从首页进入（展示全部草稿）时，只有全部草稿属于同一视频才可导出。
    qint64 srtSourceId = -1;
    if (m_resultsSourceId >= 0) {
        srtSourceId = m_resultsSourceId;
    } else if (!drafts.isEmpty()) {
        const qint64 sharedSourceId = drafts.first().sourceId;
        bool shared = sharedSourceId >= 0;
        for (const ClipDraft &draft : drafts) {
            if (draft.sourceId != sharedSourceId) {
                shared = false;
                break;
            }
        }
        if (shared) {
            srtSourceId = sharedSourceId;
        }
    }
    m_resultsSrtSourceId = srtSourceId;

    bool srtAvailable = false;
    QString srtUnavailableReason;
    if (srtSourceId < 0) {
        srtUnavailableReason =
            drafts.isEmpty()
                ? QStringLiteral("暂无可导出的直播全文转写")
                : QStringLiteral(
                      "当前展示多个视频的草稿，请从视频库进入单个视频的结果页后导出 SRT 字幕");
    } else {
        bool found = false;
        QString srtError;
        if (!m_repository->hasAsrResult(srtSourceId, &found, &srtError)) {
            qWarning() << "Failed to check ASR transcript:" << srtError;
            srtUnavailableReason = QStringLiteral("读取直播全文转写失败，无法导出 SRT 字幕");
        } else if (!found) {
            srtUnavailableReason =
                QStringLiteral("该视频暂无直播全文转写，请先完成一次一键成片");
        } else {
            srtAvailable = true;
        }
    }
    m_results->setSrtExportState(srtAvailable, srtUnavailableReason);
    m_results->setDrafts(drafts);
    scheduleDashboardRefresh();
}

void MainWindow::exportResultsSrt()
{
    if (!m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法导出 SRT 字幕。"));
        return;
    }
    const qint64 sourceId = m_resultsSrtSourceId;
    if (sourceId < 0) {
        showToast(QStringLiteral("请从视频库进入单个视频的结果页后再导出 SRT 字幕。"));
        return;
    }

    QString error;
    const MediaSource source = m_repository->source(sourceId, &error);
    if (source.id < 0) {
        showToast(error.isEmpty() ? QStringLiteral("未找到对应的源视频。") : error);
        return;
    }

    AsrTranscript transcript;
    bool found = false;
    error.clear();
    if (!m_repository->loadAsrResult(sourceId, &transcript, &found, &error)) {
        showToast(error);
        return;
    }
    if (!found) {
        showToast(QStringLiteral("该视频暂无直播全文转写，请先完成一次一键成片。"));
        return;
    }
    const QString srtText = SrtExport::buildFullTranscript(transcript);
    if (srtText.isEmpty()) {
        showToast(QStringLiteral("转写内容为空，无法导出 SRT 字幕。"));
        return;
    }

    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    QString startDir = config.storage.exportDir.trimmed();
    if (!startDir.isEmpty() && !QDir(startDir).exists()) {
        QDir().mkpath(startDir);
    }
    if (startDir.isEmpty() || !QDir(startDir).exists()) {
        startDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        if (startDir.isEmpty()) {
            startDir = QDir::homePath();
        }
    }
    QString baseName = source.title.trimmed().isEmpty()
        ? QStringLiteral("直播全文")
        : MediaUtils::sanitizeFileComponent(source.title, 48);
    const QString defaultPath =
        QDir(startDir).filePath(baseName + QStringLiteral(".srt"));
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出 SRT 字幕"), defaultPath,
        QStringLiteral("SRT 字幕文件 (*.srt)"));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QStringLiteral(".srt"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".srt");
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        showToast(QStringLiteral("导出 SRT 字幕失败：%1").arg(file.errorString()));
        return;
    }
    file.write(srtText.toUtf8());
    if (!file.commit()) {
        showToast(QStringLiteral("导出 SRT 字幕失败：%1").arg(file.errorString()));
        return;
    }
    showToast(QStringLiteral("SRT 字幕已导出：%1").arg(QFileInfo(path).fileName()));
}

void MainWindow::refreshTasks()
{
    if (!m_tasks || !m_repository || !m_repository->isOpen()) {
        return;
    }
    QString error;
    const QVector<ClipTask> tasks = m_repository->clipTasks(&error);
    if (!error.isEmpty()) {
        qWarning() << "Failed to load clip tasks:" << error;
        Telemetry::reportRuntimeError(QStringLiteral("persistence"),
                                      QStringLiteral("读取任务列表失败"), error,
                                      QString(), QStringLiteral("refresh_tasks"));
    }
    m_tasks->setTasks(tasks);
    if (error.isEmpty() && m_material) {
        // 任务进度/排队位次变化时原地刷新源视频卡片状态，不重建卡片。
        m_material->setActiveTasks(activeTasksBySource(tasks));
    }

    int active = 0;
    for (const ClipTask &task : tasks) {
        if (task.status == ClipTaskStatus::Running
            || task.status == ClipTaskStatus::Queued) {
            ++active;
        }
    }
    if (m_sideBar) {
        m_sideBar->setBadge(QStringLiteral("tasks"),
                            active > 0 ? QString::number(active) : QString());
    }
    if (m_shell) {
        m_shell->statusBar()->setQueueCount(active);
    }
    scheduleDashboardRefresh();
}

void MainWindow::scheduleTasksRefresh()
{
    if (!m_tasks || m_tasksRefreshPending) {
        return;
    }
    m_tasksRefreshPending = true;
    // 进度、草稿数、排队变化可能连续触发，合并到下一轮事件循环刷新一次列表。
    QTimer::singleShot(0, this, [this] {
        m_tasksRefreshPending = false;
        refreshTasks();
    });
}

void MainWindow::scheduleDashboardRefresh()
{
    if (!m_dashboard || m_dashboardRefreshPending) {
        return;
    }
    m_dashboardRefreshPending = true;
    // 一次操作可能连续触发素材、草稿、任务三处刷新，合并到下一轮事件循环只读一次库。
    QTimer::singleShot(0, this, [this] {
        m_dashboardRefreshPending = false;
        refreshDashboard();
    });
}

void MainWindow::refreshDashboard()
{
    if (!m_dashboard) {
        return;
    }
    if (!m_repository || !m_repository->isOpen()) {
        m_dashboard->setData({}, {}, {},
                             m_databaseError.isEmpty()
                                 ? QStringLiteral("本地数据库尚未打开。")
                                 : m_databaseError);
        if (m_shell) {
            m_shell->statusBar()->setDraftCount(-1);
        }
        return;
    }

    QString error;
    const QVector<MediaSource> sources = m_repository->sources(&error);
    if (!error.isEmpty()) {
        qWarning() << "Failed to load dashboard sources:" << error;
        Telemetry::reportRuntimeError(QStringLiteral("persistence"),
                                      QStringLiteral("读取首页素材失败"), error,
                                      QString(), QStringLiteral("refresh_dashboard"));
    }
    error.clear();
    const QVector<ClipDraft> drafts = m_repository->clipDrafts(-1, &error);
    if (!error.isEmpty()) {
        qWarning() << "Failed to load dashboard drafts:" << error;
        Telemetry::reportRuntimeError(QStringLiteral("persistence"),
                                      QStringLiteral("读取首页草稿失败"), error,
                                      QString(), QStringLiteral("refresh_dashboard"));
    }
    error.clear();
    const QVector<ClipTask> tasks = m_repository->clipTasks(&error);
    if (!error.isEmpty()) {
        qWarning() << "Failed to load dashboard tasks:" << error;
        Telemetry::reportRuntimeError(QStringLiteral("persistence"),
                                      QStringLiteral("读取首页任务失败"), error,
                                      QString(), QStringLiteral("refresh_dashboard"));
    }
    if (m_shell) {
        m_shell->statusBar()->setDraftCount(drafts.size());
    }
    m_dashboard->setData(sources, drafts, tasks);
}

void MainWindow::openTask(qint64 taskId)
{
    if (!m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法打开任务。"));
        return;
    }
    QString error;
    const ClipTask task = m_repository->clipTask(taskId, &error);
    if (task.id < 0) {
        Telemetry::reportRuntimeError(QStringLiteral("persistence"),
                                      QStringLiteral("读取任务失败"), error,
                                      QString::number(taskId),
                                      QStringLiteral("open_task"));
        showToast(error);
        return;
    }

    if (task.status == ClipTaskStatus::Running) {
        m_pipelineTaskId = taskId;
        navigateTo(QStringLiteral("pipeline"));
        if (!m_pipeline) {
            return;
        }
        // 当前会话仍在运行的任务：回放已缓存的过程事件，恢复到完整过程页。
        if (m_clipTasks && m_clipTasks->hasRunningTask(taskId)) {
            const QVector<PipelineUi::Event> events =
                m_clipTasks->cachedEvents(taskId);
            if (!events.isEmpty()) {
                m_pipeline->resetRun();
                for (const PipelineUi::Event &event : events) {
                    m_pipeline->handleEvent(event);
                }
                return;
            }
        }
        const qint64 elapsedMs =
            qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - task.createdAtMs);
        m_pipeline->showTaskSummary(task.title, task.step, task.message,
                                    task.progress, elapsedMs);
    } else if (task.status == ClipTaskStatus::Queued) {
        navigateTo(QStringLiteral("tasks"));
        const int position =
            m_clipTasks ? m_clipTasks->queuedPosition(taskId) : -1;
        showToast(position >= 0
                      ? QStringLiteral("任务排队中，当前排在第 %1 位").arg(position + 1)
                      : QStringLiteral("任务排队中，等待前面的任务完成"));
    } else if (task.status == ClipTaskStatus::Completed) {
        m_resultsSourceId = task.sourceId;
        // 旧版本任务没有参数快照，也没有 task_id 草稿归属，退回按源视频展示。
        m_resultsTaskId = task.optionsJson.trimmed().isEmpty() ? -1 : task.id;
        m_lastSourceId = task.sourceId;
        refreshResults();
        navigateTo(QStringLiteral("workspace"));
    } else {
        showToast(task.message.isEmpty() ? QStringLiteral("任务执行失败。") : task.message);
    }
}

ClipTask MainWindow::activeTaskForSource(qint64 sourceId) const
{
    if (!m_repository || !m_repository->isOpen() || sourceId < 0) {
        return ClipTask();
    }
    QString error;
    const ClipTask task = m_repository->activeClipTaskForSource(sourceId, &error);
    if (!error.isEmpty()) {
        qWarning() << "Failed to load active clip task for source" << sourceId << ":"
                   << error;
    }
    return task;
}

bool MainWindow::focusActiveTaskForSource(qint64 sourceId)
{
    const ClipTask active = activeTaskForSource(sourceId);
    if (active.id < 0) {
        return false;
    }
    // 运行中打开过程页（可回放已缓存事件），排队中打开任务中心显示位次。
    showToast(active.isRunning()
                  ? QStringLiteral("该视频已有成片任务在进行中，已为你打开进度。")
                  : QStringLiteral("该视频已有成片任务在排队中，已为你打开任务中心。"));
    openTask(active.id);
    return true;
}

void MainWindow::retryTask(qint64 taskId)
{
    if (!m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法重试任务。"));
        return;
    }
    QString error;
    const ClipTask task = m_repository->clipTask(taskId, &error);
    if (task.id < 0) {
        showToast(error);
        return;
    }
    if (focusActiveTaskForSource(task.sourceId)) {
        return;
    }
    if (task.optionsJson.trimmed().isEmpty()) {
        // 旧任务没有参数快照：沿用旧行为打开成片弹窗重新选择参数。
        openStartPipeline(task.sourceId);
        return;
    }
    if (!m_clipTasks) {
        showToast(QStringLiteral("任务队列不可用，无法重试任务。"));
        return;
    }
    const ClipTaskEnqueueResult result = m_clipTasks->retry(taskId);
    if (!result.ok()) {
        showToast(result.error);
        return;
    }
    if (result.started) {
        m_pipelineTaskId = result.taskId;
        navigateTo(QStringLiteral("pipeline"));
        if (m_pipeline) {
            m_pipeline->resetRun();
        }
    } else {
        showToast(QStringLiteral("已重新加入队列，当前排在第 %1 位")
                      .arg(result.queuedAhead + 1));
        navigateTo(QStringLiteral("tasks"));
    }
}

void MainWindow::cancelTask(qint64 taskId)
{
    if (!m_clipTasks || !m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法取消任务。"));
        return;
    }
    QString error;
    const ClipTask task = m_repository->clipTask(taskId, &error);
    if (task.id < 0) {
        showToast(error);
        return;
    }
    if (task.status == ClipTaskStatus::Queued) {
        if (!m_clipTasks->cancelQueued(taskId, &error)) {
            showToast(error);
            return;
        }
        showToast(QStringLiteral("已取消排队任务"));
    } else if (task.status == ClipTaskStatus::Running) {
        if (!m_clipTasks->cancelRunning(taskId, &error)) {
            showToast(error);
            return;
        }
        showToast(QStringLiteral("正在取消任务…"));
    } else {
        showToast(QStringLiteral("任务已结束，无需取消。"));
    }
}

void MainWindow::startClipPipeline(qint64 sourceId, const QString &promptText,
                                   const QString &promptLabel, int targetClipCount,
                                   const QString &llmModel)
{
    if (!m_clipTasks || !m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法开始任务。"));
        return;
    }
    // 各发起入口的统一守卫：同一源视频未结束时不再创建第二个任务。
    if (focusActiveTaskForSource(sourceId)) {
        return;
    }

    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    ClipTaskOptions options;
    options.promptText = promptText;
    options.promptLabel = promptLabel;
    options.targetClipCount = targetClipCount;
    options.llmModel = llmModel.trimmed();
    options.speedAuto = config.finish.speedAuto;
    options.fixedSpeed = config.finish.fixedSpeed;
    options.bilingualSubtitles = config.finish.bilingualSubtitles;
    options.transitions = config.finish.transitions;
    options.effects = config.finish.effects;
    options.filters = config.finish.filters;
    options.stickers = config.finish.stickers;
    options.bgm = config.finish.bgm;
    options.sfx = config.finish.sfx;
    options.dedup = config.finish.dedup;

    const ClipTaskEnqueueResult result =
        m_clipTasks->enqueue(sourceId, QString(), options);
    if (!result.ok()) {
        showToast(result.error);
        return;
    }

    m_lastSourceId = sourceId;
    m_lastPromptText = promptText;
    m_lastPromptLabel = promptLabel;
    m_lastClipTarget = targetClipCount > 0 ? targetClipCount : -1;
    m_lastLlmModel = llmModel.trimmed();
    m_resultsSourceId = sourceId;
    m_resultsTaskId = -1;

    if (result.started) {
        m_pipelineTaskId = result.taskId;
        navigateTo(QStringLiteral("pipeline"));
        if (m_pipeline) {
            m_pipeline->resetRun();
        }
    } else {
        showToast(QStringLiteral("已加入队列，当前排在第 %1 位")
                      .arg(result.queuedAhead + 1));
        navigateTo(QStringLiteral("tasks"));
    }
}

QString MainWindow::resolveDraftDirectoryForExport()
{
    if (m_configStore) {
        QString draftDir = m_configStore->config().storage.draftDir.trimmed();
        if (draftDir.isEmpty()) {
            // 用户可能刚打开过剪映生成了草稿目录，导出前再探测一次。
            draftDir = m_configStore->ensureDraftDirectory();
        }
        if (!draftDir.isEmpty()) {
            return draftDir;
        }
    }

    showToast(QStringLiteral("未找到剪映草稿目录，请先打开一次剪映，"
                             "再在「设置 → 存储与输出」中选择草稿目录"));
    showDraftDirectorySettings();
    return QString();
}

void MainWindow::showDraftDirectorySettings()
{
    if (m_settings) {
        m_settings->showStoragePane();
    }
    navigateTo(QStringLiteral("settings"));
}

void MainWindow::requestDraftDownload(qint64 draftRowId)
{
    if (!m_repository || !m_repository->isOpen() || !m_downloads) {
        showToast(QStringLiteral("本地数据库不可用，无法下载草稿。"));
        return;
    }

    QString error;
    const ClipDraft draft = m_repository->clipDraft(draftRowId, &error);
    if (draft.id < 0) {
        showToast(error);
        return;
    }

    const QString draftDir = resolveDraftDirectoryForExport();
    if (draftDir.isEmpty()) {
        return;
    }

    // 已有任务：进行中或失败时重新打开进度弹窗，已完成的直接打开目录。
    if (m_downloads->hasJob(draftRowId)) {
        const DraftDownloadJob job = m_downloads->job(draftRowId);
        if (job.status == DraftDownloadStatus::Done) {
            if (QFileInfo(job.localPath).isDir()) {
                openDraftFolder(job.localPath);
                showToast(FileManager::draftFolderOpenedMessage(
                    job.draftName.isEmpty() ? draft.draftId : job.draftName));
                return;
            }
            // 草稿目录已被删除：继续往下重新下载。
        } else {
            showDraftDownloadDialog(draftRowId);
            return;
        }
    }

    // 已下载到当前草稿目录：直接打开，避免重复下载。
    if (!draft.downloadedPath.isEmpty()
        && MediaUtils::isWithinDirectory(draftDir, draft.downloadedPath)
        && QFileInfo(draft.downloadedPath).isDir()) {
        openDraftFolder(draft.downloadedPath);
        showToast(FileManager::draftFolderOpenedMessage(draft.draftId));
        return;
    }

    m_downloads->start(draft, m_repository->databasePath(), draftDir);
    showDraftDownloadDialog(draftRowId);
}

void MainWindow::showDraftDownloadDialog(qint64 draftRowId)
{
    if (!m_downloads || !m_modalOverlay) {
        return;
    }
    const DraftDownloadJob job = m_downloads->job(draftRowId);
    if (job.draftRowId < 0) {
        return;
    }

    auto *dialog = new DraftDownloadDialog;
    dialog->setJob(job);
    connect(dialog, &DraftDownloadDialog::cancelRequested, m_downloads,
            &DraftDownloadManager::cancel);
    connect(dialog, &DraftDownloadDialog::retryRequested, m_downloads,
            &DraftDownloadManager::retry);
    connect(dialog, &DraftDownloadDialog::openFolderRequested, this,
            [this](const QString &path) {
                const bool exists = !path.isEmpty() && QFileInfo(path).isDir();
                openDraftFolder(path);
                if (exists) {
#ifdef Q_OS_MACOS
                    showToast(QStringLiteral("已在访达中打开剪映草稿文件夹"));
#else
                    showToast(QStringLiteral("已在资源管理器中打开剪映草稿文件夹"));
#endif
                }
            });
    connect(dialog, &DraftDownloadDialog::toastRequested, this,
            &MainWindow::showToast);
    connect(dialog, &DraftDownloadDialog::layoutChanged, this, [this] {
        if (m_modalOverlay) {
            m_modalOverlay->relayout();
        }
    });

    m_downloadDialog = dialog;
    m_downloadDialogDraftId = draftRowId;
    m_modalOverlay->showModal(dialog);
}

void MainWindow::requestDraftBatch(const QVector<qint64> &draftRowIds)
{
    if (!m_repository || !m_repository->isOpen() || !m_downloads) {
        showToast(QStringLiteral("本地数据库不可用，无法批量导出草稿。"));
        return;
    }
    if (m_videos && m_videos->batchRunning()) {
        showToast(QStringLiteral("已有批量导出成片正在进行，请等待完成或先停止"));
        return;
    }
    const QString draftDir = resolveDraftDirectoryForExport();
    if (draftDir.isEmpty()) {
        return;
    }

    QVector<ClipDraft> drafts;
    drafts.reserve(draftRowIds.size());
    for (qint64 draftRowId : draftRowIds) {
        QString error;
        const ClipDraft draft = m_repository->clipDraft(draftRowId, &error);
        if (draft.id >= 0) {
            drafts.append(draft);
        }
    }
    if (drafts.isEmpty()) {
        showToast(QStringLiteral("没有可导出的草稿。"));
        return;
    }

    m_downloads->startBatch(drafts, m_repository->databasePath(), draftDir);
    showDraftBatchDialog();
}

void MainWindow::showDraftBatchDialog()
{
    if (!m_downloads || !m_modalOverlay) {
        return;
    }
    const DraftBatchSnapshot batch = m_downloads->batch();
    if (batch.id == 0 || batch.items.isEmpty()) {
        return;
    }

    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    auto *dialog = new BatchExportDialog(BatchExportDialog::Mode::Draft,
                                         config.storage.draftDir);
    dialog->setDraftBatch(batch);
    connect(dialog, &BatchExportDialog::cancelRequested, m_downloads,
            &DraftDownloadManager::cancelBatch);
    connect(dialog, &BatchExportDialog::retryFailedRequested, m_downloads,
            &DraftDownloadManager::retryBatchFailed);
    connect(dialog, &BatchExportDialog::openFolderRequested, this,
            &MainWindow::openDraftFolder);
    connect(dialog, &BatchExportDialog::toastRequested, this,
            &MainWindow::showToast);
    connect(dialog, &BatchExportDialog::layoutChanged, this, [this] {
        if (m_modalOverlay) {
            m_modalOverlay->relayout();
        }
    });

    m_batchDialog = dialog;
    m_modalOverlay->showModal(dialog);
}

void MainWindow::requestVideoExport(qint64 draftRowId)
{
    if (!m_repository || !m_repository->isOpen() || !m_videos) {
        showToast(QStringLiteral("本地数据库不可用，无法导出成片。"));
        return;
    }

    QString error;
    const ClipDraft draft = m_repository->clipDraft(draftRowId, &error);
    if (draft.id < 0) {
        showToast(error);
        return;
    }

    // 已导出成片：直接在文件管理器中定位，不要求 API 密钥与导出目录仍可用。
    if (m_videos->hasJob(draftRowId)) {
        const VideoExportJob existing = m_videos->job(draftRowId);
        if (existing.status == VideoExportStatus::Done
            && QFileInfo::exists(existing.outputPath)) {
            revealExportedFile(existing.outputPath, draft.title);
            return;
        }
    } else if (!draft.exportedPath.isEmpty()
               && QFileInfo::exists(draft.exportedPath)) {
        revealExportedFile(draft.exportedPath, draft.title);
        return;
    }

    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    const QString apiKey = config.service.apiKey.trimmed();
    const QString exportDir = config.storage.exportDir.trimmed();
    if (apiKey.isEmpty()) {
        showToast(QStringLiteral("尚未配置 API 密钥，请到「设置 → 服务连接」填写。"));
        return;
    }
    if (exportDir.isEmpty()) {
        showToast(QStringLiteral("尚未配置成片导出目录，请到「设置 → 存储与输出」填写。"));
        return;
    }
    if (draft.draftUrl.trimmed().isEmpty()) {
        showToast(QStringLiteral("该草稿缺少云端地址，无法导出成片。"));
        return;
    }

    if (m_videos->hasJob(draftRowId)) {
        const VideoExportJob job = m_videos->job(draftRowId);
        if (job.status == VideoExportStatus::Done) {
            // 成片已被移动或删除：重新导出。
            m_videos->restart(draft, apiKey, exportDir);
            showVideoExportDialog(draftRowId);
            return;
        }
        if (job.status == VideoExportStatus::Error) {
            m_videos->retry(draftRowId);
        }
        showVideoExportDialog(draftRowId);
        return;
    }

    m_videos->start(draft, apiKey, exportDir);
    showVideoExportDialog(draftRowId);
}

void MainWindow::previewExportedVideo(qint64 draftRowId)
{
    if (!m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法预览成片。"));
        return;
    }
    QString error;
    const ClipDraft draft = m_repository->clipDraft(draftRowId, &error);
    if (draft.id < 0) {
        showToast(error);
        return;
    }

    QString path;
    if (m_videos && m_videos->hasJob(draftRowId)) {
        const VideoExportJob job = m_videos->job(draftRowId);
        if (job.status == VideoExportStatus::Done) {
            path = job.outputPath;
        }
    }
    if (path.isEmpty()) {
        path = draft.exportedPath;
    }
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        // 打开前文件被移动或删除：转为重新导出确认。
        confirmVideoExport(draftRowId);
        return;
    }
    openVideoPreviewPath(draft.title.trimmed().isEmpty()
                             ? QStringLiteral("成片预览")
                             : draft.title,
                         path);
}

void MainWindow::confirmVideoExport(qint64 draftRowId)
{
    if (!m_modalOverlay) {
        return;
    }
    if (!m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法导出成片。"));
        return;
    }
    QString error;
    const ClipDraft draft = m_repository->clipDraft(draftRowId, &error);
    if (draft.id < 0) {
        showToast(error);
        return;
    }

    const QString title = draft.title.trimmed().isEmpty()
        ? QStringLiteral("直播切片")
        : draft.title.trimmed();

    // 弹窗打开前状态可能已变化：已开始导出或已导出完成时直接进入对应界面。
    bool retry = false;
    bool missing = false;
    if (m_videos && m_videos->hasJob(draftRowId)) {
        const VideoExportJob job = m_videos->job(draftRowId);
        if (job.status == VideoExportStatus::Running) {
            showVideoExportDialog(draftRowId);
            return;
        }
        if (job.status == VideoExportStatus::Done) {
            if (QFileInfo::exists(job.outputPath)) {
                openVideoPreviewPath(title, job.outputPath);
                return;
            }
            missing = true;
        } else if (job.status == VideoExportStatus::Error) {
            retry = true;
        }
    } else if (!draft.exportedPath.isEmpty()) {
        if (QFileInfo::exists(draft.exportedPath)) {
            openVideoPreviewPath(title, draft.exportedPath);
            return;
        }
        missing = true;
    }
    QString heading;
    QString body;
    QString confirmText;
    if (retry) {
        heading = QStringLiteral("「%1」上次导出失败").arg(title);
        body = QStringLiteral(
            "已生成的画面会保留，重新导出将从断点继续。\n是否现在重新导出成片？");
        confirmText = QStringLiteral("重新导出");
    } else if (missing) {
        heading = QStringLiteral("成片文件已不存在");
        body = QStringLiteral(
            "「%1」之前导出的成片可能已被移动或删除。\n"
            "是否重新导出到当前成片导出目录？")
                   .arg(title);
        confirmText = QStringLiteral("重新导出");
    } else {
        heading = QStringLiteral("「%1」还没有导出成片").arg(title);
        body = QStringLiteral(
            "导出成片会由云端合成 MP4 并下载到本地，单条约需 2–3 分钟。\n"
            "导出完成后封面会自动显示首帧，点击即可预览。");
        confirmText = QStringLiteral("开始导出");
    }

    auto *card = new ModalCard(QStringLiteral("导出成片"), 460);
    card->setContentSpacing(14);

    auto *hero = new QWidget(card);
    auto *heroLayout = new QHBoxLayout(hero);
    heroLayout->setContentsMargins(0, 0, 0, 0);
    heroLayout->setSpacing(12);

    auto *iconHost = new QWidget(hero);
    iconHost->setAttribute(Qt::WA_StyledBackground, true);
    iconHost->setFixedSize(42, 42);
    iconHost->setStyleSheet(QStringLiteral(
        "background:rgba(110,139,255,0.14);border:1px solid rgba(110,139,255,0.30);"
        "border-radius:10px;"));
    auto *iconLayout = new QVBoxLayout(iconHost);
    iconLayout->setContentsMargins(0, 0, 0, 0);
    constexpr int kIconSide = 18;
    constexpr qreal kIconPixelRatio = 2.0;
    QPixmap iconPixmap(qRound(kIconSide * kIconPixelRatio),
                       qRound(kIconSide * kIconPixelRatio));
    iconPixmap.setDevicePixelRatio(kIconPixelRatio);
    iconPixmap.fill(Qt::transparent);
    {
        QPainter painter(&iconPixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        Icons::paint(&painter, QRectF(0, 0, kIconSide, kIconSide),
                     Icons::Glyph::Film, Theme::Primary, 2.0);
    }
    auto *iconLabel = new QLabel(iconHost);
    iconLabel->setPixmap(iconPixmap);
    iconLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    iconLayout->addWidget(iconLabel, 0, Qt::AlignCenter);
    heroLayout->addWidget(iconHost, 0, Qt::AlignTop);

    auto *textColumn = new QWidget(hero);
    auto *textLayout = new QVBoxLayout(textColumn);
    textLayout->setContentsMargins(0, 1, 0, 1);
    textLayout->setSpacing(6);
    auto *headingLabel = Ui::label(heading, 13, 600, Theme::Text1, textColumn);
    headingLabel->setWordWrap(true);
    textLayout->addWidget(headingLabel);
    auto *bodyLabel = Ui::label(body, 12, 400, Theme::Text2, textColumn);
    bodyLabel->setWordWrap(true);
    textLayout->addWidget(bodyLabel);
    heroLayout->addWidget(textColumn, 1);
    card->contentLayout()->addWidget(hero);

    auto *hintRow = new QWidget(card);
    hintRow->setObjectName(QStringLiteral("exportConfirmHint"));
    hintRow->setAttribute(Qt::WA_StyledBackground, true);
    hintRow->setStyleSheet(
        QStringLiteral("#exportConfirmHint{background:%1;border-radius:6px;}")
            .arg(Theme::Surface2.name()));
    auto *hintLayout = new QHBoxLayout(hintRow);
    hintLayout->setContentsMargins(10, 8, 10, 8);
    hintLayout->setSpacing(6);
    hintLayout->addWidget(Ui::label(
        QStringLiteral("导出在后台进行，关闭进度窗口不会中断。"), 11, 400,
        Theme::Text3, hintRow));
    hintLayout->addStretch(1);
    card->contentLayout()->addWidget(hintRow);

    auto *cancel = new Button(QStringLiteral("暂不导出"), Button::Default, card);
    auto *confirm = new Button(confirmText, Button::Primary, card);
    confirm->setLeadingGlyph(Icons::Glyph::Film);
    connect(cancel, &QAbstractButton::clicked, this, [this] {
        if (m_modalOverlay) {
            m_modalOverlay->closeModal();
        }
    });
    connect(confirm, &QAbstractButton::clicked, this, [this, draftRowId] {
        if (m_modalOverlay) {
            m_modalOverlay->closeModal();
        }
        requestVideoExport(draftRowId);
    });
    card->addFooterButton(cancel);
    card->addFooterButton(confirm);
    m_modalOverlay->showModal(card);
}

void MainWindow::showVideoExportDialog(qint64 draftRowId)
{
    if (!m_videos || !m_modalOverlay) {
        return;
    }
    const VideoExportJob job = m_videos->job(draftRowId);
    if (job.draftRowId < 0) {
        return;
    }

    auto *dialog = new VideoExportDialog;
    dialog->setJob(job);
    connect(dialog, &VideoExportDialog::cancelRequested, m_videos,
            &VideoExportManager::cancel);
    connect(dialog, &VideoExportDialog::retryRequested, m_videos,
            &VideoExportManager::retry);
    connect(dialog, &VideoExportDialog::revealRequested, this,
            [this](const QString &path) {
                revealExportedFile(path, QFileInfo(path).completeBaseName());
            });
    connect(dialog, &VideoExportDialog::toastRequested, this,
            &MainWindow::showToast);
    connect(dialog, &VideoExportDialog::layoutChanged, this, [this] {
        if (m_modalOverlay) {
            m_modalOverlay->relayout();
        }
    });

    m_videoDialog = dialog;
    m_videoDialogDraftId = draftRowId;
    m_modalOverlay->showModal(dialog);
}

void MainWindow::requestVideoBatch(const QVector<qint64> &draftRowIds)
{
    if (!m_repository || !m_repository->isOpen() || !m_videos) {
        showToast(QStringLiteral("本地数据库不可用，无法批量导出成片。"));
        return;
    }
    if (m_downloads && m_downloads->batchRunning()) {
        showToast(QStringLiteral("已有批量导出草稿正在进行，请等待完成或先停止"));
        return;
    }

    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    const QString apiKey = config.service.apiKey.trimmed();
    const QString exportDir = config.storage.exportDir.trimmed();
    if (apiKey.isEmpty()) {
        showToast(QStringLiteral("尚未配置 API 密钥，请到「设置 → 服务连接」填写。"));
        return;
    }
    if (exportDir.isEmpty()) {
        showToast(QStringLiteral("尚未配置成片导出目录，请到「设置 → 存储与输出」填写。"));
        return;
    }

    QVector<ClipDraft> drafts;
    drafts.reserve(draftRowIds.size());
    int exportedCount = 0;
    for (qint64 draftRowId : draftRowIds) {
        QString error;
        const ClipDraft draft = m_repository->clipDraft(draftRowId, &error);
        if (draft.id < 0 || draft.draftUrl.trimmed().isEmpty()) {
            continue;
        }
        if (!draft.exportedPath.isEmpty() && QFileInfo::exists(draft.exportedPath)) {
            ++exportedCount;
            continue;
        }
        drafts.append(draft);
    }
    if (drafts.isEmpty()) {
        showToast(exportedCount > 0
                      ? QStringLiteral("所选草稿均已导出成片，无需重复导出")
                      : QStringLiteral("所选草稿缺少云端地址，无法导出成片。"));
        return;
    }
    if (exportedCount > 0) {
        showToast(QStringLiteral("已跳过 %1 个已导出成片的草稿").arg(exportedCount));
    }

    m_videos->startBatch(drafts, apiKey, exportDir);
    showVideoBatchDialog();
}

void MainWindow::showVideoBatchDialog()
{
    if (!m_videos || !m_modalOverlay) {
        return;
    }
    const VideoBatchSnapshot batch = m_videos->batch();
    if (batch.id == 0 || batch.items.isEmpty()) {
        return;
    }

    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    auto *dialog = new BatchExportDialog(BatchExportDialog::Mode::Video,
                                         config.storage.exportDir);
    dialog->setVideoBatch(batch);
    connect(dialog, &BatchExportDialog::cancelRequested, m_videos,
            &VideoExportManager::cancelBatch);
    connect(dialog, &BatchExportDialog::retryFailedRequested, m_videos,
            &VideoExportManager::retryBatchFailed);
    connect(dialog, &BatchExportDialog::openFolderRequested, this,
            &MainWindow::openExportFolder);
    connect(dialog, &BatchExportDialog::toastRequested, this,
            &MainWindow::showToast);
    connect(dialog, &BatchExportDialog::layoutChanged, this, [this] {
        if (m_modalOverlay) {
            m_modalOverlay->relayout();
        }
    });

    m_batchDialog = dialog;
    m_modalOverlay->showModal(dialog);
}

void MainWindow::openDraftFolder(const QString &path)
{
    if (path.isEmpty() || !QFileInfo(path).isDir()) {
        showToast(QStringLiteral("草稿目录不存在：%1").arg(path));
        return;
    }
    if (!FileManager::revealDraftFolder(path)) {
        showToast(QStringLiteral("无法打开草稿目录：%1").arg(path));
    }
}

void MainWindow::openExportFolder(const QString &path)
{
    if (path.isEmpty()) {
        showToast(QStringLiteral("尚未配置成片导出目录。"));
        return;
    }
    if (!QDir().mkpath(path)) {
        showToast(QStringLiteral("无法创建成片导出目录：%1").arg(path));
        return;
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
        showToast(QStringLiteral("无法打开成片导出目录：%1").arg(path));
    }
}

void MainWindow::revealExportedFile(const QString &path, const QString &title)
{
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        showToast(QStringLiteral("成片文件不存在：%1").arg(path));
        return;
    }
    if (!FileManager::revealPath(path)) {
        showToast(QStringLiteral("无法在文件管理器中显示：%1").arg(path));
        return;
    }
#ifdef Q_OS_MACOS
    showToast(QStringLiteral("已在访达中显示「%1.mp4」").arg(title));
#else
    showToast(QStringLiteral("已在资源管理器中显示「%1.mp4」").arg(title));
#endif
}

void MainWindow::showVideoExportPreview(const QString &state)
{
    if (!m_modalOverlay) {
        return;
    }
    const bool done = state.endsWith(QLatin1String("done"));
    const bool failed = state.endsWith(QLatin1String("error"));

    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    VideoExportJob job;
    job.draftRowId = -1;
    job.title = QStringLiteral("面霜机制讲解 + 价格锚点");
    job.draftName = QStringLiteral("202610221509505958369c");
    job.rangeText = QStringLiteral("00:12:04");
    job.durationText = QStringLiteral("61s");
    job.outputPath =
        QDir(config.storage.exportDir).filePath(QStringLiteral("面霜机制讲解 + 价格锚点.mp4"));
    job.expectedMs = 150000;
    job.elapsedMs = done ? 148000 : 61000;
    job.fileSizeBytes = qint64(61 * 0.42 * 1024 * 1024);
    job.framesTotal = 61 * 30;
    job.segmentsTotal = 3;
    job.framesDone = done ? job.framesTotal : job.framesTotal * 62 / 100;
    job.segmentsDone = done ? 3 : 1;
    job.progress = done ? 100.0 : 47.0;
    job.stage = done ? VideoExportStage::Done : VideoExportStage::Compose;
    job.etaSeconds = done ? -1 : 92;
    job.status = done ? VideoExportStatus::Done
                      : (failed ? VideoExportStatus::Error
                                : VideoExportStatus::Running);
    if (failed) {
        job.stage = VideoExportStage::Encode;
        job.segmentsDone = 2;
        job.progress = 68.0;
        job.etaSeconds = -1;
        job.error = QStringLiteral("云端合成超时（HTTP 504）");
    }

    auto *dialog = new VideoExportDialog;
    dialog->setJob(job);
    connect(dialog, &VideoExportDialog::toastRequested, this,
            &MainWindow::showToast);
    connect(dialog, &VideoExportDialog::layoutChanged, this, [this] {
        if (m_modalOverlay) {
            m_modalOverlay->relayout();
        }
    });
    m_modalOverlay->showModal(dialog);
}

void MainWindow::showBatchExportPreview(const QString &state)
{
    if (!m_modalOverlay) {
        return;
    }
    const bool draft = state.startsWith(QLatin1String("batch-draft"));
    const bool failed = state.contains(QLatin1String("error"));
    const bool done = state.contains(QLatin1String("done")) || failed;

    const QStringList titles = {
        QStringLiteral("面霜机制讲解 + 价格锚点"),
        QStringLiteral("质地现场展示，推开即吸收"),
        QStringLiteral("敏感肌适用说明 + 检测报告"),
        QStringLiteral("返场加单话术 + 库存紧迫感"),
        QStringLiteral("空瓶真实反馈，推荐回购"),
        QStringLiteral("主播答疑：色号与肤质选择"),
    };
    const QStringList durations = {QStringLiteral("61s"), QStringLiteral("58s"),
                                   QStringLiteral("63s"), QStringLiteral("59s"),
                                   QStringLiteral("62s"), QStringLiteral("57s")};

    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    const QString folder = draft ? config.storage.draftDir : config.storage.exportDir;

    if (draft) {
        DraftBatchSnapshot batch;
        batch.id = 1;
        batch.running = !done;
        for (int i = 0; i < titles.size(); ++i) {
            DraftBatchItem item;
            item.draftRowId = i + 1;
            item.title = titles.at(i);
            item.durationText = durations.at(i);
            item.totalBytes = qint64(60 * 0.9 * 1024 * 1024);
            if (done) {
                if (failed && i == titles.size() - 1) {
                    item.status = DraftBatchItemStatus::Error;
                    item.progress = 12.0;
                    item.loadedBytes = item.totalBytes * 12 / 100;
                    item.error = QStringLiteral("网络连接中断（HTTP 504）");
                    ++batch.failedCount;
                } else {
                    item.status = DraftBatchItemStatus::Done;
                    item.progress = 100.0;
                    item.loadedBytes = item.totalBytes;
                    ++batch.doneCount;
                }
            } else if (i < 2) {
                item.status = DraftBatchItemStatus::Done;
                item.progress = 100.0;
                item.loadedBytes = item.totalBytes;
                ++batch.doneCount;
            } else if (i == 2) {
                item.status = DraftBatchItemStatus::Downloading;
                item.progress = 42.0;
                item.loadedBytes = item.totalBytes * 42 / 100;
                ++batch.activeCount;
            } else if (i == 3) {
                item.status = DraftBatchItemStatus::Writing;
                item.progress = 100.0;
                item.loadedBytes = item.totalBytes;
                ++batch.activeCount;
            } else {
                item.status = DraftBatchItemStatus::Queued;
                ++batch.queuedCount;
            }
            batch.loadedBytes += item.loadedBytes;
            batch.totalBytes += item.totalBytes;
            batch.items.append(item);
        }
        batch.progress = done ? 100.0 : 51.0;
        batch.elapsedMs = done ? 96000 : 43000;
        batch.etaSeconds = done ? -1 : 24;

        auto *dialog = new BatchExportDialog(BatchExportDialog::Mode::Draft, folder);
        dialog->setDraftBatch(batch);
        connect(dialog, &BatchExportDialog::toastRequested, this,
                &MainWindow::showToast);
        connect(dialog, &BatchExportDialog::layoutChanged, this, [this] {
            if (m_modalOverlay) {
                m_modalOverlay->relayout();
            }
        });
        m_modalOverlay->showModal(dialog);
        return;
    }

    VideoBatchSnapshot batch;
    batch.id = 1;
    batch.running = !done;
    for (int i = 0; i < titles.size(); ++i) {
        VideoBatchItem item;
        item.draftRowId = i + 1;
        item.title = titles.at(i);
        item.durationText = durations.at(i);
        item.fileSizeBytes = qint64(60 * 0.42 * 1024 * 1024);
        item.expectedMs = 128000 + i * 9000;
        if (done) {
            if (failed && i == titles.size() - 1) {
                item.status = VideoBatchItemStatus::Error;
                item.progress = 58.0;
                item.stage = VideoExportStage::Encode;
                item.hasStage = true;
                item.downloadedBytes = 0;
                item.elapsedMs = 82000;
                item.error = QStringLiteral("云端合成超时（HTTP 504）");
                ++batch.failedCount;
            } else {
                item.status = VideoBatchItemStatus::Done;
                item.progress = 100.0;
                item.stage = VideoExportStage::Done;
                item.hasStage = true;
                item.downloadedBytes = item.fileSizeBytes;
                item.elapsedMs = item.expectedMs;
                ++batch.doneCount;
            }
        } else if (i < 2) {
            item.status = VideoBatchItemStatus::Done;
            item.progress = 100.0;
            item.stage = VideoExportStage::Done;
            item.hasStage = true;
            item.downloadedBytes = item.fileSizeBytes;
            item.elapsedMs = item.expectedMs;
            ++batch.doneCount;
        } else if (i == 2) {
            item.status = VideoBatchItemStatus::Running;
            item.progress = 35.0;
            item.stage = VideoExportStage::Compose;
            item.hasStage = true;
            item.elapsedMs = 42000;
            ++batch.activeCount;
        } else if (i == 3) {
            item.status = VideoBatchItemStatus::Running;
            item.progress = 78.0;
            item.stage = VideoExportStage::Download;
            item.hasStage = true;
            item.downloadedBytes = item.fileSizeBytes * 20 / 100;
            item.elapsedMs = 104000;
            ++batch.activeCount;
        } else {
            item.status = VideoBatchItemStatus::Queued;
            ++batch.queuedCount;
        }
        batch.totalBytes += item.fileSizeBytes;
        batch.downloadedBytes += item.downloadedBytes;
        batch.items.append(item);
    }
    batch.progress = done ? 100.0 : 47.0;
    batch.elapsedMs = done ? 178000 : 56000;
    batch.etaSeconds = done ? -1 : 86;

    auto *dialog = new BatchExportDialog(BatchExportDialog::Mode::Video, folder);
    dialog->setVideoBatch(batch);
    connect(dialog, &BatchExportDialog::toastRequested, this,
            &MainWindow::showToast);
    connect(dialog, &BatchExportDialog::layoutChanged, this, [this] {
        if (m_modalOverlay) {
            m_modalOverlay->relayout();
        }
    });
    m_modalOverlay->showModal(dialog);
}

void MainWindow::showDraftDownloadPreview(const QString &state)
{
    struct Seed
    {
        const char *path;
        DraftFileKind kind;
        qint64 size;
    };
    const qint64 kb = 1024;
    const qint64 mb = 1024 * kb;
    const Seed seeds[] = {
        {"draft_content.json", DraftFileKind::Config, 186 * kb},
        {"draft_meta_info.json", DraftFileKind::Config, 8 * kb},
        {"draft_info.json", DraftFileKind::Config, 9 * kb},
        {"draft_agency_config.json", DraftFileKind::Config, 2 * kb},
        {"attachment_pc_common.json", DraftFileKind::Config, 1 * kb},
        {"assets/videos/202610221509505958369c_01.mp4", DraftFileKind::Video, 49 * mb},
        {"assets/videos/202610221509505958369c_02.mp4", DraftFileKind::Video, 12 * mb},
        {"assets/audios/202610221509505958369c_voice_01.mp3", DraftFileKind::Audio,
         2 * mb + 614 * kb},
        {"assets/audios/202610221509505958369c_voice_02.mp3", DraftFileKind::Audio,
         3 * mb},
        {"assets/audios/bgm_soft_piano.mp3", DraftFileKind::Audio, 2 * mb},
        {"assets/images/202610221509505958369c_cover.png", DraftFileKind::Image,
         614 * kb},
    };

    const bool doneState = state == QLatin1String("download-done");
    const bool errorState = state == QLatin1String("download-error");
    const bool writingState = state == QLatin1String("download-writing");

    DraftDownloadJob job;
    job.draftRowId = -1;
    job.title = QStringLiteral("面霜机制讲解 + 价格锚点");
    job.draftName = QStringLiteral("202610221509505958369c");
    job.rangeText = QStringLiteral("00:12:04");
    job.durationText = QStringLiteral("61s");

    qint64 loaded = 0;
    qint64 total = 0;
    int doneFiles = 0;
    int index = 0;
    for (const Seed &seed : seeds) {
        DraftFileProgress file;
        file.path = QString::fromLatin1(seed.path);
        file.kind = seed.kind;
        file.totalBytes = seed.size;
        if (doneState || writingState || index < 5) {
            file.status = DraftFileStatus::Done;
            file.loadedBytes = seed.size;
            file.progress = 100;
            ++doneFiles;
        } else if (errorState && index == 5) {
            file.status = DraftFileStatus::Error;
        } else if (!errorState && index == 5) {
            file.status = DraftFileStatus::Downloading;
            file.loadedBytes = seed.size * 42 / 100;
            file.progress = 42;
        } else {
            file.status = DraftFileStatus::Queued;
        }
        loaded += file.loadedBytes;
        total += seed.size;
        job.files.append(file);
        ++index;
    }

    job.loadedBytes = loaded;
    job.totalBytes = total;
    job.doneFiles = doneFiles;
    job.totalFiles = job.files.size();
    if (doneState) {
        job.status = DraftDownloadStatus::Done;
        job.stage = DraftDownloadStage::Done;
        job.progress = 100.0;
        job.localPath = QStringLiteral(
            "~/Movies/JianyingPro/User Data/Projects/com.lveditor.draft/"
            "面霜机制讲解_202610221509505958369c");
    } else if (writingState) {
        job.status = DraftDownloadStatus::Writing;
        job.stage = DraftDownloadStage::Writing;
        job.progress = 94.0;
    } else if (errorState) {
        job.status = DraftDownloadStatus::Error;
        job.stage = DraftDownloadStage::Assets;
        job.progress = 15.0;
        job.error = QStringLiteral("下载失败：网络连接中断（HTTP 504）");
    } else {
        job.status = DraftDownloadStatus::Downloading;
        job.stage = DraftDownloadStage::Assets;
        job.progress = 42.0;
        job.speed = 9.4 * 1024.0 * 1024.0;
        job.etaSeconds = 6;
    }

    if (state == QLatin1String("download-card")) {
        // 预览结果页卡片与状态栏的进行中样式。
        if (m_repository && m_repository->isOpen() && m_results) {
            QString error;
            const QVector<ClipDraft> drafts = m_repository->clipDrafts(-1, &error);
            if (!drafts.isEmpty()) {
                job.draftRowId = drafts.first().id;
                job.title = drafts.first().title;
                job.draftName = drafts.first().draftId;
                m_results->setDownloadJob(job);
                m_shell->statusBar()->setDraftDownloadStatus(
                    QStringLiteral("● 剪映草稿下载中 42%"), false, job.draftRowId);
            }
        }
        navigateTo(QStringLiteral("workspace"));
        return;
    }

    auto *dialog = new DraftDownloadDialog;
    dialog->setJob(job);
    connect(dialog, &DraftDownloadDialog::toastRequested, this, &MainWindow::showToast);
    connect(dialog, &DraftDownloadDialog::layoutChanged, this, [this] {
        if (m_modalOverlay) {
            m_modalOverlay->relayout();
        }
    });
    m_modalOverlay->showModal(dialog);
}

void MainWindow::updateDraftStatusBar()
{
    if (!m_shell) {
        return;
    }

    StatusBar *bar = m_shell->statusBar();

    // 草稿：批量任务优先于单条下载。
    if (m_downloads && m_downloads->batchRunning()) {
        const DraftBatchSnapshot batch = m_downloads->batch();
        const int processed = batch.doneCount + batch.failedCount;
        bar->setDraftBatchStatus(
            QStringLiteral("● 批量导出草稿 %1/%2 · %3%")
                .arg(processed)
                .arg(batch.items.size())
                .arg(qMin(99, int(batch.progress))),
            false);
    } else {
        bar->clearDraftBatchStatus();
        const QVector<DraftDownloadJob> jobs =
            m_downloads ? m_downloads->jobs() : QVector<DraftDownloadJob>();

        int activeIndex = -1;
        int failedIndex = -1;
        for (int i = 0; i < jobs.size(); ++i) {
            if (activeIndex < 0 && jobs.at(i).isRunning()) {
                activeIndex = i;
            } else if (failedIndex < 0
                       && jobs.at(i).status == DraftDownloadStatus::Error) {
                failedIndex = i;
            }
        }

        const int index = activeIndex >= 0 ? activeIndex : failedIndex;
        if (index < 0) {
            bar->clearDraftDownloadStatus();
        } else {
            const DraftDownloadJob &job = jobs.at(index);
            QString text;
            if (job.status == DraftDownloadStatus::Error) {
                text = QStringLiteral("● 剪映草稿下载失败");
            } else if (job.status == DraftDownloadStatus::Writing) {
                text = QStringLiteral("● 剪映草稿写入中 %1%")
                           .arg(qMin(99, int(job.progress)));
            } else {
                text = QStringLiteral("● 剪映草稿下载中 %1%")
                           .arg(qMin(99, int(job.progress)));
            }
            bar->setDraftDownloadStatus(
                text, job.status == DraftDownloadStatus::Error, job.draftRowId);
        }
    }

    // 成片：批量任务优先于单条导出。
    if (m_videos && m_videos->batchRunning()) {
        const VideoBatchSnapshot batch = m_videos->batch();
        const int processed = batch.doneCount + batch.failedCount;
        bar->setVideoExportStatus(
            QStringLiteral("● 批量导出成片 %1/%2 · %3%")
                .arg(processed)
                .arg(batch.items.size())
                .arg(qMin(99, int(batch.progress))),
            false, StatusBar::kBatchIndicator);
        return;
    }

    const QVector<VideoExportJob> jobs =
        m_videos ? m_videos->jobs() : QVector<VideoExportJob>();
    const VideoExportJob *active = nullptr;
    const VideoExportJob *failed = nullptr;
    for (const VideoExportJob &job : jobs) {
        if (!active && job.status == VideoExportStatus::Running) {
            active = &job;
        } else if (!failed && job.status == VideoExportStatus::Error) {
            failed = &job;
        }
    }
    const VideoExportJob *indicator = active ? active : failed;
    if (!indicator) {
        bar->clearVideoExportStatus();
        return;
    }
    const QString text =
        indicator->status == VideoExportStatus::Error
        ? QStringLiteral("● 成片导出失败")
        : QStringLiteral("● 成片导出中 %1%")
              .arg(qMin(99, int(indicator->progress)));
    bar->setVideoExportStatus(text,
                              indicator->status == VideoExportStatus::Error,
                              indicator->draftRowId);
}

void MainWindow::openMergeDialog(const QVector<qint64> &sourceIds)
{
    if (!m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法合并素材。"));
        return;
    }
    if (m_merge && m_merge->hasActiveMerge()) {
        showToast(QStringLiteral("已有合并任务正在进行，请等待完成后再试。"));
        return;
    }
    QVector<MediaSource> sources;
    sources.reserve(sourceIds.size());
    for (qint64 sourceId : sourceIds) {
        QString error;
        const MediaSource source = m_repository->source(sourceId, &error);
        if (source.id < 0 || !source.isReady()) {
            showToast(error.isEmpty() ? QStringLiteral("部分素材状态已变化，请刷新后重试。")
                                      : error);
            refreshMaterialLibrary();
            return;
        }
        sources.append(source);
    }
    if (sources.size() < 2) {
        showToast(QStringLiteral("至少选择 2 段素材进行合并"));
        return;
    }
    // 默认按录制/导入时间正序：先录制的素材排在前面，确认弹窗中仍可调整。
    std::sort(sources.begin(), sources.end(),
              [](const MediaSource &left, const MediaSource &right) {
                  if (left.createdAtMs != right.createdAtMs) {
                      return left.createdAtMs < right.createdAtMs;
                  }
                  return left.id < right.id;
              });

    qint64 requiredBytes = 0;
    for (const MediaSource &source : sources) {
        requiredBytes += qMax<qint64>(0, source.sizeBytes);
    }
    qint64 availableBytes = -1;
    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    QString dirPath = config.storage.recordingDir.trimmed();
    if (dirPath.isEmpty()) {
        dirPath = QDir(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation))
                      .filePath(QStringLiteral("LiveMix/Recordings"));
    }
    QDir probeDir(dirPath);
    while (!probeDir.exists() && !probeDir.isRoot()) {
        if (!probeDir.cdUp()) {
            break;
        }
    }
    if (probeDir.exists()) {
        const QStorageInfo storage(probeDir.absolutePath());
        if (storage.isValid() && storage.isReady()) {
            availableBytes = storage.bytesAvailable();
        }
    }

    auto *dialog = new MergeDialog(sources, requiredBytes, availableBytes);
    connect(dialog, &MergeDialog::mergeConfirmed, this,
            [this](const QVector<qint64> &orderedIds, const QString &title) {
                if (m_modalOverlay) {
                    m_modalOverlay->closeModal();
                }
                startMerge(orderedIds, title);
            });
    if (m_modalOverlay) {
        m_modalOverlay->showModal(dialog);
    }
}

void MainWindow::startMerge(const QVector<qint64> &sourceIds, const QString &title)
{
    if (!m_merge) {
        showToast(QStringLiteral("合并服务不可用。"));
        return;
    }
    const MergeService::StartResult result = m_merge->startMerge(sourceIds, title);
    if (!result.ok) {
        showToast(result.error.isEmpty() ? QStringLiteral("开始合并失败。") : result.error);
        refreshMaterialLibrary();
        return;
    }
    if (m_material) {
        m_material->exitSelectionMode();
    }
    refreshMaterialLibrary();
    if (m_material && m_stack && m_stack->currentWidget() == m_material) {
        m_material->revealSource(result.sourceId, false);
    }
}

void MainWindow::retryMerge(qint64 sourceId)
{
    if (!m_merge) {
        showToast(QStringLiteral("合并服务不可用。"));
        return;
    }
    const MergeService::StartResult result = m_merge->retryMerge(sourceId);
    if (!result.ok) {
        showToast(result.error.isEmpty() ? QStringLiteral("重试合并失败。") : result.error);
        refreshMaterialLibrary();
        return;
    }
    refreshMaterialLibrary();
    if (m_material && m_stack && m_stack->currentWidget() == m_material) {
        m_material->revealSource(result.sourceId, false);
    }
}

void MainWindow::openMergeSourcesDialog(qint64 sourceId)
{
    if (!m_repository || !m_repository->isOpen() || !m_modalOverlay) {
        return;
    }
    QString error;
    const MediaSource source = m_repository->source(sourceId, &error);
    if (source.id < 0) {
        showToast(error);
        return;
    }
    QVector<MediaSource> children;
    for (qint64 childId : source.mergedFrom) {
        QString childError;
        const MediaSource child = m_repository->source(childId, &childError);
        if (child.id >= 0) {
            children.append(child);
        }
    }
    if (children.isEmpty()) {
        showToast(QStringLiteral("未找到原素材记录。"));
        return;
    }
    auto *dialog = new MergeSourcesDialog(children);
    connect(dialog, &MergeSourcesDialog::previewRequested, this, [this](qint64 childId) {
        if (m_modalOverlay) {
            m_modalOverlay->closeModal();
        }
        openVideoPreview(childId);
    });
    m_modalOverlay->showModal(dialog);
}

void MainWindow::deleteSource(qint64 sourceId)
{
    if (m_recording && m_recording->isRecording(sourceId)) {
        showToast(QStringLiteral("录制进行中，请先停止录制。"));
        return;
    }
    if ((m_merge && m_merge->isMerging(sourceId))
        || (m_repository && m_repository->isOpen()
            && m_repository->source(sourceId).isMerging())) {
        showToast(QStringLiteral("合并进行中，请先取消合并。"));
        return;
    }
    if (!m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法删除。"));
        return;
    }
    QString error;
    const MediaSource source = m_repository->source(sourceId, &error);
    if (!m_repository->removeSource(sourceId, &error)) {
        Telemetry::reportRuntimeError(QStringLiteral("persistence"),
                                      QStringLiteral("删除源视频失败"), error,
                                      QString::number(sourceId),
                                      QStringLiteral("delete_source"));
        showToast(QStringLiteral("删除失败：%1").arg(error));
        return;
    }
    const bool wasMerged = source.isMerged();
    if (wasMerged && !source.localPath.trimmed().isEmpty()) {
        // 合并结果由应用生成，删除时一并清理；原素材文件不受影响。
        QFile::remove(source.localPath);
        QFile::remove(source.localPath + QStringLiteral(".part"));
        QFile::remove(source.localPath + QStringLiteral(".concat.txt"));
    }
    if (sourceId == m_resultsSourceId) {
        m_resultsSourceId = -1;
        m_resultsTaskId = -1;
    }
    refreshMaterialLibrary();
    // 草稿、ASR 缓存与任务记录通过外键级联删除，相关页面需要同步刷新。
    refreshResults();
    refreshTasks();
    showToast(wasMerged ? QStringLiteral("已删除合并视频，原素材已恢复到视频库。")
                        : QStringLiteral("已从视频库移除，本地文件保留。"));
}

void MainWindow::openVideoPreview(qint64 sourceId)
{
    if (!m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法播放视频。"));
        return;
    }
    QString error;
    const MediaSource source = m_repository->source(sourceId, &error);
    if (source.id < 0) {
        showToast(error);
        return;
    }
    if (source.localPath.isEmpty() || !QFileInfo::exists(source.localPath)) {
        Telemetry::reportDegraded(QStringLiteral("playback"),
                                  QStringLiteral("视频文件不存在，无法播放"),
                                  QStringLiteral("path=%1").arg(source.localPath),
                                  QString::number(sourceId),
                                  QStringLiteral("preview"));
        showToast(QStringLiteral("视频文件不存在，无法播放。"));
        return;
    }
    openVideoPreviewPath(source.title, source.localPath);
}

void MainWindow::openVideoPreviewPath(const QString &title, const QString &filePath)
{
    if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
        Telemetry::reportDegraded(QStringLiteral("playback"),
                                  QStringLiteral("视频文件不存在，无法播放"),
                                  QStringLiteral("path=%1; title=%2").arg(filePath, title),
                                  QString(), QStringLiteral("preview"));
        showToast(QStringLiteral("视频文件不存在，无法播放。"));
        return;
    }
    // 在界面线程、响应用户操作时先做只读探测：macOS 对受保护位置（如其他应用
    // 容器目录）的首次访问会在 open() 内弹出系统授权确认，用户允许后直接继续播放；
    // 拒绝时返回 EPERM，改为展示应用内引导弹窗。
    const MediaUtils::ReadAccess access = MediaUtils::probeReadAccess(filePath);
    if (access == MediaUtils::ReadAccess::PermissionDenied) {
        showMediaAccessDialog(title, filePath);
        return;
    }
    if (access == MediaUtils::ReadAccess::NotFound) {
        showToast(QStringLiteral("视频文件不存在，无法播放。"));
        return;
    }
    if (!m_modalOverlay) {
        return;
    }
    auto *card = new VideoPreviewCard(title, filePath);
    m_modalOverlay->showModal(card);
}

void MainWindow::showMediaAccessDialog(const QString &title, const QString &filePath)
{
    auto *card = new ModalCard(QStringLiteral("需要文件访问权限"), 580);
    auto *heading = Ui::label(QStringLiteral("无法读取「%1」").arg(title), 13, 600,
                              Theme::Text1, card);
    heading->setWordWrap(true);
    card->contentLayout()->addWidget(heading);

    const QString reason =
        isInsideOtherAppContainer(filePath)
            ? QStringLiteral("该素材位于其他应用的受保护目录（例如企业微信缓存），"
                             "macOS 未允许 LiveMix 读取。")
            : QStringLiteral("macOS 未允许 LiveMix 读取该视频所在的位置"
                             "（可能是受保护的文件夹）。");
    auto *body = Ui::label(
        reason
#ifdef Q_OS_MACOS
            + QStringLiteral(
                "\n\n· 重新选择文件授权：在文件选择框中选中该文件并点击「打开」，"
                "系统会为本应用重新授权；\n"
                "· 打开系统设置：在「隐私与安全性 → 完全磁盘访问权限」中允许 "
                "LiveMix Studio，完成后点击「重试」。"),
#else
            + QStringLiteral(
                "\n\n请确认当前用户有读取权限，或点击「重新选择文件授权…」"
                "重新选择可以访问的视频文件。"),
#endif
        12, 400, Theme::Text2, card);
    body->setWordWrap(true);
    card->contentLayout()->addWidget(body);

    auto *pathLabel = Ui::label(QDir::toNativeSeparators(filePath), 11, 400,
                                Theme::Text3, card);
    pathLabel->setWordWrap(true);
    pathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    card->contentLayout()->addWidget(pathLabel);

    auto *cancel = new Button(QStringLiteral("取消"), Button::Default, card);
    auto *openSettings = new Button(QStringLiteral("打开系统设置"), Button::Default, card);
    auto *retry = new Button(QStringLiteral("重试"), Button::Default, card);
    auto *reselect = new Button(QStringLiteral("重新选择文件授权…"), Button::Primary, card);

    connect(cancel, &QAbstractButton::clicked, this,
            [this] { m_modalOverlay->closeModal(); });
    connect(openSettings, &QAbstractButton::clicked, this, [this] {
        if (!openFullDiskAccessSettings()) {
            showToast(QStringLiteral(
                "无法打开系统设置，请手动前往「系统设置 → 隐私与安全性 → "
                "完全磁盘访问权限」。"));
        } else {
            showToast(QStringLiteral(
                "请在「完全磁盘访问权限」中允许 LiveMix Studio，完成后点击「重试」。"));
        }
    });
    connect(retry, &QAbstractButton::clicked, this, [this, title, filePath] {
        const MediaUtils::ReadAccess access = MediaUtils::probeReadAccess(filePath);
        if (access == MediaUtils::ReadAccess::PermissionDenied) {
            showToast(QStringLiteral(
                "仍无访问权限：请确认已允许 LiveMix Studio（开启后如仍失败可重启应用）。"));
            return;
        }
        if (access == MediaUtils::ReadAccess::NotFound) {
            showToast(QStringLiteral("视频文件不存在，无法播放。"));
            return;
        }
        m_modalOverlay->closeModal();
        refreshMaterialLibrary();
        openVideoPreviewPath(title, filePath);
    });
    connect(reselect, &QAbstractButton::clicked, this, [this, title, filePath] {
        const QFileInfo info(filePath);
        // 必须使用系统原生文件选择框：用户在其中确认选择后，macOS 才会为本应用
        // 重新授予该文件的访问权限（重建 com.apple.macl）。
        QFileDialog dialog(this, QStringLiteral("选择视频文件以授权"),
                           info.absolutePath(), MediaUtils::videoFileFilter());
        dialog.setFileMode(QFileDialog::ExistingFile);
        dialog.setAcceptMode(QFileDialog::AcceptOpen);
        dialog.selectFile(info.fileName());
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        const QStringList selected = dialog.selectedFiles();
        if (selected.isEmpty()) {
            return;
        }
        const QString chosen = selected.first();
        const MediaUtils::ReadAccess access = MediaUtils::probeReadAccess(chosen);
        if (access == MediaUtils::ReadAccess::PermissionDenied) {
            showToast(QStringLiteral("仍无法读取所选文件，请尝试开启完全磁盘访问权限。"));
            return;
        }
        if (access == MediaUtils::ReadAccess::NotFound) {
            showToast(QStringLiteral("所选文件不存在，无法播放。"));
            return;
        }
        m_modalOverlay->closeModal();
        refreshMaterialLibrary();
        openVideoPreviewPath(title, chosen);
    });

    card->addFooterButton(cancel);
    card->addFooterButton(openSettings);
    card->addFooterButton(retry);
    card->addFooterButton(reselect);
#ifndef Q_OS_MACOS
    openSettings->hide();
#endif
    if (m_modalOverlay) {
        m_modalOverlay->showModal(card);
    }
}

bool MainWindow::openFullDiskAccessSettings()
{
#ifdef Q_OS_MACOS
    // Ventura 之后部分版本使用新的系统设置扩展标识，优先尝试新地址。
    if (QDesktopServices::openUrl(QUrl(QStringLiteral(
            "x-apple.systempreferences:com.apple.settings.PrivacySecurity.extension"
            "?Privacy_AllFiles")))) {
        return true;
    }
    return QDesktopServices::openUrl(QUrl(QStringLiteral(
        "x-apple.systempreferences:com.apple.preference.security?Privacy_AllFiles")));
#else
    return false;
#endif
}

void MainWindow::openStartPipeline(qint64 sourceId)
{
    if (!m_repository || !m_repository->isOpen()) {
        showToast(QStringLiteral("本地数据库不可用，无法开始一键成片。"));
        return;
    }

    // 指定了源视频就直接使用；否则选最近一个已就绪且文件仍存在的视频。
    MediaSource source;
    if (sourceId >= 0) {
        QString error;
        source = m_repository->source(sourceId, &error);
        if (source.id < 0) {
            showToast(error);
            return;
        }
    } else {
        const QVector<MediaSource> sources = m_repository->sources();
        for (const MediaSource &candidate : sources) {
            if (candidate.isReady() && !candidate.localPath.isEmpty()
                && QFileInfo::exists(candidate.localPath)) {
                source = candidate;
                break;
            }
        }
        if (source.id < 0) {
            showToast(QStringLiteral("请先在视频库导入本地视频，或完成一次下载/录制。"));
            return;
        }
    }

    if (!source.isReady()) {
        showToast(QStringLiteral("该视频尚未就绪，请等待下载或录制完成。"));
        return;
    }
    m_lastSourceId = source.id;
    // 同一源视频已有任务进行中/排队中：直接打开已有任务，避免误触重复发起。
    if (focusActiveTaskForSource(source.id)) {
        return;
    }
    if (!QFileInfo::exists(source.localPath)) {
        showToast(QStringLiteral("源视频文件不存在：%1").arg(source.localPath));
        return;
    }

    auto *card = new ModalCard(QStringLiteral("一键成片"), 440);

    auto *videoInput = new InputField(card);
    videoInput->setText(QStringLiteral("%1 · %2")
                            .arg(source.title,
                                 MediaUtils::formatDuration(source.durationMs)));
    videoInput->setReadOnly(true);
    auto *videoField = new FormField(
        QStringLiteral("视频"), videoInput,
        QStringLiteral("成片数量按素材时长限制：每 5 分钟素材最多生成 1 条"
                       "（避免切片重复，可能被抖音等平台判违规），每条最多使用 "
                       "60 分钟素材（避免浪费），默认每 30 分钟素材生成 1 条。"
                       "先提取 MP3 并调用 ASR，再按目标条数把素材均分为等长时间段，"
                       "切点尽量落在句号上。"),
        false, card);
    card->contentLayout()->addWidget(videoField);

    auto *promptGroup = new QWidget(card);
    auto *promptLayout = new QVBoxLayout(promptGroup);
    promptLayout->setContentsMargins(0, 0, 0, 0);
    promptLayout->setSpacing(6);
    promptLayout->addWidget(
        Ui::label(QStringLiteral("使用提示词"), 12, 400, Theme::Text2, promptGroup));
    auto *select = new SelectBox(promptGroup);
    for (const PromptEntry &prompt : m_prompts) {
        select->addItem(prompt.name);
    }
    const AppConfig config = m_configStore ? m_configStore->config() : AppConfig();
    const int defaultPromptIndex = select->findText(config.ai.defaultPrompt);
    if (defaultPromptIndex >= 0) {
        select->setCurrentIndex(defaultPromptIndex);
    }
    promptLayout->addWidget(select);
    auto *hintRow = new QWidget(promptGroup);
    auto *hintLayout = new QHBoxLayout(hintRow);
    hintLayout->setContentsMargins(0, 0, 0, 0);
    hintLayout->setSpacing(4);
    hintLayout->addWidget(
        Ui::label(QStringLiteral("提示词决定 AI 怎么选片段。"), 11, 400, Theme::Text3,
                  hintRow));
    auto *manage = new LinkLabel(QStringLiteral("管理提示词 →"), hintRow);
    manage->setPixelSize(11);
    connect(manage, &QAbstractButton::clicked, this, [this] {
        m_modalOverlay->closeModal();
        navigateTo(QStringLiteral("prompt"));
    });
    hintLayout->addWidget(manage);
    hintLayout->addStretch(1);
    promptLayout->addWidget(hintRow);
    card->contentLayout()->addWidget(promptGroup);

    // AI 模型：默认「自动」沿用当前默认模型，可搜索并选择清单中的其它模型。
    auto *modelGroup = new QWidget(card);
    auto *modelLayout = new QVBoxLayout(modelGroup);
    modelLayout->setContentsMargins(0, 0, 0, 0);
    modelLayout->setSpacing(6);
    auto *modelLabelRow = new QWidget(modelGroup);
    auto *modelLabelLayout = new QHBoxLayout(modelLabelRow);
    modelLabelLayout->setContentsMargins(0, 0, 0, 0);
    modelLabelLayout->setSpacing(6);
    modelLabelLayout->addWidget(
        Ui::label(QStringLiteral("AI 模型"), 12, 400, Theme::Text2, modelLabelRow));
    modelLabelLayout->addStretch(1);
    auto *modelDocs = new LinkLabel(QStringLiteral("查看支持模型 →"), modelLabelRow);
    modelDocs->setPixelSize(11);
    connect(modelDocs, &QAbstractButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://docs.jcaigc.cn/llm/")));
    });
    modelLabelLayout->addWidget(modelDocs);
    modelLayout->addWidget(modelLabelRow);

    auto *modelSelect = new LlmModelSelect(modelGroup);
    modelLayout->addWidget(modelSelect);

    auto *modelHint = Ui::label(QString(), 11, 400, Theme::Text3, modelGroup);
    modelHint->setWordWrap(true);
    modelLayout->addWidget(modelHint);
    const auto updateModelHint = [modelHint, modelSelect] {
        if (const LlmModels::ModelInfo *model =
                LlmModels::find(modelSelect->selectedModelId())) {
            modelHint->setText(
                QStringLiteral("%1 · 输入 ¥%2 / 输出 ¥%3（元/百万 token）")
                    .arg(model->provider, model->priceInput, model->priceOutput));
            modelHint->setToolTip(
                QStringLiteral("%1\n%2").arg(model->summary, model->priceDetail));
        } else {
            modelHint->setText(
                QStringLiteral("自动：沿用默认模型 %1，与当前实现一致。")
                    .arg(LlmModels::defaultModelId()));
            modelHint->setToolTip(QString());
        }
    };
    connect(modelSelect, &LlmModelSelect::selectionChanged, this,
            [updateModelHint](const QString &) { updateModelHint(); });
    updateModelHint();
    card->contentLayout()->addWidget(modelGroup);

    // 成片数量：自动，或按素材时长指定条数。
    // 每 5 分钟素材最多 1 条，避免过度切片导致内容重复；每条最多使用 60 分钟
    // 素材，避免条数过少浪费素材；默认每 30 分钟素材生成 1 条。
    const qint64 sourceDurationMs = source.durationMs;
    const int minClipCount = minClipCountForDuration(sourceDurationMs);
    const int maxClipCount = maxClipCountForDuration(sourceDurationMs);
    const QString durationText = MediaUtils::formatDuration(sourceDurationMs);
    const int defaultClipCount =
        qBound(minClipCount, defaultClipCountForDuration(sourceDurationMs),
               maxClipCount);
    auto *countGroup = new QWidget(card);
    auto *countLayout = new QVBoxLayout(countGroup);
    countLayout->setContentsMargins(0, 0, 0, 0);
    countLayout->setSpacing(6);

    auto *countLabelRow = new QWidget(countGroup);
    auto *countLabelLayout = new QHBoxLayout(countLabelRow);
    countLabelLayout->setContentsMargins(0, 0, 0, 0);
    countLabelLayout->setSpacing(6);
    countLabelLayout->addWidget(
        Ui::label(QStringLiteral("成片数量"), 12, 400, Theme::Text2, countLabelRow));
    countLabelLayout->addStretch(1);
    auto *countRange = Ui::label(QStringLiteral("%1–%2")
                                     .arg(minClipCount)
                                     .arg(maxClipCount),
                                 10, 400, Theme::Text3, countLabelRow);
    countRange->setFont(Theme::monoFont(10));
    countLabelLayout->addWidget(countRange);
    countLayout->addWidget(countLabelRow);

    auto *countModeRow = new QWidget(countGroup);
    auto *countModeLayout = new QHBoxLayout(countModeRow);
    countModeLayout->setContentsMargins(0, 0, 0, 0);
    countModeLayout->setSpacing(6);
    auto *countAutoButton = new ChoiceButton(QStringLiteral("自动"), countModeRow);
    auto *countFixedButton =
        new ChoiceButton(QStringLiteral("指定数量"), countModeRow);
    countModeLayout->addWidget(countAutoButton);
    countModeLayout->addWidget(countFixedButton);
    countModeLayout->addStretch(1);
    countLayout->addWidget(countModeRow);

    auto *countInputRow = new QWidget(countGroup);
    auto *countInputLayout = new QHBoxLayout(countInputRow);
    countInputLayout->setContentsMargins(0, 0, 0, 0);
    countInputLayout->setSpacing(8);
    auto *countInput = new InputField(countInputRow);
    countInput->setFixedWidth(84);
    countInput->setText(QString::number(defaultClipCount));
    countInput->setPlaceholder(QString::number(defaultClipCount));
    if (countInput->lineEdit()) {
        countInput->lineEdit()->setValidator(
            new QIntValidator(0, qMax(1000, maxClipCount), countInput));
        countInput->lineEdit()->setAlignment(Qt::AlignCenter);
    }
    countInputLayout->addWidget(countInput);
    countInputLayout->addWidget(
        Ui::label(QStringLiteral("条"), 12, 400, Theme::Text2, countInputRow));
    countInputLayout->addStretch(1);
    countInputRow->hide();
    countLayout->addWidget(countInputRow);

    auto *countHint = Ui::label(QString(), 11, 400, Theme::Text3, countGroup);
    countHint->setWordWrap(true);
    countLayout->addWidget(countHint);
    card->contentLayout()->addWidget(countGroup);

    card->contentLayout()->addWidget(makeNotice(
        QStringLiteral("流程：提取 MP3 → ASR 转写（缓存到本地）→ 按成片数量把素材"
                       "均分为等长时间段（每条成片独占一段，每段 5–60 分钟素材），"
                       "由 AI 在各自时间段内按提示词选片并合并成成片 → 裁剪并生成"
                       "剪映草稿。草稿只在点击「导出到剪映」时下载。"
                       "若有任务正在运行，新任务会自动排队并在有空位时开始。"),
        card));

    auto *cancel = new Button(QStringLiteral("取消"), Button::Default, card);
    auto *start = new Button(QStringLiteral("开始"), Button::Primary, card);

    auto applyCountUi =
        [countAutoButton, countFixedButton, countInputRow, countHint, countInput,
         start, minClipCount, maxClipCount, defaultClipCount, sourceDurationMs,
         durationText](bool focusInput) {
            const bool automatic = countAutoButton->isSelected();
            countFixedButton->setSelected(!automatic);
            countInputRow->setVisible(!automatic);

            bool ok = false;
            const int value = countInput->text().trimmed().toInt(&ok);
            bool isError = false;
            QString hint;

            if (automatic) {
                hint = QStringLiteral(
                    "自动：默认每 30 分钟素材生成 1 条成片（当前为 %1 条）。")
                           .arg(defaultClipCount);
            } else if (!ok || value <= 0) {
                hint = QStringLiteral("请输入 %1–%2 之间的整数。")
                           .arg(minClipCount)
                           .arg(maxClipCount);
                isError = true;
            } else if (value > maxClipCount) {
                hint = QStringLiteral(
                    "素材时长 %1，最多只能生成 %2 条：每 5 分钟素材最多生成 1 条，"
                    "数量过多会导致切片重复，可能被抖音等平台判违规。")
                           .arg(durationText)
                           .arg(maxClipCount);
                isError = true;
            } else if (value < minClipCount) {
                hint = QStringLiteral(
                    "素材时长 %1，至少需要生成 %2 条：每条最多使用 60 分钟素材，"
                    "数量过少会浪费素材。")
                           .arg(durationText)
                           .arg(minClipCount);
                isError = true;
            } else {
                const qint64 perClipMs =
                    sourceDurationMs > 0 ? sourceDurationMs / value : 0;
                hint = perClipMs > 0
                           ? QStringLiteral(
                                 "每条约使用 %1 素材：素材将均分为 %2 个时间段，"
                                 "每个时间段生成 1 条成片。")
                                 .arg(MediaUtils::formatDuration(perClipMs))
                                 .arg(value)
                           : QStringLiteral("AI 会按目标条数精选，数量越多生成越久。");
            }

            start->setEnabled(!isError);
            countHint->setText(hint);
            countHint->setStyleSheet(
                isError ? QStringLiteral("color:#F6465D;background:transparent;")
                        : QStringLiteral("color:#62697E;background:transparent;"));

            if (focusInput && !automatic && countInput->lineEdit()) {
                countInput->lineEdit()->setFocus();
                countInput->lineEdit()->selectAll();
            }
        };

    connect(countAutoButton, &QAbstractButton::clicked, this,
            [countAutoButton, countFixedButton, applyCountUi] {
                countAutoButton->setSelected(true);
                countFixedButton->setSelected(false);
                applyCountUi(false);
            });
    connect(countFixedButton, &QAbstractButton::clicked, this,
            [countAutoButton, countFixedButton, applyCountUi] {
                countAutoButton->setSelected(false);
                countFixedButton->setSelected(true);
                applyCountUi(true);
            });
    if (countInput->lineEdit()) {
        connect(countInput->lineEdit(), &QLineEdit::textChanged, this,
                [applyCountUi](const QString &) { applyCountUi(false); });
    }
    countAutoButton->setSelected(true);
    applyCountUi(false);

    connect(cancel, &QAbstractButton::clicked, this, [this] { m_modalOverlay->closeModal(); });
    connect(start, &QAbstractButton::clicked, this,
            [this, start, source, select, modelSelect, countAutoButton, countInput,
             minClipCount, maxClipCount] {
                // 立即禁用，避免双击/回车在弹窗关闭前重复提交。
                start->setEnabled(false);
                int targetClipCount = -1;
                if (!countAutoButton->isSelected()) {
                    bool ok = false;
                    const int value = countInput->text().trimmed().toInt(&ok);
                    if (!ok || value < minClipCount || value > maxClipCount) {
                        start->setEnabled(true);
                        return;
                    }
                    targetClipCount = value;
                }
                QString promptText;
                const int index = select->currentIndex();
                if (index >= 0 && index < m_prompts.size()) {
                    promptText = m_prompts.at(index).content;
                }
                const QString promptLabel = select->currentText();
                m_modalOverlay->closeModal();
                startClipPipeline(source.id, promptText, promptLabel,
                                  targetClipCount,
                                  modelSelect->selectedModelId());
            });
    card->addFooterButton(cancel);
    card->addFooterButton(start);

    m_modalOverlay->showModal(card);
}

void MainWindow::refreshPrompts()
{
    QString error;
    m_prompts = PromptCatalog::all(m_repository.get(), &error);
    if (!error.isEmpty()) {
        qWarning() << "Failed to load prompts:" << error;
        Telemetry::reportRuntimeError(QStringLiteral("persistence"),
                                      QStringLiteral("读取提示词失败"), error,
                                      QString(), QStringLiteral("refresh_prompts"));
    }
    if (m_prompt) {
        m_prompt->setPrompts(m_prompts);
    }
    if (m_settings) {
        m_settings->setPrompts(m_prompts);
    }
}

void MainWindow::openPromptEditor(int index)
{
    m_editingPromptId = -1;
    if (index >= 0 && index < m_prompts.size()) {
        const PromptEntry &entry = m_prompts[index];
        // 内置提示词不可编辑，即使从编辑入口进入也保持只读。
        if (!entry.builtIn) {
            m_editingPromptId = entry.id;
        }
        openFullscreenPrompt(entry.name, entry.note, entry.content, entry.builtIn);
        return;
    }
    openFullscreenPrompt(QString(), QString(), QString(), false, true);
}

void MainWindow::openPromptViewer(int index)
{
    if (index < 0 || index >= m_prompts.size()) {
        return;
    }
    const PromptEntry &entry = m_prompts[index];
    m_editingPromptId = entry.builtIn ? -1 : entry.id;
    // 支持编辑的提示词直接进入可编辑页面，内置提示词保持只读。
    openFullscreenPrompt(entry.name, entry.note, entry.content, entry.builtIn);
}

void MainWindow::openFullscreenPrompt(const QString &name, const QString &note,
                                      const QString &content, bool readOnly, bool creating)
{
    m_fullEditor->openPrompt(name, note, content, readOnly, creating);
    m_fullEditor->raise();
}

void MainWindow::showToast(const QString &message)
{
    if (!m_toast) {
        return;
    }
    m_toast->raise();
    m_toast->showMessage(message);
}

void MainWindow::toggleMaximize()
{
    if (isMaximized() || isFullScreen()) {
        showNormal();
    } else {
        showMaximized();
    }
}

void MainWindow::applyWindowState()
{
    if (!m_shell) {
        return;
    }
    const bool maximized = isMaximized() || isFullScreen();
    m_shell->titleBar()->setMaximized(maximized);
    if (maximized == m_maximized) {
        return;
    }
    m_maximized = maximized;
    if (auto *layout = this->layout()) {
        const int margin = maximized ? 0 : m_shadowMargin;
        layout->setContentsMargins(margin, margin, margin, margin);
    }
    m_shell->setRounded(!maximized);
    updateResizeHandles();
    update();
}

void MainWindow::createResizeHandles()
{
    auto add = [this](Qt::Edges edges, Qt::CursorShape cursor) {
        auto *handle = new ResizeHandle(edges, cursor, this);
        handle->setAttribute(Qt::WA_TransparentForMouseEvents, false);
        m_resizeHandles.append(handle);
        handle->show();
        handle->raise();
    };
    add(Qt::LeftEdge | Qt::TopEdge, Qt::SizeFDiagCursor);
    add(Qt::RightEdge | Qt::TopEdge, Qt::SizeBDiagCursor);
    add(Qt::LeftEdge | Qt::BottomEdge, Qt::SizeBDiagCursor);
    add(Qt::RightEdge | Qt::BottomEdge, Qt::SizeFDiagCursor);
    add(Qt::TopEdge, Qt::SizeVerCursor);
    add(Qt::BottomEdge, Qt::SizeVerCursor);
    add(Qt::LeftEdge, Qt::SizeHorCursor);
    add(Qt::RightEdge, Qt::SizeHorCursor);
    updateResizeHandles();
}

void MainWindow::updateResizeHandles()
{
    if (m_resizeHandles.size() < 8) {
        return;
    }
    const bool visible = !m_maximized;
    for (QWidget *handle : m_resizeHandles) {
        handle->setVisible(visible);
    }
    if (!visible) {
        return;
    }
    const int corner = m_shadowMargin;
    const int edge = 8;
    const int w = width();
    const int h = height();
    m_resizeHandles[0]->setGeometry(0, 0, corner, corner);
    m_resizeHandles[1]->setGeometry(w - corner, 0, corner, corner);
    m_resizeHandles[2]->setGeometry(0, h - corner, corner, corner);
    m_resizeHandles[3]->setGeometry(w - corner, h - corner, corner, corner);
    m_resizeHandles[4]->setGeometry(corner, 0, w - 2 * corner, edge);
    m_resizeHandles[5]->setGeometry(corner, h - edge, w - 2 * corner, edge);
    m_resizeHandles[6]->setGeometry(0, corner, edge, h - 2 * corner);
    m_resizeHandles[7]->setGeometry(w - edge, corner, edge, h - 2 * corner);
    for (QWidget *handle : m_resizeHandles) {
        handle->raise();
    }
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateResizeHandles();
    if (m_toast) {
        m_toast->reposition();
    }
}

void MainWindow::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
        applyWindowState();
    }
}

void MainWindow::paintEvent(QPaintEvent *)
{
    if (m_maximized) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF shellRect = QRectF(rect()).adjusted(m_shadowMargin, m_shadowMargin,
                                                     -m_shadowMargin, -m_shadowMargin);
    // Windows 11 的窗口阴影比 macOS 更收敛，圆角也更小。
    const bool windows = Theme::isWindowsWindowStyle();
    const int radius = Theme::windowCornerRadius();
    const int layers = windows ? 10 : 13;
    painter.setBrush(Qt::NoBrush);
    for (int i = layers; i >= 0; --i) {
        const qreal expansion = i + 1.0;
        QColor shadow(0, 0, 0, (windows ? 3 : 4) + (layers - i));
        painter.setPen(QPen(shadow, 2.0));
        const QRectF r = shellRect.adjusted(-expansion, -expansion + 3, expansion,
                                            expansion + 3);
        painter.drawRoundedRect(r, radius + expansion, radius + expansion);
    }
}

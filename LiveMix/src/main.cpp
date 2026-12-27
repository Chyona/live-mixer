// 文件作用：应用入口，初始化日志、主题与主窗口，并处理开发预览参数。
#include "app/ApplicationStyle.h"
#include "app/MainWindow.h"
#include "core/AppConfig.h"
#include "core/CrashHandler.h"
#include "core/Logger.h"
#include "core/SingleInstance.h"
#include "oral/OralAdmissionsCli.h"
#include "services/TelemetryService.h"
#include "services/UpdateService.h"
#include "ui/Icons.h"

#include <QAbstractButton>
#include <QApplication>
#include <QByteArray>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QPixmap>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>

#include <memory>

namespace {

// 开发构建（位于 CMake 构建目录中，由 scripts/build.sh 直接编译运行）不参与
// 自动更新：否则启动时会安装后台下载的正式版更新包，甚至切换成旧的已安装版本，
// 导致本地修改的代码并没有真正运行。
bool isDevelopmentBuild()
{
    QDir dir(QCoreApplication::applicationDirPath());
    for (int depth = 0; depth < 6; ++depth) {
        if (QFileInfo::exists(dir.filePath(QStringLiteral("CMakeCache.txt")))) {
            return true;
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    return false;
}

} // namespace

int main(int argc, char *argv[])
{
    // 视频预览使用 QGraphicsVideoItem，其 paint() 会在界面线程调用
    // QVideoFrame::map() 把硬件帧回读到 CPU；与此同时 FFmpeg 解码线程仍在
    // 同一 D3D11 设备上硬解，两边会在 NVIDIA 用户态驱动内互相等待导致跨线程
    // 死锁（Windows AppHang），预览 HEVC 成片时稳定复现。这里在加载多媒体
    // 后端前禁用 FFmpeg 硬件解码，让解码回退到软件路径；"vaapi" 在 Windows
    // 上不可用，Qt 会安静地回退到软件解码。需要排查硬件解码时可显式设置该
    // 环境变量覆盖。
    if (!qEnvironmentVariableIsSet("QT_FFMPEG_DECODING_HW_DEVICE_TYPES")) {
        qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", QByteArrayLiteral("vaapi"));
    }

    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("LiveMix"));
    QApplication::setApplicationName(QStringLiteral("LiveMix Studio"));
    QApplication::setApplicationDisplayName(QStringLiteral("LiveMix Studio"));
    QApplication::setApplicationVersion(QStringLiteral(LIVEMIX_VERSION));

    if (!Logger::install()) {
        qWarning() << "Unable to write log files under" << Logger::logDirectory();
    }
    CrashHandler::install();
    qInfo() << "LiveMix Studio" << QApplication::applicationVersion()
            << "starting; log directory:" << Logger::logDirectory();

    Theme::apply(app);
    app.setWindowIcon(Icons::appIcon());

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("LiveMix Studio desktop client"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption pageOption(
        QStringLiteral("page"),
        QStringLiteral("Open a specific page for preview "
                       "(dash/material/oral/digital/mixcut/workspace/pipeline/prompt/tasks/settings/spec)."),
        QStringLiteral("page"));
    QCommandLineOption modalOption(
        QStringLiteral("modal"),
        QStringLiteral("Open a modal or the prompt page for preview "
                       "(add/add-local/start/prompt/viewer)."),
        QStringLiteral("modal"));
    QCommandLineOption fullscreenOption(
        QStringLiteral("fullscreen"),
        QStringLiteral("Open the full-screen prompt editor (edit/view)."),
        QStringLiteral("mode"));
    QCommandLineOption pipelineStepOption(
        QStringLiteral("pipeline-step"),
        QStringLiteral("Open the generation pipeline at a specific step (1-3)."),
        QStringLiteral("step"));
    QCommandLineOption clickOption(
        QStringLiteral("click"),
        QStringLiteral("Click buttons with these labels in order after launch, "
                       "comma separated (development preview)."),
        QStringLiteral("labels"));
    QCommandLineOption scrollBottomOption(
        QStringLiteral("scroll-bottom"),
        QStringLiteral("Scroll the visible page to the bottom (development preview)."));
    QCommandLineOption screenshotOption(
        QStringLiteral("screenshot"),
        QStringLiteral("Grab the window to a PNG file and exit (development preview)."),
        QStringLiteral("path"));
    QCommandLineOption screenshotDelayOption(
        QStringLiteral("screenshot-delay"),
        QStringLiteral("Delay before taking the screenshot in milliseconds "
                       "(development preview, default 650)."),
        QStringLiteral("ms"), QStringLiteral("650"));
    QCommandLineOption localFileOption(
        QStringLiteral("local-file"),
        QStringLiteral("Preselect a local video in the add-source dialog "
                       "(development preview)."),
        QStringLiteral("path"));
    QCommandLineOption oralAdmissionsOption(
        QStringLiteral("oral-admissions"),
        QStringLiteral("Run the oral 'admissions' template headlessly on a video "
                       "(acceptance test helper)."),
        QStringLiteral("video"));
    QCommandLineOption oralOutOption(
        QStringLiteral("oral-out"),
        QStringLiteral("Output directory for --oral-admissions "
                       "(default: storage export dir)."),
        QStringLiteral("dir"));
    QCommandLineOption oralDraftOption(
        QStringLiteral("oral-draft-dir"),
        QStringLiteral("Jianying draft root for --oral-admissions "
                       "(default: storage draft dir)."),
        QStringLiteral("dir"));
    QCommandLineOption oralTemplateOption(
        QStringLiteral("oral-template"),
        QStringLiteral("Template id for --oral-admissions "
                       "(default: admissions; use clean for the clear template)."),
        QStringLiteral("id"));
    QCommandLineOption oralDraftOnlyOption(
        QStringLiteral("oral-draft-only"),
        QStringLiteral("Only compose and download the Jianying draft, skip "
                       "cloud rendering (acceptance helper)."));
    parser.addOptions({pageOption, modalOption, fullscreenOption, pipelineStepOption,
                       clickOption, scrollBottomOption, screenshotOption,
                       screenshotDelayOption, localFileOption,
                       oralAdmissionsOption, oralOutOption, oralDraftOption,
                       oralTemplateOption, oralDraftOnlyOption});
    parser.process(app);

    if (parser.isSet(oralAdmissionsOption)) {
        return Oral::runAdmissionsCli(parser.value(oralAdmissionsOption),
                                      parser.value(oralOutOption),
                                      parser.value(oralDraftOption),
                                      parser.value(oralTemplateOption),
                                      parser.isSet(oralDraftOnlyOption));
    }

    const bool previewMode = parser.isSet(pageOption) || parser.isSet(modalOption)
        || parser.isSet(fullscreenOption) || parser.isSet(pipelineStepOption)
        || parser.isSet(clickOption) || parser.isSet(scrollBottomOption)
        || parser.isSet(screenshotOption) || parser.isSet(localFileOption);
    const bool developmentBuild = isDevelopmentBuild();
    if (developmentBuild) {
        qInfo() << "Development build detected; auto-update disabled";
    }

    // 单实例保护：正常启动只允许一个主进程；重复启动时通知已有实例把窗口带到前台，
    // 当前进程直接退出。无界面验收 CLI（前面已返回）与开发预览/截图模式不参与限制，
    // 避免阻塞测试脚本。开发构建与正式安装版本使用不同分组，方便本地调试。
    std::unique_ptr<SingleInstanceGuard> singleInstance;
    if (!previewMode) {
        singleInstance = std::make_unique<SingleInstanceGuard>();
        const QString instanceKey = developmentBuild ? QStringLiteral("livemix-studio-dev")
                                                     : QStringLiteral("livemix-studio");
        if (singleInstance->acquire(instanceKey) == SingleInstance::Result::Secondary) {
            qInfo() << "Another LiveMix Studio instance is already running;"
                       " activation requested, exiting";
            return 0;
        }
    }

    // 上次启动时已在后台下载好的更新包：在创建主窗口前静默安装并退出当前进程，
    // 由安装器/升级脚本替换应用后启动新版本；开发预览模式与开发构建跳过以免
    // 误替换或切到旧的已安装版本。
    if (!previewMode && !developmentBuild) {
        if (UpdateService::instance().hasPendingUpdate()) {
            ConfigStore startupConfig;
            startupConfig.load();
            Telemetry::start(&startupConfig);
            if (UpdateService::instance().installPendingUpdate()) {
                return 0;
            }
        }
        // 升级完成后新版本首次启动时清理旧安装包、解压目录等残留，
        // 同时回收异常中断或手动升级留下的孤儿文件，避免长期占用磁盘。
        UpdateService::instance().cleanupOrphanedUpdateFiles();
    }

    MainWindow window;
    if (singleInstance && singleInstance->isPrimary()) {
        singleInstance->setActivationHandler([&window] { window.bringToFront(); });
    }
    window.initializeBackgroundServices(!previewMode && !developmentBuild);
    window.setPreviewLocalFile(parser.value(localFileOption));
    if (parser.isSet(pageOption)) {
        window.showPageForPreview(parser.value(pageOption));
    }
    if (parser.isSet(pipelineStepOption)) {
        window.showPipelineStepForPreview(parser.value(pipelineStepOption).toInt() - 1);
    }
    window.show();

    if (parser.isSet(modalOption)) {
        const QString modal = parser.value(modalOption);
        QTimer::singleShot(120, &window, [&window, modal] {
            window.showModalForPreview(modal);
        });
    }
    if (parser.isSet(fullscreenOption)) {
        const bool readOnly = parser.value(fullscreenOption) == QLatin1String("view");
        QTimer::singleShot(120, &window, [&window, readOnly] {
            window.showFullscreenForPreview(readOnly);
        });
    }
    if (parser.isSet(clickOption)) {
        const QStringList labels =
            parser.value(clickOption).split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (int i = 0; i < labels.size(); ++i) {
            const QString label = labels.at(i).trimmed();
            QTimer::singleShot(260 + i * 600, &window, [&window, label] {
                const QList<QAbstractButton *> buttons =
                    window.findChildren<QAbstractButton *>();
                for (QAbstractButton *button : buttons) {
                    if (button->isVisible() && button->text() == label) {
                        button->click();
                        break;
                    }
                }
            });
        }
    }
    if (parser.isSet(scrollBottomOption)) {
        QTimer::singleShot(300, &window, [&window] {
            const QList<QScrollArea *> areas = window.findChildren<QScrollArea *>();
            for (QScrollArea *area : areas) {
                if (area->isVisible() && area->verticalScrollBar()) {
                    area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum());
                    break;
                }
            }
        });
    }

    if (parser.isSet(screenshotOption)) {
        const QString path = parser.value(screenshotOption);
        int delay = parser.value(screenshotDelayOption).toInt();
        if (delay <= 0) {
            delay = 650;
        }
        QTimer::singleShot(delay, &window, [&window, path] {
            window.grab().save(path);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}

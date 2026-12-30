// LiveMix 客户端 offscreen UI 状态测试（Qt Test + offscreen 平台）。
//
// 覆盖：ModalCard 展开状态与信号；VideoPreviewCard 的全屏/还原按钮状态与提示、
// 媒体状态 InvalidMedia / 权限错误 / 通用播放失败的状态与禁用控制条、
// 播放结束保留末帧蒙层与重播状态恢复。
// 为稳定验证播放器状态机，测试仅在本编译单元内通过访问宏读取控件/状态成员，
// 不修改 LiveMix 源码；所有控件在 QT_QPA_PLATFORM=offscreen 下构造，不依赖真实显示。

#include <QtTest>
#include <QAbstractButton>
#include <QApplication>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsItem>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMediaPlayer>
#include <QProcess>
#include <QSlider>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>
#include <QVideoFrame>

#include "media/FfmpegLocator.h"
#include "data/LlmModels.h"
#include "ui/Controls.h"
#include "ui/ModelSelect.h"
#include "ui/Overlays.h"

#define private public
#include "ui/VideoPreview.h"
#undef private

#include "TestIdentity.h"

namespace {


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

} // namespace

class TestLiveMixUi : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void modalCardExpandsAndEmitsSignal();
    void videoPreviewExpansionUpdatesControls();
    void videoPreviewInvalidMediaShowsErrorAndDisablesControls();
    void videoPreviewPermissionErrorShowsHint();
    void videoPreviewPlaybackErrorShowsMessage();
    void videoPreviewEndedStateAndReplayReset();
    void videoPreviewSeekSliderMapsClickInMilliseconds();
    void llmModelSelectDefaultsToAutoAndSelectsByKeyboard();
    void llmModelSelectSearchFiltersAndEscClosesPopup();
    void llmModelSelectReopenKeepsListLaidOut();

private:
    QTemporaryDir *m_dir = nullptr;
    QString m_videoPath;
};

void TestLiveMixUi::initTestCase()
{
    QCoreApplication::setOrganizationName(livemixTestOrg());
    QCoreApplication::setApplicationName(livemixTestApp());
    QCoreApplication::setApplicationVersion(QStringLiteral("2.1.7"));
    cleanTestPaths();
    m_dir = new QTemporaryDir();
    QVERIFY(m_dir->isValid());

    const QString ffmpeg = FfmpegLocator::ffmpegPath();
    if (ffmpeg.isEmpty()) {
        qWarning("未找到 ffmpeg，使用占位视频路径");
        m_videoPath = m_dir->filePath(QStringLiteral("placeholder.mp4"));
        return;
    }
    m_videoPath = m_dir->filePath(QStringLiteral("preview-2s.mp4"));
    QProcess process;
    process.start(ffmpeg, {
        QStringLiteral("-y"), QStringLiteral("-hide_banner"),
        QStringLiteral("-loglevel"), QStringLiteral("error"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("testsrc=size=160x120:rate=15"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100"),
        QStringLiteral("-t"), QStringLiteral("2"),
        QStringLiteral("-c:v"), QStringLiteral("libx264"),
        QStringLiteral("-preset"), QStringLiteral("ultrafast"),
        QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
        QStringLiteral("-c:a"), QStringLiteral("aac"),
        QStringLiteral("-shortest"), m_videoPath,
    });
    if (!process.waitForFinished(30000) || process.exitStatus() != QProcess::NormalExit
        || process.exitCode() != 0 || !QFileInfo::exists(m_videoPath)) {
        qWarning() << "生成测试视频失败：" << process.readAllStandardError();
        m_videoPath = m_dir->filePath(QStringLiteral("placeholder.mp4"));
    }
}

void TestLiveMixUi::cleanupTestCase()
{
    cleanTestPaths();
    delete m_dir;
    m_dir = nullptr;
}

void TestLiveMixUi::modalCardExpandsAndEmitsSignal()
{
    ModalCard card(QStringLiteral("标题"), 800);
    QVERIFY(!card.isExpandable());
    card.setExpandable(true);
    QVERIFY(card.isExpandable());
    QVERIFY(!card.isExpanded());
    QSignalSpy spy(&card, &ModalCard::expandedChanged);

    card.setExpanded(true);
    QVERIFY(card.isExpanded());
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toBool(), true);
    // 重复设置同一状态不应重复发信号。
    card.setExpanded(true);
    QCOMPARE(spy.count(), 1);

    card.setExpanded(false);
    QVERIFY(!card.isExpanded());
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(1).at(0).toBool(), false);

    // 不允许展开的卡片忽略 setExpanded。
    ModalCard fixed(QStringLiteral("固定"), 600);
    fixed.setExpanded(true);
    QVERIFY(!fixed.isExpanded());
    QCOMPARE(fixed.preferredWidth(), 600);
}

void TestLiveMixUi::videoPreviewExpansionUpdatesControls()
{
    VideoPreviewCard card(QStringLiteral("预览"), m_videoPath);
    QVERIFY(card.isExpandable());
    QVERIFY(!card.shadowEnabled());
    QVERIFY(card.m_expandButton != nullptr);
    QCOMPARE(card.m_expandButton->text(), QStringLiteral("全屏预览"));
    QVERIFY(card.m_expandButton->toolTip().contains(QStringLiteral("全屏预览")));
    QCOMPARE(card.m_expandButton->accessibleName(), QStringLiteral("全屏预览"));
    QVERIFY(card.m_videoHost != nullptr);
    QCOMPARE(card.m_videoHost->height(), 441);

    QSignalSpy spy(&card, &ModalCard::expandedChanged);
    card.setExpanded(true);
    QVERIFY(card.isExpanded());
    QCOMPARE(spy.count(), 1);
    QCOMPARE(card.m_expandButton->text(), QStringLiteral("退出全屏"));
    QVERIFY2(card.m_expandButton->toolTip().contains(QStringLiteral("退出全屏")),
             qPrintable(card.m_expandButton->toolTip()));
    QVERIFY2(card.m_expandButton->accessibleName().contains(QStringLiteral("退出全屏")),
             qPrintable(card.m_expandButton->accessibleName()));
    QVERIFY(card.m_videoHost->minimumHeight() == 180);
    QVERIFY(card.m_videoHost->maximumHeight() > 10000);
    QCOMPARE(card.m_videoHost->sizePolicy().verticalPolicy(), QSizePolicy::Expanding);

    card.setExpanded(false);
    QVERIFY(!card.isExpanded());
    QCOMPARE(spy.count(), 2);
    QCOMPARE(card.m_expandButton->text(), QStringLiteral("全屏预览"));
    QVERIFY(card.m_expandButton->toolTip().contains(QStringLiteral("全屏预览")));
    QCOMPARE(card.m_videoHost->height(), 441);
    QCOMPARE(card.m_videoHost->maximumHeight(), 441);
    QCOMPARE(card.m_videoHost->sizePolicy().verticalPolicy(), QSizePolicy::Preferred);

    // 点击按钮与按 F / 双击视频共用 toggleExpanded。
    QTest::mouseClick(card.m_expandButton, Qt::LeftButton);
    QVERIFY(card.isExpanded());
    QTest::mouseClick(card.m_expandButton, Qt::LeftButton);
    QVERIFY(!card.isExpanded());
}

void TestLiveMixUi::videoPreviewInvalidMediaShowsErrorAndDisablesControls()
{
    const QString missing = m_dir->filePath(QStringLiteral("missing-video.mp4"));
    VideoPreviewCard card(QStringLiteral("缺失"), missing);
    QVERIFY(card.m_player != nullptr);
    QVERIFY(card.m_status != nullptr);
    QVERIFY(card.m_playButton != nullptr);
    QVERIFY(card.m_slider != nullptr);
    QVERIFY(card.m_playButton->isEnabled());

    const bool invoked = QMetaObject::invokeMethod(
        card.m_player, "mediaStatusChanged", Qt::DirectConnection,
        Q_ARG(QMediaPlayer::MediaStatus, QMediaPlayer::InvalidMedia));
    QVERIFY(invoked);
    QCoreApplication::processEvents();
    QVERIFY(card.m_error);
    QVERIFY2(card.m_status->text().contains(QStringLiteral("无法播放该视频")),
             qPrintable(card.m_status->text()));
    QVERIFY(!card.m_playButton->isEnabled());
    QVERIFY(!card.m_slider->isEnabled());
    // 出错后点击播放按钮不会触发播放。
    QTest::mouseClick(card.m_playButton, Qt::LeftButton);
    QVERIFY(card.m_error);
}

void TestLiveMixUi::videoPreviewPermissionErrorShowsHint()
{
    const QString missing = m_dir->filePath(QStringLiteral("denied-video.mp4"));
    VideoPreviewCard card(QStringLiteral("权限"), missing);
    QVERIFY(card.m_player != nullptr);
    const bool invoked = QMetaObject::invokeMethod(
        card.m_player, "errorOccurred", Qt::DirectConnection,
        Q_ARG(QMediaPlayer::Error, QMediaPlayer::ResourceError),
        Q_ARG(QString, QStringLiteral("Operation not permitted")));
    QVERIFY(invoked);
    QCoreApplication::processEvents();
    QVERIFY(card.m_error);
    QVERIFY(card.m_permissionError);
    QVERIFY2(card.m_status->text().contains(QStringLiteral("无法读取视频")),
             qPrintable(card.m_status->text()));
    QVERIFY2(card.m_status->text().contains(QStringLiteral("完全磁盘访问权限")),
             qPrintable(card.m_status->text()));
    QVERIFY(!card.m_playButton->isEnabled());
}

void TestLiveMixUi::videoPreviewPlaybackErrorShowsMessage()
{
    // 使用真实可加载的视频并等待初始加载完成，避免异步的 LoadingMedia /
    // InvalidMedia 状态在注入错误后覆盖播放失败文案（Windows FFmpeg 后端较易触发）。
    VideoPreviewCard card(QStringLiteral("失败"), m_videoPath);
    QVERIFY(card.m_player != nullptr);
#if defined(Q_OS_MACOS)
    // macOS offscreen + Qt darwin 多媒体后端对本地 MP4 会一直停留在 LoadingMedia，
    // 不会发出 LoadedMedia / BufferedMedia（见 2026-12-24 macOS 稳定性测试报告）。
    // 该平台下直接注入错误即可验证错误态；真实加载回归由 Windows FFmpeg 后端覆盖。
    QTest::qWait(50);
#else
    QTRY_VERIFY_WITH_TIMEOUT(
        card.m_player->mediaStatus() == QMediaPlayer::LoadedMedia
            || card.m_player->mediaStatus() == QMediaPlayer::BufferedMedia
            || card.m_player->mediaStatus() == QMediaPlayer::EndOfMedia,
        5000);
#endif
    const bool invoked = QMetaObject::invokeMethod(
        card.m_player, "errorOccurred", Qt::DirectConnection,
        Q_ARG(QMediaPlayer::Error, QMediaPlayer::FormatError),
        Q_ARG(QString, QStringLiteral("decoder error 42")));
    QVERIFY(invoked);
    QCoreApplication::processEvents();
    QVERIFY(card.m_error);
    QVERIFY(!card.m_permissionError);
    QVERIFY2(card.m_status->text().contains(QStringLiteral("播放失败")),
             qPrintable(card.m_status->text()));
    QVERIFY2(card.m_status->text().contains(QStringLiteral("decoder error 42")),
             qPrintable(card.m_status->text()));
    QVERIFY(!card.m_playButton->isEnabled());
}

void TestLiveMixUi::videoPreviewEndedStateAndReplayReset()
{
    VideoPreviewCard card(QStringLiteral("播放"), m_videoPath);
    QVERIFY(card.m_player != nullptr);
    QVERIFY(card.m_replayOverlay != nullptr);
    QVERIFY(card.m_endFrameItem != nullptr);
    QVERIFY(!card.m_ended);
    QVERIFY(!card.m_replayOverlay->isVisible());

    // 先处理构造阶段排队的加载/播放定时器，避免其异步播放状态覆盖结束态。
    QCoreApplication::processEvents();
    // 媒体状态 EndOfMedia 触发结束态：保留画面并显示居中重播入口。
    const bool invoked = QMetaObject::invokeMethod(
        card.m_player, "mediaStatusChanged", Qt::DirectConnection,
        Q_ARG(QMediaPlayer::MediaStatus, QMediaPlayer::EndOfMedia));
    QVERIFY(invoked);
    QVERIFY(card.m_ended);
    QVERIFY(card.m_replayOverlay->isVisible());
    QCOMPARE(card.m_replayOverlay->toolTip(), QStringLiteral("点击重新播放"));
    QCOMPARE(card.m_playButton->text(), QStringLiteral("播放预览"));
    // 重复收到 EndOfMedia 不应重复处理。
    QMetaObject::invokeMethod(
        card.m_player, "mediaStatusChanged", Qt::DirectConnection,
        Q_ARG(QMediaPlayer::MediaStatus, QMediaPlayer::EndOfMedia));
    QVERIFY(card.m_ended);
    QVERIFY(card.m_replayOverlay->isVisible());

    // 重播：清除结束态、隐藏蒙层并回到从头播放意图。
    // 通过真实点击重播图元触发；MSVC 的成员函数符号修饰包含访问级别，
    // 无法像 Itanium ABI 那样通过 `#define private public` 直接调用私有方法。
    card.m_playIntent = false;
    card.resize(820, 660);
    QCoreApplication::processEvents();
    const QRectF overlayArea = card.m_replayOverlay->boundingRect();
    QVERIFY(!overlayArea.isEmpty());
    const QPointF clickPos = overlayArea.center();
    QGraphicsSceneMouseEvent press(QEvent::GraphicsSceneMousePress);
    press.setButton(Qt::LeftButton);
    press.setButtons(Qt::LeftButton);
    press.setPos(clickPos);
    press.setScenePos(clickPos);
    QVERIFY(card.m_scene->sendEvent(card.m_replayOverlay, &press));
    QGraphicsSceneMouseEvent release(QEvent::GraphicsSceneMouseRelease);
    release.setButton(Qt::LeftButton);
    release.setButtons(Qt::NoButton);
    release.setPos(clickPos);
    release.setScenePos(clickPos);
    QVERIFY(card.m_scene->sendEvent(card.m_replayOverlay, &release));
    QVERIFY(!card.m_ended);
    QVERIFY(!card.m_replayOverlay->isVisible());
    QVERIFY(card.m_playIntent);
    QVERIFY(!card.m_endFrameItem->isVisible());
}

void TestLiveMixUi::videoPreviewSeekSliderMapsClickInMilliseconds()
{
    VideoPreviewCard card(QStringLiteral("进度条"), m_videoPath);
    QVERIFY(card.m_slider != nullptr);

    // 模拟加载到一个 30 秒视频：进度条范围必须是毫秒，不能按整秒量化。
    QVERIFY(QMetaObject::invokeMethod(
        card.m_player, "durationChanged", Qt::DirectConnection,
        Q_ARG(qint64, 30000)));
    QCOMPARE(card.m_slider->minimum(), 0);
    QCOMPARE(card.m_slider->maximum(), 30000);

    QVERIFY(QMetaObject::invokeMethod(
        card.m_player, "positionChanged", Qt::DirectConnection,
        Q_ARG(qint64, 12345)));
    QCOMPARE(card.m_slider->value(), 12345);

    card.resize(820, 620);
    card.show();
    QCoreApplication::processEvents();
    // 后台可能异步上报真实视频时长，这里重新固定为 30 秒。
    QVERIFY(QMetaObject::invokeMethod(
        card.m_player, "durationChanged", Qt::DirectConnection,
        Q_ARG(qint64, 30000)));
    QSlider *slider = card.m_slider;
    slider->setEnabled(true);
    QVERIFY(slider->width() > 64);

    // 样式表固定手柄宽度 12px，手柄在轨道内移动的行程为 width - 12。
    constexpr qreal handleWidth = 12.0;
    const int span = qMax(1, qRound(slider->width() - handleWidth));

    for (qreal fraction : {0.25, 0.5, 0.75}) {
        const int x = qRound(slider->width() * fraction);
        QTest::mouseClick(slider, Qt::LeftButton, Qt::NoModifier,
                          QPoint(x, slider->height() / 2));
        const int expectPos = qBound(
            0, qRound(x - handleWidth / 2.0), span);
        const int expected = qRound(
            qreal(expectPos) * slider->maximum() / span);
        QVERIFY2(qAbs(slider->value() - expected) <= 2,
                 qPrintable(QStringLiteral("fraction=%1 x=%2 width=%3 value=%4 expected=%5")
                                .arg(fraction)
                                .arg(x)
                                .arg(slider->width())
                                .arg(slider->value())
                                .arg(expected)));
        // 手柄中心应正好落在鼠标点击位置。
        const qreal knobCenter = handleWidth / 2.0
            + qreal(slider->value() - slider->minimum())
                / qMax(1, slider->maximum() - slider->minimum()) * span;
        QVERIFY2(qAbs(knobCenter - x) <= 1.0,
                 qPrintable(QStringLiteral("fraction=%1 knobCenter=%2 click=%3")
                                .arg(fraction)
                                .arg(knobCenter)
                                .arg(x)));
    }
}

namespace {

QWidget *visibleModelPopup()
{
    for (QWidget *widget : QApplication::topLevelWidgets()) {
        if (widget->objectName() == QLatin1String("llmModelPopup")
            && widget->isVisible()) {
            return widget;
        }
    }
    return nullptr;
}

QAbstractButton *findPopupRow(QWidget *popup, const QString &text)
{
    for (QAbstractButton *button : popup->findChildren<QAbstractButton *>()) {
        if (button->text() == text) {
            return button;
        }
    }
    return nullptr;
}

} // namespace

void TestLiveMixUi::llmModelSelectDefaultsToAutoAndSelectsByKeyboard()
{
    LlmModelSelect select;
    select.resize(404, 35);
    select.show();
    QTest::qWait(20);
    QCOMPARE(select.selectedModelId(), QString());
    QCOMPARE(select.selectedLabel(), QStringLiteral("自动"));
    QCOMPARE(select.text(), QStringLiteral("自动"));
    QSignalSpy spy(&select, &LlmModelSelect::selectionChanged);

    select.openPopup();
    QTest::qWait(20);
    QWidget *popup = visibleModelPopup();
    QVERIFY(popup != nullptr);
    auto *search = popup->findChild<QLineEdit *>();
    QVERIFY(search != nullptr);
    QVERIFY(search->text().isEmpty());

    // 搜索后只保留匹配的模型行，自动选项与其它厂商行隐藏。
    QTest::keyClicks(search, QStringLiteral("deepseek"));
    QTest::qWait(10);
    QAbstractButton *pro = findPopupRow(popup, QStringLiteral("DeepSeek-V4-Pro"));
    QAbstractButton *flash =
        findPopupRow(popup, QStringLiteral("DeepSeek-V4.1-Flash"));
    QAbstractButton *gpt = findPopupRow(popup, QStringLiteral("gpt-6-luna"));
    QVERIFY(pro != nullptr && flash != nullptr && gpt != nullptr);
    QVERIFY(!pro->isHidden());
    QVERIFY(!flash->isHidden());
    QVERIFY(gpt->isHidden());
    QVERIFY(findPopupRow(popup, QStringLiteral("自动"))->isHidden());

    // 首项默认高亮；下移到第二项后回车确认。
    QTest::keyClick(search, Qt::Key_Down);
    QTest::keyClick(search, Qt::Key_Return);
    QTest::qWait(10);
    QCOMPARE(select.selectedModelId(), QStringLiteral("deepseek-flash"));
    QCOMPARE(select.selectedLabel(), QStringLiteral("DeepSeek-V4.1-Flash"));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("deepseek-flash"));
    QVERIFY(visibleModelPopup() == nullptr);

    // 再次打开会清空搜索词；Esc 只关闭下拉，不改变已选模型。
    select.openPopup();
    QTest::qWait(20);
    popup = visibleModelPopup();
    QVERIFY(popup != nullptr);
    search = popup->findChild<QLineEdit *>();
    QVERIFY(search != nullptr);
    QVERIFY(search->text().isEmpty());
    QTest::keyClick(search, Qt::Key_Escape);
    QTest::qWait(10);
    QVERIFY(visibleModelPopup() == nullptr);
    QCOMPARE(select.selectedModelId(), QStringLiteral("deepseek-flash"));
    QCOMPARE(spy.count(), 1);

    // 点击「自动」恢复默认，并发出空字符串选择。
    select.openPopup();
    QTest::qWait(20);
    popup = visibleModelPopup();
    QVERIFY(popup != nullptr);
    QAbstractButton *autoRow = findPopupRow(popup, QStringLiteral("自动"));
    QVERIFY(autoRow != nullptr);
    autoRow->click();
    QTest::qWait(10);
    QCOMPARE(select.selectedModelId(), QString());
    QCOMPARE(select.selectedLabel(), QStringLiteral("自动"));
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(1).at(0).toString(), QString());
}

void TestLiveMixUi::llmModelSelectSearchFiltersAndEscClosesPopup()
{
    LlmModelSelect select;
    select.resize(404, 35);
    select.show();
    QTest::qWait(20);

    // 程序化设置（不通知）：有效 ID 直接生效，未知 ID 回退为自动。
    QSignalSpy spy(&select, &LlmModelSelect::selectionChanged);
    select.setSelectedModelId(QStringLiteral("gemini-3.8-flash"));
    QCOMPARE(select.selectedModelId(), QStringLiteral("gemini-3.8-flash"));
    QCOMPARE(select.selectedLabel(), QStringLiteral("gemini-3.8-flash"));
    QCOMPARE(spy.count(), 0);
    select.setSelectedModelId(QStringLiteral("unknown-model"));
    QCOMPARE(select.selectedModelId(), QString());
    select.setSelectedModelId(QString());

    select.openPopup();
    QTest::qWait(20);
    QWidget *popup = visibleModelPopup();
    QVERIFY(popup != nullptr);
    auto *search = popup->findChild<QLineEdit *>();
    QVERIFY(search != nullptr);

    // 中文厂商别名（通义）可检索到阿里百炼的全部 8 个模型。
    search->setText(QStringLiteral("通义"));
    QTest::qWait(10);
    int visibleModels = 0;
    for (const LlmModels::ModelInfo &model : LlmModels::supported()) {
        QAbstractButton *row = findPopupRow(popup, model.name);
        QVERIFY(row != nullptr);
        if (!row->isHidden()) {
            ++visibleModels;
        }
    }
    QCOMPARE(visibleModels, 8);
    QVERIFY(findPopupRow(popup, QStringLiteral("gpt-6-luna"))->isHidden());
    QVERIFY(!findPopupRow(popup, QStringLiteral("qwen3.8-flash"))->isHidden());

    // 无匹配时展示空状态；清空搜索恢复全部模型。
    search->setText(QStringLiteral("no-such-model"));
    QTest::qWait(10);
    bool emptyVisible = false;
    for (QLabel *label : popup->findChildren<QLabel *>()) {
        if (label->text().contains(QStringLiteral("没有找到匹配的模型"))
            && label->isVisible()) {
            emptyVisible = true;
            break;
        }
    }
    QVERIFY(emptyVisible);
    search->clear();
    QTest::qWait(10);
    QVERIFY(!findPopupRow(popup, QStringLiteral("gpt-6-luna"))->isHidden());
    QVERIFY(!findPopupRow(popup, QStringLiteral("自动"))->isHidden());

    // 点击具体模型行完成选择并关闭下拉。
    QAbstractButton *qwen = findPopupRow(popup, QStringLiteral("qwen3.8-flash"));
    QVERIFY(qwen != nullptr);
    qwen->click();
    QTest::qWait(10);
    QCOMPARE(select.selectedModelId(), QStringLiteral("qwen3.8-flash"));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("qwen3.8-flash"));
    QVERIFY(visibleModelPopup() == nullptr);
}

void TestLiveMixUi::llmModelSelectReopenKeepsListLaidOut()
{
    LlmModelSelect select;
    select.resize(404, 35);
    select.show();
    QTest::qWait(20);

    select.openPopup();
    QTest::qWait(20);
    QWidget *popup = visibleModelPopup();
    QVERIFY(popup != nullptr);
    auto *autoRow = findPopupRow(popup, QStringLiteral("自动"));
    QVERIFY(autoRow != nullptr);
    QVERIFY(autoRow->isVisible());
    QVERIFY(autoRow->width() > 0);

    // 不选择直接关闭后再次打开：列表行必须保留有效宽度，不能显示成空列表。
    auto *search = popup->findChild<QLineEdit *>();
    QVERIFY(search != nullptr);
    QTest::keyClick(search, Qt::Key_Escape);
    QTest::qWait(20);
    QVERIFY(visibleModelPopup() == nullptr);

    select.openPopup();
    QTest::qWait(20);
    popup = visibleModelPopup();
    QVERIFY(popup != nullptr);
    autoRow = findPopupRow(popup, QStringLiteral("自动"));
    QVERIFY(autoRow != nullptr);
    QVERIFY(!autoRow->isHidden());
    QVERIFY(autoRow->width() > 0);
    QAbstractButton *flash = findPopupRow(popup, QStringLiteral("DeepSeek-V4.1-Flash"));
    QVERIFY(flash != nullptr);
    QVERIFY(!flash->isHidden());
    QVERIFY(flash->width() > 0);

    // 搜索过滤后关闭再打开：搜索词清空、全部模型恢复且布局正常。
    search = popup->findChild<QLineEdit *>();
    QVERIFY(search != nullptr);
    search->setText(QStringLiteral("deepseek"));
    QTest::qWait(20);
    QTest::keyClick(search, Qt::Key_Escape);
    QTest::qWait(20);
    QVERIFY(visibleModelPopup() == nullptr);

    select.openPopup();
    QTest::qWait(20);
    popup = visibleModelPopup();
    QVERIFY(popup != nullptr);
    search = popup->findChild<QLineEdit *>();
    QVERIFY(search != nullptr);
    QVERIFY(search->text().isEmpty());
    autoRow = findPopupRow(popup, QStringLiteral("自动"));
    QVERIFY(autoRow != nullptr);
    QVERIFY(!autoRow->isHidden());
    QVERIFY(autoRow->width() > 0);
    QAbstractButton *gpt = findPopupRow(popup, QStringLiteral("gpt-6-luna"));
    QVERIFY(gpt != nullptr);
    QVERIFY(!gpt->isHidden());
    QVERIFY(gpt->width() > 0);
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    app.setOrganizationName(livemixTestOrg());
    app.setApplicationName(livemixTestApp());
    app.setApplicationVersion(QStringLiteral("2.1.7"));
    cleanTestPaths();
    TestLiveMixUi tc;
    const int status = QTest::qExec(&tc, argc, argv);
    cleanTestPaths();
    return status;
}

#include "tst_livemix_ui.moc"

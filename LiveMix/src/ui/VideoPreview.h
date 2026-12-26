#pragma once

// 文件作用：应用内视频预览弹窗（源视频、成片与素材视频共用）。
// 使用 Qt Multimedia 播放本地视频；HLS 录像先转封装开头一小段立即播放，
// 完整文件在后台继续生成，并通过第二个播放器无缝交接，同时提供进度定位，
// 以及全屏 / 退出全屏预览（双击视频或按 F 切换，Esc 先退出全屏再关闭）。

#include "Overlays.h"

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QVideoFrame>

class QAudioOutput;
class QEvent;
class GlyphButton;
class QGraphicsItem;
class QGraphicsPixmapItem;
class QGraphicsScene;
class QGraphicsVideoItem;
class QGraphicsView;
class QLabel;
class QMediaPlayer;
class QProcess;
class QSlider;
class QVideoSink;

class VideoPreviewCard : public ModalCard
{
    Q_OBJECT

public:
    VideoPreviewCard(const QString &title, const QString &filePath,
                     QWidget *parent = nullptr);
    ~VideoPreviewCard() override;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void expansionChanged(bool expanded) override;

public:
    // 全屏进出动画期间显示静态帧并暂停视频视图刷新，动画结束后恢复实时渲染。
    void setFullscreenTransitionFrozen(bool frozen) override;

private:
    void toggleExpanded();
    void setStatus(const QString &text, bool error);
    // 播放结束后保留最后一帧并显示居中的重新播放入口。
    void showEndedState();
    void clearEndedState();
    void replayFromStart();
    void startPlayback(const QString &filePath);
    void prepareHlsPreview(const QString &playlistPath);
    void startHeadPreview(const QString &playlistPath);
    void playHeadPreview(const QString &filePath);
    void startFullPreview();
    void onFullPreviewReady();
    void setupPlaybackConnections(QMediaPlayer *player);
    void preloadFullPreview();
    void beginFullPreviewHandoff();
    void scheduleHandoffPoll(int generation);
    void handoffToFullPreview(bool resume);
    void abortFullPreviewHandoff(bool markPending);
    void discardPreloadPlayer();
    void verifyFullPreviewPosition(int attempt);
    void updateVideoGeometry();
#ifdef Q_OS_WIN
    // 解除全屏转场冻结后，等视频视图画出并呈现首帧实时画面再隐藏冻结帧层。
    void finishTransitionReveal();
#endif

    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audio = nullptr;
    QWidget *m_videoHost = nullptr;
    QWidget *m_freezeLayer = nullptr;   // 全屏转场期间覆盖视频区的静态帧层
    bool m_transitionFrozen = false;
#ifdef Q_OS_WIN
    // 解除冻结后等待视频视图呈现一帧实时画面的状态。
    bool m_revealPending = false;
    bool m_revealPainted = false;
    int m_revealGeneration = 0;
    QMetaObject::Connection m_revealConnection;
#endif
    GlyphButton *m_expandButton = nullptr;
    // 全屏时「退出全屏」按钮的按下跟踪（松手后延迟触发，与 Esc 路径保持一致）。
    bool m_expandButtonPressed = false;
    // 完整预览在后台预加载到的第二个播放器；切换时直接交换输出，避免换源卡顿。
    QMediaPlayer *m_preloadPlayer = nullptr;
    QAudioOutput *m_preloadAudio = nullptr;
    QVideoSink *m_preloadSink = nullptr;
    QGraphicsView *m_view = nullptr;
    QGraphicsScene *m_scene = nullptr;
    QGraphicsVideoItem *m_videoItem = nullptr;
    QGraphicsPixmapItem *m_endFrameItem = nullptr;
    QVideoFrame m_lastVideoFrame;
    QImage m_endFrameImage;
    QGraphicsItem *m_replayOverlay = nullptr;
    bool m_ended = false;
    QSlider *m_slider = nullptr;
    QLabel *m_current = nullptr;
    QLabel *m_duration = nullptr;
    QLabel *m_status = nullptr;
    GlyphButton *m_playButton = nullptr;
    QProcess *m_prepare = nullptr;      // 开头预览（前 60 秒）的转封装进程
    QProcess *m_fullPrepare = nullptr;  // 完整预览的后台转封装进程
    QString m_filePath;
    QString m_hlsPlaylistPath;
    QString m_hlsFullCachePath;
    QString m_prepareTempPath;
    QString m_fullTempPath;
    QByteArray m_prepareOutput;
    QByteArray m_fullOutput;
    qint64 m_prepareDurationMs = 0;
    qint64 m_switchPositionMs = 0;
    qint64 m_seekTargetMs = -1;
    qint64 m_lastKnownPositionMs = 0;
    bool m_headPreviewActive = false;
    bool m_fullPrepareScheduled = false;
    bool m_preloadReady = false;
    // 追帧交接进行中：完整预览在后台播放并逐渐追上开头预览的实时位置。
    bool m_handoffActive = false;
    int m_handoffGeneration = 0;
    qint64 m_handoffTargetMs = 0;
    // 暂停交接后短暂播放以渲染首帧，期间不切换播放按钮图标。
    bool m_holdPausedFrame = false;
    // 用户的播放意图：开头预览自然播完（EndOfMedia）后切换完整预览仍应续播，
    // 用户主动暂停时切换后保持暂停。
    bool m_playIntent = true;
    bool m_pendingFullSwitch = false;
    bool m_switchPositionGuardCancelled = false;
    bool m_seeking = false;
    bool m_error = false;
    // 最近一次加载失败是否由文件访问权限（macOS TCC）导致，用于区分错误文案。
    bool m_permissionError = false;
};

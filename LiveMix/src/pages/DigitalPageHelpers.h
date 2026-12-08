#pragma once

// 数字人口播页面共用的局部控件构造工具，视觉参数与其它工作室页面一致。

#include "../data/DigitalData.h"
#include "../ui/Icons.h"

#include <QColor>
#include <QString>
#include <QStringList>

#include <functional>

class QLabel;
class QWidget;

namespace Studio {
class VoiceOrbWidget;
}

namespace DigitalUi {

QString cssColor(const QColor &color);
QLabel *monoLabel(const QString &text, int pixelSize, const QColor &color,
                  QWidget *parent);
QWidget *iconCircle(Icons::Glyph glyph, int size, const QColor &foreground,
                    const QColor &background, const QColor &border,
                    QWidget *parent);
QWidget *softPill(Icons::Glyph glyph, const QString &text,
                  const QColor &foreground, const QColor &background,
                  const QColor &border, QWidget *parent);
QWidget *bullet(const QString &text, const QColor &color, QWidget *parent);
QWidget *sectionHeading(const QString &title, const QString &hint,
                        QWidget *right, QWidget *parent);
QWidget *copyButton(const QString &label, std::function<void()> onCopy,
                    QWidget *parent);
QWidget *generationPill(QLabel **valueLabel, QWidget *parent);
QWidget *infoPanel(const QString &title, Icons::Glyph glyph, QWidget *content,
                   QWidget *parent);
// 圆形对勾角标（选中状态）：用于形象、音色与模板。
QWidget *checkBadge(int size, const QColor &fill, QWidget *parent);
// qrc 中的示例音需要先释放到缓存目录，QMediaPlayer 才能直接播放。
QString sampleAudioLocalPath(const QString &voiceId);
Studio::VoiceOrbWidget *voiceOrb(const DigitalData::DigitalVoice &voice,
                                 int size, QWidget *parent);
QString highlightedScriptHtml(const QString &line, const QStringList &keywords);

} // namespace DigitalUi

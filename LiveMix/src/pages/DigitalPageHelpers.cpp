#include "DigitalPageHelpers.h"

#include "../app/ApplicationStyle.h"
#include "../ui/Controls.h"
#include "../ui/Icons.h"
#include "../ui/StudioPosters.h"
#include "../ui/StudioWidgets.h"
#include "../ui/WindowChrome.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace DigitalUi {

QString cssColor(const QColor &color)
{
    return color.name(QColor::HexArgb);
}

QLabel *monoLabel(const QString &text, int pixelSize, const QColor &color,
                  QWidget *parent)
{
    auto *label = Ui::label(text, pixelSize, QFont::Normal, color, parent);
    label->setFont(Theme::monoFont(pixelSize));
    return label;
}

QWidget *iconCircle(Icons::Glyph glyph, int size, const QColor &foreground,
                    const QColor &background, const QColor &border,
                    QWidget *parent)
{
    auto *host = new QWidget(parent);
    host->setFixedSize(size, size);
    host->setObjectName(QStringLiteral("digitalIconCircle"));
    host->setStyleSheet(
        QStringLiteral("#digitalIconCircle { background:%1; border:1px solid %2;"
                       " border-radius:%3px; }")
            .arg(cssColor(background), cssColor(border))
            .arg(size / 2));
    auto *layout = new QHBoxLayout(host);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(Studio::iconLabel(glyph, qMax(9, qRound(size * 0.48)),
                                        foreground, host),
                      0, Qt::AlignCenter);
    return host;
}

QWidget *softPill(Icons::Glyph glyph, const QString &text,
                  const QColor &foreground, const QColor &background,
                  const QColor &border, QWidget *parent)
{
    auto *host = new QWidget(parent);
    host->setObjectName(QStringLiteral("digitalSoftPill"));
    host->setStyleSheet(
        QStringLiteral("#digitalSoftPill { background:%1; border:1px solid %2;"
                       " border-radius:9px; }")
            .arg(cssColor(background), cssColor(border)));
    auto *layout = new QHBoxLayout(host);
    layout->setContentsMargins(8, 2, 8, 2);
    layout->setSpacing(4);
    layout->addWidget(Studio::iconLabel(glyph, 10, foreground, host), 0,
                      Qt::AlignVCenter);
    layout->addWidget(Ui::label(text, 9, QFont::Medium, foreground, host));
    host->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return host;
}

QWidget *bullet(const QString &text, const QColor &color, QWidget *parent)
{
    auto *row = new QWidget(parent);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    layout->addWidget(Studio::iconLabel(Icons::Glyph::Check, 10, color, row), 0,
                      Qt::AlignVCenter);
    layout->addWidget(Ui::label(text, 10, QFont::Normal, Theme::Text3, row));
    layout->addStretch(1);
    return row;
}

QWidget *sectionHeading(const QString &title, const QString &hint,
                        QWidget *right, QWidget *parent)
{
    auto *row = new QWidget(parent);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    layout->addWidget(Ui::label(title, 13, QFont::DemiBold, Theme::Text1, row));
    if (!hint.isEmpty()) {
        layout->addWidget(Ui::label(hint, 10, QFont::Normal, Theme::Text3, row));
    }
    layout->addStretch(1);
    if (right) {
        layout->addWidget(right, 0, Qt::AlignVCenter);
    }
    return row;
}

QWidget *copyButton(const QString &label, std::function<void()> onCopy,
                    QWidget *parent)
{
    auto *button = new GlyphButton(Icons::Glyph::Copy, 18, parent);
    button->setGlyphSize(11);
    button->setColors(Theme::Text3, Theme::Primary);
    button->setToolTipText(QStringLiteral("复制%1").arg(label));
    QObject::connect(button, &QAbstractButton::clicked, button,
                     [onCopy = std::move(onCopy)] {
                         if (onCopy) {
                             onCopy();
                         }
                     });
    return button;
}

QWidget *generationPill(QLabel **valueLabel, QWidget *parent)
{
    auto *host = new QWidget(parent);
    host->setObjectName(QStringLiteral("digitalGenerationPill"));
    host->setStyleSheet(
        QStringLiteral("#digitalGenerationPill { background:%1; border:1px solid %2;"
                       " border-radius:5px; }")
            .arg(Theme::Surface2.name(), Theme::Border.name()));
    host->setFixedHeight(21);
    auto *layout = new QHBoxLayout(host);
    layout->setContentsMargins(8, 0, 8, 0);
    layout->setSpacing(6);
    layout->addWidget(Studio::iconLabel(Icons::Glyph::Clock, 12, Theme::Text3,
                                        host));
    layout->addWidget(Ui::label(QStringLiteral("生成时间"), 10, QFont::Normal,
                                Theme::Text3, host));
    auto *value = monoLabel(QString(), 9, Theme::Text1, host);
    layout->addWidget(value);
    if (valueLabel) {
        *valueLabel = value;
    }
    return host;
}

QWidget *infoPanel(const QString &title, Icons::Glyph glyph, QWidget *content,
                   QWidget *parent)
{
    auto *box = new QWidget(parent);
    box->setObjectName(QStringLiteral("digitalInfoPanel"));
    box->setStyleSheet(
        QStringLiteral("#digitalInfoPanel { background:%1; border:1px solid %2;"
                       " border-radius:7px; }")
            .arg(Theme::Surface1.name(), Theme::Border.name()));
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(4);
    auto *header = new QWidget(box);
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(4);
    headerLayout->addWidget(Studio::iconLabel(glyph, 10, Theme::Ai, header));
    headerLayout->addWidget(Ui::label(title, 9, QFont::Normal, Theme::Text3,
                                      header));
    headerLayout->addStretch(1);
    layout->addWidget(header);
    layout->addWidget(content);
    return box;
}

QWidget *checkBadge(int size, const QColor &fill, QWidget *parent)
{
    auto *host = new QWidget(parent);
    host->setFixedSize(size, size);
    host->setObjectName(QStringLiteral("digitalCheckBadge"));
    host->setStyleSheet(
        QStringLiteral("#digitalCheckBadge { background:%1; border:1px solid %1;"
                       " border-radius:%2px; }")
            .arg(fill.name())
            .arg(size / 2));
    auto *layout = new QHBoxLayout(host);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(Studio::iconLabel(Icons::Glyph::Check,
                                        qMax(6, qRound(size * 0.56)),
                                        Theme::OnAccent, host),
                      0, Qt::AlignCenter);
    return host;
}

QString sampleAudioLocalPath(const QString &voiceId)
{
    QFile resource(QStringLiteral(":/audio/doubao/%1.mp3").arg(voiceId));
    if (!resource.exists() || !resource.open(QIODevice::ReadOnly)) {
        return QString();
    }
    const QByteArray data = resource.readAll();
    resource.close();
    if (data.isEmpty()) {
        return QString();
    }
    QString cacheDir =
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheDir.isEmpty()) {
        cacheDir = QDir::tempPath();
    }
    cacheDir = QDir(cacheDir).filePath(QStringLiteral("voice-samples"));
    if (!QDir().mkpath(cacheDir)) {
        return QString();
    }
    const QString path = QDir(cacheDir).filePath(voiceId + QStringLiteral(".mp3"));
    if (QFileInfo::exists(path) && QFileInfo(path).size() == data.size()) {
        return path;
    }
    QFile target(path);
    if (!target.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return QString();
    }
    if (target.write(data) != data.size()) {
        target.close();
        return QString();
    }
    target.close();
    return path;
}

Studio::VoiceOrbWidget *voiceOrb(const DigitalData::DigitalVoice &voice,
                                 int size, QWidget *parent)
{
    return new Studio::VoiceOrbWidget(DigitalData::toMixcutVoice(voice), size,
                                      parent);
}

QString highlightedScriptHtml(const QString &line, const QStringList &keywords)
{
    if (keywords.isEmpty()) {
        return line.toHtmlEscaped();
    }
    QStringList active;
    for (const QString &keyword : keywords) {
        if (!keyword.isEmpty() && line.contains(keyword)) {
            active.append(QRegularExpression::escape(keyword));
        }
    }
    if (active.isEmpty()) {
        return line.toHtmlEscaped();
    }
    const QRegularExpression pattern(active.join(QLatin1Char('|')));
    QString html;
    int last = 0;
    auto it = pattern.globalMatch(line);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        if (match.capturedStart() > last) {
            html += line.mid(last, match.capturedStart() - last).toHtmlEscaped();
        }
        html += QStringLiteral(
                    "<span style=\"color:%1;font-weight:600;\">%2</span>")
                    .arg(Theme::Ai.name(),
                         match.captured(0).toHtmlEscaped());
        last = match.capturedEnd();
    }
    if (last < line.size()) {
        html += line.mid(last).toHtmlEscaped();
    }
    return html;
}

} // namespace DigitalUi

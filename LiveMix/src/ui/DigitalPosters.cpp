#include "DigitalPosters.h"

#include "Icons.h"

#include "../app/ApplicationStyle.h"

#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QTextDocument>

#include <memory>

#include <cmath>

namespace Studio {
namespace {

struct LookPalette {
    QColor bg0;
    QColor bg1;
    QColor skin;
    QColor skinShade;
    QColor hair;
    QColor top;
    QColor topShade;
    QColor accent;
    QColor lip;
};

LookPalette paletteFor(DigitalData::AvatarLook look)
{
    switch (look) {
    case DigitalData::AvatarLook::Kai:
        return {QColor(QStringLiteral("#1B2637")), QColor(QStringLiteral("#090F17")),
                QColor(QStringLiteral("#E3B08E")), QColor(QStringLiteral("#B97F5E")),
                QColor(QStringLiteral("#211B18")), QColor(QStringLiteral("#2C3647")),
                QColor(QStringLiteral("#1A222E")), QColor(QStringLiteral("#7FB3E8")),
                QColor(QStringLiteral("#9A5F55"))};
    case DigitalData::AvatarLook::Mei:
        return {QColor(QStringLiteral("#37243A")), QColor(QStringLiteral("#150E18")),
                QColor(QStringLiteral("#F1C6B3")), QColor(QStringLiteral("#CC957F")),
                QColor(QStringLiteral("#3A232B")), QColor(QStringLiteral("#F2E6DE")),
                QColor(QStringLiteral("#C4AFA2")), QColor(QStringLiteral("#D8A8DC")),
                QColor(QStringLiteral("#C96F84"))};
    case DigitalData::AvatarLook::Luna:
    default:
        return {QColor(QStringLiteral("#302738")), QColor(QStringLiteral("#100D15")),
                QColor(QStringLiteral("#EFC3A8")), QColor(QStringLiteral("#C99273")),
                QColor(QStringLiteral("#2A1F22")), QColor(QStringLiteral("#E8DACD")),
                QColor(QStringLiteral("#B9A28E")), QColor(QStringLiteral("#FFB27A")),
                QColor(QStringLiteral("#C9726E"))};
    }
}

void applyLookScale(QPainter &painter, const QRectF &rect, qreal viewWidth,
                    qreal viewHeight, qreal viewAnchorX, qreal viewAnchorY)
{
    const qreal scale =
        qMax(rect.width() / viewWidth, rect.height() / viewHeight);
    painter.translate(rect.center());
    painter.scale(scale, scale);
    painter.translate(-viewAnchorX, -viewAnchorY);
}

QPainterPath hairBackDigital(DigitalData::AvatarLook look, const LookPalette &palette)
{
    Q_UNUSED(palette);
    QPainterPath path;
    if (look == DigitalData::AvatarLook::Kai) {
        path.moveTo(96, 174);
        path.cubicTo(93, 104, 117, 64, 150, 64);
        path.cubicTo(183, 64, 207, 104, 204, 174);
        path.lineTo(195, 188);
        path.cubicTo(186, 146, 174, 130, 150, 130);
        path.cubicTo(126, 130, 114, 146, 105, 188);
        path.closeSubpath();
    } else if (look == DigitalData::AvatarLook::Mei) {
        path.moveTo(80, 190);
        path.cubicTo(71, 86, 107, 40, 150, 40);
        path.cubicTo(193, 40, 229, 86, 220, 190);
        path.lineTo(235, 346);
        path.cubicTo(212, 363, 185, 371, 150, 371);
        path.cubicTo(115, 371, 88, 363, 65, 346);
        path.closeSubpath();
    } else {
        path.moveTo(84, 194);
        path.cubicTo(76, 96, 109, 48, 150, 48);
        path.cubicTo(191, 48, 224, 96, 216, 194);
        path.lineTo(226, 294);
        path.cubicTo(205, 311, 180, 319, 150, 319);
        path.cubicTo(120, 319, 95, 311, 74, 294);
        path.closeSubpath();
    }
    return path;
}

QPainterPath hairFrontDigital(DigitalData::AvatarLook look)
{
    QPainterPath path;
    if (look == DigitalData::AvatarLook::Kai) {
        path.moveTo(97, 160);
        path.cubicTo(97, 104, 117, 72, 150, 72);
        path.cubicTo(180, 72, 200, 98, 203, 152);
        path.cubicTo(191, 122, 177, 108, 157, 106);
        path.cubicTo(138, 104, 120, 120, 97, 160);
        path.closeSubpath();
    } else if (look == DigitalData::AvatarLook::Mei) {
        path.moveTo(87, 173);
        path.cubicTo(83, 95, 111, 57, 150, 57);
        path.cubicTo(189, 57, 217, 95, 213, 173);
        path.cubicTo(203, 125, 197, 107, 182, 97);
        path.cubicTo(174, 91, 164, 89, 150, 89);
        path.cubicTo(136, 89, 126, 91, 118, 97);
        path.cubicTo(103, 107, 97, 125, 87, 173);
        path.closeSubpath();
    } else {
        path.moveTo(88, 170);
        path.cubicTo(84, 98, 110, 58, 150, 58);
        path.cubicTo(190, 58, 216, 98, 212, 170);
        path.cubicTo(204, 130, 194, 110, 178, 102);
        path.cubicTo(164, 96, 150, 102, 136, 106);
        path.cubicTo(116, 112, 98, 116, 88, 170);
        path.closeSubpath();
    }
    return path;
}

QPainterPath studioHairBack(DigitalData::AvatarLook look)
{
    QPainterPath path;
    if (look == DigitalData::AvatarLook::Mei) {
        path.moveTo(262, 136);
        path.cubicTo(254, 48, 286, 10, 320, 10);
        path.cubicTo(354, 10, 386, 48, 378, 136);
        path.lineTo(392, 278);
        path.cubicTo(372, 293, 348, 300, 320, 300);
        path.cubicTo(292, 300, 268, 293, 248, 278);
        path.closeSubpath();
    } else if (look == DigitalData::AvatarLook::Kai) {
        path.moveTo(274, 154);
        path.cubicTo(270, 84, 294, 50, 320, 50);
        path.cubicTo(346, 50, 370, 84, 366, 154);
        path.lineTo(361, 176);
        path.cubicTo(352, 136, 341, 120, 320, 120);
        path.cubicTo(299, 120, 288, 136, 279, 176);
        path.closeSubpath();
    } else {
        path.moveTo(268, 158);
        path.cubicTo(261, 78, 290, 40, 320, 40);
        path.cubicTo(350, 40, 379, 78, 372, 158);
        path.lineTo(381, 240);
        path.cubicTo(364, 254, 344, 260, 320, 260);
        path.cubicTo(296, 260, 276, 254, 259, 240);
        path.closeSubpath();
    }
    return path;
}

QPainterPath studioHairFront(DigitalData::AvatarLook look)
{
    QPainterPath path;
    if (look == DigitalData::AvatarLook::Kai) {
        path.moveTo(277, 138);
        path.cubicTo(276, 90, 294, 62, 320, 62);
        path.cubicTo(346, 62, 364, 90, 363, 138);
        path.cubicTo(356, 112, 346, 99, 332, 94);
        path.cubicTo(323, 91, 313, 94, 305, 97);
        path.cubicTo(292, 102, 283, 110, 277, 138);
        path.closeSubpath();
    } else if (look == DigitalData::AvatarLook::Mei) {
        path.moveTo(270, 148);
        path.cubicTo(266, 86, 290, 56, 320, 56);
        path.cubicTo(350, 56, 374, 86, 370, 148);
        path.cubicTo(362, 110, 357, 96, 345, 88);
        path.cubicTo(339, 84, 330, 82, 320, 82);
        path.cubicTo(310, 82, 301, 84, 295, 88);
        path.cubicTo(283, 96, 278, 110, 270, 148);
        path.closeSubpath();
    } else {
        path.moveTo(271, 146);
        path.cubicTo(267, 88, 289, 58, 320, 58);
        path.cubicTo(351, 58, 373, 88, 369, 146);
        path.cubicTo(362, 114, 354, 98, 341, 92);
        path.cubicTo(330, 87, 319, 92, 308, 95);
        path.cubicTo(292, 100, 278, 103, 271, 146);
        path.closeSubpath();
    }
    return path;
}

QString layoutLabel(DigitalData::TemplateLayout layout)
{
    switch (layout) {
    case DigitalData::TemplateLayout::Business:
        return QStringLiteral("BUSINESS INSIGHT");
    case DigitalData::TemplateLayout::Finance:
        return QStringLiteral("MARKET VIEW");
    case DigitalData::TemplateLayout::Knowledge:
    default:
        return QStringLiteral("CHAPTER 01");
    }
}

struct PosterScale {
    qreal pad;
    qreal chip;
    qreal title;
    qreal caption;
    qreal meta;
    qreal gap;
};

PosterScale scaleFor(int size)
{
    if (size <= 0) {
        return {8, 5.4, 11.5, 7.4, 5.2, 5};
    }
    if (size >= 2) {
        return {16, 9, 27, 13.5, 9, 9};
    }
    return {12, 7, 19, 10.5, 7, 7};
}

QFont posterFont(const DigitalData::DigitalTemplate &tmpl, qreal pixelSize, int weight)
{
    QFont font = Theme::font(qMax(1, qRound(pixelSize)), weight);
    if (tmpl.layout == DigitalData::TemplateLayout::Business) {
        QFont serif(QStringLiteral("Songti SC"));
        serif.setStyleHint(QFont::Serif);
        serif.setPixelSize(qMax(1, qRound(pixelSize)));
        serif.setWeight(static_cast<QFont::Weight>(weight));
        font = serif;
    } else if (tmpl.layout == DigitalData::TemplateLayout::Finance) {
        font = Theme::monoFont(qMax(1, qRound(pixelSize)), weight);
    }
    return font;
}

qreal documentHeight(const QTextDocument &document)
{
    return document.size().height();
}

std::unique_ptr<QTextDocument> makeDocument(const QString &html, const QFont &font,
                                            qreal maxWidth)
{
    auto document = std::make_unique<QTextDocument>();
    document->setDocumentMargin(0);
    document->setDefaultFont(font);
    document->setTextWidth(maxWidth);
    document->setHtml(html);
    return document;
}

QString htmlText(const QString &text, const QColor &color)
{
    return QStringLiteral("<span style=\"color:%1;\">%2</span>")
        .arg(color.name(), text.toHtmlEscaped());
}

QString captionHtml(const QString &text, const QString &highlight,
                    const QColor &base)
{
    if (highlight.isEmpty() || !text.contains(highlight)) {
        return htmlText(text, base);
    }
    QStringList parts = text.split(highlight);
    QString html;
    for (int index = 0; index < parts.size(); ++index) {
        html += htmlText(parts.at(index), base);
        if (index < parts.size() - 1) {
            html += QStringLiteral(
                        "<span style=\"color:#FFC24B;font-weight:600;\">%1</span>")
                        .arg(highlight.toHtmlEscaped());
        }
    }
    return html;
}

void drawDocument(QPainter &painter, QTextDocument &document,
                  const QPointF &topLeft)
{
    painter.save();
    painter.translate(topLeft);
    document.drawContents(&painter,
                          QRectF(0, 0, document.textWidth(),
                                 document.size().height()));
    painter.restore();
}

void drawMiniWave(QPainter &painter, const QRectF &rect, const QColor &color,
                  int bars = 7)
{
    const qreal barWidth = qMax<qreal>(1.0, rect.width() / (bars * 2.0 - 1.0));
    const qreal spacing = barWidth;
    for (int index = 0; index < bars; ++index) {
        const int heightPercent = 22 + (index * 37) % 66;
        const qreal height = rect.height() * heightPercent / 100.0;
        const QRectF bar(rect.left() + index * (barWidth + spacing),
                         rect.center().y() - height / 2.0, barWidth, height);
        QColor barColor = color;
        barColor.setAlphaF(0.86);
        painter.fillRect(bar, barColor);
    }
}

} // namespace

void paintDigitalAvatar(QPainter &painter, const QRectF &rect,
                        DigitalData::AvatarLook look, bool dim)
{
    if (rect.width() < 4 || rect.height() < 4) {
        return;
    }
    const LookPalette palette = paletteFor(look);

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setClipRect(rect);
    applyLookScale(painter, rect, 300, 400, 150, 200);

    QLinearGradient background(0, 0, 300, 400);
    background.setColorAt(0, palette.bg0);
    background.setColorAt(1, palette.bg1);
    painter.fillRect(QRectF(0, 0, 300, 400), background);

    QRadialGradient glow(150, 160, 152);
    QColor glowColor = palette.accent;
    glowColor.setAlphaF(0.42);
    glow.setColorAt(0, glowColor);
    QColor glowEdge = palette.accent;
    glowEdge.setAlpha(0);
    glow.setColorAt(1, glowEdge);
    painter.fillRect(QRectF(0, 0, 300, 400), glow);

    painter.setBrush(Qt::NoBrush);
    QColor accentLine = palette.accent;
    accentLine.setAlphaF(0.2);
    painter.setPen(QPen(accentLine, 1.0));
    painter.drawEllipse(QPointF(150, 158), 108, 108);
    accentLine.setAlphaF(0.08);
    painter.setPen(QPen(accentLine, 1.0));
    painter.drawEllipse(QPointF(150, 158), 124, 124);

    painter.setPen(QPen(QColor(255, 255, 255, 10), 1.0));
    painter.drawLine(QPointF(0, 86), QPointF(300, 86));
    painter.drawLine(QPointF(0, 196), QPointF(300, 196));
    painter.drawLine(QPointF(0, 306), QPointF(300, 306));
    painter.drawLine(QPointF(76, 0), QPointF(76, 400));
    painter.drawLine(QPointF(224, 0), QPointF(224, 400));
    painter.setPen(Qt::NoPen);
    QColor accentPanel = palette.accent;
    accentPanel.setAlphaF(0.045);
    painter.fillRect(QRectF(236, 26, 34, 150), accentPanel);
    painter.fillRect(QRectF(28, 58, 18, 210), QColor(255, 255, 255, 7));

    painter.setBrush(palette.hair);
    painter.drawPath(hairBackDigital(look, palette));

    QLinearGradient jacket(34, 287, 266, 400);
    jacket.setColorAt(0, palette.top);
    jacket.setColorAt(1, palette.topShade);
    painter.setBrush(jacket);
    QPainterPath shoulders;
    shoulders.moveTo(34, 400);
    shoulders.cubicTo(39, 320, 86, 287, 150, 287);
    shoulders.cubicTo(214, 287, 261, 320, 266, 400);
    shoulders.closeSubpath();
    painter.drawPath(shoulders);

    painter.setBrush(palette.skinShade);
    painter.setOpacity(0.7);
    QPainterPath neck;
    neck.moveTo(126, 272);
    neck.lineTo(174, 272);
    neck.lineTo(174, 314);
    neck.cubicTo(174, 329, 126, 329, 126, 314);
    neck.closeSubpath();
    painter.drawPath(neck);
    painter.setOpacity(1.0);

    QColor chestShade = palette.bg1;
    chestShade.setAlphaF(0.34);
    painter.setBrush(chestShade);
    QPainterPath chest;
    chest.moveTo(116, 305);
    chest.cubicTo(126, 292, 138, 286, 150, 286);
    chest.cubicTo(162, 286, 174, 292, 184, 305);
    chest.lineTo(170, 400);
    chest.lineTo(130, 400);
    chest.closeSubpath();
    painter.drawPath(chest);
    QColor stripe = palette.top;
    stripe.setAlphaF(0.4);
    painter.setBrush(stripe);
    QPainterPath center;
    center.moveTo(150, 306);
    center.lineTo(166, 400);
    center.lineTo(134, 400);
    center.closeSubpath();
    painter.drawPath(center);

    if (look == DigitalData::AvatarLook::Kai) {
        painter.setBrush(QColor(233, 238, 246, 230));
        QPainterPath shirt;
        shirt.moveTo(116, 298);
        shirt.lineTo(150, 348);
        shirt.lineTo(184, 298);
        shirt.lineTo(175, 400);
        shirt.lineTo(125, 400);
        shirt.closeSubpath();
        painter.drawPath(shirt);
        QColor shirtCenter = palette.bg1;
        shirtCenter.setAlphaF(0.45);
        painter.setBrush(shirtCenter);
        QPainterPath shirtStripe;
        shirtStripe.moveTo(150, 348);
        shirtStripe.lineTo(162, 400);
        shirtStripe.lineTo(138, 400);
        shirtStripe.closeSubpath();
        painter.drawPath(shirtStripe);
        QColor shirtSide = palette.topShade;
        shirtSide.setAlphaF(0.62);
        painter.setBrush(shirtSide);
        QPainterPath side;
        side.moveTo(117, 299);
        side.lineTo(150, 347);
        side.lineTo(141, 400);
        side.lineTo(128, 400);
        side.closeSubpath();
        painter.drawPath(side);
        QPainterPath sideRight;
        sideRight.moveTo(183, 299);
        sideRight.lineTo(150, 347);
        sideRight.lineTo(159, 400);
        sideRight.lineTo(172, 400);
        sideRight.closeSubpath();
        painter.drawPath(sideRight);
    }

    QLinearGradient skin(100, 106, 210, 254);
    skin.setColorAt(0, palette.skin);
    skin.setColorAt(1, palette.skinShade);
    painter.setBrush(skin);
    painter.drawEllipse(QPointF(150, 180), 58, 74);
    painter.setBrush(palette.skin);
    painter.setOpacity(0.8);
    painter.drawEllipse(QPointF(93, 182), 9, 15);
    painter.setOpacity(0.62);
    painter.drawEllipse(QPointF(207, 182), 9, 15);
    painter.setOpacity(1.0);

    painter.setBrush(palette.hair);
    painter.drawPath(hairFrontDigital(look));

    if (look == DigitalData::AvatarLook::Mei) {
        painter.setPen(QPen(palette.hair, 14, Qt::SolidLine, Qt::RoundCap));
        painter.setOpacity(0.82);
        QPainterPath strand;
        strand.moveTo(84, 204);
        strand.cubicTo(78, 256, 82, 300, 92, 336);
        painter.drawPath(strand);
        QPainterPath strandRight;
        strandRight.moveTo(216, 204);
        strandRight.cubicTo(222, 256, 218, 300, 208, 336);
        painter.drawPath(strandRight);
        painter.setOpacity(1.0);
    }

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(palette.hair, 2.2, Qt::SolidLine, Qt::RoundCap));
    painter.setOpacity(0.4);
    painter.drawLine(QPointF(119, 158), QPointF(135, 158));
    painter.drawLine(QPointF(165, 158), QPointF(181, 158));
    painter.setOpacity(0.78);
    painter.setPen(QPen(palette.hair, 2.6, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPointF(120, 174), QPointF(134, 174));
    painter.drawLine(QPointF(166, 174), QPointF(180, 174));
    painter.setOpacity(0.5);
    painter.setPen(QPen(palette.skinShade, 2.0, Qt::SolidLine, Qt::RoundCap));
    QPainterPath nose;
    nose.moveTo(150, 184);
    nose.cubicTo(148, 192, 149, 197, 153, 200);
    painter.drawPath(nose);
    painter.setOpacity(0.85);
    painter.setPen(QPen(palette.lip, 2.6, Qt::SolidLine, Qt::RoundCap));
    QPainterPath mouth;
    mouth.moveTo(139, 212);
    mouth.cubicTo(146, 217, 154, 217, 161, 212);
    painter.drawPath(mouth);
    painter.setOpacity(1.0);

    painter.setPen(Qt::NoPen);
    QColor blush = palette.lip;
    blush.setAlphaF(0.12);
    painter.setBrush(blush);
    painter.drawEllipse(QPointF(112, 196), 13, 6);
    QColor blushRight = palette.lip;
    blushRight.setAlphaF(0.1);
    painter.setBrush(blushRight);
    painter.drawEllipse(QPointF(188, 196), 13, 6);

    if (look == DigitalData::AvatarLook::Kai) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(palette.hair, 2.0, Qt::SolidLine, Qt::RoundCap));
        painter.setOpacity(0.16);
        QPainterPath noseShadow;
        noseShadow.moveTo(137, 195);
        noseShadow.cubicTo(141, 197, 145, 197, 149, 195);
        painter.drawPath(noseShadow);
        painter.setOpacity(1.0);
    }

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(palette.skinShade, 2.0, Qt::SolidLine, Qt::RoundCap));
    painter.setOpacity(0.3);
    QPainterPath chin;
    chin.moveTo(150, 226);
    chin.cubicTo(154, 229, 159, 229, 163, 226);
    painter.drawPath(chin);
    painter.setOpacity(1.0);

    if (look == DigitalData::AvatarLook::Kai) {
        QColor beard = palette.hair;
        beard.setAlphaF(0.09);
        painter.setBrush(beard);
        painter.setPen(Qt::NoPen);
        QPainterPath jaw;
        jaw.moveTo(125, 216);
        jaw.cubicTo(131, 233, 140, 243, 150, 243);
        jaw.cubicTo(160, 243, 169, 234, 175, 216);
        jaw.cubicTo(169, 241, 161, 255, 150, 255);
        jaw.cubicTo(139, 255, 131, 241, 125, 216);
        jaw.closeSubpath();
        painter.drawPath(jaw);
    }

    painter.setBrush(QColor(QStringLiteral("#0D1118")));
    QPainterPath earpiece;
    earpiece.moveTo(190, 300);
    earpiece.lineTo(197, 303);
    earpiece.lineTo(197, 318);
    earpiece.lineTo(190, 321);
    earpiece.closeSubpath();
    painter.drawPath(earpiece);
    painter.setBrush(palette.accent);
    painter.drawEllipse(QPointF(193.5, 306), 1.7, 1.7);

    if (look != DigitalData::AvatarLook::Kai) {
        painter.setOpacity(0.9);
        painter.drawEllipse(QPointF(93, 206), 2.6, 2.6);
        painter.drawEllipse(QPointF(207, 206), 2.6, 2.6);
        painter.setOpacity(1.0);
    }

    painter.setBrush(Qt::NoBrush);
    QColor halo = palette.accent;
    halo.setAlphaF(0.22);
    painter.setPen(QPen(halo, 2.5, Qt::SolidLine, Qt::RoundCap));
    QPainterPath haloPath;
    haloPath.moveTo(96, 148);
    haloPath.cubicTo(94, 98, 115, 64, 150, 64);
    haloPath.cubicTo(185, 64, 206, 98, 204, 148);
    painter.drawPath(haloPath);

    painter.setPen(Qt::NoPen);
    QColor sparkle = palette.accent;
    sparkle.setAlphaF(0.55);
    painter.setBrush(sparkle);
    painter.drawEllipse(QPointF(58, 298), 3.5, 3.5);
    painter.setBrush(QColor(255, 255, 255, 71));
    painter.drawEllipse(QPointF(242, 120), 2.5, 2.5);
    painter.setBrush(QColor(255, 255, 255, 51));
    painter.drawEllipse(QPointF(70, 132), 1.8, 1.8);

    QLinearGradient vignette(0, 0, 0, 400);
    vignette.setColorAt(0, QColor(4, 5, 9, 13));
    vignette.setColorAt(0.62, QColor(4, 5, 9, 0));
    vignette.setColorAt(1, QColor(4, 5, 9, 153));
    painter.fillRect(QRectF(0, 0, 300, 400), vignette);
    if (dim) {
        painter.fillRect(QRectF(0, 0, 300, 400), QColor(5, 6, 10, 92));
    }
    painter.restore();
}

void paintDigitalStudioScene(QPainter &painter, const QRectF &rect,
                             DigitalData::AvatarLook look)
{
    if (rect.width() < 4 || rect.height() < 4) {
        return;
    }
    const LookPalette palette = paletteFor(look);

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setClipRect(rect);
    applyLookScale(painter, rect, 640, 360, 320, 180);

    QLinearGradient background(0, 0, 640, 360);
    background.setColorAt(0, palette.bg0);
    background.setColorAt(1, palette.bg1);
    painter.fillRect(QRectF(0, 0, 640, 360), background);

    QRadialGradient glow(320, 148, 250);
    QColor glowColor = palette.accent;
    glowColor.setAlphaF(0.4);
    glow.setColorAt(0, glowColor);
    QColor glowEdge = palette.accent;
    glowEdge.setAlpha(0);
    glow.setColorAt(1, glowEdge);
    painter.fillRect(QRectF(0, 0, 640, 360), glow);

    painter.setBrush(Qt::NoBrush);
    QColor accentLine = palette.accent;
    accentLine.setAlphaF(0.18);
    painter.setPen(QPen(accentLine, 1.0));
    painter.drawEllipse(QPointF(320, 150), 106, 106);
    accentLine.setAlphaF(0.07);
    painter.setPen(QPen(accentLine, 1.0));
    painter.drawEllipse(QPointF(320, 150), 132, 132);

    painter.setPen(QPen(QColor(255, 255, 255, 9), 1.0));
    painter.drawLine(QPointF(0, 92), QPointF(640, 92));
    painter.drawLine(QPointF(0, 208), QPointF(640, 208));
    painter.drawLine(QPointF(0, 310), QPointF(640, 310));
    painter.drawLine(QPointF(132, 0), QPointF(132, 360));
    painter.drawLine(QPointF(508, 0), QPointF(508, 360));
    painter.setPen(Qt::NoPen);

    painter.setBrush(QColor(255, 255, 255, 10));
    painter.drawRoundedRect(QRectF(26, 34, 118, 150), 5, 5);
    painter.setPen(QPen(QColor(255, 255, 255, 13), 1.0));
    painter.drawLine(QPointF(85, 34), QPointF(85, 184));
    painter.drawLine(QPointF(26, 109), QPointF(144, 109));
    painter.setPen(Qt::NoPen);
    QColor accentBox = palette.accent;
    accentBox.setAlphaF(0.06);
    painter.setBrush(accentBox);
    painter.drawRoundedRect(QRectF(500, 48, 112, 66), 5, 5);
    QColor ring = palette.accent;
    ring.setAlphaF(0.14);
    painter.setBrush(ring);
    painter.drawEllipse(QPointF(560, 81), 16, 16);
    QColor ringCore = palette.accent;
    ringCore.setAlphaF(0.4);
    painter.setBrush(ringCore);
    painter.drawEllipse(QPointF(560, 81), 7, 7);
    QColor accentLine2 = palette.accent;
    accentLine2.setAlphaF(0.2);
    painter.setPen(QPen(accentLine2, 2.0, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPointF(526, 98), QPointF(580, 98));
    painter.setPen(Qt::NoPen);
    QColor accentCircle = palette.accent;
    accentCircle.setAlphaF(0.05);
    painter.setBrush(accentCircle);
    painter.drawEllipse(QPointF(104, 282), 34, 34);
    painter.setBrush(QColor(255, 255, 255, 7));
    painter.drawEllipse(QPointF(558, 300), 22, 22);
    painter.setPen(QPen(QColor(255, 255, 255, 15), 1.0));
    painter.drawLine(QPointF(0, 318), QPointF(640, 318));
    painter.setPen(Qt::NoPen);
    painter.fillRect(QRectF(0, 318, 640, 42), QColor(3, 4, 10, 82));

    QLinearGradient jacket(148, 238, 492, 360);
    jacket.setColorAt(0, palette.top);
    jacket.setColorAt(1, palette.topShade);
    painter.setBrush(jacket);
    QPainterPath shoulders;
    shoulders.moveTo(148, 360);
    shoulders.cubicTo(156, 272, 224, 238, 320, 238);
    shoulders.cubicTo(416, 238, 484, 272, 492, 360);
    shoulders.closeSubpath();
    painter.drawPath(shoulders);

    QColor neckColor = palette.skinShade;
    neckColor.setAlphaF(0.7);
    painter.setBrush(neckColor);
    QPainterPath neck;
    neck.moveTo(302, 236);
    neck.lineTo(338, 236);
    neck.lineTo(338, 274);
    neck.cubicTo(338, 287, 302, 287, 302, 274);
    neck.closeSubpath();
    painter.drawPath(neck);

    QColor chestShade = palette.bg1;
    chestShade.setAlphaF(0.34);
    painter.setBrush(chestShade);
    QPainterPath chest;
    chest.moveTo(292, 266);
    chest.cubicTo(301, 255, 311, 250, 320, 250);
    chest.cubicTo(329, 250, 339, 255, 348, 266);
    chest.lineTo(336, 360);
    chest.lineTo(304, 360);
    chest.closeSubpath();
    painter.drawPath(chest);
    QColor stripe = palette.top;
    stripe.setAlphaF(0.4);
    painter.setBrush(stripe);
    QPainterPath center;
    center.moveTo(320, 268);
    center.lineTo(333, 360);
    center.lineTo(307, 360);
    center.closeSubpath();
    painter.drawPath(center);

    if (look == DigitalData::AvatarLook::Kai) {
        painter.setBrush(QColor(233, 238, 246, 230));
        QPainterPath shirt;
        shirt.moveTo(290, 262);
        shirt.lineTo(320, 308);
        shirt.lineTo(350, 262);
        shirt.lineTo(342, 360);
        shirt.lineTo(298, 360);
        shirt.closeSubpath();
        painter.drawPath(shirt);
        QColor shirtCenter = palette.bg1;
        shirtCenter.setAlphaF(0.45);
        painter.setBrush(shirtCenter);
        QPainterPath shirtStripe;
        shirtStripe.moveTo(320, 308);
        shirtStripe.lineTo(330, 360);
        shirtStripe.lineTo(310, 360);
        shirtStripe.closeSubpath();
        painter.drawPath(shirtStripe);
        QColor shirtSide = palette.topShade;
        shirtSide.setAlphaF(0.6);
        painter.setBrush(shirtSide);
        QPainterPath side;
        side.moveTo(291, 263);
        side.lineTo(320, 307);
        side.lineTo(312, 360);
        side.lineTo(301, 360);
        side.closeSubpath();
        painter.drawPath(side);
        QPainterPath sideRight;
        sideRight.moveTo(349, 263);
        sideRight.lineTo(320, 307);
        sideRight.lineTo(328, 360);
        sideRight.lineTo(339, 360);
        sideRight.closeSubpath();
        painter.drawPath(sideRight);
    }

    painter.setBrush(palette.hair);
    painter.drawPath(studioHairBack(look));

    QLinearGradient skin(260, 76, 400, 236);
    skin.setColorAt(0, palette.skin);
    skin.setColorAt(1, palette.skinShade);
    painter.setBrush(skin);
    painter.drawEllipse(QPointF(320, 148), 52, 66);
    painter.setBrush(palette.skin);
    painter.setOpacity(0.78);
    painter.drawEllipse(QPointF(272, 150), 8, 13);
    painter.setOpacity(0.6);
    painter.drawEllipse(QPointF(368, 150), 8, 13);
    painter.setOpacity(1.0);

    painter.setBrush(palette.hair);
    painter.drawPath(studioHairFront(look));

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(palette.hair, 2.0, Qt::SolidLine, Qt::RoundCap));
    painter.setOpacity(0.4);
    painter.drawLine(QPointF(296, 128), QPointF(309, 128));
    painter.drawLine(QPointF(331, 128), QPointF(344, 128));
    painter.setOpacity(0.76);
    painter.setPen(QPen(palette.hair, 2.3, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPointF(297, 143), QPointF(310, 143));
    painter.drawLine(QPointF(333, 143), QPointF(346, 143));
    painter.setOpacity(0.5);
    painter.setPen(QPen(palette.skinShade, 2.0, Qt::SolidLine, Qt::RoundCap));
    QPainterPath nose;
    nose.moveTo(320, 152);
    nose.cubicTo(318, 159, 319, 164, 323, 167);
    painter.drawPath(nose);
    painter.setOpacity(0.85);
    painter.setPen(QPen(palette.lip, 2.4, Qt::SolidLine, Qt::RoundCap));
    QPainterPath mouth;
    mouth.moveTo(310, 178);
    mouth.cubicTo(316, 182, 324, 182, 330, 178);
    painter.drawPath(mouth);
    painter.setOpacity(1.0);

    painter.setPen(Qt::NoPen);
    QColor blush = palette.lip;
    blush.setAlphaF(0.1);
    painter.setBrush(blush);
    painter.drawEllipse(QPointF(286, 164), 11, 5);
    QColor blushRight = palette.lip;
    blushRight.setAlphaF(0.09);
    painter.setBrush(blushRight);
    painter.drawEllipse(QPointF(354, 164), 11, 5);

    painter.setBrush(QColor(QStringLiteral("#0D1118")));
    QPainterPath earpiece;
    earpiece.moveTo(348, 258);
    earpiece.lineTo(354, 261);
    earpiece.lineTo(354, 275);
    earpiece.lineTo(348, 278);
    earpiece.closeSubpath();
    painter.drawPath(earpiece);
    painter.setBrush(palette.accent);
    painter.drawEllipse(QPointF(351, 263), 1.5, 1.5);

    if (look != DigitalData::AvatarLook::Kai) {
        painter.setOpacity(0.88);
        painter.drawEllipse(QPointF(272, 172), 2.2, 2.2);
        painter.drawEllipse(QPointF(368, 172), 2.2, 2.2);
        painter.setOpacity(1.0);
    }

    painter.setBrush(Qt::NoBrush);
    QColor halo = palette.accent;
    halo.setAlphaF(0.22);
    painter.setPen(QPen(halo, 2.4, Qt::SolidLine, Qt::RoundCap));
    QPainterPath haloPath;
    haloPath.moveTo(282, 112);
    haloPath.cubicTo(280, 70, 298, 42, 320, 42);
    haloPath.cubicTo(342, 42, 360, 70, 358, 112);
    painter.drawPath(haloPath);

    QLinearGradient vignette(0, 0, 0, 360);
    vignette.setColorAt(0, QColor(4, 5, 9, 46));
    vignette.setColorAt(0.62, QColor(4, 5, 9, 0));
    vignette.setColorAt(1, QColor(4, 5, 9, 158));
    painter.fillRect(QRectF(0, 0, 640, 360), vignette);
    painter.restore();
}

void paintImageCover(QPainter &painter, const QRectF &rect,
                     const QImage &image)
{
    if (image.isNull() || rect.width() < 1 || rect.height() < 1) {
        return;
    }
    const qreal scale = qMax(rect.width() / image.width(),
                             rect.height() / image.height());
    const QSizeF scaled(image.width() * scale, image.height() * scale);
    const QRectF target(
        rect.center() - QPointF(scaled.width() / 2.0, scaled.height() / 2.0),
        scaled);
    painter.drawImage(target, image);
}

void paintDigitalPoster(QPainter &painter, const QRectF &rect,
                        const DigitalPosterSpec &spec)
{
    if (rect.width() < 4 || rect.height() < 4) {
        return;
    }
    const DigitalData::DigitalTemplate tmpl = DigitalData::getTemplate(spec.templateId);
    const PosterScale scale = scaleFor(spec.size);
    const QColor accent = tmpl.accent;
    // 66–98px 的最近记录/模板缩略图：收窄字号并隐藏会互相挤压的角落信息。
    const bool narrow = rect.width() < 110;

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath clip;
    clip.addRoundedRect(rect, 10, 10);
    painter.setClipPath(clip);

    if (!spec.frameImage.isNull()) {
        // 成片首帧按 cover 裁切铺满海报区域。
        const QImage image = spec.frameImage;
        const qreal imageRatio =
            qreal(image.width()) / qMax(1, image.height());
        const qreal targetRatio = rect.width() / qMax<qreal>(1.0, rect.height());
        QRectF source(0, 0, image.width(), image.height());
        if (imageRatio > targetRatio) {
            const qreal width = image.height() * targetRatio;
            source.setLeft((image.width() - width) / 2.0);
            source.setWidth(width);
        } else if (imageRatio < targetRatio) {
            const qreal height = image.width() / targetRatio;
            source.setTop((image.height() - height) / 2.0);
            source.setHeight(height);
        }
        painter.drawImage(rect, image, source);
    } else {
        paintDigitalAvatar(painter, rect, spec.look);
    }

    QLinearGradient shade(rect.topLeft(), rect.bottomLeft());
    shade.setColorAt(0.0, QColor(4, 5, 9, 153));
    shade.setColorAt(0.3, QColor(4, 5, 9, 16));
    shade.setColorAt(0.52, QColor(4, 5, 9, 0));
    shade.setColorAt(1.0, QColor(4, 5, 9, 219));
    painter.fillRect(rect, shade);

    QRadialGradient accentGlow(rect.right(), rect.top(),
                               qMax(rect.width(), rect.height()) * 1.1);
    QColor accentColor = accent;
    accentColor.setAlphaF(0.18);
    accentGlow.setColorAt(0, accentColor);
    QColor accentEdge = accent;
    accentEdge.setAlpha(0);
    accentGlow.setColorAt(0.58, accentEdge);
    painter.fillRect(rect, accentGlow);

    // 顶部细网格，向下渐隐。
    painter.setPen(QPen(QColor(255, 255, 255, 7), 1.0));
    const qreal step = qMax<qreal>(18.0, 34.0);
    for (qreal x = rect.left(); x < rect.right(); x += step) {
        const qreal fade = 1.0 - qBound<qreal>(0.0,
            (x - rect.left()) / rect.width(), 1.0) * 0.4;
        Q_UNUSED(fade);
        painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.top() + rect.height() * 0.68));
    }
    for (qreal y = rect.top(); y < rect.top() + rect.height() * 0.68; y += step) {
        painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
    }
    painter.setPen(Qt::NoPen);

    const qreal pad = scale.pad;
    const qreal gap = scale.gap;

    // 右上角模板标记。
    if (!narrow) {
        const QFont chipFont = Theme::monoFont(qMax(1, qRound(scale.chip * 0.8)));
        const QFontMetricsF metrics(chipFont);
        const QString label = layoutLabel(tmpl.layout);
        const qreal textWidth = metrics.horizontalAdvance(label);
        const qreal pillHeight = qMax<qreal>(10, scale.chip * 1.7);
        const QRectF pill(rect.right() - pad - textWidth - 10, rect.top() + pad,
                          textWidth + 10, pillHeight);
        QColor border = accent;
        border.setAlphaF(0.4);
        painter.setPen(QPen(border, 1.0));
        painter.setBrush(QColor(4, 5, 9, 89));
        painter.drawRoundedRect(pill, 3, 3);
        painter.setFont(chipFont);
        painter.setPen(accent);
        painter.drawText(pill, Qt::AlignCenter, label);
    }

    // 左下角取景框角标。
    {
        const qreal corner = qMax<qreal>(12, pad * 2);
        painter.setPen(QPen(QColor(255, 255, 255, 51), 1.0));
        painter.setBrush(Qt::NoBrush);
        const qreal left = rect.left() + pad;
        const qreal bottom = rect.bottom() - pad;
        painter.drawLine(QPointF(left, bottom - corner), QPointF(left, bottom));
        painter.drawLine(QPointF(left, bottom), QPointF(left + corner, bottom));
    }

    // 左上角形象徽标。
    {
        const QFont chipFont = Theme::font(qMax(3, qRound(scale.chip)), QFont::Medium);
        const QFontMetricsF metrics(chipFont);
        const QString text = spec.badge.isEmpty()
            ? QString()
            : ((spec.avatarName.isEmpty() || narrow)
                   ? spec.badge
                   : QStringLiteral("%1 · %2").arg(spec.badge, spec.avatarName));
        if (!text.isEmpty()) {
            const qreal dotSpace = scale.chip * 1.5;
            const qreal pillHeight = qMax<qreal>(10, scale.chip * 2.4);
            const QRectF pill(rect.left() + pad, rect.top() + pad,
                              metrics.horizontalAdvance(text) + dotSpace
                                  + gap * 1.4,
                              pillHeight);
            painter.setPen(QPen(QColor(255, 255, 255, 51), 1.0));
            painter.setBrush(QColor(0, 0, 0, 82));
            painter.drawRoundedRect(pill, pillHeight / 2.0, pillHeight / 2.0);
            const QPointF dotCenter(pill.left() + gap * 0.8,
                                    pill.center().y());
            QColor dotHalo = accent;
            dotHalo.setAlphaF(0.5);
            painter.setPen(Qt::NoPen);
            painter.setBrush(dotHalo);
            painter.drawEllipse(dotCenter, scale.chip * 0.45,
                                scale.chip * 0.45);
            painter.setBrush(accent);
            painter.drawEllipse(dotCenter, scale.chip * 0.3, scale.chip * 0.3);
            painter.setPen(QColor(255, 255, 255, 209));
            painter.setFont(chipFont);
            painter.drawText(pill.adjusted(dotSpace, 0, -gap * 0.4, 0),
                             Qt::AlignLeft | Qt::AlignVCenter, text);
        }
    }

    // 顶部标题与模板说明。
    qreal titleBottom = rect.top() + pad;
    const qreal contentLeft = rect.left() + pad;
    const qreal contentWidth = rect.width() - pad * 2;
    const qreal titleClipBottom = rect.bottom() - pad
        - (scale.meta * 1.6 + gap)
        - (spec.caption.isEmpty() ? 0 : scale.caption * 3.4 + gap)
        - ((!spec.voiceName.isEmpty() && spec.size > 0)
               ? scale.meta * 2.4 + gap
               : 0);
    if (!spec.title.isEmpty()) {
        const qreal pillHeight = qMax<qreal>(10, scale.chip * 2.4);
        const qreal titlePixels =
            narrow ? qMax<qreal>(7, scale.title * 0.8) : scale.title;
        QFont titleFont = posterFont(tmpl, titlePixels, QFont::Bold);
        const bool business = tmpl.layout == DigitalData::TemplateLayout::Business;
        if (business) {
            titleFont.setLetterSpacing(QFont::PercentageSpacing, 104);
        }
        QColor titleColor(255, 255, 255);
        if (business) {
            titleColor = QColor(QStringLiteral("#F4EAD7"));
        } else if (tmpl.layout == DigitalData::TemplateLayout::Finance) {
            titleColor = QColor(QStringLiteral("#E6FFF8"));
        }
        const qreal barWidth = business ? 16 : qMax<qreal>(2, scale.caption * 0.18);
        const qreal barHeight = business ? 2 : titlePixels * 0.86;
        const qreal textLeft = contentLeft + barWidth + gap * 0.8;
        const qreal textMaxWidth =
            qMax<qreal>(30, contentWidth * 0.84 - barWidth - gap);
        const std::unique_ptr<QTextDocument> document = makeDocument(
            htmlText(spec.title, titleColor), titleFont, textMaxWidth);
        const qreal textHeight = documentHeight(*document);
        const qreal titleTop = rect.top() + pad + pillHeight + gap + 2;
        painter.setPen(Qt::NoPen);
        painter.setBrush(accent);
        painter.drawRoundedRect(
            QRectF(contentLeft, titleTop + (business ? scale.title * 0.22 : 0),
                   barWidth, barHeight),
            1, 1);
        painter.save();
        painter.setClipRect(QRectF(rect.left(), titleTop, rect.width(),
                                   qMax<qreal>(0, titleClipBottom - titleTop)));
        drawDocument(painter, *document, QPointF(textLeft, titleTop));
        painter.restore();
        titleBottom = titleTop + textHeight;

        if (!narrow) {
            const QFont tagFont =
                Theme::monoFont(qMax(1, qRound(scale.chip * 0.86)));
            const QFontMetricsF tagMetrics(tagFont);
            const QString tag = QStringLiteral("DIGITAL HUMAN · VIDEO");
            const QRectF tagPill(contentLeft,
                                 titleBottom + gap * 0.9,
                                 tagMetrics.horizontalAdvance(tag) + gap * 1.2,
                                 qMax<qreal>(10, scale.chip * 1.8));
            if (tagPill.bottom() < titleClipBottom) {
                painter.setPen(QPen(QColor(255, 255, 255, 38), 1.0));
                painter.setBrush(QColor(0, 0, 0, 71));
                painter.drawRoundedRect(tagPill, 3, 3);
                painter.setFont(tagFont);
                painter.setPen(QColor(255, 255, 255, 140));
                painter.drawText(tagPill, Qt::AlignCenter, tag);
            }
        }
    }

    // 底部：配音、字幕与品牌行，自下而上排布。
    qreal bottomCursor = rect.bottom() - pad;

    const QFont metaFont = Theme::font(qMax(1, qRound(scale.meta)));
    const QFont metaMono = Theme::monoFont(qMax(1, qRound(scale.meta)));
    const QFontMetricsF metaMetrics(metaFont);

    // 品牌行。
    {
        const qreal rowHeight = qMax<qreal>(8, scale.meta * 1.6);
        const QString timecode = spec.timecode.isEmpty()
            ? QStringLiteral("00:00")
            : spec.timecode;
        QFont brandFont = metaFont;
        brandFont.setLetterSpacing(QFont::PercentageSpacing, 110);
        painter.setFont(brandFont);
        painter.setPen(QColor(255, 255, 255, 115));
        const qreal brandWidth = QFontMetricsF(brandFont).horizontalAdvance(
            QStringLiteral("LIVEMIX"));
        painter.drawText(QRectF(contentLeft, bottomCursor - rowHeight, brandWidth,
                                rowHeight),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("LIVEMIX"));
        painter.setFont(metaMono);
        const qreal timeWidth = QFontMetricsF(metaMono).horizontalAdvance(timecode);
        painter.drawText(
            QRectF(rect.right() - pad - timeWidth, bottomCursor - rowHeight,
                   timeWidth, rowHeight),
            Qt::AlignRight | Qt::AlignVCenter, timecode);
        painter.setPen(QPen(QColor(255, 255, 255, 38), 1.0));
        const qreal lineLeft = contentLeft + brandWidth + gap;
        const qreal lineRight = rect.right() - pad - timeWidth - gap;
        if (lineRight > lineLeft) {
            painter.drawLine(
                QPointF(lineLeft, bottomCursor - rowHeight / 2.0),
                QPointF(lineRight, bottomCursor - rowHeight / 2.0));
        }
        bottomCursor -= rowHeight + gap;
    }

    // 字幕卡片。
    if (!spec.caption.isEmpty()) {
        const qreal captionSize = scale.caption;
        QFont captionFont = posterFont(tmpl, captionSize, QFont::Normal);
        QColor captionColor(255, 255, 255);
        QString prefix;
        if (tmpl.layout == DigitalData::TemplateLayout::Business) {
            captionColor = QColor(QStringLiteral("#F4EAD7"));
        } else if (tmpl.layout == DigitalData::TemplateLayout::Finance) {
            captionColor = QColor(QStringLiteral("#DFFCFF"));
            prefix = QStringLiteral("▸ ");
        }
        const qreal innerPadX = qMax<qreal>(4, captionSize * 0.55);
        const qreal innerPadY = qMax<qreal>(2, captionSize * 0.36);
        const qreal barWidth = qMax<qreal>(1.5, captionSize * 0.16);
        const qreal captionMaxWidth =
            qMin<qreal>(rect.width() * 0.94,
                        contentWidth - innerPadX * 2 - barWidth - gap * 0.8);
        const std::unique_ptr<QTextDocument> document = makeDocument(
            captionHtml(prefix + spec.caption, spec.highlight, captionColor),
            captionFont, captionMaxWidth);
        const qreal textHeight = documentHeight(*document);
        const qreal boxHeight = textHeight + innerPadY * 2;
        const QRectF box(contentLeft, bottomCursor - boxHeight,
                         captionMaxWidth + innerPadX * 2 + barWidth
                             + gap * 0.8,
                         boxHeight);
        painter.setPen(Qt::NoPen);
        if (tmpl.layout == DigitalData::TemplateLayout::Knowledge) {
            painter.setBrush(QColor(7, 16, 24, 199));
            painter.drawRoundedRect(box, 4, 4);
            painter.setBrush(accent);
            painter.drawRect(QRectF(box.left(), box.top() + 2, barWidth,
                                    box.height() - 4));
        } else if (tmpl.layout == DigitalData::TemplateLayout::Business) {
            painter.setBrush(QColor(12, 10, 7, 115));
            painter.drawRoundedRect(box, 4, 4);
            QColor border = accent;
            border.setAlphaF(0.55);
            painter.setPen(QPen(border, 1.0));
            painter.drawLine(QPointF(box.left(), box.top() + 0.5),
                             QPointF(box.right(), box.top() + 0.5));
            painter.setPen(Qt::NoPen);
        } else {
            painter.setBrush(QColor(6, 19, 24, 204));
            painter.drawRoundedRect(box, 4, 4);
            QColor border = accent;
            border.setAlphaF(0.55);
            painter.setPen(QPen(border, 1.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
            painter.setPen(Qt::NoPen);
            painter.setBrush(accent);
            painter.drawRoundedRect(QRectF(box.left() + innerPadX * 0.2,
                                           box.center().y() - barWidth,
                                           barWidth, barWidth * 2),
                                    1, 1);
        }
        const qreal textLeft = box.left() + innerPadX + barWidth + gap * 0.6;
        drawDocument(painter, *document,
                     QPointF(textLeft, box.top() + innerPadY));
        bottomCursor -= boxHeight + gap;
    }

    // 配音行。
    if (!spec.voiceName.isEmpty() && spec.size > 0) {
        const QString voiceText =
            QStringLiteral("AI 配音 · %1").arg(spec.voiceName);
        const QFont voiceFont = Theme::font(qMax(1, qRound(scale.meta)));
        const QFontMetricsF voiceMetrics(voiceFont);
        const qreal waveWidth = 7 * (2 * 1.5 + 1.5);
        const qreal pillHeight = qMax<qreal>(10, scale.meta * 2.4);
        const qreal pillWidth = voiceMetrics.horizontalAdvance(voiceText)
            + waveWidth + gap * 2.2;
        const QRectF pill(contentLeft, bottomCursor - pillHeight, pillWidth,
                          pillHeight);
        painter.setPen(QPen(QColor(255, 255, 255, 38), 1.0));
        painter.setBrush(QColor(0, 0, 0, 97));
        painter.drawRoundedRect(pill, pillHeight / 2.0, pillHeight / 2.0);
        drawMiniWave(painter,
                     QRectF(pill.left() + gap * 0.75,
                            pill.center().y() - pillHeight * 0.22,
                            waveWidth, pillHeight * 0.44),
                     accent);
        painter.setFont(voiceFont);
        painter.setPen(QColor(255, 255, 255, 209));
        painter.drawText(pill.adjusted(waveWidth + gap * 1.4, 0, -gap * 0.6, 0),
                         Qt::AlignLeft | Qt::AlignVCenter, voiceText);
        bottomCursor -= pillHeight + gap;
    }

    if (spec.showPlay) {
        const qreal side = qMin<qreal>(44, qMin(rect.width(), rect.height()) * 0.3);
        const QRectF circle(rect.center().x() - side / 2.0,
                            rect.center().y() - side / 2.0, side, side);
        painter.setPen(QPen(QColor(255, 255, 255, 76), 1.0));
        painter.setBrush(QColor(0, 0, 0, 102));
        painter.drawEllipse(circle);
        Icons::paint(&painter, circle.adjusted(side * 0.3, side * 0.3,
                                               -side * 0.3, -side * 0.3),
                     Icons::Glyph::Play, Qt::white, 1.8);
    }

    if (spec.dimmed) {
        painter.fillRect(rect, QColor(5, 6, 10, 122));
    }

    if (spec.progress >= 0) {
        const qreal barHeight = 3;
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 77));
        painter.drawRect(QRectF(rect.left(), rect.bottom() - barHeight,
                                rect.width(), barHeight));
        painter.setBrush(accent);
        painter.drawRect(QRectF(rect.left(), rect.bottom() - barHeight,
                                rect.width() * qBound(0, spec.progress, 100)
                                    / 100.0,
                                barHeight));
    }

    painter.restore();
}

/* ------------------------------------------------------------------ */
/* 组件                                                                 */
/* ------------------------------------------------------------------ */

DigitalPosterWidget::DigitalPosterWidget(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
}

void DigitalPosterWidget::setSpec(const DigitalPosterSpec &spec)
{
    m_spec = spec;
    update();
}

void DigitalPosterWidget::setProgress(int progress)
{
    m_spec.progress = progress;
    update();
}

void DigitalPosterWidget::setDimmed(bool dimmed)
{
    m_spec.dimmed = dimmed;
    update();
}

void DigitalPosterWidget::setShowPlay(bool showPlay)
{
    m_spec.showPlay = showPlay;
    update();
}

void DigitalPosterWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    paintDigitalPoster(painter, QRectF(rect()), m_spec);
}

DigitalAvatarView::DigitalAvatarView(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
}

void DigitalAvatarView::setLook(DigitalData::AvatarLook look)
{
    m_look = look;
    update();
}

void DigitalAvatarView::setDimmed(bool dimmed)
{
    m_dimmed = dimmed;
    update();
}

void DigitalAvatarView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    paintDigitalAvatar(painter, QRectF(rect()), m_look, m_dimmed);
}

DigitalStudioSceneView::DigitalStudioSceneView(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
}

void DigitalStudioSceneView::setLook(DigitalData::AvatarLook look)
{
    m_look = look;
    update();
}

void DigitalStudioSceneView::setFrameImage(const QImage &image)
{
    m_frameImage = image;
    update();
}

void DigitalStudioSceneView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    const QRectF area = QRectF(rect());
    if (m_frameImage.isNull()) {
        paintDigitalStudioScene(painter, area, m_look);
        return;
    }
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setClipRect(area);
    paintImageCover(painter, area, m_frameImage);
    QLinearGradient vignette(area.topLeft(), area.bottomLeft());
    vignette.setColorAt(0.0, QColor(4, 5, 9, 40));
    vignette.setColorAt(0.55, QColor(4, 5, 9, 0));
    vignette.setColorAt(1.0, QColor(4, 5, 9, 130));
    painter.fillRect(area, vignette);
    painter.restore();
}

} // namespace Studio

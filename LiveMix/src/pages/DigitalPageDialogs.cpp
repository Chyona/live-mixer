#include "DigitalPage.h"

#include "DigitalPageHelpers.h"
#include "DigitalPageWidgets.h"

#include "../core/AppConfig.h"
#include "../digital/DigitalVoiceCloneTask.h"
#include "../ui/Controls.h"
#include "../ui/Icons.h"
#include "../ui/Overlays.h"
#include "../ui/StudioWidgets.h"

#include <QAudioOutput>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMediaPlayer>
#include <QMessageBox>
#include <QPointer>
#include <QScrollArea>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTextEdit>
#include <QTextCursor>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>
#include <memory>

using namespace DigitalData;

namespace {

QString formatSampleSize(qint64 bytes)
{
    if (bytes <= 0) {
        return QStringLiteral("1.8 MB");
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(qMax(1, int(std::lround(bytes / 1024.0))));
    }
    return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
}

} // namespace

/* ------------------------------------------------------------------ */
/* 音色试听                                                             */
/* ------------------------------------------------------------------ */

void DigitalPage::stopVoiceSample()
{
    if (m_samplePlayer) {
        m_samplePlayer->stop();
    }
    if (m_sampleVoiceId.isEmpty()) {
        refreshVoiceSampleButton();
        return;
    }
    m_sampleVoiceId.clear();
    refreshVoiceSampleButton();
    emit voiceSampleChanged();
}

void DigitalPage::toggleVoiceSample(const QString &voiceId)
{
    const DigitalVoice voice = getVoice(voiceId, m_project.clonedVoices);
    if (voice.id != voiceId) {
        return;
    }
    if (m_sampleVoiceId == voiceId) {
        stopVoiceSample();
        return;
    }
    stopVoiceSample();

    QString path = voice.sampleSrc;
    if (path.startsWith(QStringLiteral(":/"))) {
        path = DigitalUi::sampleAudioLocalPath(voice.id);
    }
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        emit toastRequested(QStringLiteral("该音色暂无可用示例音"));
        return;
    }
    m_samplePlayer->setSource(QUrl::fromLocalFile(path));
    m_samplePlayer->play();
    m_sampleVoiceId = voiceId;
    refreshVoiceSampleButton();
    emit voiceSampleChanged();
}

/* ------------------------------------------------------------------ */
/* 文案提示词全屏编辑                                                   */
/* ------------------------------------------------------------------ */

void DigitalPage::openPromptEditor()
{
    auto *host = window();
    if (!host) {
        return;
    }
    auto *overlay = new ModalOverlay(host);
    auto *card = new ModalCard(QStringLiteral("编辑文案提示词"), 720);
    card->titleLayout()->insertWidget(
        0, Studio::iconLabel(Icons::Glyph::Sparkle, 14, Theme::Ai, card));

    auto *hintRow = new QWidget(card);
    auto *hintLayout = new QHBoxLayout(hintRow);
    hintLayout->setContentsMargins(0, 0, 0, 0);
    hintLayout->setSpacing(8);
    auto *hint = Ui::label(
        QStringLiteral("输入主题、观点，或直接粘贴参考文案；保存后让 AI 写成"
                       "完整口播稿。口播稿只可由 AI 生成，不能在这里直接编辑。"),
        10, QFont::Normal, Theme::Text3, hintRow);
    hint->setWordWrap(true);
    hintLayout->addWidget(hint, 1);
    auto *countLabel = DigitalUi::monoLabel(QString(), 10, Theme::Text3,
                                             hintRow);
    hintLayout->addWidget(countLabel, 0, Qt::AlignTop);
    card->contentLayout()->addWidget(hintRow);

    auto *editor = new QTextEdit(card);
    Studio::applyTextAreaStyle(editor, false, 12);
    editor->setAcceptRichText(false);
    editor->setMinimumHeight(300);
    editor->setPlainText(m_project.prompt);
    editor->setPlaceholderText(
        QStringLiteral("例如：夏天通勤防晒怎么选；也可以直接粘贴一段产品介绍、"
                       "直播话术或资料，AI 会改写成适合数字人口播的终稿。"));
    card->contentLayout()->addWidget(editor);

    auto *footerHint = Ui::label(
        QStringLiteral("⌘/Ctrl + Enter 保存 · Esc 取消         "
                       "保存后需重新生成 AI 文案"),
        9, QFont::Normal, Theme::Text3, card);
    card->contentLayout()->addWidget(footerHint);

    auto updateCount = [countLabel, editor] {
        countLabel->setText(QStringLiteral("%1 字")
                                .arg(editor->toPlainText().trimmed().size()));
    };
    updateCount();
    connect(editor, &QTextEdit::textChanged, card, updateCount);

    auto *cancel = new Button(QStringLiteral("取消"), Button::Default, card);
    auto *save = new Button(QStringLiteral("保存"), Button::Primary, card);
    connect(cancel, &QAbstractButton::clicked, overlay,
            &ModalOverlay::closeModal);
    auto savePrompt = [this, overlay, editor] {
        m_project.prompt = editor->toPlainText().trimmed();
        m_project.scriptStale = !m_project.script.trimmed().isEmpty();
        if (m_promptEdit) {
            m_settingText = true;
            m_promptEdit->setPlainText(m_project.prompt);
            m_settingText = false;
        }
        refreshStudioState();
        overlay->closeModal();
    };
    connect(save, &QAbstractButton::clicked, save, savePrompt);
    auto *shortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return),
                                   card);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut, &QShortcut::activated, save, savePrompt);
    card->addFooterButton(cancel);
    card->addFooterButton(save);
    connect(overlay, &ModalOverlay::closed, overlay, &QObject::deleteLater);
    overlay->showModal(card);
    editor->setFocus();
    editor->moveCursor(QTextCursor::End);
}

/* ------------------------------------------------------------------ */
/* 音色选择                                                             */
/* ------------------------------------------------------------------ */

void DigitalPage::openVoicePicker()
{
    auto *host = window();
    if (!host) {
        return;
    }
    auto *overlay = new ModalOverlay(host);
    auto *card = new ModalCard(QStringLiteral("选择配音音色"), 760);
    card->setContentSpacing(10);
    card->titleLayout()->insertWidget(
        0, Studio::iconLabel(Icons::Glyph::Mic, 14, Theme::Ai, card));
    const int clonedCount = m_project.clonedVoices.size();
    card->titleLayout()->insertWidget(
        2, Studio::pillLabel(
               QStringLiteral("豆包语音 · %1 种预置%2")
                   .arg(presetVoices().size())
                   .arg(clonedCount > 0
                            ? QStringLiteral(" + %1 个克隆").arg(clonedCount)
                            : QString()),
               Theme::Text3, Theme::Surface2, Theme::Border, 9, card));

    struct PickerState {
        QString draftId;
        QString query;
        QString source = QStringLiteral("全部");
        QString gender = QStringLiteral("全部");
        QVector<DigitalUi::VoiceOptionTile *> buttons;
        QGridLayout *grid = nullptr;
        QWidget *gridHost = nullptr;
        QLabel *countLabel = nullptr;
        QLabel *footerLabel = nullptr;
        std::function<void()> rebuild;
        std::function<void()> refresh;
    };
    auto state = std::make_shared<PickerState>();
    state->draftId = m_project.voiceId;

    QVector<DigitalVoice> allVoices = m_project.clonedVoices;
    allVoices.append(presetVoices());

    auto *searchRow = new QWidget(card);
    auto *searchRowLayout = new QHBoxLayout(searchRow);
    searchRowLayout->setContentsMargins(0, 0, 0, 0);
    searchRowLayout->setSpacing(8);
    auto *searchHost = new QWidget(searchRow);
    searchHost->setFixedHeight(32);
    searchHost->setObjectName(QStringLiteral("digitalVoiceSearch"));
    searchHost->setStyleSheet(
        QStringLiteral("#digitalVoiceSearch { background:%1; border:1px solid %2;"
                       " border-radius:7px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.6).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *searchLayout = new QHBoxLayout(searchHost);
    searchLayout->setContentsMargins(10, 0, 6, 0);
    searchLayout->setSpacing(6);
    searchLayout->addWidget(Studio::iconLabel(Icons::Glyph::Search, 12,
                                               Theme::Text3, searchHost));
    auto *searchEdit = new QLineEdit(searchHost);
    searchEdit->setPlaceholderText(
        QStringLiteral("搜索音色名称、场景或音色 ID"));
    searchEdit->setStyleSheet(
        QStringLiteral("QLineEdit { background:transparent; border:none;"
                       " color:%1; selection-background-color:#4A63BC; }")
            .arg(Theme::Text1.name()));
    searchEdit->setFont(Theme::font(10));
    searchLayout->addWidget(searchEdit, 1);
    auto *clearSearch = new GlyphButton(Icons::Glyph::Close, 16, searchHost);
    clearSearch->setGlyphSize(9);
    clearSearch->setColors(Theme::Text3, Theme::Text1);
    clearSearch->setBackgroundColors(Qt::transparent, Theme::Surface3);
    clearSearch->setToolTipText(QStringLiteral("清空搜索"));
    clearSearch->hide();
    searchLayout->addWidget(clearSearch);
    searchRowLayout->addWidget(searchHost, 1);
    state->countLabel = DigitalUi::monoLabel(QString(), 9, Theme::Text3,
                                              searchRow);
    searchRowLayout->addWidget(state->countLabel, 0, Qt::AlignVCenter);
    card->contentLayout()->addWidget(searchRow);

    auto *filterRow = new QWidget(card);
    auto *filterLayout = new QHBoxLayout(filterRow);
    filterLayout->setContentsMargins(0, 0, 0, 0);
    filterLayout->setSpacing(6);
    filterLayout->addWidget(Ui::label(QStringLiteral("音色来源"), 9,
                                       QFont::Normal, Theme::Text3, filterRow));
    auto *sourceControl = new Studio::SegmentedControl(filterRow);
    sourceControl->setOptions({QStringLiteral("全部"),
                               QStringLiteral("预置音色"),
                               QStringLiteral("我的克隆")});
    sourceControl->setCompact(true);
    sourceControl->setFixedWidth(198);
    filterLayout->addWidget(sourceControl);
    filterLayout->addSpacing(4);
    filterLayout->addWidget(Ui::label(QStringLiteral("性别"), 9, QFont::Normal,
                                       Theme::Text3, filterRow));
    auto *genderControl = new Studio::SegmentedControl(filterRow);
    genderControl->setOptions({QStringLiteral("全部"), QStringLiteral("女声"),
                               QStringLiteral("男声")});
    genderControl->setCompact(true);
    genderControl->setFixedWidth(132);
    filterLayout->addWidget(genderControl);
    filterLayout->addStretch(1);
    auto *previewHint = new QWidget(filterRow);
    auto *previewHintLayout = new QHBoxLayout(previewHint);
    previewHintLayout->setContentsMargins(0, 0, 0, 0);
    previewHintLayout->setSpacing(4);
    previewHintLayout->addWidget(Studio::iconLabel(Icons::Glyph::Play, 10,
                                                    Theme::Text3,
                                                    previewHint));
    previewHintLayout->addWidget(Ui::label(QStringLiteral("点击卡片试听"), 9,
                                            QFont::Normal, Theme::Text3,
                                            previewHint));
    filterLayout->addWidget(previewHint, 0, Qt::AlignVCenter);
    card->contentLayout()->addWidget(filterRow);

    auto *gridContent = new QWidget;
    state->grid = new QGridLayout(gridContent);
    state->grid->setContentsMargins(0, 0, 0, 0);
    state->grid->setHorizontalSpacing(6);
    state->grid->setVerticalSpacing(6);
    state->grid->setAlignment(Qt::AlignTop);
    state->gridHost = gridContent;
    auto *scroll = new QScrollArea(card);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setMaximumHeight(360);
    scroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background: transparent; border: none; }"
        "QScrollArea > QWidget > QWidget { background: transparent; }"));
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setWidget(gridContent);
    card->contentLayout()->addWidget(scroll);

    state->rebuild = [this, state, allVoices, clonedCount] {
        while (QLayoutItem *item = state->grid->takeAt(0)) {
            if (QWidget *widget = item->widget()) {
                widget->deleteLater();
            }
            delete item;
        }
        state->buttons.clear();
        if (state->source == QStringLiteral("我的克隆") && clonedCount == 0) {
            auto *empty = new QWidget(state->gridHost);
            empty->setMinimumHeight(220);
            auto *emptyLayout = new QVBoxLayout(empty);
            emptyLayout->setContentsMargins(0, 0, 0, 0);
            emptyLayout->setAlignment(Qt::AlignCenter);
            emptyLayout->addWidget(
                DigitalUi::iconCircle(Icons::Glyph::Sparkle, 36, Theme::Ai,
                                      Studio::aiSoft(),
                                      Theme::alpha(Theme::Ai, 0.30), empty),
                0, Qt::AlignHCenter);
            emptyLayout->addSpacing(8);
            emptyLayout->addWidget(Ui::label(
                QStringLiteral("还没有克隆音色"), 11, QFont::Medium,
                Theme::Text1, empty), 0, Qt::AlignHCenter);
            emptyLayout->addWidget(Ui::label(
                QStringLiteral("关闭音色面板后，点击「克隆声音」上传人声样本"
                               "即可创建。"),
                9, QFont::Normal, Theme::Text3, empty), 0, Qt::AlignHCenter);
            state->grid->addWidget(empty, 0, 0, 1, 3);
            state->countLabel->setText(QStringLiteral("0/%1").arg(allVoices.size()));
            return;
        }
        const QString keyword = state->query.trimmed().toLower();
        QVector<DigitalVoice> filtered;
        for (const DigitalVoice &voice : allVoices) {
            if (state->source == QStringLiteral("预置音色") && voice.cloned) {
                continue;
            }
            if (state->source == QStringLiteral("我的克隆") && !voice.cloned) {
                continue;
            }
            if (state->gender != QStringLiteral("全部")
                && voice.gender != state->gender) {
                continue;
            }
            if (!keyword.isEmpty()) {
                const QString haystack = QStringLiteral("%1 %2 %3 %4 %5 %6")
                                             .arg(voice.name, voice.id,
                                                  voice.label, voice.language,
                                                  voice.scene, voice.gender)
                                             .toLower();
                if (!haystack.contains(keyword)) {
                    continue;
                }
            }
            filtered.append(voice);
        }
        state->countLabel->setText(QStringLiteral("%1/%2")
                                       .arg(filtered.size())
                                       .arg(allVoices.size()));
        if (filtered.isEmpty()) {
            auto *empty = Ui::label(
                QStringLiteral("没有找到匹配的音色，试试其他关键词或筛选条件"),
                10, QFont::Normal, Theme::Text3, state->gridHost);
            empty->setAlignment(Qt::AlignCenter);
            empty->setMinimumHeight(180);
            state->grid->addWidget(empty, 0, 0, 1, 3);
            return;
        }
        for (int index = 0; index < filtered.size(); ++index) {
            const DigitalVoice voice = filtered.at(index);
            auto *option = new DigitalUi::VoiceOptionTile(
                voice, voice.id == state->draftId,
                voice.id == m_project.voiceId, state->gridHost);
            option->setPlaying(voice.id == m_sampleVoiceId);
            state->buttons.append(option);
            connect(option, &QAbstractButton::clicked, this,
                    [this, state, id = voice.id] {
                        state->draftId = id;
                        if (state->refresh) {
                            state->refresh();
                        }
                        toggleVoiceSample(id);
                    });
            state->grid->addWidget(option, index / 3, index % 3);
        }
    };

    state->refresh = [this, state] {
        for (DigitalUi::VoiceOptionTile *button : state->buttons) {
            button->setSelected(button->voiceId() == state->draftId);
            button->setPlaying(button->voiceId() == m_sampleVoiceId);
        }
        if (!state->footerLabel) {
            return;
        }
        const DigitalVoice currentVoice =
            getVoice(m_project.voiceId, m_project.clonedVoices);
        QString html = QStringLiteral(
                           "<span style=\"color:%1;\">当前使用</span> "
                           "<span style=\"color:%2;\">%3</span> "
                           "<span style=\"color:%4;\">·</span> "
                           "<span style=\"color:%1;\">%5</span>")
                           .arg(Theme::Text3.name(), Theme::Text2.name(),
                                currentVoice.name,
                                Theme::BorderStrong.name(),
                                currentVoice.label);
        if (state->draftId != m_project.voiceId) {
            html += QStringLiteral(
                        " <span style=\"color:%1;\">→</span> "
                        "<span style=\"color:%2;\">已选 %3</span>")
                        .arg(Theme::BorderStrong.name(), Theme::Primary.name(),
                             getVoice(state->draftId,
                                      m_project.clonedVoices)
                                 .name);
        }
        state->footerLabel->setText(html);
    };

    auto *footerLabel = Ui::richLabel(QString(), 9, Theme::Text3, card);
    footerLabel->setMinimumWidth(260);
    state->footerLabel = footerLabel;
    card->footerLayout()->insertWidget(0, footerLabel);

    auto *cancel = new Button(QStringLiteral("取消"), Button::Default, card);
    auto *apply = new Button(QStringLiteral("使用此音色"), Button::Primary, card);
    connect(cancel, &QAbstractButton::clicked, overlay,
            &ModalOverlay::closeModal);
    connect(apply, &QAbstractButton::clicked, this, [this, overlay, state] {
        chooseVoice(state->draftId);
        overlay->closeModal();
    });
    card->addFooterButton(cancel);
    card->addFooterButton(apply);

    connect(searchEdit, &QLineEdit::textChanged, this,
            [state, clearSearch](const QString &text) {
                state->query = text;
                clearSearch->setVisible(!text.isEmpty());
                if (state->rebuild) {
                    state->rebuild();
                }
            });
    connect(clearSearch, &QAbstractButton::clicked, searchEdit,
            &QLineEdit::clear);
    connect(sourceControl, &Studio::SegmentedControl::currentChanged, this,
            [state](int index) {
                state->source = index == 1 ? QStringLiteral("预置音色")
                    : (index == 2 ? QStringLiteral("我的克隆")
                                  : QStringLiteral("全部"));
                if (state->rebuild) {
                    state->rebuild();
                }
            });
    connect(genderControl, &Studio::SegmentedControl::currentChanged, this,
            [state](int index) {
                state->gender = index == 1 ? QStringLiteral("女声")
                    : (index == 2 ? QStringLiteral("男声")
                                  : QStringLiteral("全部"));
                if (state->rebuild) {
                    state->rebuild();
                }
            });
    connect(this, &DigitalPage::voiceSampleChanged, card, [state] {
        if (state->refresh) {
            state->refresh();
        }
    });
    connect(overlay, &ModalOverlay::closed, this, [this, overlay] {
        stopVoiceSample();
        overlay->deleteLater();
    });

    state->rebuild();
    state->refresh();
    overlay->showModal(card);
    searchEdit->setFocus();
    state->refresh();
}

/* ------------------------------------------------------------------ */
/* 形象库选择                                                           */
/* ------------------------------------------------------------------ */

void DigitalPage::openAvatarPicker()
{
    auto *host = window();
    if (!host) {
        return;
    }
    auto *overlay = new ModalOverlay(host);
    auto *card = new ModalCard(QStringLiteral("选择数字人形象"), 680);
    card->setContentSpacing(10);
    card->titleLayout()->insertWidget(
        0, Studio::iconLabel(Icons::Glyph::DigitalHuman, 14, Theme::Ai, card));
    const QVector<DigitalAvatar> presets = presetAvatars();
    card->titleLayout()->insertWidget(
        2, Studio::pillLabel(
               QStringLiteral("预置视频形象 · %1 个").arg(presets.size()),
               Theme::Text3, Theme::Surface2, Theme::Border, 9, card));

    struct PickerState {
        QString draftId;
        QString query;
        QString gender = QStringLiteral("全部");
        QVector<DigitalUi::AvatarOptionTile *> buttons;
        QGridLayout *grid = nullptr;
        QWidget *gridHost = nullptr;
        QLabel *countLabel = nullptr;
        QLabel *footerLabel = nullptr;
        Button *applyButton = nullptr;
        std::function<void()> rebuild;
        std::function<void()> refresh;
    };
    auto state = std::make_shared<PickerState>();
    state->draftId = (hasAvatar() && m_project.avatar.preset)
                         ? m_project.avatar.id
                         : QString();

    auto *searchRow = new QWidget(card);
    auto *searchRowLayout = new QHBoxLayout(searchRow);
    searchRowLayout->setContentsMargins(0, 0, 0, 0);
    searchRowLayout->setSpacing(8);
    auto *searchHost = new QWidget(searchRow);
    searchHost->setFixedHeight(32);
    searchHost->setObjectName(QStringLiteral("digitalAvatarSearch"));
    searchHost->setStyleSheet(
        QStringLiteral("#digitalAvatarSearch { background:%1; border:1px solid %2;"
                       " border-radius:7px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.6).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *searchLayout = new QHBoxLayout(searchHost);
    searchLayout->setContentsMargins(10, 0, 6, 0);
    searchLayout->setSpacing(6);
    searchLayout->addWidget(Studio::iconLabel(Icons::Glyph::Search, 12,
                                               Theme::Text3, searchHost));
    auto *searchEdit = new QLineEdit(searchHost);
    searchEdit->setPlaceholderText(QStringLiteral("搜索形象名称"));
    searchEdit->setStyleSheet(
        QStringLiteral("QLineEdit { background:transparent; border:none;"
                       " color:%1; selection-background-color:#4A63BC; }")
            .arg(Theme::Text1.name()));
    searchEdit->setFont(Theme::font(10));
    searchLayout->addWidget(searchEdit, 1);
    auto *clearSearch = new GlyphButton(Icons::Glyph::Close, 16, searchHost);
    clearSearch->setGlyphSize(9);
    clearSearch->setColors(Theme::Text3, Theme::Text1);
    clearSearch->setBackgroundColors(Qt::transparent, Theme::Surface3);
    clearSearch->setToolTipText(QStringLiteral("清空搜索"));
    clearSearch->hide();
    searchLayout->addWidget(clearSearch);
    searchRowLayout->addWidget(searchHost, 1);
    state->countLabel = DigitalUi::monoLabel(QString(), 9, Theme::Text3,
                                              searchRow);
    searchRowLayout->addWidget(state->countLabel, 0, Qt::AlignVCenter);
    card->contentLayout()->addWidget(searchRow);

    auto *filterRow = new QWidget(card);
    auto *filterLayout = new QHBoxLayout(filterRow);
    filterLayout->setContentsMargins(0, 0, 0, 0);
    filterLayout->setSpacing(8);
    filterLayout->addWidget(Ui::label(QStringLiteral("性别"), 9, QFont::Normal,
                                       Theme::Text3, filterRow));
    auto *genderControl = new Studio::SegmentedControl(filterRow);
    genderControl->setOptions({QStringLiteral("全部"), QStringLiteral("女"),
                               QStringLiteral("男")});
    genderControl->setCompact(true);
    genderControl->setFixedWidth(168);
    filterLayout->addWidget(genderControl);
    filterLayout->addStretch(1);
    auto *previewHint = new QWidget(filterRow);
    auto *previewHintLayout = new QHBoxLayout(previewHint);
    previewHintLayout->setContentsMargins(0, 0, 0, 0);
    previewHintLayout->setSpacing(4);
    previewHintLayout->addWidget(Studio::iconLabel(Icons::Glyph::DigitalHuman,
                                                    10, Theme::Text3,
                                                    previewHint));
    previewHintLayout->addWidget(Ui::label(
        QStringLiteral("选定后在数字人形象区域预览"), 9, QFont::Normal,
        Theme::Text3, previewHint));
    filterLayout->addWidget(previewHint, 0, Qt::AlignVCenter);
    card->contentLayout()->addWidget(filterRow);

    auto *gridContent = new QWidget;
    state->grid = new QGridLayout(gridContent);
    state->grid->setContentsMargins(0, 0, 0, 0);
    state->grid->setHorizontalSpacing(6);
    state->grid->setVerticalSpacing(6);
    state->grid->setAlignment(Qt::AlignTop);
    state->gridHost = gridContent;
    auto *scroll = new QScrollArea(card);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setMaximumHeight(320);
    scroll->setStyleSheet(QStringLiteral(
        "QScrollArea { background: transparent; border: none; }"
        "QScrollArea > QWidget > QWidget { background: transparent; }"));
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setWidget(gridContent);
    card->contentLayout()->addWidget(scroll);

    state->rebuild = [this, state, presets] {
        while (QLayoutItem *item = state->grid->takeAt(0)) {
            if (QWidget *widget = item->widget()) {
                widget->deleteLater();
            }
            delete item;
        }
        state->buttons.clear();
        const QString keyword = state->query.trimmed().toLower();
        QVector<DigitalAvatar> filtered;
        for (const DigitalAvatar &avatar : presets) {
            if (state->gender != QStringLiteral("全部")
                && avatar.gender != state->gender) {
                continue;
            }
            if (!keyword.isEmpty()) {
                const QString haystack = QStringLiteral("%1 %2 %3")
                                             .arg(avatar.name, avatar.gender,
                                                  avatar.id)
                                             .toLower();
                if (!haystack.contains(keyword)) {
                    continue;
                }
            }
            filtered.append(avatar);
        }
        state->countLabel->setText(QStringLiteral("%1/%2")
                                       .arg(filtered.size())
                                       .arg(presets.size()));
        if (filtered.isEmpty()) {
            auto *empty = Ui::label(
                QStringLiteral("没有找到匹配的形象，试试其他关键词或筛选条件"),
                10, QFont::Normal, Theme::Text3, state->gridHost);
            empty->setAlignment(Qt::AlignCenter);
            empty->setMinimumHeight(180);
            state->grid->addWidget(empty, 0, 0, 1, 3);
            return;
        }
        for (int index = 0; index < filtered.size(); ++index) {
            const DigitalAvatar avatar = filtered.at(index);
            auto *option = new DigitalUi::AvatarOptionTile(
                avatar, avatar.id == state->draftId,
                hasAvatar() && avatar.id == m_project.avatar.id,
                state->gridHost);
            state->buttons.append(option);
            connect(option, &QAbstractButton::clicked, this,
                    [state, id = avatar.id] {
                        state->draftId = id;
                        if (state->refresh) {
                            state->refresh();
                        }
                    });
            state->grid->addWidget(option, index / 3, index % 3);
        }
    };

    state->refresh = [this, state, presets] {
        for (DigitalUi::AvatarOptionTile *button : state->buttons) {
            button->setSelected(button->avatarId() == state->draftId);
        }
        if (!state->footerLabel) {
            return;
        }
        const bool hasCurrent = hasAvatar();
        const QString currentName =
            hasCurrent ? m_project.avatar.name : QStringLiteral("未选择");
        QString currentType = QStringLiteral("尚未选择");
        if (hasCurrent) {
            if (!m_project.avatar.preset) {
                currentType = QStringLiteral("上传形象");
            } else if (!m_project.avatar.gender.trimmed().isEmpty()) {
                currentType = m_project.avatar.gender.trimmed();
            } else {
                currentType = QStringLiteral("预置形象");
            }
        }
        QString html = QStringLiteral(
                           "<span style=\"color:%1;\">当前使用</span> "
                           "<span style=\"color:%2;\">%3</span> "
                           "<span style=\"color:%4;\">·</span> "
                           "<span style=\"color:%1;\">%5</span>")
                           .arg(Theme::Text3.name(), Theme::Text2.name(),
                                currentName.toHtmlEscaped(),
                                Theme::BorderStrong.name(),
                                currentType.toHtmlEscaped());
        QString draftName;
        for (const DigitalAvatar &avatar : presets) {
            if (avatar.id == state->draftId) {
                draftName = avatar.name;
                break;
            }
        }
        const bool changed =
            !draftName.isEmpty()
            && (!hasCurrent || state->draftId != m_project.avatar.id);
        if (changed) {
            html += QStringLiteral(
                        " <span style=\"color:%1;\">→</span> "
                        "<span style=\"color:%2;\">已选 %3</span>")
                        .arg(Theme::BorderStrong.name(), Theme::Primary.name(),
                             draftName.toHtmlEscaped());
        }
        state->footerLabel->setText(html);
        if (state->applyButton) {
            state->applyButton->setEnabled(changed);
        }
    };

    auto *footerLabel = Ui::richLabel(QString(), 9, Theme::Text3, card);
    footerLabel->setMinimumWidth(260);
    state->footerLabel = footerLabel;

    auto *cancel = new Button(QStringLiteral("取消"), Button::Default, card);
    auto *apply = new Button(QStringLiteral("使用此形象"), Button::Primary, card);
    state->applyButton = apply;
    connect(cancel, &QAbstractButton::clicked, overlay,
            &ModalOverlay::closeModal);
    connect(apply, &QAbstractButton::clicked, this,
            [this, overlay, state, presets] {
                for (const DigitalAvatar &avatar : presets) {
                    if (avatar.id == state->draftId) {
                        chooseAvatar(avatar);
                        break;
                    }
                }
                overlay->closeModal();
            });
    card->addFooterButton(cancel);
    card->addFooterButton(apply);
    // 先放按钮再插入说明文字，Windows 风格下主操作仍保持右侧排列。
    card->footerLayout()->insertWidget(0, footerLabel);

    connect(searchEdit, &QLineEdit::textChanged, this,
            [state, clearSearch](const QString &text) {
                state->query = text;
                clearSearch->setVisible(!text.isEmpty());
                if (state->rebuild) {
                    state->rebuild();
                }
            });
    connect(clearSearch, &QAbstractButton::clicked, searchEdit,
            &QLineEdit::clear);
    connect(genderControl, &Studio::SegmentedControl::currentChanged, this,
            [state](int index) {
                state->gender = index == 1 ? QStringLiteral("女")
                    : (index == 2 ? QStringLiteral("男")
                                  : QStringLiteral("全部"));
                if (state->rebuild) {
                    state->rebuild();
                }
            });
    connect(overlay, &ModalOverlay::closed, overlay, &QObject::deleteLater);

    state->rebuild();
    state->refresh();
    overlay->showModal(card);
    searchEdit->setFocus();
}

/* ------------------------------------------------------------------ */
/* 克隆专属声音                                                         */
/* ------------------------------------------------------------------ */

void DigitalPage::openCloneVoiceDialog()
{
    auto *host = window();
    if (!host) {
        return;
    }
    auto *overlay = new ModalOverlay(host);
    auto *card = new ModalCard(QStringLiteral("克隆专属声音"), 620);
    card->titleLayout()->insertWidget(
        0, Studio::iconLabel(Icons::Glyph::Mic, 14, Theme::Ai, card));
    card->titleLayout()->insertWidget(
        2, Studio::pillLabel(QStringLiteral("我的克隆音色"), Theme::Text3,
                              Theme::Surface2, Theme::Border, 9, card));

    struct CloneState {
        enum class Step { Form, Cloning, Done };
        Step step = Step::Form;
        QString samplePath;
        QString sampleLabel;
        QString sampleSize;
        QString sampleDuration;
        QString name;
        int progress = 0;
        bool previewing = false;
        QStackedWidget *pages = nullptr;
        QWidget *formPage = nullptr;
        QWidget *cloningPage = nullptr;
        QWidget *donePage = nullptr;
        QStackedWidget *sampleStack = nullptr;
        QWidget *dropPage = nullptr;
        QWidget *chosenPage = nullptr;
        ElidedLabel *sampleName = nullptr;
        QLabel *sampleMeta = nullptr;
        QLineEdit *nameEdit = nullptr;
        DigitalUi::ConsentRow *consent = nullptr;
        QLabel *stageLabel = nullptr;
        QLabel *progressPercent = nullptr;
        QLabel *progressName = nullptr;
        ProgressBar *progressBar = nullptr;
        QLabel *doneText = nullptr;
        Button *cancelButton = nullptr;
        Button *startButton = nullptr;
        Button *cancelCloneButton = nullptr;
        QWidget *doneFooter = nullptr;
        QTimer *closeTimer = nullptr;
        QPointer<QThread> cloneThread;
        QPointer<Digital::VoiceCloneTask> cloneTask;
        QMediaPlayer *player = nullptr;
        QAudioOutput *audio = nullptr;
        GlyphButton *samplePlay = nullptr;
        DigitalVoice voice;
        std::function<void()> refresh;
    };
    auto state = std::make_shared<CloneState>();
    const int existingCount = m_project.clonedVoices.size();
    state->name = QStringLiteral("我的声音 %1").arg(existingCount + 1);
    state->player = new QMediaPlayer(card);
    state->audio = new QAudioOutput(card);
    state->audio->setVolume(0.8);
    state->player->setAudioOutput(state->audio);
    state->closeTimer = new QTimer(card);
    state->closeTimer->setSingleShot(true);
    state->closeTimer->setInterval(900);

    state->pages = new QStackedWidget(card);
    state->pages->setStyleSheet(
        QStringLiteral("QStackedWidget { background:transparent; }"));
    card->contentLayout()->addWidget(state->pages);

    // 第一步：上传样本与授权。
    state->formPage = new QWidget(state->pages);
    auto *formLayout = new QVBoxLayout(state->formPage);
    formLayout->setContentsMargins(0, 0, 0, 0);
    formLayout->setSpacing(0);
    auto *description = Ui::label(
        QStringLiteral("上传 3–30 秒清晰人声样本（干声最佳），AI 会提取音色"
                       "特征，生成可在数字人口播中使用的专属音色。"),
        10, QFont::Normal, Theme::Text3, state->formPage);
    description->setWordWrap(true);
    formLayout->addWidget(description);
    formLayout->addSpacing(10);

    state->sampleStack = new QStackedWidget(state->formPage);
    state->sampleStack->setStyleSheet(
        QStringLiteral("QStackedWidget { background:transparent; }"));
    // 空状态：拖入或上传。
    auto *drop = new DigitalUi::DashedDropArea(state->sampleStack);
    drop->setMinimumHeight(112);
    auto *dropLayout = drop->contentLayout();
    drop->setCursor(Qt::PointingHandCursor);
    auto *dropIcon = DigitalUi::iconCircle(Icons::Glyph::Mic, 32,
                                            Theme::Text2, Theme::Surface2,
                                            Theme::BorderStrong, drop);
    dropLayout->addWidget(dropIcon, 0, Qt::AlignHCenter);
    dropLayout->addSpacing(6);
    dropLayout->addWidget(Ui::label(QStringLiteral("拖入人声样本，或上传本地文件"),
                                    11, QFont::Medium, Theme::Text1, drop),
                          0, Qt::AlignHCenter);
    auto *dropHint = Ui::label(
        QStringLiteral("支持 MP3 / WAV / M4A / MP4，3–30 秒，单人说话、"
                       "背景安静效果更好。"),
        9, QFont::Normal, Theme::Text3, drop);
    dropHint->setAlignment(Qt::AlignCenter);
    dropLayout->addWidget(dropHint, 0, Qt::AlignHCenter);
    auto *dropButtons = new QWidget(drop);
    auto *dropButtonsLayout = new QHBoxLayout(dropButtons);
    dropButtonsLayout->setContentsMargins(0, 0, 0, 0);
    dropButtonsLayout->setSpacing(8);
    dropButtonsLayout->addStretch(1);
    auto *uploadSample = new Button(QStringLiteral("上传样本"), Button::Primary,
                                    dropButtons);
    uploadSample->setCompact(true);
    uploadSample->setLeadingGlyph(Icons::Glyph::Upload);
    dropButtonsLayout->addWidget(uploadSample);
    auto *demoSample = new Button(QStringLiteral("使用示例样本"),
                                  Button::Default, dropButtons);
    demoSample->setCompact(true);
    dropButtonsLayout->addWidget(demoSample);
    dropButtonsLayout->addStretch(1);
    dropLayout->addWidget(dropButtons);
    state->dropPage = drop;
    state->sampleStack->addWidget(state->dropPage);

    // 已选样本。
    auto *chosen = new QWidget(state->sampleStack);
    chosen->setObjectName(QStringLiteral("digitalSampleChosen"));
    chosen->setStyleSheet(
        QStringLiteral("#digitalSampleChosen { background:%1; border:1px solid %2;"
                       " border-radius:8px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.45).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *chosenLayout = new QHBoxLayout(chosen);
    chosenLayout->setContentsMargins(10, 10, 10, 10);
    chosenLayout->setSpacing(10);
    state->samplePlay = new GlyphButton(Icons::Glyph::Play, 32, chosen);
    state->samplePlay->setGlyphSize(12);
    state->samplePlay->setCornerRadius(16);
    state->samplePlay->setColors(Theme::Text1, Theme::Primary);
    state->samplePlay->setBackgroundColors(Theme::Surface2, Theme::Surface3);
    state->samplePlay->setToolTipText(QStringLiteral("试听人声样本"));
    chosenLayout->addWidget(state->samplePlay, 0, Qt::AlignVCenter);
    auto *sampleTexts = new QVBoxLayout;
    sampleTexts->setContentsMargins(0, 0, 0, 0);
    sampleTexts->setSpacing(1);
    state->sampleName = new ElidedLabel(QString(), chosen);
    state->sampleName->setPixelSize(10);
    state->sampleName->setFontWeight(QFont::Medium);
    state->sampleName->setTextColor(Theme::Text1);
    sampleTexts->addWidget(state->sampleName);
    state->sampleMeta = Ui::label(QString(), 9, QFont::Normal, Theme::Text3,
                                  chosen);
    sampleTexts->addWidget(state->sampleMeta);
    chosenLayout->addLayout(sampleTexts, 1);
    auto *replace = new Button(QStringLiteral("替换"), Button::Ghost, chosen);
    replace->setCompact(true);
    chosenLayout->addWidget(replace);
    auto *removeSample = new GlyphButton(Icons::Glyph::Trash, 24, chosen);
    removeSample->setGlyphSize(10);
    removeSample->setColors(Theme::Text3, Theme::Danger);
    removeSample->setBackgroundColors(Qt::transparent, Theme::Surface3);
    removeSample->setToolTipText(QStringLiteral("移除人声样本"));
    chosenLayout->addWidget(removeSample);
    state->chosenPage = chosen;
    state->sampleStack->addWidget(state->chosenPage);
    formLayout->addWidget(state->sampleStack);
    formLayout->addSpacing(12);

    auto *nameBlock = new QWidget(state->formPage);
    auto *nameBlockLayout = new QVBoxLayout(nameBlock);
    nameBlockLayout->setContentsMargins(0, 0, 0, 0);
    nameBlockLayout->setSpacing(4);
    auto *nameLabelRow = new QWidget(nameBlock);
    auto *nameLabelLayout = new QHBoxLayout(nameLabelRow);
    nameLabelLayout->setContentsMargins(0, 0, 0, 0);
    nameLabelLayout->setSpacing(8);
    nameLabelLayout->addWidget(Ui::label(QStringLiteral("音色名称"), 10,
                                          QFont::Normal, Theme::Text2,
                                          nameLabelRow));
    nameLabelLayout->addStretch(1);
    auto *autoType = new QWidget(nameLabelRow);
    auto *autoTypeLayout = new QHBoxLayout(autoType);
    autoTypeLayout->setContentsMargins(0, 0, 0, 0);
    autoTypeLayout->setSpacing(3);
    autoTypeLayout->addWidget(Studio::iconLabel(
        Icons::Glyph::Sparkle, 10, Theme::alpha(Theme::Ai, 0.8), autoType));
    autoTypeLayout->addWidget(Ui::label(
        QStringLiteral("声音类型由 AI 自动识别，无需选择"), 8, QFont::Normal,
        Theme::Text3, autoType));
    nameLabelLayout->addWidget(autoType);
    nameBlockLayout->addWidget(nameLabelRow);
    state->nameEdit = new QLineEdit(state->name, nameBlock);
    state->nameEdit->setMaxLength(30);
    state->nameEdit->setFixedHeight(32);
    state->nameEdit->setPlaceholderText(QStringLiteral("例如：我的声音"));
    state->nameEdit->setStyleSheet(
        QStringLiteral("QLineEdit { background:%1; border:1px solid %2;"
                       " border-radius:7px; padding:0 9px; color:%3;"
                       " selection-background-color:#4A63BC; }"
                       "QLineEdit:focus { border-color:%4; }")
            .arg(Theme::alpha(Theme::Surface2, 0.6).name(QColor::HexArgb),
                 Theme::Border.name(), Theme::Text1.name(),
                 Theme::Primary.name()));
    state->nameEdit->setFont(Theme::font(11));
    nameBlockLayout->addWidget(state->nameEdit);
    formLayout->addWidget(nameBlock);
    formLayout->addSpacing(12);

    state->consent = new DigitalUi::ConsentRow(
        QStringLiteral("我确认已获得声音本人的授权，并同意仅将克隆音色用于"
                       "本人或已授权的内容创作。"),
        state->formPage);
    formLayout->addWidget(state->consent);
    formLayout->addSpacing(8);
    auto *noteRow = new QWidget(state->formPage);
    auto *noteLayout = new QHBoxLayout(noteRow);
    noteLayout->setContentsMargins(0, 0, 0, 0);
    noteLayout->setSpacing(4);
    noteLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 10,
                                             Theme::Ai, noteRow), 0,
                          Qt::AlignTop);
    auto *noteLabel = Ui::label(
        QStringLiteral("音色克隆由云端语音服务完成：样本会上传用于训练，"
                       "每个音色约需 1–3 分钟，创建成功后按次计费。"),
        8, QFont::Normal, Theme::Text3, noteRow);
    noteLabel->setWordWrap(true);
    noteLayout->addWidget(noteLabel, 1);
    formLayout->addWidget(noteRow);
    state->pages->addWidget(state->formPage);

    // 第二步：克隆中。
    state->cloningPage = new QWidget(state->pages);
    auto *cloningLayout = new QVBoxLayout(state->cloningPage);
    cloningLayout->setContentsMargins(20, 20, 20, 20);
    cloningLayout->setSpacing(0);
    cloningLayout->setAlignment(Qt::AlignCenter);
    auto *cloneOrb = DigitalUi::iconCircle(Icons::Glyph::Mic, 64, Theme::Ai,
                                            Studio::aiSoft(),
                                            Theme::alpha(Theme::Ai, 0.30),
                                            state->cloningPage);
    cloningLayout->addWidget(cloneOrb, 0, Qt::AlignHCenter);
    cloningLayout->addSpacing(14);
    cloningLayout->addWidget(Ui::label(
        QStringLiteral("正在克隆专属音色"), 14, QFont::DemiBold, Theme::Text1,
        state->cloningPage), 0, Qt::AlignHCenter);
    state->stageLabel = Ui::label(QString(), 10, QFont::Normal, Theme::Text3,
                                   state->cloningPage);
    state->stageLabel->setAlignment(Qt::AlignCenter);
    cloningLayout->addWidget(state->stageLabel);
    cloningLayout->addSpacing(14);
    auto *progressHost = new QWidget(state->cloningPage);
    progressHost->setFixedWidth(320);
    auto *progressLayout = new QVBoxLayout(progressHost);
    progressLayout->setContentsMargins(0, 0, 0, 0);
    progressLayout->setSpacing(5);
    auto *progressTop = new QWidget(progressHost);
    auto *progressTopLayout = new QHBoxLayout(progressTop);
    progressTopLayout->setContentsMargins(0, 0, 0, 0);
    progressTopLayout->setSpacing(8);
    state->progressName = DigitalUi::monoLabel(QString(), 9, Theme::Text3,
                                                progressTop);
    progressTopLayout->addWidget(state->progressName, 1);
    state->progressPercent = DigitalUi::monoLabel(QStringLiteral("0%"), 9,
                                                   Theme::Ai, progressTop);
    progressTopLayout->addWidget(state->progressPercent);
    progressLayout->addWidget(progressTop);
    state->progressBar = new ProgressBar(progressHost);
    state->progressBar->setBarColor(Theme::Ai);
    state->progressBar->setFixedHeight(3);
    state->progressBar->setValue(0);
    progressLayout->addWidget(state->progressBar);
    cloningLayout->addWidget(progressHost, 0, Qt::AlignHCenter);
    cloningLayout->addSpacing(14);
    auto *cloneNote = new QWidget(state->cloningPage);
    cloneNote->setObjectName(QStringLiteral("digitalCloneNote"));
    cloneNote->setStyleSheet(
        QStringLiteral("#digitalCloneNote { background:%1; border:1px solid %2;"
                       " border-radius:7px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.45).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *cloneNoteLayout = new QHBoxLayout(cloneNote);
    cloneNoteLayout->setContentsMargins(10, 7, 10, 7);
    cloneNoteLayout->setSpacing(4);
    cloneNoteLayout->addWidget(Studio::iconLabel(Icons::Glyph::Sparkle, 9,
                                                  Theme::Ai, cloneNote));
    auto *cloneNoteLabel = Ui::label(
        QStringLiteral("克隆完成后会自动加入「我的克隆」，并设为当前音色"), 9,
        QFont::Normal, Theme::Text3, cloneNote);
    cloneNoteLabel->setWordWrap(true);
    cloneNoteLayout->addWidget(cloneNoteLabel, 1);
    cloningLayout->addWidget(cloneNote, 0, Qt::AlignHCenter);
    state->pages->addWidget(state->cloningPage);

    // 第三步：完成。
    state->donePage = new QWidget(state->pages);
    auto *doneLayout = new QVBoxLayout(state->donePage);
    doneLayout->setContentsMargins(20, 20, 20, 20);
    doneLayout->setSpacing(0);
    doneLayout->setAlignment(Qt::AlignCenter);
    auto *doneIcon = DigitalUi::iconCircle(
        Icons::Glyph::Check, 64, Theme::Success, Studio::successSoft(),
        Theme::alpha(Theme::Success, 0.35), state->donePage);
    doneLayout->addWidget(doneIcon, 0, Qt::AlignHCenter);
    doneLayout->addSpacing(14);
    doneLayout->addWidget(Ui::label(QStringLiteral("克隆完成"), 14,
                                     QFont::DemiBold, Theme::Text1,
                                     state->donePage),
                          0, Qt::AlignHCenter);
    state->doneText = Ui::label(QString(), 10, QFont::Normal, Theme::Text2,
                                 state->donePage);
    state->doneText->setAlignment(Qt::AlignCenter);
    state->doneText->setWordWrap(true);
    doneLayout->addWidget(state->doneText);
    doneLayout->addSpacing(12);
    auto *doneNote = new QWidget(state->donePage);
    doneNote->setObjectName(QStringLiteral("digitalDoneNote"));
    doneNote->setStyleSheet(
        QStringLiteral("#digitalDoneNote { background:%1; border:1px solid %2;"
                       " border-radius:5px; }")
            .arg(Theme::alpha(Theme::Surface2, 0.5).name(QColor::HexArgb),
                 Theme::Border.name()));
    auto *doneNoteLayout = new QHBoxLayout(doneNote);
    doneNoteLayout->setContentsMargins(8, 5, 8, 5);
    doneNoteLayout->setSpacing(4);
    doneNoteLayout->addWidget(Studio::iconLabel(Icons::Glyph::Mic, 9,
                                                 Theme::Ai, doneNote));
    doneNoteLayout->addWidget(Ui::label(
        QStringLiteral("生成数字人口播时，会按 AI 文案自动合成配音"), 9,
        QFont::Normal, Theme::Text3, doneNote));
    doneLayout->addWidget(doneNote, 0, Qt::AlignHCenter);
    state->pages->addWidget(state->donePage);

    // 底栏按钮。
    state->cancelButton = new Button(QStringLiteral("取消"), Button::Default,
                                     card);
    state->startButton = new Button(QStringLiteral("开始克隆"), Button::Primary,
                                    card);
    state->startButton->setLeadingGlyph(Icons::Glyph::Sparkle);
    state->cancelCloneButton = new Button(QStringLiteral("取消克隆"),
                                          Button::Default, card);
    state->doneFooter = new QWidget(card);
    auto *doneFooterLayout = new QHBoxLayout(state->doneFooter);
    doneFooterLayout->setContentsMargins(0, 0, 0, 0);
    doneFooterLayout->setSpacing(4);
    doneFooterLayout->addWidget(Studio::iconLabel(Icons::Glyph::Check, 12,
                                                   Theme::Success,
                                                   state->doneFooter));
    doneFooterLayout->addWidget(Ui::label(
        QStringLiteral("音色已添加到「我的克隆」"), 9, QFont::Normal,
        Theme::Success, state->doneFooter));
    card->addFooterButton(state->doneFooter);
    card->addFooterButton(state->cancelCloneButton);
    card->addFooterButton(state->cancelButton);
    card->addFooterButton(state->startButton);

    auto stopPreview = [state] {
        if (state->player) {
            state->player->stop();
        }
        state->previewing = false;
        if (state->samplePlay) {
            state->samplePlay->setGlyph(Icons::Glyph::Play);
            state->samplePlay->setToolTipText(QStringLiteral("试听人声样本"));
        }
    };

    state->refresh = [state] {
        state->pages->setCurrentWidget(
            state->step == CloneState::Step::Form
                ? state->formPage
                : (state->step == CloneState::Step::Cloning
                       ? state->cloningPage
                       : state->donePage));
        state->cancelButton->setVisible(state->step
                                        == CloneState::Step::Form);
        state->startButton->setVisible(state->step
                                       == CloneState::Step::Form);
        state->startButton->setEnabled(
            !state->samplePath.isEmpty()
            && !state->nameEdit->text().trimmed().isEmpty()
            && state->consent->isChecked());
        state->startButton->setToolTip(
            state->samplePath.isEmpty()
                ? QStringLiteral("请先上传人声样本")
                : (state->nameEdit->text().trimmed().isEmpty()
                       ? QStringLiteral("请填写音色名称")
                       : (!state->consent->isChecked()
                              ? QStringLiteral("请先确认声音授权")
                              : QStringLiteral("开始克隆专属音色"))));
        state->cancelCloneButton->setVisible(
            state->step == CloneState::Step::Cloning);
        state->doneFooter->setVisible(state->step == CloneState::Step::Done);
        if (state->step == CloneState::Step::Form) {
            state->sampleStack->setFixedHeight(
                state->samplePath.isEmpty() ? 112 : 56);
            state->sampleStack->setCurrentWidget(
                state->samplePath.isEmpty() ? state->dropPage
                                            : state->chosenPage);
            if (!state->samplePath.isEmpty()) {
                state->sampleName->setText(state->sampleLabel);
                state->sampleMeta->setText(
                    QStringLiteral("%1 · %2 · %3")
                        .arg(state->sampleDuration, state->sampleSize,
                             QStringLiteral("样本已就绪")));
            }
        }
    };

    auto setSample = [state](const QString &path, const QString &label,
                                   const QString &size,
                                   const QString &duration) {
        state->samplePath = path;
        state->sampleLabel = label;
        state->sampleSize = size;
        state->sampleDuration = duration;
        if (state->refresh) {
            state->refresh();
        }
    };

    auto importSample = [this, state, setSample](const QString &path) {
        if (path.isEmpty()) {
            return;
        }
        if (!isVoiceSampleFile(path)) {
            emit toastRequested(
                QStringLiteral("请上传音频或视频人声样本"
                               "（MP3 / WAV / MP4 / MOV）"));
            return;
        }
        if (state->player) {
            state->player->stop();
        }
        state->previewing = false;
        if (state->samplePlay) {
            state->samplePlay->setGlyph(Icons::Glyph::Play);
        }
        const QFileInfo info(path);
        setSample(info.absoluteFilePath(), info.fileName(),
                  formatSampleSize(info.size()), QStringLiteral("00:18"));
    };

    auto openSamplePicker = [this, importSample] {
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("上传人声样本"), QString(),
            QStringLiteral("音频或视频 (*.mp3 *.wav *.m4a *.aac *.flac *.ogg "
                           "*.mp4 *.mov *.m4v *.webm)"));
        importSample(path);
    };

    connect(uploadSample, &QAbstractButton::clicked, card, openSamplePicker);
    connect(replace, &QAbstractButton::clicked, card, openSamplePicker);
    connect(demoSample, &QAbstractButton::clicked, card,
            [this, state, setSample, stopPreview] {
        stopPreview();
        const QString path =
            DigitalUi::sampleAudioLocalPath(defaultVoiceId());
        if (path.isEmpty()) {
            emit toastRequested(QStringLiteral("示例样本不可用"));
            return;
        }
        setSample(path, QStringLiteral("示例人声样本.mp3"),
                  QStringLiteral("1.8 MB"), QStringLiteral("00:20"));
    });
    connect(drop, &DigitalUi::DashedDropArea::filesDropped, card,
            [importSample](const QStringList &paths) {
                if (!paths.isEmpty()) {
                    importSample(paths.first());
                }
            });
    connect(removeSample, &QAbstractButton::clicked, card,
            [state, stopPreview] {
        stopPreview();
        state->samplePath.clear();
        state->sampleLabel.clear();
        state->sampleSize.clear();
        state->sampleDuration.clear();
        if (state->refresh) {
            state->refresh();
        }
    });
    connect(state->samplePlay, &QAbstractButton::clicked, card,
            [state, stopPreview] {
                if (state->samplePath.isEmpty()) {
                    return;
                }
                if (state->previewing) {
                    stopPreview();
                    return;
                }
                state->player->setSource(
                    QUrl::fromLocalFile(state->samplePath));
                state->player->play();
                state->previewing = true;
                state->samplePlay->setGlyph(Icons::Glyph::Pause);
                state->samplePlay->setToolTipText(
                    QStringLiteral("停止试听人声样本"));
            });
    connect(state->player, &QMediaPlayer::mediaStatusChanged, card,
            [state, stopPreview](QMediaPlayer::MediaStatus status) {
                if (status == QMediaPlayer::EndOfMedia
                    || status == QMediaPlayer::InvalidMedia) {
                    stopPreview();
                }
            });
    connect(state->player, &QMediaPlayer::errorOccurred, card,
            [stopPreview](QMediaPlayer::Error, const QString &) {
                stopPreview();
            });
    connect(state->nameEdit, &QLineEdit::textChanged, card,
            [state](const QString &) {
                if (state->refresh) {
                    state->refresh();
                }
            });
    connect(state->consent, &QAbstractButton::toggled, card,
            [state](bool) {
                if (state->refresh) {
                    state->refresh();
                }
            });

    auto stopCloneTask = [state] {
        if (state->cloneTask) {
            state->cloneTask->cancel();
            disconnect(state->cloneTask, nullptr, nullptr, nullptr);
            state->cloneTask = nullptr;
        }
        if (state->cloneThread) {
            state->cloneThread->quit();
            state->cloneThread->wait(3000);
            state->cloneThread = nullptr;
        }
    };
    auto stopTimers = [state, stopCloneTask] {
        stopCloneTask();
        if (state->closeTimer) {
            state->closeTimer->stop();
        }
    };

    connect(state->closeTimer, &QTimer::timeout, card,
            [overlay] { overlay->closeModal(); });
    connect(state->startButton, &QAbstractButton::clicked, card,
            [this, state, stopPreview, stopCloneTask, overlay] {
                if (state->step != CloneState::Step::Form
                    || state->samplePath.isEmpty()
                    || state->nameEdit->text().trimmed().isEmpty()
                    || !state->consent->isChecked()) {
                    return;
                }
                const AppConfig config =
                    m_config ? m_config->config() : AppConfig();
                if (config.service.apiKey.trimmed().isEmpty()) {
                    emit toastRequested(
                        QStringLiteral("克隆音色需要 API Key，请先在设置中填写"));
                    overlay->closeModal();
                    emit navigateRequested(QStringLiteral("settings"));
                    return;
                }
                stopPreview();
                stopCloneTask();
                state->step = CloneState::Step::Cloning;
                state->progress = 0;
                if (state->progressName) {
                    state->progressName->setText(state->sampleLabel);
                }
                if (state->progressPercent) {
                    state->progressPercent->setText(QStringLiteral("0%"));
                }
                if (state->progressBar) {
                    state->progressBar->setValue(0);
                }
                if (state->stageLabel) {
                    state->stageLabel->setText(
                        QStringLiteral("正在准备人声样本 · 请保持页面打开"));
                }
                if (state->refresh) {
                    state->refresh();
                }

                QString cacheDir = QStandardPaths::writableLocation(
                    QStandardPaths::CacheLocation);
                if (cacheDir.isEmpty()) {
                    cacheDir = QDir::tempPath();
                }
                Digital::VoiceCloneRequest request;
                request.baseUrl = config.service.apiUrl;
                request.apiKey = config.service.apiKey.trimmed();
                request.samplePath = state->samplePath;
                request.sampleLabel = state->sampleLabel;
                request.name = state->nameEdit->text().trimmed();
                request.workDir =
                    QDir(cacheDir).filePath(
                        QStringLiteral("digital/clone_%1")
                            .arg(QDateTime::currentMSecsSinceEpoch()));

                auto *task = new Digital::VoiceCloneTask(request);
                auto *thread = new QThread;
                task->moveToThread(thread);
                connect(thread, &QThread::started, task,
                        &Digital::VoiceCloneTask::run);
                connect(task, &Digital::VoiceCloneTask::progressChanged,
                        this, [state](int percent, const QString &status) {
                            if (state->step != CloneState::Step::Cloning) {
                                return;
                            }
                            state->progress = qBound(0, percent, 100);
                            if (state->stageLabel) {
                                state->stageLabel->setText(
                                    QStringLiteral("%1 · 请保持页面打开")
                                        .arg(status));
                            }
                            if (state->progressPercent) {
                                state->progressPercent->setText(
                                    QStringLiteral("%1%").arg(percent));
                            }
                            if (state->progressBar) {
                                state->progressBar->setValue(
                                    qMax(3, percent));
                            }
                        });
                connect(task, &Digital::VoiceCloneTask::finished, this,
                        [this, state](
                            bool success, const QString &voiceId,
                            const QString &voiceModel, const QString &name,
                            const QString &error) {
                            if (state->step != CloneState::Step::Cloning) {
                                return;
                            }
                            if (state->cloneThread) {
                                state->cloneThread->quit();
                                state->cloneThread->wait(2000);
                                state->cloneThread = nullptr;
                            }
                            state->cloneTask = nullptr;
                            if (!success) {
                                state->progress = 0;
                                state->step = CloneState::Step::Form;
                                if (state->refresh) {
                                    state->refresh();
                                }
                                QMessageBox::warning(
                                    this, QStringLiteral("克隆音色失败"),
                                    error.isEmpty()
                                        ? QStringLiteral("请稍后重试。")
                                        : error);
                                emit toastRequested(
                                    QStringLiteral("克隆音色失败：%1")
                                        .arg(error));
                                return;
                            }
                            state->voice = makeClonedVoice(
                                name, state->samplePath, state->sampleLabel,
                                m_project.clonedVoices.size(), voiceId,
                                voiceModel);
                            // 立即写入「我的克隆」：完成页之后可能被
                            // Esc/关闭按钮提前关闭，不能延后到自动关闭。
                            addClonedVoice(state->voice);
                            state->step = CloneState::Step::Done;
                            state->progress = 100;
                            if (state->doneText) {
                                state->doneText->setText(
                                    QStringLiteral("「%1」已加入「我的克隆」，"
                                                   "并设为当前音色")
                                        .arg(name));
                            }
                            if (state->refresh) {
                                state->refresh();
                            }
                            state->closeTimer->start();
                        });
                connect(thread, &QThread::finished, task,
                        &QObject::deleteLater);
                connect(thread, &QThread::finished, thread,
                        &QObject::deleteLater);
                state->cloneTask = task;
                state->cloneThread = thread;
                thread->start();
            });
    connect(state->cancelCloneButton, &QAbstractButton::clicked, card,
            [state, stopTimers, stopPreview] {
                stopTimers();
                stopPreview();
                state->progress = 0;
                state->step = CloneState::Step::Form;
                if (state->refresh) {
                    state->refresh();
                }
            });
    connect(state->cancelButton, &QAbstractButton::clicked, overlay,
            &ModalOverlay::closeModal);
    connect(overlay, &ModalOverlay::closed, card,
            [state, overlay, stopTimers, stopPreview] {
                stopTimers();
                stopPreview();
                if (state->player) {
                    state->player->stop();
                }
                overlay->deleteLater();
            });

    state->refresh();
    overlay->showModal(card);
    state->nameEdit->setFocus();
    state->nameEdit->selectAll();
}

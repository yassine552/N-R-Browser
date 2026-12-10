// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <ui/TranslationBar.h>

#include <ui/IconProvider.h>
#include <core/TranslationService.h>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>

TranslationBar::TranslationBar(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("translationBar"));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 4, 8, 4);
    layout->setSpacing(6);

    m_label = new QLabel(this);
    m_label->setObjectName(QStringLiteral("translationLabel"));

    m_language = new QComboBox(this);
    m_language->setObjectName(QStringLiteral("translationLanguage"));

    m_action = new QPushButton(this);
    m_action->setObjectName(QStringLiteral("translationAction"));

    m_settings = new QPushButton(this);

    m_close = new QPushButton(IconProvider::icon(QStringLiteral("close")),
                              QString(), this);
    m_close->setToolTip(tr("Close"));
    m_close->setFixedWidth(m_close->sizeHint().height());

    layout->addWidget(m_label, 1);
    layout->addWidget(m_language);
    layout->addWidget(m_action);
    layout->addWidget(m_settings);
    layout->addWidget(m_close);

    connect(m_action, &QPushButton::clicked, this, [this]() {
        if (m_mode == Mode::Offer || m_mode == Mode::Error)
            emit translateRequested(m_language->currentData().toString());
        else if (m_mode == Mode::Done)
            emit restoreRequested();
    });
    connect(m_language, &QComboBox::currentIndexChanged, this, [this]() {
        // Switching the target of an already-translated page re-translates
        // from the ORIGINAL text (PageTranslator restores first).
        if (m_mode == Mode::Done)
            emit translateRequested(m_language->currentData().toString());
    });
    connect(m_settings, &QPushButton::clicked, this, &TranslationBar::settingsRequested);
    connect(m_close, &QPushButton::clicked, this, [this]() {
        hideBar();
        emit dismissed();
    });

    hide();
}

QString TranslationBar::languageName(const QString &code)
{
    const QString name = TranslationService::languageDisplayName(code);
    return name.isEmpty() ? code : name;
}

void TranslationBar::rebuildLanguageModel(const QString &selectCode)
{
    m_language->blockSignals(true);
    m_language->clear();
    const QList<TranslationLanguage> languages = TranslationService::commonLanguages();
    int index = 0;
    for (int i = 0; i < languages.size(); ++i) {
        m_language->addItem(languages.at(i).name, languages.at(i).code);
        if (languages.at(i).code == selectCode)
            index = i;
    }
    m_language->setCurrentIndex(index);
    m_language->blockSignals(false);
}

void TranslationBar::setMode(Mode mode)
{
    m_mode = mode;
    m_language->setVisible(mode == Mode::Offer || mode == Mode::Done);
    m_settings->setVisible(mode == Mode::Error);
    m_action->setVisible(true);
    switch (mode) {
    case Mode::Offer:
        m_action->setText(tr("Translate"));
        m_settings->hide();
        break;
    case Mode::Progress:
        m_action->hide();
        m_settings->hide();
        break;
    case Mode::Done:
        m_action->setText(tr("Show original"));
        m_settings->hide();
        break;
    case Mode::Error:
        m_action->setText(tr("Retry"));
        m_settings->setText(tr("Settings…"));
        break;
    case Mode::Hidden:
        break;
    }
    if (mode == Mode::Hidden)
        hide();
    else
        show();
}

void TranslationBar::showOffer(const QString &pageLanguageName, const QString &targetCode)
{
    m_offerPageLanguage = pageLanguageName;
    rebuildLanguageModel(targetCode);
    m_label->setText(tr("This page appears to be in %1.")
                         .arg(pageLanguageName.isEmpty()
                                  ? tr("another language") : pageLanguageName));
    setMode(Mode::Offer);
}

void TranslationBar::showProgress(const QString &targetCode, int done, int total)
{
    if (m_mode == Mode::Hidden || m_mode == Mode::Offer) {
        rebuildLanguageModel(targetCode);
        m_language->hide();
    }
    const int percent = total > 0 ? int(100.0 * done / total) : 0;
    if (total > 1)
        m_label->setText(tr("Translating to %1… %2%")
                             .arg(languageName(targetCode)).arg(percent));
    else
        m_label->setText(tr("Translating to %1…").arg(languageName(targetCode)));
    setMode(Mode::Progress);
}

void TranslationBar::showDone(const QString &targetCode)
{
    rebuildLanguageModel(targetCode);
    m_label->setText(tr("Translated to %1.").arg(languageName(targetCode)));
    setMode(Mode::Done);
}

void TranslationBar::showError(const QString &message)
{
    m_label->setText(message);
    setMode(Mode::Error);
}

void TranslationBar::hideBar()
{
    setMode(Mode::Hidden);
}

QString TranslationBar::currentTarget() const
{
    return m_language->currentData().toString();
}

void TranslationBar::retranslateUi()
{
    m_close->setToolTip(tr("Close"));
    switch (m_mode) {
    case Mode::Offer:
        m_label->setText(tr("This page appears to be in %1.")
                             .arg(m_offerPageLanguage.isEmpty()
                                      ? tr("another language") : m_offerPageLanguage));
        m_action->setText(tr("Translate"));
        break;
    case Mode::Done:
        m_action->setText(tr("Show original"));
        break;
    case Mode::Error:
        m_action->setText(tr("Retry"));
        m_settings->setText(tr("Settings…"));
        break;
    default:
        break;
    }
}

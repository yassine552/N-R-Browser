// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;

// Slim in-chrome bar for full-page translation, mirroring the classic
// browser translate bar:
//   Offer     "This page appears to be in French." [Translate] [Not now]
//   Progress  "Translating to French… 45%"
//   Done      "Translated to French." [Show original] [target selector]
//   Error     message [Retry] [Settings…]
// The bar NEVER starts a translation by itself: every network request is
// triggered by an explicit user click (Translate / Retry).
class TranslationBar : public QWidget
{
    Q_OBJECT
public:
    enum class Mode {
        Hidden,
        Offer,      // page language differs; waiting for an explicit click
        Progress,   // batches in flight
        Done,       // translated; original restorable
        Error,      // failure with a message
    };

    explicit TranslationBar(QWidget *parent = nullptr);

    void showOffer(const QString &pageLanguageName, const QString &targetCode);
    void showProgress(const QString &targetCode, int done, int total);
    void showDone(const QString &targetCode);
    void showError(const QString &message);
    void hideBar();

    QString currentTarget() const;

    void retranslateUi();

signals:
    // The user explicitly asked to translate into this code.
    void translateRequested(const QString &targetCode);
    // The user asked to see the original text again.
    void restoreRequested();
    void settingsRequested();
    void dismissed();

private:
    void setMode(Mode mode);
    void rebuildLanguageModel(const QString &selectCode);
    static QString languageName(const QString &code);

    Mode m_mode = Mode::Hidden;
    QLabel *m_label = nullptr;
    QComboBox *m_language = nullptr;
    QPushButton *m_action = nullptr;    // Translate / Show original / Retry
    QPushButton *m_settings = nullptr;  // "Settings…" (error mode)
    QPushButton *m_close = nullptr;
    QString m_offerPageLanguage;
};

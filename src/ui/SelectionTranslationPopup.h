// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QWidget>

class QLabel;
class QPushButton;
class QComboBox;
class TranslationService;

// Clean floating popup for selected-text translation.
//
// Shows the original selection (elided), the translation, a target
// language selector and a Copy button. The translation request is made
// ONLY when the user explicitly invokes "Translate selection" (context
// menu / toolbar) or changes the target language in this popup.
class SelectionTranslationPopup : public QWidget
{
    Q_OBJECT
public:
    explicit SelectionTranslationPopup(TranslationService *service,
                                       QWidget *parent = nullptr);

    // Starts a translation of `text` into `targetCode` and shows the
    // popup near `globalPos` (kept inside the parent window).
    void translateAndShow(const QString &text, const QString &targetCode,
                          const QPoint &globalPos);

    void retranslateUi();

signals:
    void closed();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void runTranslation(const QString &targetCode);
    void placeNear(const QPoint &globalPos);
    void setBusy(bool busy);

    TranslationService *m_service = nullptr;
    QString m_text;
    QLabel *m_source = nullptr;      // elided original
    QLabel *m_result = nullptr;      // translation (selectable)
    QComboBox *m_language = nullptr; // target selector
    QPushButton *m_copy = nullptr;
    QPushButton *m_close = nullptr;
    QLabel *m_status = nullptr;      // busy / error line
    QString m_lastTranslation;
};

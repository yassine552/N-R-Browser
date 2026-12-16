// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <updater/UpdaterService.h>

#include <QDialog>

class QLabel;
class QProgressBar;
class QPushButton;
class QTextEdit;
class UpdaterService;

// Help > Check for Updates: a small, modeless window that mirrors the
// UpdaterService lifecycle. It is the ONLY UI of the update system:
// a state label, the release notes, a progress bar and the consent
// buttons — versions, signature verification and platform hand-off all
// come from UpdaterService (see INSTALLER_UPDATE_REPORT.md §4).
class UpdateDialog : public QDialog
{
    Q_OBJECT
public:
    explicit UpdateDialog(QWidget *parent = nullptr);
    ~UpdateDialog() override;

    void retranslateUi();

protected:
    void showEvent(QShowEvent *event) override;

private:
    void updateState();
    void onCheckFinished(bool updateAvailable, const QString &detail);
    void onVerificationFinished(bool ok, const QString &detail);
    void onInstallLaunched(bool ok, const QString &detail);
    void openReleasesPage();

    UpdaterService *m_service = nullptr;
    QLabel *m_infoLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    QTextEdit *m_notes = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_checkButton = nullptr;
    QPushButton *m_downloadButton = nullptr;
    QPushButton *m_installButton = nullptr;
    QPushButton *m_pageButton = nullptr;
    QPushButton *m_closeButton = nullptr;
    bool m_autoChecked = false;
};

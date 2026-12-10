// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <ui/ClearDataDialog.h>

#include <adblock/AdBlockClient.h>
#include <ui/UiContext.h>
#include <data/FaviconStore.h>
#include <data/HistoryStore.h>
#include <core/Paths.h>
#include <data/TopSitesStore.h>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

using namespace std::chrono_literals;

ClearDataDialog::ClearDataDialog(const UiContext &services, QWidget *parent)
    : QDialog(parent)
    , m_services(services)
{
    setModal(true);
    setWindowTitle(tr("Clear browsing data"));

    auto *layout = new QVBoxLayout(this);
    auto *info = new QLabel(tr("Select what to delete. Clearing affects this device only."), this);
    info->setWordWrap(true);

    m_historyCheck = new QCheckBox(tr("Browsing history"), this);
    m_historyCheck->setChecked(true);
    m_cookiesCheck = new QCheckBox(tr("Cookies and site sign-ins"), this);
    m_cookiesCheck->setChecked(true);
    m_cacheCheck = new QCheckBox(tr("Cached files and images"), this);
    m_cacheCheck->setChecked(true);
    m_storageCheck = new QCheckBox(
        tr("All persistent site storage (applied on next restart)"), this);
    m_storageCheck->setChecked(false);

    auto *storageNote = new QLabel(
        tr("Persistent storage (local storage, databases, service workers) is removed "
           "before the browser starts again, because the engine must be closed for a "
           "safe wipe."), this);
    storageNote->setWordWrap(true);
    storageNote->setObjectName(QStringLiteral("noteLabel"));

    m_resultLabel = new QLabel(this);
    m_resultLabel->setWordWrap(true);

    auto *buttons = new QDialogButtonBox(Qt::Horizontal, this);
    QPushButton *clear = buttons->addButton(tr("Clear now"), QDialogButtonBox::ActionRole);
    QPushButton *close = buttons->addButton(QDialogButtonBox::Close);
    connect(clear, &QPushButton::clicked, this, &ClearDataDialog::clearNow);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);

    layout->addWidget(info);
    layout->addWidget(m_historyCheck);
    layout->addWidget(m_cookiesCheck);
    layout->addWidget(m_cacheCheck);
    layout->addWidget(m_storageCheck);
    layout->addWidget(storageNote);
    layout->addWidget(m_resultLabel);
    layout->addWidget(buttons);
}

void ClearDataDialog::clearNow()
{
    QStringList cleared;

    if (m_historyCheck->isChecked()) {
        if (m_services.history->clearAll()) {
            // Derived-from-history data must go with it: the favicon cache
            // (its host set IS browsing data) and the Top-Sites dismissal
            // list. Explicitly pinned sites survive, like bookmarks.
            if (m_services.favicons)
                m_services.favicons->clearAll();
            cleared << tr("history");
        }
    }
    if (m_cookiesCheck->isChecked()) {
        emit clearCookiesRequested();
        m_services.adBlock->resetBlockedTotal();
        cleared << tr("cookies");
    }
    if (m_cacheCheck->isChecked()) {
        emit clearHttpCacheRequested();
        emit clearVisitedLinksRequested();
        cleared << tr("cache");
    }
    if (m_storageCheck->isChecked()) {
        Paths::setPendingClearSiteStorage(true);
        cleared << tr("site storage (on next restart)");
    }

    m_resultLabel->setText(cleared.isEmpty()
                               ? tr("Nothing was selected.")
                               : tr("Cleared: %1.").arg(cleared.join(QStringLiteral(", "))));
}

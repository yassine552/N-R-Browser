// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QDialog>

#include <ui/UiContext.h>

class QWidget;
class QLabel;
class QListWidget;
class QPushButton;

// Downloads list with progress, states, open/cancel/clear actions.
class DownloadsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit DownloadsDialog(const UiContext &services, QWidget *parent = nullptr);

private slots:
    void refresh();
    void openSelected();
    void cancelSelected();
    void clearFinished();

private:
    UiContext m_services;
    QListWidget *m_list = nullptr;
    QPushButton *m_openButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QPushButton *m_clearButton = nullptr;
    QLabel *m_emptyLabel = nullptr;
};

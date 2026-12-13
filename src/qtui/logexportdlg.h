/***************************************************************************
 *   Copyright (C) 2005-2026 by the Quassel Project                        *
 *   devel@quassel-irc.org                                                 *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) version 3.                                           *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.         *
 ***************************************************************************/

#pragma once

#include <QDialog>
#include <QVariantList>

class QLabel;
class QProgressBar;
class QPushButton;
class QTreeWidget;

/**
 * Lists the log exports the core has built, starts new ones, downloads and deletes them.
 * Exports are built by the core in the background; the list updates live.
 */
class LogExportDlg : public QDialog
{
    Q_OBJECT

public:
    explicit LogExportDlg(QWidget* parent = nullptr);

    /**
     * Asks for the details (date range, and the scope if \p scope is empty) and starts an export.
     * @return true if an export was requested
     */
    static bool startExport(QWidget* parent, const QString& scope = {}, const QVariantList& ids = {}, const QString& title = {});

private slots:
    void refresh();
    void updateButtons();
    void onNewExport();
    void onDownload();
    void onCancel();
    void onDelete();
    void onDownloadProgress(const QString& id, qint64 received, qint64 total);
    void onDownloadFinished(const QString& id, bool ok, const QString& error);

private:
    QString selectedId() const;

    QTreeWidget* _list;
    QPushButton* _newButton;
    QPushButton* _downloadButton;
    QPushButton* _cancelButton;
    QPushButton* _deleteButton;
    QLabel* _downloadLabel;
    QProgressBar* _downloadProgress;
};

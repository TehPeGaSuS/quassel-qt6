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

#include "logexportdlg.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimeZone>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "client.h"
#include "clientlogexportmanager.h"
#include "network.h"

namespace {
QString stateText(const QVariantMap& entry)
{
    const QString state = entry.value("state").toString();
    if (state == "running")
        return LogExportDlg::tr("Building… %1%").arg(entry.value("progress").toInt());
    if (state == "ready")
        return LogExportDlg::tr("Ready");
    if (state == "cancelled")
        return LogExportDlg::tr("Cancelled");
    const QString error = entry.value("error").toString();
    return error.isEmpty() ? LogExportDlg::tr("Failed") : LogExportDlg::tr("Failed: %1").arg(error);
}

QString fileSafe(QString name)
{
    static const QString bad = QStringLiteral("/\\:*?\"<>|# ");
    for (QChar& c : name) {
        if (bad.contains(c) || c.unicode() < 0x20)
            c = '_';
    }
    return name.isEmpty() ? QStringLiteral("logs") : name;
}
}  // namespace

LogExportDlg::LogExportDlg(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Log Exports"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(720, 360);

    auto* info = new QLabel(tr("The core builds exports in the background, so you can close this window or disconnect meanwhile. "
                               "Each export is a .tar.gz with one plain-text log per chat. The core deletes old exports after a few days."),
                            this);
    info->setWordWrap(true);

    _list = new QTreeWidget(this);
    _list->setRootIsDecorated(false);
    _list->setHeaderLabels({tr("Export"), tr("Created"), tr("Size"), tr("Status")});
    _list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    _list->header()->setStretchLastSection(false);
    _list->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);

    _newButton = new QPushButton(tr("New Export..."), this);
    _downloadButton = new QPushButton(tr("Download..."), this);
    _cancelButton = new QPushButton(tr("Cancel"), this);
    _deleteButton = new QPushButton(tr("Delete"), this);
    auto* closeButton = new QPushButton(tr("Close"), this);

    _downloadLabel = new QLabel(this);
    _downloadProgress = new QProgressBar(this);
    _downloadLabel->hide();
    _downloadProgress->hide();

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(_newButton);
    buttons->addWidget(_downloadButton);
    buttons->addWidget(_cancelButton);
    buttons->addWidget(_deleteButton);
    buttons->addStretch();
    buttons->addWidget(closeButton);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(info);
    layout->addWidget(_list);
    layout->addWidget(_downloadLabel);
    layout->addWidget(_downloadProgress);
    layout->addLayout(buttons);

    connect(_newButton, &QPushButton::clicked, this, &LogExportDlg::onNewExport);
    connect(_downloadButton, &QPushButton::clicked, this, &LogExportDlg::onDownload);
    connect(_cancelButton, &QPushButton::clicked, this, &LogExportDlg::onCancel);
    connect(_deleteButton, &QPushButton::clicked, this, &LogExportDlg::onDelete);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::close);
    connect(_list, &QTreeWidget::itemSelectionChanged, this, &LogExportDlg::updateButtons);
    connect(_list, &QTreeWidget::itemDoubleClicked, this, &LogExportDlg::onDownload);

    if (ClientLogExportManager* manager = Client::logExportManager()) {
        connect(manager, &LogExportManager::exportsChanged, this, &LogExportDlg::refresh);
        connect(manager, &ClientLogExportManager::downloadProgress, this, &LogExportDlg::onDownloadProgress);
        connect(manager, &ClientLogExportManager::downloadFinished, this, &LogExportDlg::onDownloadFinished);
        if (manager->isDownloading()) {
            _downloadLabel->setText(tr("Downloading..."));
            _downloadLabel->show();
            _downloadProgress->show();
        }
    }
    refresh();
}

QString LogExportDlg::selectedId() const
{
    const QList<QTreeWidgetItem*> selected = _list->selectedItems();
    return selected.isEmpty() ? QString() : selected.first()->data(0, Qt::UserRole).toString();
}

void LogExportDlg::refresh()
{
    ClientLogExportManager* manager = Client::logExportManager();
    const QString selected = selectedId();
    _list->clear();
    if (!manager) {
        updateButtons();
        return;
    }
    const QLocale locale;
    for (const QVariant& item : manager->exports()) {
        const QVariantMap entry = item.toMap();
        auto* row = new QTreeWidgetItem(_list);
        row->setData(0, Qt::UserRole, entry.value("id"));
        row->setText(0, entry.value("title").toString());
        row->setText(1, locale.toString(QDateTime::fromMSecsSinceEpoch(entry.value("created").toLongLong()).toLocalTime(), QLocale::ShortFormat));
        const qint64 size = entry.value("size").toLongLong();
        row->setText(2, size > 0 ? locale.formattedDataSize(size) : QString());
        row->setText(3, stateText(entry));
        row->setToolTip(3, entry.value("error").toString());
        if (entry.value("id").toString() == selected)
            row->setSelected(true);
    }
    _list->resizeColumnToContents(1);
    _list->resizeColumnToContents(2);
    updateButtons();
}

void LogExportDlg::updateButtons()
{
    ClientLogExportManager* manager = Client::logExportManager();
    const QVariantMap entry = manager ? manager->exportInfo(selectedId()) : QVariantMap();
    const QString state = entry.value("state").toString();
    _newButton->setEnabled(manager != nullptr);
    _downloadButton->setEnabled(manager && state == "ready" && !manager->isDownloading());
    _cancelButton->setEnabled(manager && (state == "running" || (manager->isDownloading() && manager->downloadingId() == selectedId())));
    _deleteButton->setEnabled(manager && !entry.isEmpty() && state != "running");
}

bool LogExportDlg::startExport(QWidget* parent, const QString& scope, const QVariantList& ids, const QString& title)
{
    ClientLogExportManager* manager = Client::logExportManager();
    if (!manager) {
        QMessageBox::information(parent, tr("Log Exports"), tr("This core can't build log exports (it needs a newer quassel-qt6 core)."));
        return false;
    }

    QDialog dlg(parent);
    dlg.setWindowTitle(tr("New Log Export"));
    auto* form = new QFormLayout;

    QComboBox* what = nullptr;
    if (scope.isEmpty()) {
        what = new QComboBox(&dlg);
        what->addItem(tr("All chats"), QVariant());
        for (NetworkId id : Client::networkIds()) {
            if (const Network* net = Client::network(id))
                what->addItem(tr("All chats on %1").arg(net->networkName()), QVariant::fromValue(id.toInt()));
        }
        form->addRow(tr("Export:"), what);
    }
    else {
        form->addRow(tr("Export:"), new QLabel(title, &dlg));
    }

    auto* range = new QCheckBox(tr("Only messages between"), &dlg);
    auto* from = new QDateEdit(QDate::currentDate().addDays(-30), &dlg);
    auto* to = new QDateEdit(QDate::currentDate(), &dlg);
    from->setCalendarPopup(true);
    to->setCalendarPopup(true);
    from->setEnabled(false);
    to->setEnabled(false);
    connect(range, &QCheckBox::toggled, from, &QWidget::setEnabled);
    connect(range, &QCheckBox::toggled, to, &QWidget::setEnabled);
    auto* rangeRow = new QHBoxLayout;
    rangeRow->addWidget(from);
    rangeRow->addWidget(new QLabel(tr("and"), &dlg));
    rangeRow->addWidget(to);
    form->addRow(range);
    form->addRow(QString(), rangeRow);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    box->button(QDialogButtonBox::Ok)->setText(tr("Start Export"));
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* layout = new QVBoxLayout(&dlg);
    layout->addLayout(form);
    layout->addWidget(box);

    if (dlg.exec() != QDialog::Accepted)
        return false;

    QVariantMap params;
    if (what) {
        if (what->currentData().isValid()) {
            params["scope"] = QStringLiteral("network");
            params["ids"] = QVariantList{what->currentData()};
        }
        else {
            params["scope"] = QStringLiteral("all");
        }
        params["title"] = what->currentText();
    }
    else {
        params["scope"] = scope;
        params["ids"] = ids;
        params["title"] = title;
    }
    if (range->isChecked()) {
        QDate first = from->date(), last = to->date();
        if (first > last)
            std::swap(first, last);
        // Local days: from the start of the first to the end of the last
        params["from"] = QDateTime(first, QTime(0, 0)).toMSecsSinceEpoch();
        params["to"] = QDateTime(last.addDays(1), QTime(0, 0)).toMSecsSinceEpoch() - 1;
        params["title"] = tr("%1, %2 to %3")
                              .arg(params["title"].toString(),
                                   QLocale().toString(first, QLocale::ShortFormat),
                                   QLocale().toString(last, QLocale::ShortFormat));
    }
    manager->requestStartExport(params);
    return true;
}

void LogExportDlg::onNewExport()
{
    startExport(this);
}

void LogExportDlg::onDownload()
{
    ClientLogExportManager* manager = Client::logExportManager();
    const QString id = selectedId();
    const QVariantMap entry = manager ? manager->exportInfo(id) : QVariantMap();
    if (entry.value("state").toString() != "ready" || manager->isDownloading())
        return;

    const QString created = QDateTime::fromMSecsSinceEpoch(entry.value("created").toLongLong()).toLocalTime().toString("yyyy-MM-dd");
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    const QString suggested = QDir(dir).filePath(QStringLiteral("quassel-%1-%2.tar.gz").arg(fileSafe(entry.value("title").toString()).left(60), created));
    const QString path = QFileDialog::getSaveFileName(this, tr("Save Log Export"), suggested, tr("Compressed archives (*.tar.gz)"));
    if (path.isEmpty())
        return;
    QString error;
    if (!manager->startDownload(id, path, &error)) {
        QMessageBox::warning(this, tr("Download"), error);
        return;
    }
    _downloadLabel->setText(tr("Downloading %1...").arg(entry.value("title").toString()));
    _downloadLabel->show();
    _downloadProgress->setRange(0, 1000);
    _downloadProgress->setValue(0);
    _downloadProgress->show();
    updateButtons();
}

void LogExportDlg::onCancel()
{
    ClientLogExportManager* manager = Client::logExportManager();
    if (!manager)
        return;
    const QString id = selectedId();
    if (manager->isDownloading() && manager->downloadingId() == id)
        manager->cancelDownload();
    else if (manager->exportInfo(id).value("state").toString() == "running")
        manager->requestCancelExport(id);
}

void LogExportDlg::onDelete()
{
    ClientLogExportManager* manager = Client::logExportManager();
    const QString id = selectedId();
    if (!manager || id.isEmpty())
        return;
    if (QMessageBox::question(this,
                              tr("Delete Export"),
                              tr("Delete \"%1\" from the core?").arg(manager->exportInfo(id).value("title").toString()),
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No)
        == QMessageBox::Yes)
        manager->requestDeleteExport(id);
}

void LogExportDlg::onDownloadProgress(const QString& id, qint64 received, qint64 total)
{
    Q_UNUSED(id)
    _downloadProgress->setRange(0, 1000);
    _downloadProgress->setValue(total > 0 ? int(received * 1000 / total) : 0);
    _downloadProgress->setFormat(QStringLiteral("%1 / %2").arg(QLocale().formattedDataSize(received), QLocale().formattedDataSize(total)));
    _downloadProgress->show();
    _downloadLabel->show();
}

void LogExportDlg::onDownloadFinished(const QString& id, bool ok, const QString& error)
{
    Q_UNUSED(id)
    _downloadProgress->hide();
    if (ok)
        _downloadLabel->setText(tr("Download finished."));
    else
        _downloadLabel->setText(tr("Download failed: %1").arg(error));
    updateButtons();
}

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

#include "clientlogexportmanager.h"

ClientLogExportManager::ClientLogExportManager(QObject* parent)
    : LogExportManager(parent)
{}

ClientLogExportManager::~ClientLogExportManager()
{
    cancelDownload();
}

bool ClientLogExportManager::startDownload(const QString& id, const QString& path, QString* error)
{
    if (isDownloading()) {
        if (error)
            *error = tr("Another download is still running");
        return false;
    }
    const QVariantMap entry = exportInfo(id);
    if (entry.value("state").toString() != "ready") {
        if (error)
            *error = tr("This export isn't ready");
        return false;
    }
    _file.setFileName(path + ".part");
    if (!_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = tr("Can't write %1").arg(_file.fileName());
        return false;
    }
    _downloadId = id;
    _targetPath = path;
    _total = exportSize(entry);
    _received = 0;
    _nextChunk = 0;
    emit downloadProgress(_downloadId, 0, _total);
    requestChunk(_downloadId, _nextChunk);
    return true;
}

void ClientLogExportManager::cancelDownload()
{
    if (!isDownloading())
        return;
    _file.close();
    _file.remove();
    const QString id = _downloadId;
    _downloadId.clear();
    emit downloadFinished(id, false, tr("Cancelled"));
}

void ClientLogExportManager::receiveChunk(const QString& id, int index, const QByteArray& data)
{
    if (id != _downloadId || index != _nextChunk)
        return;  // a reply for a cancelled or older download
    if (data.isEmpty()) {
        if (_received >= _total)
            finishDownload(true, {});
        else
            finishDownload(false, tr("The core stopped sending the export (was it deleted?)"));
        return;
    }
    if (_file.write(data) != data.size()) {
        finishDownload(false, tr("Writing %1 failed (disk full?)").arg(_file.fileName()));
        return;
    }
    _received += data.size();
    ++_nextChunk;
    emit downloadProgress(_downloadId, _received, _total);
    if (_received >= _total)
        finishDownload(true, {});
    else
        requestChunk(_downloadId, _nextChunk);  // one chunk at a time, so the connection stays usable
}

void ClientLogExportManager::finishDownload(bool ok, const QString& error)
{
    const QString id = _downloadId;
    _downloadId.clear();
    _file.close();
    QString message = error;
    if (ok) {
        QFile::remove(_targetPath);
        if (!_file.rename(_targetPath)) {
            ok = false;
            message = tr("Can't rename the download to %1").arg(_targetPath);
        }
    }
    if (!ok)
        _file.remove();
    emit downloadFinished(id, ok, message);
}

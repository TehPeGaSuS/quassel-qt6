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

#include "client-export.h"

#include <QFile>

#include "logexportmanager.h"

//! Client side of LogExportManager: downloads a finished export chunk by chunk into a local file
class CLIENT_EXPORT ClientLogExportManager : public LogExportManager
{
    Q_OBJECT

public:
    explicit ClientLogExportManager(QObject* parent = nullptr);
    ~ClientLogExportManager() override;

    //! Starts downloading export \p id into \p path; false (and \p error) if it can't start
    bool startDownload(const QString& id, const QString& path, QString* error = nullptr);
    void cancelDownload();
    bool isDownloading() const { return !_downloadId.isEmpty(); }
    QString downloadingId() const { return _downloadId; }

public slots:
    void receiveChunk(const QString& id, int index, const QByteArray& data) override;

signals:
    void downloadProgress(const QString& id, qint64 received, qint64 total);
    void downloadFinished(const QString& id, bool ok, const QString& error);

private:
    void finishDownload(bool ok, const QString& error);

    QString _downloadId;
    QString _targetPath;
    QFile _file;
    qint64 _total{0};
    qint64 _received{0};
    int _nextChunk{0};
};

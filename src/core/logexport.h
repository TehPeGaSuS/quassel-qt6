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

#include <atomic>

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QString>

#include "bufferinfo.h"
#include "message.h"
#include "types.h"

//! Plain-text log formatting shared by the admin --export-logs and the background exports
namespace LogExport {
QString formatLine(const Message& msg);  //!< "[yyyy-MM-dd HH:mm:ss] <nick> text"; empty for day changes
QString fileSafe(QString name);          //!< A name usable as a file name
}  // namespace LogExport

/**
 * Builds one export archive (.tar.gz, one .log per chat) in a worker thread.
 * Reads the backlog in pages, oldest first; cancel() stops it between pages.
 */
class LogExportJob : public QObject
{
    Q_OBJECT

public:
    LogExportJob(UserId user,
                 std::vector<BufferInfo> buffers,
                 QHash<int, QString> networkNames,
                 QDateTime from,
                 QDateTime to,
                 QString path);

    void cancel() { _cancel = true; }

public slots:
    void run();

signals:
    void progress(int percent);
    void finished(bool ok, const QString& error);

private:
    bool writeEntry(void* gz, const QString& name, const QString& sourceFile, qint64 size);

    UserId _user;
    std::vector<BufferInfo> _buffers;
    QHash<int, QString> _networkNames;
    QDateTime _from, _to;
    QString _path;
    std::atomic_bool _cancel{false};
};

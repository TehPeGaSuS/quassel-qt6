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

#include <QPointer>
#include <QThread>
#include <QTimer>

#include "logexportmanager.h"
#include "types.h"

class CoreSession;
class LogExportJob;

//! Core side of LogExportManager: runs export jobs and serves the finished archives
class CoreLogExportManager : public LogExportManager
{
    Q_OBJECT

public:
    explicit CoreLogExportManager(CoreSession* parent);
    ~CoreLogExportManager() override;

    //! Admin policy (command line / environment)
    static bool exportsEnabled();
    static int keepDays();
    static qint64 maxBytesPerUser();

public slots:
    void requestStartExport(const QVariantMap& params) override;
    void requestCancelExport(const QString& id) override;
    void requestDeleteExport(const QString& id) override;
    QByteArray requestChunk(const QString& id, qint64 offset) override;

private slots:
    void onJobProgress(int percent);
    void onJobFinished(bool ok, const QString& error);
    void cleanup();

private:
    QString exportDir() const;
    QString archivePath(const QString& id) const;
    QString metaPath(const QString& id) const;
    void load();
    void saveMeta(const QVariantMap& entry) const;
    void updateEntry(const QString& id, const QVariantMap& changes);
    void reportError(const QString& text);

    CoreSession* _session;
    UserId _user;
    QThread _thread;
    QPointer<LogExportJob> _job;
    QString _runningId;
    QTimer _cleanupTimer;
};

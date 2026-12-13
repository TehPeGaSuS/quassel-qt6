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

#include "common-export.h"

#include <QByteArray>
#include <QVariantList>
#include <QVariantMap>

#include "syncableobject.h"

/**
 * Log exports built by the core in the background and downloaded by clients.
 *
 * A client asks the core to build an export (requestStartExport); the core writes a .tar.gz with
 * one plain-text .log per chat into its own folder and keeps the list of exports up to date
 * (setExports, broadcast to every client). Clients download a finished export in chunks
 * (requestChunk → receiveChunk, answered only to the asking client).
 *
 * Each entry of exports() is a QVariantMap. Only types the Quassel protocol can carry (no qint64):
 *   id (QString), title (QString), created (QDateTime, UTC), size (QString: bytes, decimal),
 *   state ("running", "ready", "failed", "cancelled"), progress (int, 0-100), error (QString)
 *
 * Requires Quassel::Feature::LogExport on both sides.
 */
class COMMON_EXPORT LogExportManager : public SyncableObject
{
    Q_OBJECT
    SYNCABLE_OBJECT

public:
    explicit LogExportManager(QObject* parent = nullptr);

    QVariantList exports() const { return _exports; }
    QVariantMap exportInfo(const QString& id) const;
    static qint64 exportSize(const QVariantMap& entry) { return entry.value("size").toString().toLongLong(); }

    //! Bytes per download chunk
    static constexpr int ChunkSize = 256 * 1024;

public slots:
    QVariantList initExports() const { return _exports; }
    void initSetExports(const QVariantList& exports);
    void setExports(const QVariantList& exports);

    /**
     * Starts an export. params:
     *   scope: "all", "network" or "buffer"
     *   ids: QVariantList of network or buffer ids (ints) for "network"/"buffer"
     *   from, to: QDateTime (absent or invalid = no limit)
     *   title: QString shown in the list
     */
    virtual void requestStartExport(const QVariantMap& params) { REQUEST(ARG(params)) }
    virtual void requestCancelExport(const QString& id) { REQUEST(ARG(id)) }
    virtual void requestDeleteExport(const QString& id) { REQUEST(ARG(id)) }
    //! Returns chunk number \p index (ChunkSize bytes each) of a finished export; empty = end (or error)
    virtual QByteArray requestChunk(const QString& id, int index)
    {
        REQUEST(ARG(id), ARG(index))
        return {};
    }
    virtual void receiveChunk(const QString& id, int index, const QByteArray& data)
    {
        Q_UNUSED(id)
        Q_UNUSED(index)
        Q_UNUSED(data)
    }

signals:
    void exportsChanged();

protected:
    QVariantList _exports;
};

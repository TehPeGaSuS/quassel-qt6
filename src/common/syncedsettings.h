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

#include <QVariantMap>

#include "syncableobject.h"
#include "types.h"

/**
 * Key/value settings stored in the core (user_setting table) and synced to every client.
 *
 * Holds the settings that describe "your IRC" rather than one client's look (see the
 * core/client split): per-chat message filters and similar. Clients write through
 * requestSetValue(); the core stores the value and broadcasts setValue().
 * An invalid QVariant as value removes the key.
 *
 * Requires Quassel::Feature::SyncedSettings on both sides.
 */
class COMMON_EXPORT SyncedSettings : public SyncableObject
{
    Q_OBJECT
    SYNCABLE_OBJECT

public:
    explicit SyncedSettings(QObject* parent = nullptr);

    QVariant value(const QString& key, const QVariant& defaultValue = {}) const;
    //! Asks the core to set (or, with an invalid QVariant, remove) a value
    void requestSet(const QString& key, const QVariant& value)
    {
        requestSetValue(key, value.isValid() ? QVariantList{value} : QVariantList{});
    }
    bool contains(const QString& key) const { return _values.contains(key); }
    QStringList keys() const { return _values.keys(); }

    //! Limits against a misbehaving client
    static constexpr int MaxKeys = 20000;
    static constexpr int MaxKeyLength = 200;
    static bool isValidKey(const QString& key);

    //! MONITOR watch list of a network (QStringList of nicks)
    static QString monitorKey(NetworkId networkId) { return QStringLiteral("Monitor/%1").arg(networkId.toInt()); }
    QStringList monitorList(NetworkId networkId) const { return value(monitorKey(networkId)).toStringList(); }

public slots:
    QVariantMap initValues() const { return _values; }
    void initSetValues(const QVariantMap& values);

    // Over the wire the value travels in a list ([value] = set, [] = remove): the sync layer can't
    // pass a bare QVariant parameter (it checks the contained type against the declared one).
    virtual void requestSetValue(const QString& key, const QVariantList& value) { REQUEST(ARG(key), ARG(value)) }
    void setValue(const QString& key, const QVariantList& value);

signals:
    void valueChanged(const QString& key, const QVariant& value);

protected:
    QVariantMap _values;
};

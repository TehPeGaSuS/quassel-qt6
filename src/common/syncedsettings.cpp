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

#include "syncedsettings.h"

SyncedSettings::SyncedSettings(QObject* parent)
    : SyncableObject(parent)
{
    setAllowClientUpdates(false);
}

QVariant SyncedSettings::value(const QString& key, const QVariant& defaultValue) const
{
    return _values.value(key, defaultValue);
}

bool SyncedSettings::isValidKey(const QString& key)
{
    return !key.isEmpty() && key.size() <= MaxKeyLength;
}

void SyncedSettings::initSetValues(const QVariantMap& values)
{
    _values.clear();
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        if (isValidKey(it.key()) && it.value().isValid())
            _values.insert(it.key(), it.value());
    }
}

void SyncedSettings::setValue(const QString& key, const QVariantList& wrapped)
{
    if (!isValidKey(key))
        return;
    const QVariant value = wrapped.isEmpty() ? QVariant() : wrapped.first();
    if (!value.isValid()) {
        if (_values.remove(key) == 0)
            return;
    }
    else {
        if (_values.value(key) == value)
            return;
        _values.insert(key, value);
    }
    SYNC(ARG(key), ARG(wrapped))
    emit valueChanged(key, value);
}

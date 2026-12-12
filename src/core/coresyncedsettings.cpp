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

#include "coresyncedsettings.h"

#include "core.h"
#include "coresession.h"

namespace {
const QString storageKey = QStringLiteral("SyncedSettings");
}

CoreSyncedSettings::CoreSyncedSettings(CoreSession* parent)
    : SyncedSettings(parent)
    , _user(parent->user())
{
    initSetValues(Core::getUserSetting(_user, storageKey).toMap());
}

void CoreSyncedSettings::requestSetValue(const QString& key, const QVariantList& wrapped)
{
    const QVariant value = wrapped.isEmpty() ? QVariant() : wrapped.first();
    if (!isValidKey(key))
        return;
    if (value.isValid() && !_values.contains(key) && _values.size() >= MaxKeys) {
        qWarning() << "SyncedSettings: too many keys for user" << _user.toInt() << "- ignoring" << key;
        return;
    }
    const int before = _values.size();
    const QVariant old = _values.value(key);
    setValue(key, wrapped);
    if (_values.size() != before || _values.value(key) != old)
        Core::setUserSetting(_user, storageKey, _values);
}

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

#include "buffersettings.h"

#include "client.h"
#include "syncedsettings.h"

namespace {
bool applyingFromCore = false;  // don't echo values that came from the core back to it

const QStringList& syncedKeyNames()
{
    static const QStringList keys{"hasMessageTypeFilter", "MessageTypeFilter", "UserNoticesTarget",
                                  "ServerNoticesTarget", "ErrorMsgsTarget"};
    return keys;
}

bool isSyncedId(const QString& idString)
{
    // One chat ("42") or the defaults; multi-chat views ("1|2|3", "*") stay local
    if (idString == QLatin1String("__default__"))
        return true;
    bool ok = false;
    idString.toInt(&ok);
    return ok;
}
}  // namespace

BufferSettings::BufferSettings(BufferId bufferId)
    : ClientSettings(QString("Buffer/%1").arg(bufferId.toInt()))
    , _idString(QString::number(bufferId.toInt()))
{}

BufferSettings::BufferSettings(RootTag)
    : ClientSettings("Buffer")
{}

BufferSettings::BufferSettings(const QString& idString)
    : ClientSettings(QString("Buffer/%1").arg(idString))
    , _idString(idString)
{}

void BufferSettings::setValue(const QString& key, const QVariant& data)
{
    setLocalValue(key, data);
}

QVariant BufferSettings::value(const QString& key, const QVariant& def) const
{
    return localValue(key, def);
}

void BufferSettings::filterMessage(Message::Type msgType, bool filter)
{
    if (!hasFilter())
        setSynced("hasMessageTypeFilter", true);
    if (filter)
        setSynced("MessageTypeFilter", localValue("MessageTypeFilter", 0).toInt() | msgType);
    else
        setSynced("MessageTypeFilter", localValue("MessageTypeFilter", 0).toInt() & ~msgType);
}

bool BufferSettings::hasFilter() const
{
    return localValue("hasMessageTypeFilter", false).toBool();
}

int BufferSettings::messageFilter() const
{
    return localValue("MessageTypeFilter", 0).toInt();
}

void BufferSettings::setMessageFilter(int filter)
{
    if (!hasFilter())
        setSynced("hasMessageTypeFilter", true);
    setSynced("MessageTypeFilter", filter);
}

void BufferSettings::removeFilter()
{
    setSynced("hasMessageTypeFilter", false);
    removeSynced("MessageTypeFilter");
}

bool BufferSettings::showUserStateIcons() const
{
    return localValue("ShowUserStateIcons", true).toBool();
}

void BufferSettings::enableUserStateIcons(bool enabled)
{
    setLocalValue("ShowUserStateIcons", enabled);
}

int BufferSettings::userNoticesTarget() const
{
    return localValue("UserNoticesTarget", RedirectTarget::DefaultBuffer | RedirectTarget::CurrentBuffer).toInt();
}

void BufferSettings::setUserNoticesTarget(int target)
{
    setSynced("UserNoticesTarget", target);
}

int BufferSettings::serverNoticesTarget() const
{
    return localValue("ServerNoticesTarget", RedirectTarget::StatusBuffer).toInt();
}

void BufferSettings::setServerNoticesTarget(int target)
{
    setSynced("ServerNoticesTarget", target);
}

int BufferSettings::errorMsgsTarget() const
{
    return localValue("ErrorMsgsTarget", RedirectTarget::DefaultBuffer).toInt();
}

void BufferSettings::setErrorMsgsTarget(int target)
{
    setSynced("ErrorMsgsTarget", target);
}

bool BufferSettings::isSyncedGroup() const
{
    return isSyncedId(_idString);
}

bool BufferSettings::isSyncedKey(const QString& key)
{
    return syncedKeyNames().contains(key);
}

void BufferSettings::setSynced(const QString& key, const QVariant& data)
{
    setLocalValue(key, data);
    if (applyingFromCore || !isSyncedGroup())
        return;
    if (SyncedSettings* synced = Client::syncedSettings())
        synced->requestSetValue(QStringLiteral("Buffer/%1/%2").arg(_idString, key), data);
}

void BufferSettings::removeSynced(const QString& key)
{
    removeLocalKey(key);
    if (applyingFromCore || !isSyncedGroup())
        return;
    if (SyncedSettings* synced = Client::syncedSettings())
        synced->requestSetValue(QStringLiteral("Buffer/%1/%2").arg(_idString, key), QVariant());
}

void BufferSettings::uploadToCore(SyncedSettings* synced)
{
    BufferSettings root{RootTag{}};
    for (const QString& id : root.localChildGroups()) {
        if (!isSyncedId(id))
            continue;
        BufferSettings bs(id);
        for (const QString& key : syncedKeyNames()) {
            const QVariant value = bs.localValue(key);
            if (value.isValid())
                synced->requestSetValue(QStringLiteral("Buffer/%1/%2").arg(id, key), value);
        }
    }
}

void BufferSettings::applyFromCore(SyncedSettings* synced)
{
    // The core is authoritative: drop local filter keys the core doesn't have, then apply its values
    BufferSettings root{RootTag{}};
    applyingFromCore = true;
    for (const QString& id : root.localChildGroups()) {
        if (!isSyncedId(id))
            continue;
        BufferSettings bs(id);
        for (const QString& key : syncedKeyNames()) {
            if (!synced->contains(QStringLiteral("Buffer/%1/%2").arg(id, key)) && bs.localValue(key).isValid())
                bs.removeLocalKey(key);
        }
    }
    applyingFromCore = false;
    for (const QString& key : synced->keys())
        applySyncedValue(key, synced->value(key));
}

void BufferSettings::applySyncedValue(const QString& syncedKey, const QVariant& value)
{
    // "Buffer/<id>/<key>"
    const QStringList parts = syncedKey.split('/');
    if (parts.size() != 3 || parts.at(0) != QLatin1String("Buffer") || !isSyncedId(parts.at(1)) || !isSyncedKey(parts.at(2)))
        return;
    BufferSettings bs(parts.at(1));
    applyingFromCore = true;
    if (value.isValid()) {
        if (bs.localValue(parts.at(2)) != value)
            bs.setLocalValue(parts.at(2), value);
    }
    else if (bs.localValue(parts.at(2)).isValid()) {
        bs.removeLocalKey(parts.at(2));
    }
    applyingFromCore = false;
}

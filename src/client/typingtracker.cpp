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

#include "typingtracker.h"

TypingTracker::TypingTracker(QObject* parent)
    : QObject(parent)
{
    _timer.setInterval(1000);
    connect(&_timer, &QTimer::timeout, this, &TypingTracker::expire);
}

QString TypingTracker::key(NetworkId networkId, const QString& target)
{
    return QStringLiteral("%1/%2").arg(networkId.toInt()).arg(target.toLower());
}

QStringList TypingTracker::typing(NetworkId networkId, const QString& target, QStringList* paused) const
{
    QStringList active;
    for (const Entry& entry : _typing.value(key(networkId, target))) {
        if (entry.active)
            active << entry.nick;
        else if (paused)
            *paused << entry.nick;
    }
    return active;
}

void TypingTracker::notification(NetworkId networkId, const QString& target, const QString& nick, const QString& state)
{
    const QString k = key(networkId, target);
    QList<Entry>& entries = _typing[k];
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry& e) { return e.nick.compare(nick, Qt::CaseInsensitive) == 0; }),
                  entries.end());
    if (state == QLatin1String("active") || state == QLatin1String("paused")) {
        const bool active = state == QLatin1String("active");
        entries.append({nick, active, QDateTime::currentDateTimeUtc().addSecs(active ? 6 : 30)});
        _timer.start();
    }
    if (entries.isEmpty())
        _typing.remove(k);
    emit changed(networkId, target);
}

void TypingTracker::messageFrom(NetworkId networkId, const QString& target, const QString& nick)
{
    if (_typing.contains(key(networkId, target)))
        notification(networkId, target, nick, QStringLiteral("done"));
}

void TypingTracker::clear()
{
    _typing.clear();
    _timer.stop();
}

void TypingTracker::expire()
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    QList<QString> changedKeys;
    for (auto it = _typing.begin(); it != _typing.end();) {
        const qsizetype before = it->size();
        it->erase(std::remove_if(it->begin(), it->end(), [&](const Entry& e) { return e.expires <= now; }), it->end());
        if (it->size() != before)
            changedKeys << it.key();
        it = it->isEmpty() ? _typing.erase(it) : std::next(it);
    }
    if (_typing.isEmpty())
        _timer.stop();
    for (const QString& k : changedKeys)
        emit changed(NetworkId(k.section('/', 0, 0).toInt()), k.section('/', 1));
}

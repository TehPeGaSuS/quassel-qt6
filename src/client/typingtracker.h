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

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QStringList>
#include <QTimer>

#include "types.h"

/**
 * Who is typing where (IRCv3 +typing, relayed by the core).
 *
 * "active" expires after 6 seconds and "paused" after 30 without a refresh, as the spec suggests;
 * "done" or a message from that nick clears it at once.
 */
class CLIENT_EXPORT TypingTracker : public QObject
{
    Q_OBJECT

public:
    explicit TypingTracker(QObject* parent = nullptr);

    //! Nicks typing in \p target ("active" ones first)
    QStringList typing(NetworkId networkId, const QString& target, QStringList* paused = nullptr) const;

    void notification(NetworkId networkId, const QString& target, const QString& nick, const QString& state);
    void messageFrom(NetworkId networkId, const QString& target, const QString& nick);
    void clear();

signals:
    void changed(NetworkId networkId, const QString& target);

private:
    struct Entry
    {
        QString nick;
        bool active{true};
        QDateTime expires;
    };
    static QString key(NetworkId networkId, const QString& target);
    void expire();

    QHash<QString, QList<Entry>> _typing;  // key → entries
    QTimer _timer;
};

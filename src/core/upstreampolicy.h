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

#include <QAbstractSocket>
#include <QHostAddress>
#include <QString>

#include "types.h"

/**
 * Per-user source addresses and IPv6-only connections to IRC servers (like soju's upstream-user-ip).
 *
 *   --upstream-user-ip <cidr>[,<cidr>]  one IPv6 and/or one IPv4 range; user N connects from range start + N + 1
 *   --upstream-ipv6-only                 users may only reach IRC servers over IPv6
 *   --upstream-ipv4-users <user>[,...]   core users exempt from --upstream-ipv6-only (and allowed proxies)
 *
 * Environment: QUASSEL_UPSTREAM_USER_IP, QUASSEL_UPSTREAM_IPV6_ONLY=1, QUASSEL_UPSTREAM_IPV4_USERS.
 */
namespace UpstreamPolicy {

//! Reads and checks the options; logs the active policy. Returns false (with error) on a bad option.
bool init(QString* error);

//! Users the restrictions apply to: IPv6 only (if enabled) and no per-network proxies (if any of it is on)
bool restricted(UserId user);
bool ipv6Only(UserId user);

//! The source address for user on the given protocol; null if there's no range for it.
//! Returns false (with error) if the user's address falls outside the range.
bool sourceAddress(UserId user, QAbstractSocket::NetworkLayerProtocol protocol, QHostAddress* address, QString* error);

}  // namespace UpstreamPolicy

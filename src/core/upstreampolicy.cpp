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

#include "upstreampolicy.h"

#include <QCoreApplication>
#include <QDebug>
#include <QPair>
#include <QStringList>

#include "core.h"
#include "quassel.h"

namespace {

struct Policy
{
    QPair<QHostAddress, int> v6{QHostAddress(), -1};
    QPair<QHostAddress, int> v4{QHostAddress(), -1};
    bool ipv6Only{false};
    QStringList ipv4Users;
};

Policy& policy()
{
    static Policy p;
    return p;
}

QString option(const char* name, const char* env)
{
    const QString value = Quassel::optionValue(name);
    return value.isEmpty() ? qEnvironmentVariable(env) : value;
}

QString tr(const char* text)
{
    return QCoreApplication::translate("UpstreamPolicy", text);
}

}  // namespace

bool UpstreamPolicy::init(QString* error)
{
    Policy& p = policy();
    for (const QString& part : option("upstream-user-ip", "QUASSEL_UPSTREAM_USER_IP").split(',', Qt::SkipEmptyParts)) {
        const QPair<QHostAddress, int> range = QHostAddress::parseSubnet(part.trimmed());
        if (range.first.isNull() || range.second < 0) {
            *error = tr("--upstream-user-ip: \"%1\" is not an address range like 2001:db8::/64").arg(part.trimmed());
            return false;
        }
        const bool v6 = range.first.protocol() == QAbstractSocket::IPv6Protocol;
        auto& slot = v6 ? p.v6 : p.v4;
        if (slot.second >= 0) {
            *error = tr("--upstream-user-ip: give at most one IPv6 and one IPv4 range");
            return false;
        }
        slot = range;
    }
    p.ipv6Only = Quassel::isOptionSet("upstream-ipv6-only") || qEnvironmentVariable("QUASSEL_UPSTREAM_IPV6_ONLY") == QLatin1String("1");
    for (const QString& user : option("upstream-ipv4-users", "QUASSEL_UPSTREAM_IPV4_USERS").split(',', Qt::SkipEmptyParts))
        p.ipv4Users << user.trimmed();

    if (p.v6.second >= 0)
        qInfo() << qPrintable(tr("Per-user IPv6 addresses from %1/%2").arg(p.v6.first.toString()).arg(p.v6.second));
    if (p.v4.second >= 0)
        qInfo() << qPrintable(tr("Per-user IPv4 addresses from %1/%2").arg(p.v4.first.toString()).arg(p.v4.second));
    if (p.ipv6Only)
        qInfo() << qPrintable(tr("IRC connections are IPv6 only%1")
                                  .arg(p.ipv4Users.isEmpty() ? QString() : tr(", except for %1").arg(p.ipv4Users.join(", "))));
    return true;
}

static bool exempt(UserId user)
{
    for (const QString& name : policy().ipv4Users) {
        if (Core::getUserId(name) == user)
            return true;
    }
    return false;
}

bool UpstreamPolicy::restricted(UserId user)
{
    const Policy& p = policy();
    if (p.v6.second < 0 && p.v4.second < 0 && !p.ipv6Only)
        return false;
    return !exempt(user);
}

bool UpstreamPolicy::ipv6Only(UserId user)
{
    return policy().ipv6Only && !exempt(user);
}

bool UpstreamPolicy::sourceAddress(UserId user, QAbstractSocket::NetworkLayerProtocol protocol, QHostAddress* address, QString* error)
{
    const Policy& p = policy();
    const auto& range = protocol == QAbstractSocket::IPv6Protocol ? p.v6 : p.v4;
    *address = QHostAddress();
    if (range.second < 0)
        return true;

    // range start + user id + 1 (the first address is left for the host, like soju)
    const quint64 offset = quint64(user.toInt()) + 1;
    if (protocol == QAbstractSocket::IPv6Protocol) {
        Q_IPV6ADDR bytes = range.first.toIPv6Address();
        quint64 carry = offset;
        for (int i = 15; i >= 0 && carry; --i) {
            const quint64 sum = quint64(bytes[i]) + (carry & 0xff);
            bytes[i] = quint8(sum & 0xff);
            carry = (carry >> 8) + (sum >> 8);
        }
        *address = QHostAddress(bytes);
    }
    else {
        *address = QHostAddress(quint32(range.first.toIPv4Address() + offset));
    }
    if (!address->isInSubnet(range.first, range.second)) {
        *error = tr("user %1's address doesn't fit in the --upstream-user-ip range %2/%3")
                     .arg(user.toInt())
                     .arg(range.first.toString())
                     .arg(range.second);
        *address = QHostAddress();
        return false;
    }
    return true;
}

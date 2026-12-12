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

// Admin command line tools for quasselcore (--list-users, --export-logs, ...).
// They work directly on the configured storage backend, SQLite or PostgreSQL.

#include <QDir>
#include <QFile>
#include <QTextStream>

#include <algorithm>

#include "core.h"
#include "quassel.h"
#include "storage.h"
#include "util.h"

namespace {
QTextStream& out()
{
    static QTextStream s(stdout);
    return s;
}

QString fileSafe(QString name)
{
    static const QString bad = QStringLiteral("/\\:*?\"<>|");
    for (QChar& c : name) {
        if (bad.contains(c) || c.unicode() < 0x20)
            c = '_';
    }
    if (name.isEmpty() || name == "." || name == "..")
        name = "_";
    return name;
}

QString formatLine(const Message& msg)
{
    const QString time = msg.timestamp().toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    const QString nick = nickFromMask(msg.sender());
    const QString who = msg.senderPrefixes() + nick;
    const QString text = stripFormatCodes(msg.contents());
    QString line;
    switch (msg.type()) {
    case Message::Plain:
        line = QStringLiteral("<%1> %2").arg(who, text);
        break;
    case Message::Action:
        line = QStringLiteral("* %1 %2").arg(who, text);
        break;
    case Message::Notice:
        line = QStringLiteral("-%1- %2").arg(who, text);
        break;
    case Message::Join:
    case Message::NetsplitJoin:
        line = QStringLiteral("--> %1 (%2) joined").arg(nick, msg.sender());
        break;
    case Message::Part:
        line = QStringLiteral("<-- %1 left (%2)").arg(nick, text);
        break;
    case Message::Quit:
    case Message::NetsplitQuit:
        line = QStringLiteral("<-- %1 quit (%2)").arg(nick, text);
        break;
    case Message::Kick:
        line = QStringLiteral("<-- %1 kicked %2").arg(nick, text);
        break;
    case Message::Nick:
        line = QStringLiteral("-- %1 is now known as %2").arg(nick, text);
        break;
    case Message::Mode:
        line = QStringLiteral("-- Mode %1 by %2").arg(text, nick);
        break;
    case Message::Topic:
        line = QStringLiteral("-- %1").arg(text);
        break;
    case Message::DayChange:
        return {};
    default:
        line = QStringLiteral("-- %1").arg(text);
    }
    return QStringLiteral("[%1] %2").arg(time, line);
}
}  // namespace

int Core::runAdminCommand()
{
    if (Quassel::isOptionSet("list-users"))
        return adminListUsers();
    if (Quassel::isOptionSet("list-networks"))
        return adminListNetworks(Quassel::optionValue("list-networks"));
    if (Quassel::isOptionSet("del-user"))
        return adminDelUser(Quassel::optionValue("del-user"));
    if (Quassel::isOptionSet("rename-user"))
        return adminRenameUser(Quassel::optionValue("rename-user"), Quassel::optionValue("new-name"));
    if (Quassel::isOptionSet("set-userpass"))
        return adminSetUserPass(Quassel::optionValue("set-userpass"));
    if (Quassel::isOptionSet("db-stats"))
        return adminDbStats();
    if (Quassel::isOptionSet("purge-now"))
        return adminPurgeNow();
    if (Quassel::isOptionSet("export-logs"))
        return adminExportLogs(Quassel::optionValue("export-logs"), Quassel::optionValue("export-dir"));
    return -1;
}

int Core::adminListUsers()
{
    for (const auto& u : _storage->listUsers())
        out() << u.id.toInt() << "\t" << u.name << "\t(" << u.authenticator << ")" << Qt::endl;
    return EXIT_SUCCESS;
}

int Core::adminListNetworks(const QString& username)
{
    const UserId user = _storage->getUserId(username);
    if (!user.isValid()) {
        qWarning() << "No such user:" << qPrintable(username);
        return EXIT_FAILURE;
    }
    const std::vector<NetworkId> connected = _storage->connectedNetworks(user);
    for (const NetworkInfo& net : _storage->networks(user)) {
        const bool isConnected = std::find(connected.begin(), connected.end(), net.networkId) != connected.end();
        QStringList servers;
        for (const auto& server : net.serverList)
            servers << QStringLiteral("%1:%2%3").arg(server.host).arg(server.port).arg(server.useSsl ? " (TLS)" : "");
        out() << net.networkId.toInt() << "\t" << net.networkName << "\t" << (isConnected ? "connected" : "disconnected") << "\t"
              << servers.join(", ") << Qt::endl;
    }
    return EXIT_SUCCESS;
}

int Core::adminDelUser(const QString& username)
{
    const UserId user = _storage->getUserId(username);
    if (!user.isValid()) {
        qWarning() << "No such user:" << qPrintable(username);
        return EXIT_FAILURE;
    }
    if (!Quassel::isOptionSet("yes")) {
        out() << "This deletes user \"" << username << "\" with all networks, identities and logs." << Qt::endl
              << "Type the user name again to confirm: " << Qt::flush;
        QTextStream in(stdin);
        if (in.readLine().trimmed() != username) {
            out() << "Not confirmed, nothing deleted." << Qt::endl;
            return EXIT_FAILURE;
        }
    }
    _storage->delUser(user);
    out() << "Deleted user " << username << "." << Qt::endl;
    return EXIT_SUCCESS;
}

int Core::adminRenameUser(const QString& username, const QString& newName)
{
    const UserId user = _storage->getUserId(username);
    if (!user.isValid()) {
        qWarning() << "No such user:" << qPrintable(username);
        return EXIT_FAILURE;
    }
    if (newName.trimmed().isEmpty()) {
        qWarning() << "Give the new name with --new-name <username>";
        return EXIT_FAILURE;
    }
    if (_storage->getUserId(newName.trimmed()).isValid()) {
        qWarning() << "A user with that name already exists:" << qPrintable(newName);
        return EXIT_FAILURE;
    }
    _storage->renameUser(user, newName.trimmed());
    out() << "Renamed " << username << " to " << newName.trimmed() << "." << Qt::endl;
    return EXIT_SUCCESS;
}

int Core::adminSetUserPass(const QString& username)
{
    const UserId user = _storage->getUserId(username);
    if (!user.isValid()) {
        qWarning() << "No such user:" << qPrintable(username);
        return EXIT_FAILURE;
    }
    if (!canChangeUserPassword(user)) {
        qWarning() << "This user's password is managed by an auth provider";
        return EXIT_FAILURE;
    }
    QTextStream in(stdin);
    const QString password = in.readLine();  // not trimmed: spaces may be part of it
    if (password.isEmpty()) {
        qWarning() << "No password on standard input";
        return EXIT_FAILURE;
    }
    if (!_storage->updateUser(user, password)) {
        qWarning() << "Failed to change the password";
        return EXIT_FAILURE;
    }
    out() << "Password changed for " << username << "." << Qt::endl;
    return EXIT_SUCCESS;
}

int Core::adminDbStats()
{
    const auto users = _storage->listUsers();
    std::vector<Storage::BufferStat> stats = _storage->bufferStats();
    QHash<int, QString> names;
    for (const auto& u : users)
        names.insert(u.id.toInt(), u.name);

    QHash<int, qint64> perUser;
    QHash<int, int> chatsPerUser;
    qint64 total = 0;
    for (const auto& s : stats) {
        perUser[s.user.toInt()] += s.messages;
        chatsPerUser[s.user.toInt()] += 1;
        total += s.messages;
    }
    out() << "Users: " << users.size() << ", chats: " << stats.size() << ", messages: " << total << Qt::endl << Qt::endl;
    for (const auto& u : users) {
        out() << u.name << ": " << _storage->networks(u.id).size() << " networks, " << chatsPerUser.value(u.id.toInt())
              << " chats, " << perUser.value(u.id.toInt()) << " messages" << Qt::endl;
    }
    std::sort(stats.begin(), stats.end(), [](const auto& a, const auto& b) { return a.messages > b.messages; });
    out() << Qt::endl << "Largest chats:" << Qt::endl;
    for (size_t i = 0; i < stats.size() && i < 20; ++i) {
        const auto& s = stats[i];
        out() << QString::number(s.messages).rightJustified(10) << "  " << names.value(s.user.toInt()) << " / " << s.network
              << " / " << (s.buffer.isEmpty() ? QStringLiteral("(status)") : s.buffer) << Qt::endl;
    }
    return EXIT_SUCCESS;
}

int Core::adminPurgeNow()
{
    QString days = Quassel::isOptionSet("backlog-retention") ? Quassel::optionValue("backlog-retention")
                                                             : qEnvironmentVariable("QUASSEL_BACKLOG_RETENTION");
    days = days.trimmed();
    if (days.endsWith('d', Qt::CaseInsensitive))
        days.chop(1);
    const int retention = days.toInt();
    if (retention <= 0) {
        qWarning() << "--purge-now needs --backlog-retention <days>";
        return EXIT_FAILURE;
    }
    QString keep = Quassel::isOptionSet("backlog-keep-min") ? Quassel::optionValue("backlog-keep-min")
                                                            : qEnvironmentVariable("QUASSEL_BACKLOG_KEEP_MIN");
    const int keepMin = keep.trimmed().isEmpty() ? 500 : qMax(0, keep.trimmed().toInt());

    const QDateTime cutoff = QDateTime::currentDateTimeUtc().addDays(-retention);
    out() << "Deleting messages older than " << retention << " days, keeping at least " << keepMin << " per chat..." << Qt::endl;
    qint64 purged = 0;
    for (;;) {
        const int deleted = _storage->purgeBacklogBatch(cutoff, keepMin, 5000);
        if (deleted < 0) {
            qWarning() << "Database error after deleting" << purged << "messages";
            return EXIT_FAILURE;
        }
        if (deleted == 0)
            break;
        purged += deleted;
        out() << "  " << purged << " deleted" << Qt::endl;
    }
    const int senders = purged > 0 ? _storage->purgeOrphanSenders() : 0;
    out() << "Done: " << purged << " messages and " << qMax(0, senders) << " unused senders deleted." << Qt::endl;
    return EXIT_SUCCESS;
}

int Core::adminExportLogs(const QString& username, QString dir)
{
    const UserId user = _storage->getUserId(username);
    if (!user.isValid()) {
        qWarning() << "No such user:" << qPrintable(username);
        return EXIT_FAILURE;
    }
    if (dir.isEmpty())
        dir = QStringLiteral("quassel-logs-%1").arg(fileSafe(username));
    QDir root(dir);
    if (!root.mkpath(".")) {
        qWarning() << "Can't create" << qPrintable(dir);
        return EXIT_FAILURE;
    }

    QHash<int, QString> networkNames;
    for (const NetworkInfo& net : _storage->networks(user))
        networkNames.insert(net.networkId.toInt(), net.networkName);

    int files = 0;
    qint64 lines = 0;
    for (const BufferInfo& info : _storage->requestBuffers(user)) {
        const QString network = fileSafe(networkNames.value(info.networkId().toInt(), QString::number(info.networkId().toInt())));
        const QString name = info.type() == BufferInfo::StatusBuffer ? QStringLiteral("_status") : fileSafe(info.bufferName());
        if (!root.mkpath(network))
            continue;
        QFile file(root.filePath(network + "/" + name + ".log"));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            qWarning() << "Can't write" << qPrintable(file.fileName());
            continue;
        }
        QTextStream stream(&file);
        MsgId next = 0;
        bool any = false;
        for (;;) {
            // Oldest first, in pages
            const std::vector<Message> page = _storage->requestMsgsForward(user, info.bufferId(), next, -1, 5000);
            if (page.empty())
                break;
            for (const Message& msg : page) {
                const QString line = formatLine(msg);
                if (!line.isEmpty()) {
                    stream << line << "\n";
                    ++lines;
                    any = true;
                }
            }
            next = MsgId(page.back().msgId().toQint64() + 1);
            if (page.size() < 5000)
                break;
        }
        file.close();
        if (any)
            ++files;
        else
            file.remove();
    }
    out() << "Exported " << lines << " lines into " << files << " files in " << QDir(dir).absolutePath() << Qt::endl;
    return EXIT_SUCCESS;
}

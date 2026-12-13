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

#include "logexport.h"

#include <QFile>
#include <QSet>
#include <QTemporaryFile>
#include <QTextStream>
#include <QThread>

#include <zlib.h>

#include "core.h"
#include "util.h"

QString LogExport::fileSafe(QString name)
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

QString LogExport::formatLine(const Message& msg)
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

LogExportJob::LogExportJob(UserId user,
                           std::vector<BufferInfo> buffers,
                           QHash<int, QString> networkNames,
                           QDateTime from,
                           QDateTime to,
                           QString path)
    : _user(user)
    , _buffers(std::move(buffers))
    , _networkNames(std::move(networkNames))
    , _from(std::move(from))
    , _to(std::move(to))
    , _path(std::move(path))
{}

namespace {
// ustar header: https://www.gnu.org/software/tar/manual/html_node/Standard.html
void octal(char* field, int width, qint64 value)
{
    // width includes the terminating NUL
    QByteArray digits = QByteArray::number(value, 8).rightJustified(width - 1, '0');
    memcpy(field, digits.constData(), size_t(width - 1));
    field[width - 1] = '\0';
}
}  // namespace

bool LogExportJob::writeEntry(void* gzPtr, const QString& name, const QString& sourceFile, qint64 size)
{
    auto gz = static_cast<gzFile>(gzPtr);
    char header[512];
    memset(header, 0, sizeof(header));

    QByteArray path = name.toUtf8();
    if (path.size() > 100) {
        // Split into prefix (155) + name (100) at a '/', else shorten the name
        const int slash = path.lastIndexOf('/', 155);
        if (slash > 0 && path.size() - slash - 1 <= 100) {
            memcpy(header + 345, path.constData(), size_t(slash));
            path = path.mid(slash + 1);
        }
        else {
            path = path.left(90) + ".log";
        }
    }
    memcpy(header, path.constData(), size_t(qMin(path.size(), 100)));
    octal(header + 100, 8, 0644);
    octal(header + 108, 8, 0);
    octal(header + 116, 8, 0);
    octal(header + 124, 12, size);
    octal(header + 136, 12, QDateTime::currentSecsSinceEpoch());
    memset(header + 148, ' ', 8);
    header[156] = '0';
    memcpy(header + 257, "ustar", 6);
    memcpy(header + 263, "00", 2);
    unsigned int sum = 0;
    for (unsigned char c : header)
        sum += c;
    QByteArray chk = QByteArray::number(sum, 8).rightJustified(6, '0');
    memcpy(header + 148, chk.constData(), 6);
    header[154] = '\0';
    header[155] = ' ';
    if (gzwrite(gz, header, sizeof(header)) != int(sizeof(header)))
        return false;

    QFile in(sourceFile);
    if (!in.open(QIODevice::ReadOnly))
        return false;
    qint64 written = 0;
    while (!in.atEnd()) {
        const QByteArray block = in.read(64 * 1024);
        if (block.isEmpty() || gzwrite(gz, block.constData(), unsigned(block.size())) != block.size())
            return false;
        written += block.size();
    }
    const qint64 pad = (512 - written % 512) % 512;
    if (pad) {
        const QByteArray zeros(int(pad), '\0');
        if (gzwrite(gz, zeros.constData(), unsigned(pad)) != int(pad))
            return false;
    }
    return true;
}

void LogExportJob::run()
{
    QThread::currentThread()->setPriority(QThread::LowestPriority);
    gzFile gz = gzopen(QFile::encodeName(_path).constData(), "wb6");
    if (!gz) {
        emit finished(false, tr("Can't create the export file"));
        return;
    }

    QSet<QString> usedNames;
    const int total = int(_buffers.size());
    int done = 0;
    bool ok = true;
    QString error;
    constexpr int pageSize = 2000;

    for (const BufferInfo& info : _buffers) {
        if (_cancel)
            break;
        const QString network = LogExport::fileSafe(_networkNames.value(info.networkId().toInt(), QString::number(info.networkId().toInt())));
        const QString chat = info.type() == BufferInfo::StatusBuffer ? QStringLiteral("_status") : LogExport::fileSafe(info.bufferName()).left(80);
        QString name = network.left(60) + "/" + chat + ".log";
        for (int n = 2; usedNames.contains(name.toLower()); ++n)
            name = network.left(60) + "/" + chat + QStringLiteral(" (%1).log").arg(n);

        QTemporaryFile tmp;
        if (!tmp.open()) {
            ok = false;
            error = tr("Can't create a temporary file");
            break;
        }
        QTextStream stream(&tmp);
        qint64 lines = 0;
        MsgId next = 0;
        bool past = false;
        while (!_cancel && !past) {
            const std::vector<Message> page = Core::requestMsgsForward(_user, info.bufferId(), next, -1, pageSize);
            if (page.empty())
                break;
            for (const Message& msg : page) {
                if (_from.isValid() && msg.timestamp() < _from)
                    continue;
                if (_to.isValid() && msg.timestamp() > _to) {
                    past = true;
                    break;
                }
                const QString line = LogExport::formatLine(msg);
                if (!line.isEmpty()) {
                    stream << line << "\n";
                    ++lines;
                }
            }
            next = MsgId(page.back().msgId().toQint64() + 1);
            if (int(page.size()) < pageSize)
                break;
            QThread::msleep(2);  // stay in the background
        }
        stream.flush();
        if (lines > 0) {
            usedNames.insert(name.toLower());
            if (!writeEntry(gz, name, tmp.fileName(), tmp.size())) {
                ok = false;
                error = tr("Writing the export failed (disk full?)");
                break;
            }
        }
        ++done;
        emit progress(total ? done * 100 / total : 100);
    }

    if (ok && !_cancel) {
        const QByteArray end(1024, '\0');  // two empty blocks end the archive
        if (gzwrite(gz, end.constData(), unsigned(end.size())) != end.size()) {
            ok = false;
            error = tr("Writing the export failed (disk full?)");
        }
    }
    if (gzclose(gz) != Z_OK && ok) {
        ok = false;
        error = tr("Writing the export failed (disk full?)");
    }
    if (_cancel) {
        emit finished(false, QStringLiteral("cancelled"));
        return;
    }
    emit finished(ok, error);
}

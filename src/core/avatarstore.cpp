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

#include "avatarstore.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QStringList>
#include <QUrl>
#include <QtEndian>

#include <array>

#include "core.h"
#include "quassel.h"

namespace {

constexpr int maxBytes = 512 * 1024;
constexpr quint32 maxSide = 512;
constexpr int maxUnused = 10;         // uploaded, but not used by an identity (yet)
constexpr int unusedSeconds = 3600;

const QString filesKey = QStringLiteral("UploadedAvatars");

struct Store
{
    QString dir;
    QString url;
};

Store& store()
{
    static Store s;
    return s;
}

QString option(const char* name, const char* env)
{
    const QString value = Quassel::optionValue(name);
    return (value.isEmpty() ? qEnvironmentVariable(env) : value).trimmed();
}

QString tr(const char* text)
{
    return QCoreApplication::translate("AvatarStore", text);
}

quint32 crc32(const char* data, qsizetype size)
{
    static const auto table = [] {
        std::array<quint32, 256> t{};
        for (quint32 n = 0; n < 256; ++n) {
            quint32 c = n;
            for (int k = 0; k < 8; ++k)
                c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        return t;
    }();
    quint32 c = 0xffffffffu;
    for (qsizetype i = 0; i < size; ++i)
        c = table[(c ^ quint8(data[i])) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

QStringList files(UserId user)
{
    return Core::getUserSetting(user, filesKey).toStringList();
}

}  // namespace

bool AvatarStore::init(QString* error)
{
    Store& s = store();
    const QString dir = option("avatar-dir", "QUASSEL_AVATAR_DIR");
    QString url = option("avatar-url", "QUASSEL_AVATAR_URL");
    if (dir.isEmpty() && url.isEmpty())
        return true;
    if (dir.isEmpty() || url.isEmpty()) {
        *error = tr("Avatar uploads need both --avatar-dir and --avatar-url");
        return false;
    }
    if (!url.endsWith('/'))
        url += '/';
    const QUrl parsed(url, QUrl::StrictMode);
    if (!parsed.isValid() || parsed.host().isEmpty() || (parsed.scheme() != "https" && parsed.scheme() != "http") || parsed.hasQuery()
        || parsed.hasFragment() || !parsed.userInfo().isEmpty() || url.size() > 200) {
        *error = tr("--avatar-url: \"%1\" is not an address like https://irc.example.org/qavatars/").arg(url);
        return false;
    }
    const QFileInfo info(dir);
    if (!info.isDir() || !info.isWritable()) {
        *error = tr("--avatar-dir: \"%1\" is not a folder the core can write to").arg(dir);
        return false;
    }
    s.dir = info.absoluteFilePath();
    s.url = url;
    qInfo() << qPrintable(tr("Avatar uploads: stored in %1, served at %2").arg(s.dir, s.url));
    return true;
}

bool AvatarStore::enabled()
{
    return !store().dir.isEmpty();
}

QString AvatarStore::baseUrl()
{
    return store().url;
}

QByteArray AvatarStore::cleanPng(const QByteArray& data)
{
    static const QByteArray signature("\x89PNG\r\n\x1a\n", 8);
    if (data.size() > maxBytes || !data.startsWith(signature))
        return {};
    QByteArray result = signature;
    bool picture = false;
    qsizetype pos = signature.size();
    for (bool first = true; pos + 12 <= data.size(); first = false) {
        const quint32 length = qFromBigEndian<quint32>(data.constData() + pos);
        if (length > quint32(data.size() - pos - 12))
            return {};
        const QByteArray type = data.mid(pos + 4, 4);
        if (crc32(data.constData() + pos + 4, length + 4) != qFromBigEndian<quint32>(data.constData() + pos + 8 + length))
            return {};
        if (first != (type == "IHDR"))
            return {};
        if (first) {
            if (length != 13)
                return {};
            const quint32 width = qFromBigEndian<quint32>(data.constData() + pos + 8);
            const quint32 height = qFromBigEndian<quint32>(data.constData() + pos + 12);
            if (width < 1 || height < 1 || width > maxSide || height > maxSide)
                return {};
        }
        // Anything else can hold text, such as where a photo was taken
        if (type == "IHDR" || type == "PLTE" || type == "tRNS" || type == "IDAT" || type == "IEND")
            result += data.mid(pos, length + 12);
        picture = picture || type == "IDAT";
        pos += length + 12;
        if (type == "IEND")
            return picture && length == 0 ? result : QByteArray();
    }
    return {};
}

QString AvatarStore::add(UserId user, const QByteArray& png, QString* error)
{
    if (!enabled()) {
        *error = tr("This core doesn't take avatar uploads.");
        return {};
    }
    const QByteArray clean = cleanPng(png);
    if (clean.isEmpty()) {
        *error = tr("The core only takes PNG pictures of at most 512 x 512 pixels and 512 KB.");
        return {};
    }
    QStringList known = files(user);
    if (known.size() >= int(Core::identities(user).size()) + maxUnused) {
        *error = tr("Too many pictures uploaded in a short time. Try again in an hour.");
        return {};
    }
    std::array<quint32, 4> random{};
    QRandomGenerator::system()->fillRange(random.data(), random.size());
    const QString name = QString::fromLatin1(
                             QByteArray(reinterpret_cast<const char*>(random.data()), sizeof(random))
                                 .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals))
                         + QStringLiteral(".png");
    QSaveFile file(QDir(store().dir).filePath(name));
    if (!file.open(QIODevice::WriteOnly) || file.write(clean) != clean.size()
        // The web server usually runs as somebody else
        || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther)
        || !file.commit()) {
        qWarning() << "Could not store an avatar:" << qPrintable(file.errorString());
        *error = tr("The core couldn't store the picture.");
        return {};
    }
    known << name;
    Core::setUserSetting(user, filesKey, known);
    return store().url + name;
}

void AvatarStore::cleanup(UserId user, const QStringList& linksInUse, const QStringList& linksDropped)
{
    if (!enabled())
        return;
    const QDir dir(store().dir);
    const QStringList known = files(user);
    QStringList kept;
    for (const QString& name : known) {
        const QString link = store().url + name;
        const QFileInfo info(dir.filePath(name));
        const bool recent = info.exists() && info.lastModified().secsTo(QDateTime::currentDateTime()) < unusedSeconds;
        if (linksInUse.contains(link) || (recent && !linksDropped.contains(link)))
            kept << name;
        else if (info.exists() && !QFile::remove(info.filePath()))
            kept << name;  // next time
    }
    if (kept != known)
        Core::setUserSetting(user, filesKey, kept);
}

void AvatarStore::removeAll(UserId user)
{
    const QStringList known = files(user);
    if (known.isEmpty())
        return;
    if (!enabled()) {
        qWarning() << "This user's uploaded avatars stay: run this with --avatar-dir and --avatar-url to delete them too:"
                   << qPrintable(known.join(", "));
        return;
    }
    for (const QString& name : known)
        QFile::remove(QDir(store().dir).filePath(name));
}

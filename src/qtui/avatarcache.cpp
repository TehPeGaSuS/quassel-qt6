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

#include "avatarcache.h"

#include <QApplication>
#include <QDir>
#include <QImage>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QScreen>
#include <QStandardPaths>
#include <QUrl>

#include "linkpreviewitem.h"

namespace {
constexpr qint64 MaxDownload = 2 * 1024 * 1024;
constexpr int MaxEntries = 500;
}  // namespace

AvatarCache* AvatarCache::instance()
{
    static AvatarCache* cache = new AvatarCache(qApp);
    return cache;
}

AvatarCache::AvatarCache(QObject* parent)
    : QObject(parent)
    , _nam(new QNetworkAccessManager(this))
{
    auto* disk = new QNetworkDiskCache(this);
    disk->setCacheDirectory(QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath("avatars"));
    disk->setMaximumCacheSize(50 * 1024 * 1024);
    _nam->setCache(disk);
}

QPixmap AvatarCache::pixmap(const QString& url)
{
    auto it = _pixmaps.constFind(url);
    if (it != _pixmaps.constEnd())
        return *it;
    if (!_loading.contains(url) && !_failed.contains(url))
        fetch(url);
    return {};
}

void AvatarCache::fetch(const QString& url)
{
    const QUrl qurl(url);
    if (!qurl.isValid() || (qurl.scheme() != "https" && qurl.scheme() != "http") || LinkPreviewItem::isLocalHost(qurl)) {
        _failed.insert(url);
        return;
    }
    _loading.insert(url);

    QNetworkRequest request(qurl);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferCache);
    request.setMaximumRedirectsAllowed(5);
    request.setTransferTimeout(20000);
    QNetworkReply* reply = _nam->get(request);

    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64 total) {
        if (received > MaxDownload || total > MaxDownload)
            reply->abort();
    });
    connect(reply, &QNetworkReply::redirected, reply, [reply](const QUrl& target) {
        if (LinkPreviewItem::isLocalHost(target))
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, url]() {
        reply->deleteLater();
        _loading.remove(url);
        QImage image;
        if (reply->error() == QNetworkReply::NoError)
            image.loadFromData(reply->readAll());
        if (image.isNull()) {
            _failed.insert(url);
            return;
        }
        // Centre-crop to a square
        image = image.scaled(PixmapSize, PixmapSize, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        image = image.copy((image.width() - PixmapSize) / 2, (image.height() - PixmapSize) / 2, PixmapSize, PixmapSize);
        if (_pixmaps.size() >= MaxEntries)
            _pixmaps.clear();
        _pixmaps.insert(url, QPixmap::fromImage(image));
        emit avatarLoaded(url);
    });
}

void AvatarCache::showPopup(const QString& url, const QPoint& globalPos)
{
    const QPixmap pm = pixmap(url);
    if (pm.isNull()) {
        hidePopup();
        return;
    }
    if (!_popup) {
        _popup = new QLabel(nullptr, Qt::ToolTip | Qt::FramelessWindowHint);
        _popup->setAttribute(Qt::WA_TransparentForMouseEvents);
        _popup->setStyleSheet("QLabel { border: 1px solid palette(mid); background: palette(base); padding: 2px; }");
    }
    if (_popupUrl != url) {
        _popupUrl = url;
        _popup->setPixmap(pm);
        _popup->adjustSize();
    }
    // Next to the cursor, kept on screen
    QPoint pos = globalPos + QPoint(16, 16);
    if (QScreen* screen = QApplication::screenAt(globalPos)) {
        const QRect area = screen->availableGeometry();
        if (pos.x() + _popup->width() > area.right())
            pos.setX(globalPos.x() - 16 - _popup->width());
        if (pos.y() + _popup->height() > area.bottom())
            pos.setY(globalPos.y() - 16 - _popup->height());
    }
    _popup->move(pos);
    _popup->show();
}

void AvatarCache::hidePopup()
{
    if (_popup)
        _popup->hide();
}

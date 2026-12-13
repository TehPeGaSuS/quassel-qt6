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

#include <QHash>
#include <QObject>
#include <QPixmap>
#include <QPointer>
#include <QSet>
#include <QString>

class QLabel;
class QNetworkAccessManager;

//! Downloads and keeps sender avatars (IRCv3 metadata "avatar" URLs) for the chat view
class AvatarCache : public QObject
{
    Q_OBJECT

public:
    static AvatarCache* instance();

    //! Square avatar (up to PixmapSize px), or a null pixmap while it's loading or if it failed
    QPixmap pixmap(const QString& url);

    //! Larger view next to the mouse while hovering a small avatar
    void showPopup(const QString& url, const QPoint& globalPos);
    void hidePopup();

    static constexpr int PixmapSize = 128;

signals:
    void avatarLoaded(const QString& url);

private:
    explicit AvatarCache(QObject* parent = nullptr);
    void fetch(const QString& url);

    QNetworkAccessManager* _nam;
    QHash<QString, QPixmap> _pixmaps;
    QSet<QString> _loading;
    QSet<QString> _failed;
    QPointer<QLabel> _popup;
    QString _popupUrl;
};

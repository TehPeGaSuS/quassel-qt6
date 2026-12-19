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

#include <QByteArray>
#include <QString>

#include "types.h"

/**
 * Avatars uploaded by users. The core writes them to a folder that the admin's web server serves:
 *
 *   --avatar-dir <folder>   where the pictures go
 *   --avatar-url <url>      the public address of that folder
 *
 * Environment: QUASSEL_AVATAR_DIR, QUASSEL_AVATAR_URL.
 * A picture has a random name; which ones belong to a user is kept in their settings, so that
 * nobody can have another user's picture deleted by using its link.
 */
namespace AvatarStore {

bool init(QString* error);
bool enabled();
//! The public address, ending in a slash
QString baseUrl();
//! Checks and stores a PNG. Returns its link, or an empty text and an error.
QString add(UserId user, const QByteArray& png, QString* error);
//! Deletes the user's pictures that none of their identities use. New ones stay for an hour, as they may not be saved yet.
void cleanup(UserId user, const QStringList& linksInUse, const QStringList& linksDropped = {});
//! Deletes all of them, before the user is deleted
void removeAll(UserId user);

//! The same picture with nothing but what is needed to show it, or nothing if it isn't a PNG we take
QByteArray cleanPng(const QByteArray& data);

}  // namespace AvatarStore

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

#include <QGraphicsObject>
#include <QImage>
#include <QPointer>
#include <QUrl>

#include <QNetworkReply>

/**
 * Hover preview of a link without WebEngine: the image itself, or a card with the page's title,
 * description and image (Open Graph / <title>). Downloads are size-limited, results are cached
 * for the session, and local addresses are never fetched.
 */
class LinkPreviewItem : public QGraphicsObject
{
    Q_OBJECT

public:
    //! Loopback, LAN, link-local etc.: never fetched
    static bool isLocalHost(const QUrl& url);

    explicit LinkPreviewItem(const QUrl& url, QGraphicsItem* parent = nullptr);
    ~LinkPreviewItem() override;

    QRectF boundingRect() const override { return _rect; }
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget = nullptr) override;

    struct Preview
    {
        QString title;
        QString description;
        QString note;  // shown instead when there's nothing else ("Not a web page", errors)
        QImage image;
        QUrl imageUrl;
    };

signals:
    void sizeChanged();

private:
    void fetchPage();
    void fetchImage(const QUrl& imageUrl);
    void pageReadyRead();
    void pageFinished();
    void imageFinished();
    void show(const Preview& preview);
    void relayout();

    static Preview parseHtml(const QByteArray& html, const QUrl& base);

    QUrl _url;
    Preview _preview;
    bool _loading{true};
    QPointer<QNetworkReply> _reply;
    QByteArray _buffer;
    bool _isImage{false};
    bool _isHtml{false};
    QRectF _rect;
    QRectF _imageRect;
    QRectF _textRect;
};

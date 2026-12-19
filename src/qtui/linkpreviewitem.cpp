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

#include "linkpreviewitem.h"

#include <QApplication>
#include <QCache>
#include <QFontMetricsF>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QRegularExpression>
#include <QTextDocumentFragment>

namespace {

constexpr qint64 MaxHtmlBytes = 512 * 1024;       // the <head> is all we need
constexpr qint64 MaxImageBytes = 6 * 1024 * 1024;
constexpr int TimeoutMs = 10000;
constexpr qreal MaxWidth = 360;
constexpr qreal MaxImageHeight = 220;
constexpr qreal Pad = 8;

QNetworkAccessManager* network()
{
    static QNetworkAccessManager* nam = new QNetworkAccessManager(qApp);
    return nam;
}

QCache<QUrl, LinkPreviewItem::Preview>& cache()
{
    static QCache<QUrl, LinkPreviewItem::Preview> c(40);
    return c;
}

QNetworkRequest makeRequest(const QUrl& url)
{
    QNetworkRequest req(url);
    req.setTransferTimeout(TimeoutMs);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setMaximumRedirectsAllowed(5);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Mozilla/5.0 (compatible; Quassel IRC link preview)"));
    req.setRawHeader("Accept", "text/html,application/xhtml+xml,image/*;q=0.9,*/*;q=0.5");
    return req;
}

QString plain(const QString& html)
{
    return QTextDocumentFragment::fromHtml(html).toPlainText().simplified();
}

}  // namespace

LinkPreviewItem::LinkPreviewItem(const QUrl& url, QGraphicsItem* parent)
    : QGraphicsObject(parent)
    , _url(url)
{
    setZValue(100);  // above the chat lines
    relayout();

    if (const Preview* cached = cache().object(url)) {
        show(*cached);
        return;
    }
    if (url.scheme() != "http" && url.scheme() != "https") {
        show({{}, {}, tr("No preview for this kind of link"), {}, {}});
        return;
    }
    if (isLocalHost(url)) {
        show({{}, {}, tr("No preview for local addresses"), {}, {}});
        return;
    }
    fetchPage();
}

LinkPreviewItem::~LinkPreviewItem()
{
    if (_reply) {
        _reply->disconnect(this);
        _reply->abort();
        _reply->deleteLater();
    }
}

bool LinkPreviewItem::isLocalHost(const QUrl& url)
{
    const QString host = url.host().toLower();
    QHostAddress addr;
    if (!addr.setAddress(host)) {
        // A name: single-label names and local suffixes stay on the LAN
        return host.isEmpty() || !host.contains('.') || host == "localhost" || host.endsWith(".localhost") || host.endsWith(".local")
               || host.endsWith(".lan") || host.endsWith(".internal") || host.endsWith(".home.arpa");
    }
    if (addr.isLoopback() || addr.isLinkLocal() || addr.isSiteLocal() || addr.isUniqueLocalUnicast()
        || addr.isNull() || addr == QHostAddress::Any || addr == QHostAddress::AnyIPv6)
        return true;
    if (addr.protocol() == QAbstractSocket::IPv4Protocol) {
        const quint32 v4 = addr.toIPv4Address();
        // Private networks; QHostAddress::isPrivateUse() needs Qt 6.6
        if ((v4 >> 24) == 10 || (v4 >> 20) == (172 << 4 | 1) || (v4 >> 16) == (192 << 8 | 168))
            return true;
        if ((v4 >> 24) == 0 || (v4 >> 22) == (100 << 2 | 1))  // 0.0.0.0/8, 100.64.0.0/10 (CGNAT)
            return true;
    }
    return false;
}

void LinkPreviewItem::fetchPage()
{
    _reply = network()->get(makeRequest(_url));
    connect(_reply, &QNetworkReply::readyRead, this, &LinkPreviewItem::pageReadyRead);
    connect(_reply, &QNetworkReply::finished, this, &LinkPreviewItem::pageFinished);
}

void LinkPreviewItem::pageReadyRead()
{
    if (!_reply)
        return;
    if (!_isImage && !_isHtml) {
        const QString type = _reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
        _isImage = type.startsWith("image/");
        _isHtml = type.contains("html");
        if (!_isImage && !_isHtml) {
            const qint64 size = _reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
            QString note = type.isEmpty() ? tr("Not a web page") : type.section(';', 0, 0);
            if (size > 0)
                note += QStringLiteral(" · %1").arg(QLocale().formattedDataSize(size));
            _reply->disconnect(this);
            _reply->abort();
            _reply->deleteLater();
            show({{}, {}, note, {}, {}});
            return;
        }
        const qint64 size = _reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        if (_isImage && size > MaxImageBytes) {
            _reply->disconnect(this);
            _reply->abort();
            _reply->deleteLater();
            show({{}, {}, tr("Image too large to preview (%1)").arg(QLocale().formattedDataSize(size)), {}, {}});
            return;
        }
    }
    _buffer += _reply->readAll();
    const qint64 limit = _isImage ? MaxImageBytes : MaxHtmlBytes;
    if (_buffer.size() >= limit) {
        _reply->disconnect(this);
        _reply->abort();
        _reply->deleteLater();
        if (_isImage)
            show({{}, {}, tr("Image too large to preview"), {}, {}});
        else
            show(parseHtml(_buffer, _reply->url()));  // enough of the page for its <head>
    }
}

void LinkPreviewItem::pageFinished()
{
    if (!_reply)
        return;
    QNetworkReply* reply = _reply;
    reply->deleteLater();
    _reply = nullptr;
    if (reply->error() != QNetworkReply::NoError && _buffer.isEmpty()) {
        show({{}, {}, tr("Preview unavailable: %1").arg(reply->errorString()), {}, {}});
        return;
    }
    _buffer += reply->readAll();
    if (_isImage) {
        Preview p;
        if (!p.image.loadFromData(_buffer))
            p.note = tr("Unsupported image");
        show(p);
        return;
    }
    show(parseHtml(_buffer, reply->url()));
}

LinkPreviewItem::Preview LinkPreviewItem::parseHtml(const QByteArray& html, const QUrl& base)
{
    // Only the head matters; tolerate any attribute order and quoting
    const QString head = QString::fromUtf8(html.left(MaxHtmlBytes));
    auto meta = [&](const QStringList& names) -> QString {
        for (const QString& name : names) {
            const QString n = QRegularExpression::escape(name);
            static const QString attr = QStringLiteral("(?:property|name)\\s*=\\s*[\"']%1[\"']");
            const QRegularExpression a(QStringLiteral("<meta\\b[^>]*") + attr.arg(n) + QStringLiteral("[^>]*content\\s*=\\s*([\"'])(.*?)\\1"),
                                       QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
            const QRegularExpression b(QStringLiteral("<meta\\b[^>]*content\\s*=\\s*([\"'])(.*?)\\1[^>]*") + attr.arg(n),
                                       QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
            for (const auto& re : {a, b}) {
                const auto m = re.match(head);
                if (m.hasMatch() && !m.captured(2).trimmed().isEmpty())
                    return plain(m.captured(2));
            }
        }
        return {};
    };
    Preview p;
    p.title = meta({"og:title", "twitter:title"});
    if (p.title.isEmpty()) {
        const auto m = QRegularExpression("<title[^>]*>(.*?)</title>", QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption)
                           .match(head);
        if (m.hasMatch())
            p.title = plain(m.captured(1));
    }
    p.description = meta({"og:description", "twitter:description", "description"});
    const QString image = meta({"og:image", "og:image:url", "twitter:image"});
    if (!image.isEmpty())
        p.imageUrl = base.resolved(QUrl(image));
    if (p.title.isEmpty() && p.description.isEmpty() && p.imageUrl.isEmpty())
        p.note = tr("No title or description");
    return p;
}

void LinkPreviewItem::fetchImage(const QUrl& imageUrl)
{
    if ((imageUrl.scheme() != "http" && imageUrl.scheme() != "https") || isLocalHost(imageUrl))
        return;
    _buffer.clear();
    _reply = network()->get(makeRequest(imageUrl));
    connect(_reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (_reply && (received > MaxImageBytes || total > MaxImageBytes))
            _reply->abort();  // imageFinished cleans up
    });
    connect(_reply, &QNetworkReply::finished, this, &LinkPreviewItem::imageFinished);
}

void LinkPreviewItem::imageFinished()
{
    if (!_reply)
        return;
    QNetworkReply* reply = _reply;
    reply->deleteLater();
    _reply = nullptr;
    if (reply->error() == QNetworkReply::NoError) {
        Preview p = _preview;
        if (p.image.loadFromData(reply->readAll())) {
            cache().insert(_url, new Preview(p));
            show(p);
        }
    }
}

void LinkPreviewItem::show(const Preview& preview)
{
    _preview = preview;
    _loading = false;
    if (!preview.imageUrl.isEmpty() && preview.image.isNull())
        fetchImage(preview.imageUrl);  // shows the text now, the image when it arrives
    else
        cache().insert(_url, new Preview(preview));
    relayout();
}

void LinkPreviewItem::relayout()
{
    const QFont font = QApplication::font();
    QFont bold = font;
    bold.setBold(true);
    const QFontMetricsF fm(font), fmBold(bold);
    const qreal textWidth = MaxWidth - 2 * Pad;

    qreal y = Pad;
    _imageRect = {};
    if (!_preview.image.isNull()) {
        QSizeF size = _preview.image.size();
        size.scale(QSizeF(textWidth, MaxImageHeight), Qt::KeepAspectRatio);
        if (size.width() > _preview.image.width())  // never upscale
            size = _preview.image.size();
        _imageRect = QRectF(Pad, y, size.width(), size.height());
        y += size.height();
    }

    qreal textHeight = 0;
    qreal width = _imageRect.isNull() ? 0 : _imageRect.width();
    auto measure = [&](const QFontMetricsF& m, const QString& text, int maxLines) {
        if (text.isEmpty())
            return;
        const QRectF r = m.boundingRect(QRectF(0, 0, textWidth, m.lineSpacing() * maxLines), Qt::TextWordWrap, text);
        textHeight += qMin(r.height(), m.lineSpacing() * maxLines) + 2;
        width = qMax(width, qMin(r.width(), textWidth));
    };
    const QString host = _url.host();
    if (_loading) {
        measure(fm, tr("Loading preview…"), 1);
    }
    else {
        measure(fmBold, _preview.title, 2);
        measure(fm, _preview.description, 3);
        measure(fm, _preview.note, 2);
        measure(fm, host, 1);
    }
    if (!_imageRect.isNull() && textHeight > 0)
        y += Pad / 2;
    _textRect = QRectF(Pad, y, qMax(width, 1.0), textHeight);

    prepareGeometryChange();
    _rect = QRectF(0, 0, width + 2 * Pad, y + textHeight + Pad);
    update();
    emit sizeChanged();
}

void LinkPreviewItem::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*)
{
    const QPalette pal = QApplication::palette();
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setRenderHint(QPainter::SmoothPixmapTransform);

    QPainterPath frame;
    frame.addRoundedRect(_rect.adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
    painter->fillPath(frame, pal.color(QPalette::ToolTipBase));
    QColor border = pal.color(QPalette::ToolTipText);
    border.setAlphaF(0.25);
    painter->setPen(border);
    painter->drawPath(frame);

    if (!_imageRect.isNull())
        painter->drawImage(_imageRect, _preview.image);

    const QFont font = QApplication::font();
    QFont bold = font;
    bold.setBold(true);
    const QFontMetricsF fm(font), fmBold(bold);
    QColor text = pal.color(QPalette::ToolTipText);
    QColor dim = text;
    dim.setAlphaF(0.65);

    qreal y = _textRect.top();
    auto draw = [&](const QFont& f, const QFontMetricsF& m, const QColor& c, const QString& s, int maxLines) {
        if (s.isEmpty())
            return;
        const qreal h = qMin(m.boundingRect(QRectF(0, 0, _textRect.width(), 1e4), Qt::TextWordWrap, s).height(), m.lineSpacing() * maxLines);
        painter->setFont(f);
        painter->setPen(c);
        painter->setClipRect(QRectF(_textRect.left(), y, _textRect.width(), h));
        painter->drawText(QRectF(_textRect.left(), y, _textRect.width(), h + m.lineSpacing()), Qt::TextWordWrap, s);
        painter->setClipping(false);
        y += h + 2;
    };
    if (_loading) {
        draw(font, fm, dim, tr("Loading preview…"), 1);
    }
    else {
        draw(bold, fmBold, text, _preview.title, 2);
        draw(font, fm, text, _preview.description, 3);
        draw(font, fm, dim, _preview.note, 2);
        draw(font, fm, dim, _url.host(), 1);
    }
    painter->restore();
}

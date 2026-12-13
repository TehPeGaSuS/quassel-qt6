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

#include "fileuploader.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeDatabase>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

#include "qtuisettings.h"

namespace {

QNetworkAccessManager* network()
{
    static QNetworkAccessManager* nam = new QNetworkAccessManager(qApp);
    return nam;
}

constexpr qint64 MaxUploadBytes = 512LL * 1024 * 1024;  // hosts have their own (smaller) limits

}  // namespace

QList<FileUploader::Service> FileUploader::presets()
{
    return {
        {"0x0", "0x0.st", QUrl("https://0x0.st"), "file", {}, {}, {}},
        {"catbox", "catbox.moe", QUrl("https://catbox.moe/user/api.php"), "fileToUpload", {"reqtype=fileupload"}, {}, {}},
        {"litterbox", tr("Litterbox (deleted after 24 hours)"), QUrl("https://litterbox.catbox.moe/resources/internals/api.php"),
         "fileToUpload", {"reqtype=fileupload", "time=24h"}, {}, {}},
        {"uguu", tr("Uguu (deleted after 3 hours)"), QUrl("https://uguu.se/upload"), "files[]", {}, {}, "files.0.url"},
        {"custom", tr("Custom"), {}, "file", {}, {}, {}},
    };
}

FileUploader::Service FileUploader::configuredService()
{
    QtUiSettings s("FileUpload");
    const QString id = s.value("Service", QString()).toString();
    for (Service service : presets()) {
        if (service.id != id)
            continue;
        if (id == "custom") {
            service.url = QUrl(s.value("CustomUrl", QString()).toString().trimmed());
            service.fileField = s.value("CustomField", "file").toString().trimmed();
            service.extraFields = s.value("CustomFields", QStringList()).toStringList();
            service.headers = s.value("CustomHeaders", QStringList()).toStringList();
            service.jsonPath = s.value("CustomJsonPath", QString()).toString().trimmed();
            if (service.fileField.isEmpty())
                service.fileField = "file";
        }
        return service;
    }
    return {};
}

bool FileUploader::isConfigured()
{
    const Service service = configuredService();
    return !service.id.isEmpty() && service.url.isValid() && (service.url.scheme() == "https" || service.url.scheme() == "http");
}

bool FileUploader::askBeforeUpload()
{
    return QtUiSettings("FileUpload").value("AskBeforeUpload", true).toBool();
}

void FileUploader::setAskBeforeUpload(bool ask)
{
    QtUiSettings("FileUpload").setValue("AskBeforeUpload", ask);
}

FileUploader::FileUploader(QObject* parent)
    : QObject(parent)
{}

FileUploader::~FileUploader()
{
    if (_reply) {
        _reply->disconnect(this);
        _reply->abort();
        _reply->deleteLater();
    }
}

void FileUploader::uploadFile(const QString& path)
{
    const QFileInfo info(path);
    QFile file(path);
    if (!info.isFile() || !file.open(QIODevice::ReadOnly)) {
        emit failed(info.fileName(), tr("Can't read the file"));
        return;
    }
    if (file.size() > MaxUploadBytes) {
        emit failed(info.fileName(), tr("The file is too large (%1)").arg(QLocale().formattedDataSize(file.size())));
        return;
    }
    start(file.readAll(), info.fileName(), QMimeDatabase().mimeTypeForFile(info).name());
}

void FileUploader::uploadData(const QByteArray& data, const QString& fileName, const QString& mimeType)
{
    start(data, fileName, mimeType);
}

void FileUploader::start(const QByteArray& data, const QString& fileName, const QString& mimeType)
{
    if (_reply) {
        emit failed(fileName, tr("Another upload is still running"));
        return;
    }
    const Service service = configuredService();
    if (!isConfigured()) {
        emit failed(fileName, tr("No file host is set up (Settings → Interface → File Upload)"));
        return;
    }
    _fileName = fileName;
    _jsonPath = service.jsonPath;

    auto* multi = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    for (const QString& field : service.extraFields) {
        const int eq = field.indexOf('=');
        if (eq <= 0)
            continue;
        QHttpPart part;
        part.setHeader(QNetworkRequest::ContentDispositionHeader, QStringLiteral("form-data; name=\"%1\"").arg(field.left(eq).trimmed()));
        part.setBody(field.mid(eq + 1).toUtf8());
        multi->append(part);
    }
    QHttpPart filePart;
    QString safeName = fileName;
    safeName.replace('"', '_').replace('\r', '_').replace('\n', '_');
    filePart.setHeader(QNetworkRequest::ContentTypeHeader, mimeType.isEmpty() ? QStringLiteral("application/octet-stream") : mimeType);
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"%1\"; filename=\"%2\"").arg(service.fileField, safeName));
    filePart.setBody(data);
    multi->append(filePart);

    QNetworkRequest req(service.url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Quassel IRC (file upload)"));
    for (const QString& header : service.headers) {
        const int colon = header.indexOf(':');
        if (colon > 0)
            req.setRawHeader(header.left(colon).trimmed().toUtf8(), header.mid(colon + 1).trimmed().toUtf8());
    }

    _reply = network()->post(req, multi);
    multi->setParent(_reply);
    connect(_reply, &QNetworkReply::uploadProgress, this, [this](qint64 sent, qint64 total) { emit progress(_fileName, sent, total); });
    connect(_reply, &QNetworkReply::finished, this, &FileUploader::replyFinished);
}

void FileUploader::cancel()
{
    if (_reply)
        _reply->abort();  // replyFinished reports it
}

void FileUploader::replyFinished()
{
    QNetworkReply* reply = _reply;
    _reply = nullptr;
    if (!reply)
        return;
    reply->deleteLater();
    const QByteArray body = reply->readAll();
    if (reply->error() == QNetworkReply::OperationCanceledError) {
        emit failed(_fileName, tr("Cancelled"));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        QString detail = QString::fromUtf8(body).simplified().left(200);
        emit failed(_fileName, detail.isEmpty() ? reply->errorString() : QStringLiteral("%1 (%2)").arg(reply->errorString(), detail));
        return;
    }
    QString error;
    const QString link = extractLink(body, _jsonPath, &error);
    if (link.isEmpty()) {
        emit failed(_fileName, error);
        return;
    }
    emit finished(_fileName, QUrl(link));
}

QString FileUploader::extractLink(const QByteArray& reply, const QString& jsonPath, QString* error)
{
    QString link;
    if (jsonPath.isEmpty()) {
        link = QString::fromUtf8(reply).trimmed().section('\n', 0, 0).trimmed();
    }
    else {
        QJsonParseError parseError;
        QJsonValue value = QJsonDocument::fromJson(reply, &parseError).object();
        if (parseError.error != QJsonParseError::NoError)
            value = QJsonDocument::fromJson(reply).array();
        for (const QString& key : jsonPath.split('.', Qt::SkipEmptyParts)) {
            bool isIndex = false;
            const int index = key.toInt(&isIndex);
            value = isIndex && value.isArray() ? value.toArray().at(index) : value.toObject().value(key);
        }
        link = value.toString().trimmed();
    }
    if (!link.startsWith("http://") && !link.startsWith("https://")) {
        if (error)
            *error = tr("The file host didn't return a link: %1").arg(QString::fromUtf8(reply).simplified().left(200));
        return {};
    }
    return link;
}

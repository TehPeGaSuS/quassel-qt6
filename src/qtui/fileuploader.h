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

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <QNetworkReply>

/**
 * Uploads a file (or pasted image) to a file host and returns its link.
 *
 * Hosts are described by a Service: a multipart POST with the file in one form field, optional
 * extra fields and headers, and a reply that is either the link as plain text or JSON (the link
 * found by a dotted path such as "files.0.url"). A few public hosts come as presets; "Custom"
 * covers anything else that works with `curl -F field=@file URL`.
 */
class FileUploader : public QObject
{
    Q_OBJECT

public:
    struct Service
    {
        QString id;            // preset id, or "custom"
        QString name;
        QUrl url;
        QString fileField{"file"};
        QStringList extraFields;  // "key=value"
        QStringList headers;      // "Name: value"
        QString jsonPath;         // empty: plain-text reply
    };

    static QList<Service> presets();
    //! The service chosen in the settings (with the custom values filled in)
    static Service configuredService();
    static bool isConfigured();  // a service is chosen (uploads are off until then)
    static bool askBeforeUpload();
    static void setAskBeforeUpload(bool ask);

    explicit FileUploader(QObject* parent = nullptr);
    ~FileUploader() override;

    bool isBusy() const { return _reply; }
    void uploadFile(const QString& path);
    void uploadData(const QByteArray& data, const QString& fileName, const QString& mimeType);
    void cancel();

    static QString extractLink(const QByteArray& reply, const QString& jsonPath, QString* error);

signals:
    void progress(const QString& fileName, qint64 sent, qint64 total);
    void finished(const QString& fileName, const QUrl& link);
    void failed(const QString& fileName, const QString& error);

private:
    void start(const QByteArray& data, const QString& fileName, const QString& mimeType);
    void replyFinished();

    QPointer<QNetworkReply> _reply;
    QString _fileName;
    QString _jsonPath;
};

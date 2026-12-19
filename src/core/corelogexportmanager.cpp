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

#include "corelogexportmanager.h"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTimeZone>
#include <QUuid>

#include "core.h"
#include "coresession.h"
#include "logexport.h"
#include "quassel.h"

namespace {
QString policyOption(const QString& option, const char* env)
{
    return Quassel::isOptionSet(option) ? Quassel::optionValue(option) : qEnvironmentVariable(env);
}
}  // namespace

bool CoreLogExportManager::exportsEnabled()
{
    return !Quassel::isOptionSet("disable-log-export") && qEnvironmentVariable("QUASSEL_DISABLE_LOG_EXPORT").isEmpty();
}

int CoreLogExportManager::keepDays()
{
    bool ok = false;
    const int days = policyOption("log-export-keep-days", "QUASSEL_LOG_EXPORT_KEEP_DAYS").toInt(&ok);
    return ok && days > 0 ? days : 7;
}

qint64 CoreLogExportManager::maxBytesPerUser()
{
    bool ok = false;
    const qint64 mb = policyOption("log-export-max-mb", "QUASSEL_LOG_EXPORT_MAX_MB").toLongLong(&ok);
    return (ok && mb > 0 ? mb : 2048) * 1024 * 1024;
}

CoreLogExportManager::CoreLogExportManager(CoreSession* parent)
    : LogExportManager(parent)
    , _session(parent)
    , _user(parent->user())
{
    _thread.setObjectName(QStringLiteral("LogExport-%1").arg(_user.toInt()));
    load();
    _cleanupTimer.setInterval(60 * 60 * 1000);  // hourly
    connect(&_cleanupTimer, &QTimer::timeout, this, &CoreLogExportManager::cleanup);
    _cleanupTimer.start();
    cleanup();
}

CoreLogExportManager::~CoreLogExportManager()
{
    if (_job)
        _job->cancel();
    _thread.quit();
    _thread.wait();
    if (!_runningId.isEmpty())
        QFile::remove(archivePath(_runningId) + ".part");
}

QString CoreLogExportManager::exportDir() const
{
    return Quassel::configDirPath() + QStringLiteral("exports/%1/").arg(_user.toInt());
}

QString CoreLogExportManager::archivePath(const QString& id) const
{
    return exportDir() + id + ".tar.gz";
}

QString CoreLogExportManager::metaPath(const QString& id) const
{
    return exportDir() + id + ".json";
}

void CoreLogExportManager::load()
{
    QVariantList list;
    QDir dir(exportDir());
    for (const QFileInfo& info : dir.entryInfoList({"*.json"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        QVariantMap entry = QJsonDocument::fromJson(file.readAll()).object().toVariantMap();
        file.close();
        const QString id = info.completeBaseName();
        entry["id"] = id;
        entry["created"] = QDateTime::fromMSecsSinceEpoch(qint64(entry.value("created").toDouble()), QTimeZone::utc());
        entry["progress"] = entry.value("state").toString() == "ready" ? 100 : 0;
        if (entry.value("state").toString() == "running") {
            // The core stopped while this was being built
            QFile::remove(archivePath(id) + ".part");
            entry["state"] = QStringLiteral("failed");
            entry["error"] = tr("Interrupted by a core restart");
            saveMeta(entry);
        }
        entry["size"] = QString::number(QFileInfo(archivePath(id)).size());
        list << entry;
    }
    std::sort(list.begin(), list.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value("created").toDateTime() > b.toMap().value("created").toDateTime();
    });
    initSetExports(list);
}

void CoreLogExportManager::saveMeta(const QVariantMap& entry) const
{
    QDir().mkpath(exportDir());
    QVariantMap meta = entry;
    meta.remove("id");
    meta.remove("progress");
    meta.remove("size");
    meta["created"] = entry.value("created").toDateTime().toMSecsSinceEpoch();
    QFile file(metaPath(entry.value("id").toString()));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(QJsonObject::fromVariantMap(meta)).toJson(QJsonDocument::Compact));
}

void CoreLogExportManager::updateEntry(const QString& id, const QVariantMap& changes)
{
    QVariantList list = _exports;
    for (QVariant& item : list) {
        QVariantMap map = item.toMap();
        if (map.value("id").toString() != id)
            continue;
        for (auto it = changes.cbegin(); it != changes.cend(); ++it)
            map[it.key()] = it.value();
        item = map;
        if (!changes.contains("progress") || changes.size() > 1)
            saveMeta(map);
        break;
    }
    setExports(list);
}

void CoreLogExportManager::reportError(const QString& text)
{
    // Shown to the client through the list: a failed entry without an archive
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QVariantMap entry{{"id", id},
                      {"title", tr("Export")},
                      {"created", QDateTime::currentDateTimeUtc()},
                      {"size", QStringLiteral("0")},
                      {"state", QStringLiteral("failed")},
                      {"progress", 0},
                      {"error", text}};
    saveMeta(entry);
    QVariantList list = _exports;
    list.prepend(entry);
    setExports(list);
}

void CoreLogExportManager::requestStartExport(const QVariantMap& params)
{
    if (!exportsEnabled()) {
        reportError(tr("Log exports are disabled on this core"));
        return;
    }
    if (!_runningId.isEmpty()) {
        reportError(tr("Another export is still running; wait for it or cancel it first"));
        return;
    }
    qint64 used = 0;
    for (const QVariant& item : _exports)
        used += exportSize(item.toMap());
    if (used >= maxBytesPerUser()) {
        reportError(tr("Your exports use too much space on the core (limit %1 MB); delete some first").arg(maxBytesPerUser() / (1024 * 1024)));
        return;
    }

    // Which chats
    const QString scope = params.value("scope").toString();
    QSet<int> ids;
    for (const QVariant& v : params.value("ids").toList())
        ids.insert(v.toInt());
    std::vector<BufferInfo> buffers;
    for (const BufferInfo& info : Core::requestBuffers(_user)) {
        if (scope == "network" && !ids.contains(info.networkId().toInt()))
            continue;
        if (scope == "buffer" && !ids.contains(info.bufferId().toInt()))
            continue;
        buffers.push_back(info);
    }
    if (buffers.empty()) {
        reportError(tr("Nothing to export"));
        return;
    }
    std::sort(buffers.begin(), buffers.end(), [](const BufferInfo& a, const BufferInfo& b) {
        if (a.networkId() != b.networkId())
            return a.networkId() < b.networkId();
        return a.bufferName().compare(b.bufferName(), Qt::CaseInsensitive) < 0;
    });
    QHash<int, QString> networkNames;
    for (const NetworkInfo& net : Core::networks(_user))
        networkNames.insert(net.networkId.toInt(), net.networkName);

    const QDateTime from = params.value("from").toDateTime();
    const QDateTime to = params.value("to").toDateTime();

    if (!QDir().mkpath(exportDir())) {
        reportError(tr("The core can't create its export folder"));
        return;
    }
    const QString id = QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss") + "-"
                       + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    QString title = params.value("title").toString().simplified().left(200);
    if (title.isEmpty())
        title = tr("Logs");
    QVariantMap entry{{"id", id},
                      {"title", title},
                      {"created", QDateTime::currentDateTimeUtc()},
                      {"size", QStringLiteral("0")},
                      {"state", QStringLiteral("running")},
                      {"progress", 0},
                      {"error", QString()}};
    saveMeta(entry);
    QVariantList list = _exports;
    list.prepend(entry);
    setExports(list);

    _runningId = id;
    auto* job = new LogExportJob(_user, std::move(buffers), networkNames, from, to, archivePath(id) + ".part");
    job->moveToThread(&_thread);
    connect(&_thread, &QThread::finished, job, &QObject::deleteLater);
    connect(job, &LogExportJob::progress, this, &CoreLogExportManager::onJobProgress);
    connect(job, &LogExportJob::finished, this, &CoreLogExportManager::onJobFinished);
    _job = job;
    if (!_thread.isRunning())
        _thread.start();
    QMetaObject::invokeMethod(job, &LogExportJob::run, Qt::QueuedConnection);
}

void CoreLogExportManager::onJobProgress(int percent)
{
    if (_runningId.isEmpty() || exportInfo(_runningId).value("progress").toInt() == percent)
        return;
    updateEntry(_runningId, {{"progress", percent}});
}

void CoreLogExportManager::onJobFinished(bool ok, const QString& error)
{
    const QString id = _runningId;
    _runningId.clear();
    if (_job) {
        _job->deleteLater();
        _job = nullptr;
    }
    if (id.isEmpty())
        return;
    const QString part = archivePath(id) + ".part";
    if (ok && QFile::rename(part, archivePath(id))) {
        updateEntry(id, {{"state", QStringLiteral("ready")}, {"progress", 100}, {"size", QString::number(QFileInfo(archivePath(id)).size())}});
        return;
    }
    QFile::remove(part);
    if (error == QLatin1String("cancelled"))
        updateEntry(id, {{"state", QStringLiteral("cancelled")}, {"error", QString()}});
    else
        updateEntry(id, {{"state", QStringLiteral("failed")}, {"error", error.isEmpty() ? tr("Unknown error") : error}});
}

void CoreLogExportManager::requestCancelExport(const QString& id)
{
    if (id == _runningId && _job)
        _job->cancel();
}

void CoreLogExportManager::requestDeleteExport(const QString& id)
{
    if (id.isEmpty() || id.contains('/') || id.contains('\\') || id.contains(".."))
        return;
    if (id == _runningId) {
        requestCancelExport(id);
        return;  // removed once the job has stopped; the user can delete the cancelled entry
    }
    QFile::remove(archivePath(id));
    QFile::remove(metaPath(id));
    QVariantList list;
    for (const QVariant& item : _exports) {
        if (item.toMap().value("id").toString() != id)
            list << item;
    }
    setExports(list);
}

QByteArray CoreLogExportManager::requestChunk(const QString& id, int index)
{
    // Only finished exports listed for this user; ids never contain path separators
    const QVariantMap entry = exportInfo(id);
    if (entry.isEmpty() || entry.value("state").toString() != "ready" || index < 0)
        return {};
    QFile file(archivePath(id));
    if (!file.open(QIODevice::ReadOnly) || !file.seek(qint64(index) * ChunkSize))
        return {};
    return file.read(ChunkSize);
}

void CoreLogExportManager::cleanup()
{
    const QDateTime cutoff = QDateTime::currentDateTimeUtc().addDays(-keepDays());
    QStringList expired;
    for (const QVariant& item : _exports) {
        const QVariantMap map = item.toMap();
        if (map.value("state").toString() != "running" && map.value("created").toDateTime() < cutoff)
            expired << map.value("id").toString();
    }
    for (const QString& id : expired)
        requestDeleteExport(id);
}

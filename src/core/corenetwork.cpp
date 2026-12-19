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

#include "corenetwork.h"

#include "upstreampolicy.h"

#include <algorithm>

#include <QDateTime>
#include <QCryptographicHash>
#include <QPasswordDigestor>
#include <QMessageAuthenticationCode>
#include <QMutex>
#include <QSettings>
#include <QDebug>
#include <QHostInfo>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTextBoundaryFinder>

#include "core.h"
#include "coreidentity.h"
#include "corenetworkconfig.h"
#include "coresession.h"
#include "coresyncedsettings.h"
#include "coreuserinputhandler.h"
#include "ircencoder.h"
#include "irccap.h"
#include "irctag.h"
#include "networkevent.h"

namespace {

QString keepModes(const QString& input, const QString& allowedModes)
{
    QString filtered;
    filtered.reserve(input.size());
    for (const QChar mode : input) {
        if (allowedModes.contains(mode))
            filtered.append(mode);
    }
    return filtered;
}

QString dropModes(const QString& input, const QString& removedModes)
{
    QString filtered;
    filtered.reserve(input.size());
    for (const QChar mode : input) {
        if (!removedModes.contains(mode))
            filtered.append(mode);
    }
    return filtered;
}

}  // namespace

namespace {

// IRCv3 STS policies, shared by all users of the core and kept in their own
// file: Quassel's Settings cache isn't safe to use from session threads.
QMutex stsMutex;

QSettings stsStore()
{
    return QSettings(Quassel::configDirPath() + QStringLiteral("sts-policies.ini"), QSettings::IniFormat);
}

QString stsKey(const QString& host)
{
    // QSettings treats '/' and '\\' specially; hostnames don't contain them
    return host.toLower();
}

/// Port of the unexpired STS policy for host, or 0
quint16 stsPolicyPort(const QString& host)
{
    QMutexLocker lock(&stsMutex);
    const QVariantMap policy = stsStore().value(stsKey(host)).toMap();
    if (policy.isEmpty() || policy.value("expires").toLongLong() <= QDateTime::currentSecsSinceEpoch())
        return 0;
    return static_cast<quint16>(policy.value("port").toUInt());
}

void setStsPolicy(const QString& host, quint16 port, qint64 expires)
{
    QMutexLocker lock(&stsMutex);
    stsStore().setValue(stsKey(host), QVariantMap{{"port", port}, {"expires", expires}});
}

void removeStsPolicy(const QString& host)
{
    QMutexLocker lock(&stsMutex);
    stsStore().remove(stsKey(host));
}

}  // namespace

static QString avatarSettingName(NetworkId id)
{
    return QStringLiteral("NetworkAvatars/%1").arg(id.toInt());
}

static QString ownAvatarSettingName(NetworkId id)
{
    return QStringLiteral("OwnAvatar/%1").arg(id.toInt());
}

CoreNetwork::CoreNetwork(const NetworkId& networkid, CoreSession* session)
    : Network(networkid, session)
    , _coreSession(session)
    , _userInputHandler(new CoreUserInputHandler(this))
    , _metricsServer(Core::instance()->metricsServer())
    , _autoReconnectCount(0)
    , _quitRequested(false)
    , _disconnectExpected(false)
    , _previousConnectionAttemptFailed(false)
    , _lastUsedServerIndex(0)
    , _requestedUserModes('-')
{
    // Remembered avatars: shown right away after a core restart or reconnect,
    // until the server tells us something newer.
    loadAvatars();
    _ownAvatar = Core::getUserSetting(_coreSession->user(), ownAvatarSettingName(networkId())).toString();
    connect(this, &Network::identitySet, this, &CoreNetwork::sendOwnAvatar);
    _avatarSaveTimer.setSingleShot(true);
    _avatarSaveTimer.setInterval(10000);
    connect(&_avatarSaveTimer, &QTimer::timeout, this, &CoreNetwork::saveAvatars);
    connect(this, &Network::ircUserAdded, this, [this](IrcUser* user) {
        auto it = _avatars.constFind(user->nick().toLower());
        if (it != _avatars.constEnd())
            syncAvatar(user, *it);
    });
    // Check if raw IRC logging is enabled
    _debugLogRawIrc = (Quassel::isOptionSet("debug-irc") || Quassel::isOptionSet("debug-irc-id"));
    _debugLogRawNetId = Quassel::optionValue("debug-irc-id").toInt();

    _autoReconnectTimer.setSingleShot(true);
    connect(&_socketCloseTimer, &QTimer::timeout, this, &CoreNetwork::onSocketCloseTimeout);

    setPingInterval(networkConfig()->pingInterval());
    connect(&_pingTimer, &QTimer::timeout, this, &CoreNetwork::sendPing);
    _capRequestTimer.setSingleShot(true);
    _capRequestTimer.setInterval(30 * 1000);
    connect(&_capRequestTimer, &QTimer::timeout, this, [this]() {
        if (!_capRequestPending)
            return;
        _capRequestPending = false;
        showMessage(NetworkInternalMessage(Message::Error,
                                           BufferInfo::StatusBuffer,
                                           "",
                                           tr("No reply to the capability request (%1), carrying on").arg(_capRequestSent)));
        sendNextCap();
    });

    setAutoWhoDelay(networkConfig()->autoWhoDelay());
    setAutoWhoInterval(networkConfig()->autoWhoInterval());

    QHash<QString, QString> channels = coreSession()->persistentChannels(networkId());
    for (const QString& chan : channels.keys()) {
        _channelKeys[chan.toLower()] = channels[chan];
    }

    QHash<QString, QByteArray> bufferCiphers = coreSession()->bufferCiphers(networkId());
    for (const QString& buffer : bufferCiphers.keys()) {
        storeChannelCipherKey(buffer.toLower(), bufferCiphers[buffer]);
    }

    connect(networkConfig(), &NetworkConfig::pingTimeoutEnabledSet, this, &CoreNetwork::enablePingTimeout);
    connect(networkConfig(), &NetworkConfig::pingIntervalSet, this, &CoreNetwork::setPingInterval);
    connect(networkConfig(), &NetworkConfig::autoWhoEnabledSet, this, &CoreNetwork::setAutoWhoEnabled);
    connect(networkConfig(), &NetworkConfig::autoWhoIntervalSet, this, &CoreNetwork::setAutoWhoInterval);
    connect(networkConfig(), &NetworkConfig::autoWhoDelaySet, this, &CoreNetwork::setAutoWhoDelay);

    connect(&_autoReconnectTimer, &QTimer::timeout, this, &CoreNetwork::doAutoReconnect);
    connect(&_autoWhoTimer, &QTimer::timeout, this, &CoreNetwork::sendAutoWho);
    connect(&_autoWhoCycleTimer, &QTimer::timeout, this, &CoreNetwork::startAutoWhoCycle);
    connect(&_tokenBucketTimer, &QTimer::timeout, this, &CoreNetwork::checkTokenBucket);

    ensureSocket();
    connect(this, &CoreNetwork::newEvent, coreSession()->eventManager(), &EventManager::postEvent);

    // Custom rate limiting
    // These react to the user changing settings in the client
    connect(this, &Network::useCustomMessageRateSet, this, &CoreNetwork::updateRateLimiting);
    connect(this, &Network::messageRateBurstSizeSet, this, &CoreNetwork::updateRateLimiting);
    connect(this, &Network::messageRateDelaySet, this, &CoreNetwork::updateRateLimiting);
    connect(this, &Network::unlimitedMessageRateSet, this, &CoreNetwork::updateRateLimiting);

    // IRCv3 capability handling
    // These react to CAP messages from the server
    connect(this, &Network::capAdded, this, &CoreNetwork::serverCapAdded);
    connect(this, &Network::capAcknowledged, this, &CoreNetwork::serverCapAcknowledged);
    connect(this, &Network::capRemoved, this, &CoreNetwork::serverCapRemoved);

    if (Quassel::isOptionSet("oidentd")) {
        connect(this, &CoreNetwork::socketInitialized, Core::instance()->oidentdConfigGenerator(), &OidentdConfigGenerator::addSocket);
        connect(this, &CoreNetwork::socketDisconnected, Core::instance()->oidentdConfigGenerator(), &OidentdConfigGenerator::removeSocket);
    }

    if (Quassel::isOptionSet("ident-daemon")) {
        connect(this, &CoreNetwork::socketInitialized, Core::instance()->identServer(), &IdentServer::addSocket);
        connect(this, &CoreNetwork::socketDisconnected, Core::instance()->identServer(), &IdentServer::removeSocket);
    }
}

CoreNetwork::~CoreNetwork()
{
    if (_avatarSaveTimer.isActive())
        saveAvatars();
    // Ensure we don't get any more signals from the socket while shutting down
    if (_socket) {
        disconnect(_socket.get(), nullptr, this, nullptr);
    }
    if (!_skipForceDisconnect && !forceDisconnect()) {
        qWarning() << QString{"Could not disconnect from network %1 (network ID: %2, user ID: %3)"}
            .arg(networkName())
            .arg(networkId().toInt())
            .arg(userId().toInt());
    }
}

void CoreNetwork::ensureSocket()
{
    if (_socket) {
        return;
    }

    _socket = std::make_unique<QSslSocket>();
    connect(_socket.get(), &QAbstractSocket::connected, this, &CoreNetwork::onSocketInitialized);
    connect(_socket.get(), &QAbstractSocket::errorOccurred, this, &CoreNetwork::onSocketError);
    connect(_socket.get(), &QAbstractSocket::stateChanged, this, &CoreNetwork::onSocketStateChanged);
    connect(_socket.get(), &QIODevice::readyRead, this, &CoreNetwork::onSocketHasData);
    connect(_socket.get(), &QSslSocket::encrypted, this, &CoreNetwork::onSocketInitialized);
    connect(_socket.get(), selectOverload<const QList<QSslError>&>(&QSslSocket::sslErrors), this, &CoreNetwork::onSslErrors);
    _skipForceDisconnect = false;
}

void CoreNetwork::cacheSocketEndpoint()
{
    if (!_socket) {
        return;
    }

    _cachedLocalAddress = _socket->localAddress();
    _cachedLocalPort = _socket->localPort();
    _cachedPeerAddress = _socket->peerAddress();
    _cachedPeerPort = _socket->peerPort();
}

void CoreNetwork::abandonSocket()
{
    if (!_socket) {
        return;
    }

    // Intentionally leak the socket during shutdown. Qt 6 can still deliver internal TLS
    // connection events after Quassel gives up on the disconnect timeout, and destroying the
    // QSslSocket in that state has been crashing in the OpenSSL backend.
    disconnect(_socket.get(), nullptr, this, nullptr);
    cacheSocketEndpoint();
    _socket.release();
}

bool CoreNetwork::forceDisconnect(int msecs)
{
    if (!_socket || _socket->state() == QAbstractSocket::UnconnectedState) {
        // Socket already disconnected.
        return true;
    }
    // Request a socket-level disconnect if not already happened
    _socket->disconnectFromHost();
    if (_socket->state() != QAbstractSocket::UnconnectedState) {
        return _socket->waitForDisconnected(msecs);
    }
    return true;
}

QString CoreNetwork::channelDecode(const QString& bufferName, const QByteArray& string) const
{
    if (!bufferName.isEmpty()) {
        IrcChannel* channel = ircChannel(bufferName);
        if (channel)
            return channel->decodeString(string);
    }
    return decodeString(string);
}

QString CoreNetwork::userDecode(const QString& userNick, const QByteArray& string) const
{
    IrcUser* user = ircUser(userNick);
    if (user)
        return user->decodeString(string);
    return decodeString(string);
}

QByteArray CoreNetwork::channelEncode(const QString& bufferName, const QString& string) const
{
    if (!bufferName.isEmpty()) {
        IrcChannel* channel = ircChannel(bufferName);
        if (channel)
            return channel->encodeString(string);
    }
    return encodeString(string);
}

QByteArray CoreNetwork::userEncode(const QString& userNick, const QString& string) const
{
    IrcUser* user = ircUser(userNick);
    if (user)
        return user->encodeString(string);
    return encodeString(string);
}

void CoreNetwork::connectToIrc(bool reconnecting)
{
    if (_shuttingDown) {
        return;
    }

    ensureSocket();

    if (Core::instance()->identServer()) {
        _socketId = Core::instance()->identServer()->addWaitingSocket();
    }

    if (_metricsServer) {
        _metricsServer->addNetwork(userId());
    }

    if (!reconnecting && useAutoReconnect() && _autoReconnectCount == 0) {
        _autoReconnectTimer.setInterval(autoReconnectInterval() * 1000);
        if (unlimitedReconnectRetries())
            _autoReconnectCount = -1;
        else
            _autoReconnectCount = autoReconnectRetries();
    }
    if (serverList().isEmpty()) {
        qWarning() << "Server list empty, ignoring connect request!";
        return;
    }
    CoreIdentity* identity = identityPtr();
    if (!identity) {
        qWarning() << "Invalid identity configures, ignoring connect request!";
        return;
    }

    // cleaning up old quit reason
    _quitReason.clear();

    // Reset capability negotiation tracking, also handling server changes during reconnect
    _capsQueuedIndividual.clear();
    _capsQueuedBundled.clear();
    clearCaps();
    _capNegotiationActive = false;
    _capInitialNegotiationEnded = false;
    _capRequestPending = false;
    _capRequestSent.clear();
    _capRequestTimer.stop();
    _historyBatches.clear();
    _avatarRequested.clear();
    _metadataSubPending = false;
    _metadataSubscribed = false;
    _ownAvatarSent = false;
    _saslMechanism.clear();
    _saslScramFailed = false;

    // An STS upgrade reconnects to the same server, just with TLS
    const bool stsUpgrade = _stsUpgradePort != 0;
    _stsPort = 0;

    // use a random server?
    if (stsUpgrade) {
        // keep _lastUsedServerIndex
    }
    else if (useRandomServer()) {
        _lastUsedServerIndex = QRandomGenerator::global()->bounded(serverList().size());
    }
    else if (_previousConnectionAttemptFailed) {
        // cycle to next server if previous connection attempt failed
        _previousConnectionAttemptFailed = false;
        showMessage(NetworkInternalMessage(
            Message::Server,
            BufferInfo::StatusBuffer,
            "",
            tr("Connection failed. Cycling to next server...")
        ));
        if (++_lastUsedServerIndex >= serverList().size()) {
            _lastUsedServerIndex = 0;
        }
    }
    else {
        // Start out with the top server in the list
        _lastUsedServerIndex = 0;
    }

    if (stsUpgrade) {
        _stsPort = _stsUpgradePort;
        _stsUpgradePort = 0;
    }
    else if (!configuredServer().useSsl) {
        _stsPort = stsPolicyPort(configuredServer().host);
        if (_stsPort) {
            showMessage(NetworkInternalMessage(
                Message::Server,
                BufferInfo::StatusBuffer,
                "",
                tr("Using TLS on port %1: this server requires secure connections (STS policy).").arg(_stsPort)
            ));
        }
    }

    Server server = usedServer();
    displayStatusMsg(tr("Connecting to %1:%2...").arg(server.host).arg(server.port));
    showMessage(NetworkInternalMessage(
        Message::Server,
        BufferInfo::StatusBuffer,
        "",
        tr("Connecting to %1:%2...").arg(server.host).arg(server.port)
    ));

    if (server.useProxy && UpstreamPolicy::restricted(userId())) {
        // A proxy would hide the user's own address from the IRC server (and bans wouldn't follow them)
        failConnection(tr("This core doesn't allow proxies for IRC connections. Turn off the proxy in this network's server settings."));
        return;
    }

    if (server.useProxy) {
        QNetworkProxy proxy((QNetworkProxy::ProxyType) server.proxyType, server.proxyHost, server.proxyPort, server.proxyUser, server.proxyPass);
        _socket->setProxy(proxy);
    }
    else {
        _socket->setProxy(QNetworkProxy::NoProxy);
    }

    enablePingTimeout();

    // Reset tracking for valid timestamps in PONG replies
    setPongTimestampValid(false);

    // Qt caches DNS entries for a minute, resulting in round-robin (e.g. for chat.freenode.net) not working if several users
    // connect at a similar time. QHostInfo::fromName(), however, always performs a fresh lookup, overwriting the cache entry.
    if (!server.useProxy) {
        // Avoid hostname lookups when a proxy is specified. The lookups won't use the proxy and may therefore leak the DNS
        // hostname of the server. Qt's DNS cache also isn't used by the proxy so we don't need to refresh the entry.
        QHostInfo::fromName(server.host);
    }
    if (server.useSsl) {
        CoreIdentity* identity = identityPtr();
        if (identity) {
            _socket->setLocalCertificate(identity->sslCert());
            _socket->setPrivateKey(identity->sslKey());
        }
    }
    if (!server.useProxy && UpstreamPolicy::restricted(userId())) {
        // Per-user source address / IPv6 only: resolve the server ourselves to pick the address
        const int attempt = ++_upstreamLookupAttempt;
        QHostInfo::lookupHost(server.host, this, [this, attempt, server](const QHostInfo& info) {
            if (attempt == _upstreamLookupAttempt)
                connectResolved(server, info);
        });
        return;
    }
    if (server.useSsl)
        _socket->connectToHostEncrypted(server.host, server.port);
    else
        _socket->connectToHost(server.host, server.port);
}

void CoreNetwork::connectResolved(const Server& server, const QHostInfo& info)
{
    if (_shuttingDown || !_socket || _socket->state() != QAbstractSocket::UnconnectedState)
        return;
    if (info.error() != QHostInfo::NoError) {
        failConnection(tr("Can't resolve %1: %2").arg(server.host, info.errorString()));
        return;
    }
    const bool v6Only = UpstreamPolicy::ipv6Only(userId());
    QHostAddress remote;
    for (const QHostAddress& address : info.addresses()) {
        if (address.protocol() == QAbstractSocket::IPv6Protocol) {
            remote = address;
            break;
        }
        if (!v6Only && remote.isNull() && address.protocol() == QAbstractSocket::IPv4Protocol)
            remote = address;
    }
    if (remote.isNull()) {
        failConnection(v6Only ? tr("%1 has no IPv6 address, and this core only allows IPv6 connections to IRC servers.").arg(server.host)
                              : tr("Can't resolve %1").arg(server.host));
        return;
    }

    QHostAddress local;
    QString error;
    if (!UpstreamPolicy::sourceAddress(userId(), remote.protocol(), &local, &error)) {
        failConnection(error);
        return;
    }
    if (!local.isNull() && !_socket->bind(local, 0)) {
        failConnection(tr("Can't use this user's address %1: %2. The core's host needs a local route for the range, see the wiki.")
                           .arg(local.toString(), _socket->errorString()));
        return;
    }

    // Connect to the resolved address, but check the TLS certificate against the server's name
    if (server.useSsl)
        _socket->connectToHostEncrypted(remote.toString(), server.port, server.host);
    else
        _socket->connectToHost(remote, server.port);
}

void CoreNetwork::failConnection(const QString& reason)
{
    _previousConnectionAttemptFailed = true;
    qWarning() << qPrintable(tr("Could not connect to %1 (%2)").arg(networkName(), reason));
    showMessage(NetworkInternalMessage(Message::Error, BufferInfo::StatusBuffer, "", tr("Connection failure: %1").arg(reason)));
    emitConnectionError(reason);
    onSocketDisconnected();
}

void CoreNetwork::disconnectFromIrc(bool requested, const QString& reason, bool withReconnect)
{
    // Disconnecting from the network, should expect a socket close or error
    _disconnectExpected = true;
    ++_upstreamLookupAttempt;  // drop a pending server lookup (per-user source address)
    _quitRequested = requested;  // see socketDisconnected();
    if (!withReconnect) {
        _autoReconnectTimer.stop();
        _autoReconnectCount = 0;  // prohibiting auto reconnect
    }
    disablePingTimeout();
    _msgQueue.clear();
    _bulkQueue.clear();
    if (_metricsServer) {
        _metricsServer->messageQueue(userId(), 0);
    }

    IrcUser* me_ = me();
    if (me_) {
        QString awayMsg;
        if (me_->isAway())
            awayMsg = me_->awayMessage();
        Core::setAwayMessage(userId(), networkId(), awayMsg);
    }

    if (reason.isEmpty() && identityPtr())
        _quitReason = identityPtr()->quitReason();
    else
        _quitReason = reason;

    showMessage(NetworkInternalMessage(
        Message::Server,
        BufferInfo::StatusBuffer,
        "",
        tr("Disconnecting. (%1)").arg((!requested && !withReconnect) ? tr("Core Shutdown") : _quitReason)
    ));

    if (_shuttingDown) {
        // During full core shutdown, don't touch the live TLS transport at all. Qt 6's OpenSSL
        // backend can still have queued connection work on a socket that is otherwise fully in use,
        // and even disconnectFromHost() can leave it in the crashy timeout path we've been hitting.
        _skipForceDisconnect = true;
        abandonSocket();
        onSocketDisconnected();
        return;
    }

    if (socketState() == QAbstractSocket::UnconnectedState) {
        onSocketDisconnected();
    }
    else {
        if (socketState() == QAbstractSocket::ConnectedState) {
            userInputHandler()->issueQuit(_quitReason, false);
        }
        else {
            _socket->close();
        }
        if (socketState() != QAbstractSocket::UnconnectedState) {
            // Wait for up to 10 seconds for the socket to close cleanly, then it will be forcefully aborted
            _socketCloseTimer.start(10000);
        }
    }
}

void CoreNetwork::onSocketCloseTimeout()
{
    qWarning() << QString{"Timed out quitting network %1 (network ID: %2, user ID: %3)"}
        .arg(networkName())
        .arg(networkId().toInt())
        .arg(userId().toInt());

    if (_shuttingDown || (_socket && _socket->mode() != QSslSocket::UnencryptedMode)) {
        // Qt 6's TLS backend can still have pending connection work queued when a disconnect stalls.
        // Avoid aborting or destroying the SSL socket in that state; mark the network down locally
        // and recreate the socket if a reconnect is later needed.
        _skipForceDisconnect = true;
        abandonSocket();
        onSocketDisconnected();
        return;
    }

    _socket->abort();
}

void CoreNetwork::shutdown()
{
    _shuttingDown = true;
    disconnectFromIrc(false, {}, false);
}

void CoreNetwork::userInput(const BufferInfo& buf, QString msg)
{
    userInputHandler()->handleUserInput(buf, msg);
}

void CoreNetwork::putRawLine(const QByteArray& s, bool prepend)
{
    if (_tokenBucket > 0 || (_skipMessageRates && _msgQueue.isEmpty())) {
        // If there's tokens remaining, ...
        // Or rate limits don't apply AND no messages are in queue (to prevent out-of-order), ...
        // Send the message now.
        writeToSocket(s);
    }
    else {
        // Otherwise, queue the message for later
        if (prepend) {
            // Jump to the start, skipping other messages
            _msgQueue.prepend(s);
        }
        else {
            // Add to back, waiting in order
            _msgQueue.append(s);
        }
        if (_metricsServer) {
            _metricsServer->messageQueue(userId(), _msgQueue.size());
        }
    }
}

void CoreNetwork::putBulkLine(const QByteArray& s)
{
    // Background requests (MODE after joining, WHO rounds, avatar and history lookups) only use a
    // spare token: there's always one left for what the user sends, which never waits behind them
    if (_msgQueue.isEmpty() && _bulkQueue.isEmpty() && bulkTokenAvailable()) {
        writeToSocket(s);
        return;
    }
    _bulkQueue.append(s);
    if (_skipMessageRates && !_tokenBucketTimer.isActive())
        _tokenBucketTimer.start(100);
}

bool CoreNetwork::bulkTokenAvailable() const
{
    // Keep one token for the user, unless the burst is a single message (then nothing would go)
    return _skipMessageRates || _tokenBucket > (_burstSize > 1 ? 1 : 0);
}

void CoreNetwork::putCmd(const QString& cmd, const QList<QByteArray>& params, const QByteArray& prefix, const QHash<IrcTagKey, QString>& tags, bool prepend)
{
    putRawLine(IrcEncoder::writeMessage(tags, prefix, cmd, params), prepend);
}

void CoreNetwork::putCmd(const QString& cmd, const QList<QList<QByteArray>>& params, const QByteArray& prefix, const QHash<IrcTagKey, QString>& tags, bool prependAll)
{
    QListIterator<QList<QByteArray>> i(params);
    while (i.hasNext()) {
        QList<QByteArray> msg = i.next();
        putCmd(cmd, msg, prefix, tags, prependAll);
    }
}

void CoreNetwork::setChannelJoined(const QString& channel)
{
    queueAutoWhoOneshot(channel);  // check this new channel first

    Core::setChannelPersistent(userId(), networkId(), channel, true);
    Core::setPersistentChannelKey(userId(), networkId(), channel, _channelKeys[channel.toLower()]);
}

void CoreNetwork::setChannelParted(const QString& channel)
{
    removeChannelKey(channel);
    _autoWhoQueue.removeAll(channel.toLower());
    _autoWhoPending.remove(channel.toLower());

    Core::setChannelPersistent(userId(), networkId(), channel, false);
}

void CoreNetwork::addChannelKey(const QString& channel, const QString& key)
{
    if (key.isEmpty()) {
        removeChannelKey(channel);
    }
    else {
        _channelKeys[channel.toLower()] = key;
    }
}

void CoreNetwork::removeChannelKey(const QString& channel)
{
    _channelKeys.remove(channel.toLower());
}

#ifdef HAVE_QCA2
Cipher* CoreNetwork::cipher(const QString& target)
{
    if (target.isEmpty())
        return nullptr;

    if (!Cipher::neededFeaturesAvailable())
        return nullptr;

    auto* channel = qobject_cast<CoreIrcChannel*>(ircChannel(target));
    if (channel) {
        return channel->cipher();
    }
    auto* user = qobject_cast<CoreIrcUser*>(ircUser(target));
    if (user) {
        return user->cipher();
    }
    else if (!isChannelName(target)) {
        return qobject_cast<CoreIrcUser*>(newIrcUser(target))->cipher();
    }
    return nullptr;
}

QByteArray CoreNetwork::cipherKey(const QString& target) const
{
    auto* c = qobject_cast<CoreIrcChannel*>(ircChannel(target));
    if (c)
        return c->cipher()->key();

    auto* u = qobject_cast<CoreIrcUser*>(ircUser(target));
    if (u)
        return u->cipher()->key();

    return QByteArray();
}

void CoreNetwork::setCipherKey(const QString& target, const QByteArray& key)
{
    auto* c = qobject_cast<CoreIrcChannel*>(ircChannel(target));
    if (c) {
        c->setEncrypted(c->cipher()->setKey(key));
        coreSession()->setBufferCipher(networkId(), target, key);
        return;
    }

    auto* u = qobject_cast<CoreIrcUser*>(ircUser(target));
    if (!u && !isChannelName(target))
        u = qobject_cast<CoreIrcUser*>(newIrcUser(target));

    if (u) {
        u->setEncrypted(u->cipher()->setKey(key));
        coreSession()->setBufferCipher(networkId(), target, key);
        return;
    }
}

bool CoreNetwork::cipherUsesCBC(const QString& target)
{
    auto* c = qobject_cast<CoreIrcChannel*>(ircChannel(target));
    if (c)
        return c->cipher()->usesCBC();
    auto* u = qobject_cast<CoreIrcUser*>(ircUser(target));
    if (u)
        return u->cipher()->usesCBC();

    return false;
}
#endif /* HAVE_QCA2 */

bool CoreNetwork::setAutoWhoDone(const QString& name)
{
    QString chanOrNick = name.toLower();
    if (_autoWhoPending.value(chanOrNick, 0) <= 0)
        return false;
    if (--_autoWhoPending[chanOrNick] <= 0)
        _autoWhoPending.remove(chanOrNick);
    return true;
}

void CoreNetwork::setMyNick(const QString& mynick)
{
    Network::setMyNick(mynick);
    if (connectionState() == Network::Initializing)
        networkInitialized();
}

void CoreNetwork::onSocketHasData()
{
    while (_socket && _socket->canReadLine()) {
        QByteArray s = _socket->readLine();
        if (_metricsServer) {
            _metricsServer->receiveDataNetwork(userId(), s.size());
        }
        if (s.endsWith("\r\n"))
            s.chop(2);
        else if (s.endsWith("\n"))
            s.chop(1);
        NetworkDataEvent* event = new NetworkDataEvent(EventManager::NetworkIncoming, this, s);
        event->setTimestamp(QDateTime::currentDateTimeUtc());
        emit newEvent(event);
    }
}

void CoreNetwork::onSocketError(QAbstractSocket::SocketError error)
{
    // Ignore socket closed errors if expected
    if (_disconnectExpected && error == QAbstractSocket::RemoteHostClosedError) {
        return;
    }

    _previousConnectionAttemptFailed = true;
    qWarning() << qPrintable(tr("Could not connect to %1 (%2)").arg(networkName(), _socket->errorString()));
    emit connectionError(_socket->errorString());
    showMessage(NetworkInternalMessage(
        Message::Error,
        BufferInfo::StatusBuffer,
        "",
        tr("Connection failure: %1").arg(_socket->errorString())
    ));
    emitConnectionError(_socket->errorString());
    if (_socket->state() < QAbstractSocket::ConnectedState) {
        onSocketDisconnected();
    }
}

void CoreNetwork::onSocketInitialized()
{
    CoreIdentity* identity = identityPtr();
    if (!identity) {
        qCritical() << "Identity invalid!";
        disconnectFromIrc();
        return;
    }

    Server server = usedServer();
    cacheSocketEndpoint();

    // Non-SSL connections enter here only once, always emit socketInitialized(...) in these cases
    // SSL connections call socketInitialized() twice, only emit socketInitialized(...) on the first (not yet encrypted) run
    if (!server.useSsl || !_socket->isEncrypted()) {
        emit socketInitialized(identity, localAddress(), localPort(), peerAddress(), peerPort(), _socketId);
    }

    if (server.useSsl && !_socket->isEncrypted()) {
        // We'll finish setup once we're encrypted, and called again
        return;
    }

    _socket->setSocketOption(QAbstractSocket::KeepAliveOption, true);

    // Update the TokenBucket, force-enabling unlimited message rates for initial registration and
    // capability negotiation.  networkInitialized() will call updateRateLimiting() without the
    // force flag to apply user preferences.  When making changes, ensure that this still happens!
    // As Quassel waits for CAP ACK/NAK and AUTHENTICATE replies, this shouldn't ever fill the IRC
    // server receive queue and cause a kill.  "Shouldn't" being the operative word; the real world
    // is a scary place.
    updateRateLimiting(true);
    // Fill up the token bucket as we're connecting from scratch
    resetTokenBucket();

    // Request capabilities as per IRCv3.2 specifications
    // Older servers should ignore this; newer servers won't downgrade to RFC1459
    showMessage(NetworkInternalMessage(
        Message::Server,
        BufferInfo::StatusBuffer,
        "",
        tr("Requesting capability list...")
    ));
    putRawLine(serverEncode(QString("CAP LS 302")));

    if (!server.password.isEmpty()) {
        putRawLine(serverEncode(QString("PASS %1").arg(server.password)));
    }
    QString nick;
    if (identity->nicks().isEmpty()) {
        nick = "quassel";
        qWarning() << "CoreNetwork::socketInitialized(): no nicks supplied for identity Id" << identity->id();
    }
    else {
        nick = identity->nicks()[0];
    }
    putRawLine(serverEncode(QString("NICK %1").arg(nick)));
    // Only allow strict-compliant idents when strict mode is enabled
    putRawLine(serverEncode(QString("USER %1 8 * :%2").arg(coreSession()->strictCompliantIdent(identity), identity->realName())));
}

void CoreNetwork::onSocketDisconnected()
{
    disablePingTimeout();
    _msgQueue.clear();
    _bulkQueue.clear();
    if (_metricsServer) {
        _metricsServer->messageQueue(userId(), 0);
    }

    _autoWhoCycleTimer.stop();
    _autoWhoTimer.stop();
    _autoWhoQueue.clear();
    _autoWhoPending.clear();

    _socketCloseTimer.stop();

    _tokenBucketTimer.stop();

    IrcUser* me_ = me();
    if (me_) {
        for (const QString& channel : me_->channels()) {
            showMessage(NetworkInternalMessage(
                Message::Quit,
                BufferInfo::ChannelBuffer,
                channel,
                _quitReason, me_->hostmask()
            ));
        }
    }

    setConnected(false);
    emit disconnected(networkId());
    emit socketDisconnected(identityPtr(), localAddress(), localPort(), peerAddress(), peerPort(), _socketId);
    // Reset disconnect expectations
    _disconnectExpected = false;
    if (_quitRequested || _shuttingDown) {
        setConnectionState(Network::Disconnected);
        // Only a requested disconnect is remembered. A core shutdown must keep
        // the network marked as connected, so it reconnects on the next start.
        if (_quitRequested)
            Core::setNetworkConnected(userId(), networkId(), false);
        _quitRequested = false;
    }
    else if (_stsUpgradePort) {
        // Reconnect right away with TLS, even if auto-reconnect is off
        setConnectionState(Network::Reconnecting);
        QTimer::singleShot(0, this, [this]() { connectToIrc(true); });
    }
    else if (_autoReconnectCount != 0) {
        setConnectionState(Network::Reconnecting);
        if (_autoReconnectCount == -1 || _autoReconnectCount == autoReconnectRetries())
            // First try is immediate, but not from in here: this can run inside the socket's own error
            // handling (a failed TLS handshake), and reconnecting the same QSslSocket there crashes Qt.
            QTimer::singleShot(0, this, &CoreNetwork::doAutoReconnect);
        else
            _autoReconnectTimer.start();
    }

    if (_metricsServer) {
        _metricsServer->removeNetwork(userId());
    }
}

void CoreNetwork::onSocketStateChanged(QAbstractSocket::SocketState socketState)
{
    Network::ConnectionState state;
    switch (socketState) {
    case QAbstractSocket::UnconnectedState:
        state = Network::Disconnected;
        onSocketDisconnected();
        break;
    case QAbstractSocket::HostLookupState:
    case QAbstractSocket::ConnectingState:
        state = Network::Connecting;
        break;
    case QAbstractSocket::ConnectedState:
        state = Network::Initializing;
        break;
    case QAbstractSocket::ClosingState:
        state = Network::Disconnecting;
        break;
    default:
        state = Network::Disconnected;
    }
    setConnectionState(state);
}

void CoreNetwork::networkInitialized()
{
    setConnectionState(Network::Initialized);
    setConnected(true);
    _disconnectExpected = false;
    _quitRequested = false;

    // Update the TokenBucket with specified rate-limiting settings, removing the force-unlimited
    // flag used for initial registration and capability negotiation.
    updateRateLimiting();

    if (useAutoReconnect()) {
        // reset counter
        _autoReconnectCount = unlimitedReconnectRetries() ? -1 : autoReconnectRetries();
    }

    // restore away state
    QString awayMsg = Core::awayMessage(userId(), networkId());
    if (!awayMsg.isEmpty()) {
        // Don't re-apply any timestamp formatting in order to preserve escaped percent signs, e.g.
        // '%%%%%%%%' -> '%%%%'  If processed again, it'd result in '%%'.
        userInputHandler()->handleAway(BufferInfo(), awayMsg, true);
    }

    sendPerform();
    syncMonitorList();

    _sendPings = true;

    if (networkConfig()->autoWhoEnabled()) {
        _autoWhoCycleTimer.start();
        _autoWhoTimer.start();
        startAutoWhoCycle();  // FIXME wait for autojoin to be completed
    }

    Core::bufferInfo(userId(), networkId(), BufferInfo::StatusBuffer);  // create status buffer
    Core::setNetworkConnected(userId(), networkId(), true);
}

void CoreNetwork::sendPerform()
{
    BufferInfo statusBuf = BufferInfo::fakeStatusBuffer(networkId());

    // do auto identify
    if (useAutoIdentify() && !autoIdentifyService().isEmpty() && !autoIdentifyPassword().isEmpty()) {
        userInputHandler()->handleMsg(statusBuf, QString("%1 IDENTIFY %2").arg(autoIdentifyService(), autoIdentifyPassword()));
    }

    // restore old user modes if server default mode is set.
    IrcUser* me_ = me();
    if (me_) {
        if (!me_->userModes().isEmpty()) {
            restoreUserModes();
        }
        else {
            connect(me_, &IrcUser::userModesSet, this, &CoreNetwork::restoreUserModes);
            connect(me_, &IrcUser::userModesAdded, this, &CoreNetwork::restoreUserModes);
        }
    }

    // send perform list
    for (const QString& line : perform()) {
        if (!line.isEmpty())
            userInput(statusBuf, line);
    }

    // rejoin channels we've been in
    if (rejoinChannels()) {
        QStringList channels, keys;
        for (const QString& chan : coreSession()->persistentChannels(networkId()).keys()) {
            QString key = channelKey(chan);
            if (!key.isEmpty()) {
                channels.prepend(chan);
                keys.prepend(key);
            }
            else {
                channels.append(chan);
            }
        }
        QString joinString = QString("%1 %2").arg(channels.join(",")).arg(keys.join(",")).trimmed();
        if (!joinString.isEmpty())
            userInputHandler()->handleJoin(statusBuf, joinString);
    }
}

void CoreNetwork::restoreUserModes()
{
    IrcUser* me_ = me();
    Q_ASSERT(me_);

    disconnect(me_, &IrcUser::userModesSet, this, &CoreNetwork::restoreUserModes);
    disconnect(me_, &IrcUser::userModesAdded, this, &CoreNetwork::restoreUserModes);

    QString modesDelta = Core::userModes(userId(), networkId());
    QString currentModes = me_->userModes();

    QString addModes, removeModes;
    if (modesDelta.contains('-')) {
        addModes = modesDelta.section('-', 0, 0);
        removeModes = modesDelta.section('-', 1);
    }
    else {
        addModes = modesDelta;
    }

    addModes = dropModes(addModes, currentModes);
    if (currentModes.isEmpty())
        removeModes = QString();
    else
        removeModes = keepModes(removeModes, currentModes);

    if (addModes.isEmpty() && removeModes.isEmpty())
        return;

    if (!addModes.isEmpty())
        addModes = '+' + addModes;
    if (!removeModes.isEmpty())
        removeModes = '-' + removeModes;

    // don't use InputHandler::handleMode() as it keeps track of our persistent mode changes
    putRawLine(serverEncode(QString("MODE %1 %2%3").arg(me_->nick()).arg(addModes).arg(removeModes)));
}

void CoreNetwork::updateIssuedModes(const QString& requestedModes)
{
    QString addModes;
    QString removeModes;
    bool addMode = true;

    for (auto requestedMode : requestedModes) {
        if (requestedMode == '+') {
            addMode = true;
            continue;
        }
        if (requestedMode == '-') {
            addMode = false;
            continue;
        }
        if (addMode) {
            addModes += requestedMode;
        }
        else {
            removeModes += requestedMode;
        }
    }

    QString addModesOld = _requestedUserModes.section('-', 0, 0);
    QString removeModesOld = _requestedUserModes.section('-', 1);

    addModes = dropModes(addModes, addModesOld);        // deduplicate
    addModesOld = dropModes(addModesOld, removeModes);  // update
    addModes += addModesOld;

    removeModes = dropModes(removeModes, removeModesOld);  // deduplicate
    removeModesOld = dropModes(removeModesOld, addModes);  // update
    removeModes += removeModesOld;

    _requestedUserModes = QString("%1-%2").arg(addModes).arg(removeModes);
}

void CoreNetwork::updatePersistentModes(QString addModes, QString removeModes)
{
    QString persistentUserModes = Core::userModes(userId(), networkId());

    QString requestedAdd = _requestedUserModes.section('-', 0, 0);
    QString requestedRemove = _requestedUserModes.section('-', 1);

    QString persistentAdd, persistentRemove;
    if (persistentUserModes.contains('-')) {
        persistentAdd = persistentUserModes.section('-', 0, 0);
        persistentRemove = persistentUserModes.section('-', 1);
    }
    else {
        persistentAdd = persistentUserModes;
    }

    // remove modes we didn't issue
    if (requestedAdd.isEmpty())
        addModes = QString();
    else
        addModes = keepModes(addModes, requestedAdd);

    if (requestedRemove.isEmpty())
        removeModes = QString();
    else
        removeModes = keepModes(removeModes, requestedRemove);

    // deduplicate
    persistentAdd = dropModes(persistentAdd, addModes);
    persistentRemove = dropModes(persistentRemove, removeModes);

    // update
    persistentAdd = dropModes(persistentAdd, removeModes);
    persistentRemove = dropModes(persistentRemove, addModes);

    // update issued mode list
    requestedAdd = dropModes(requestedAdd, addModes);
    requestedRemove = dropModes(requestedRemove, removeModes);
    _requestedUserModes = QString("%1-%2").arg(requestedAdd).arg(requestedRemove);

    persistentAdd += addModes;
    persistentRemove += removeModes;
    Core::setUserModes(userId(), networkId(), QString("%1-%2").arg(persistentAdd).arg(persistentRemove));
}

void CoreNetwork::resetPersistentModes()
{
    _requestedUserModes = QString('-');
    Core::setUserModes(userId(), networkId(), QString());
}

void CoreNetwork::setUseAutoReconnect(bool use)
{
    Network::setUseAutoReconnect(use);
    if (!use)
        _autoReconnectTimer.stop();
}

void CoreNetwork::setAutoReconnectInterval(quint32 interval)
{
    Network::setAutoReconnectInterval(interval);
    _autoReconnectTimer.setInterval(interval * 1000);
}

void CoreNetwork::setAutoReconnectRetries(quint16 retries)
{
    Network::setAutoReconnectRetries(retries);
    if (_autoReconnectCount != 0) {
        if (unlimitedReconnectRetries())
            _autoReconnectCount = -1;
        else
            _autoReconnectCount = autoReconnectRetries();
    }
}

void CoreNetwork::doAutoReconnect()
{
    if (connectionState() != Network::Disconnected && connectionState() != Network::Reconnecting) {
        qWarning() << "CoreNetwork::doAutoReconnect(): Cannot reconnect while not being disconnected!";
        return;
    }
    if (_autoReconnectCount > 0 || _autoReconnectCount == -1)
        _autoReconnectCount--;  // -2 means we delay the next reconnect
    connectToIrc(true);
}

void CoreNetwork::sendPing()
{
    qint64 now = QDateTime::currentDateTime().toMSecsSinceEpoch();
    if (_pingCount != 0 && _socket) {
        qDebug() << "UserId:" << userId() << "Network:" << networkName() << "missed" << _pingCount << "pings."
                 << "BA:" << _socket->bytesAvailable() << "BTW:" << _socket->bytesToWrite();
    }
    if ((int) _pingCount >= networkConfig()->maxPingCount() && (now - _lastPingTime) <= (_pingTimer.interval() + (1 * 1000))) {
        // In transitioning to 64-bit time, the interval no longer needs converted down to seconds.
        // However, to reduce the risk of breaking things by changing past behavior, we still allow
        // up to 1 second missed instead of enforcing a stricter 1 millisecond allowance.
        //
        // the second check compares the actual elapsed time since the last ping and the pingTimer interval
        // if the interval is shorter then the actual elapsed time it means that this thread was somehow blocked
        // and unable to even handle a ping answer. So we ignore those misses.
        disconnectFromIrc(false,
                          QString("No Ping reply in %1 seconds.").arg(_pingCount * _pingTimer.interval() / 1000),
                          true /* withReconnect */);
    }
    else {
        _lastPingTime = now;
        _pingCount++;
        // Don't send pings until the network is initialized
        if (_sendPings) {
            // Mark as waiting for a reply
            _pongReplyPending = true;
            // Send default timestamp ping
            userInputHandler()->handlePing(BufferInfo(), QString());
        }
    }
}

void CoreNetwork::enablePingTimeout(bool enable)
{
    if (!enable)
        disablePingTimeout();
    else {
        resetPingTimeout();
        resetPongReplyPending();
        if (networkConfig()->pingTimeoutEnabled())
            _pingTimer.start();
    }
}

void CoreNetwork::disablePingTimeout()
{
    _pingTimer.stop();
    _sendPings = false;
    resetPingTimeout();
    resetPongReplyPending();
}

void CoreNetwork::setPingInterval(int interval)
{
    _pingTimer.setInterval(interval * 1000);
}

void CoreNetwork::setPongTimestampValid(bool validTimestamp)
{
    _pongTimestampValid = validTimestamp;
}

/******** Custom Rate Limiting ********/

void CoreNetwork::updateRateLimiting(bool forceUnlimited)
{
    // Verify and apply custom rate limiting options, always resetting the delay and burst size
    // (safe-guarding against accidentally starting the timer), but don't reset the token bucket as
    // this may be called while connected to a server.

    if (useCustomMessageRate() || forceUnlimited) {
        // Custom message rates enabled, or chosen by means of forcing unlimited.  Let's go for it!

        _messageDelay = messageRateDelay();

        _burstSize = messageRateBurstSize();
        if (_burstSize < 1) {
            qWarning() << "Invalid messageRateBurstSize data, cannot have zero message burst size!" << _burstSize;
            // Can't go slower than one message at a time
            _burstSize = 1;
        }

        if (_tokenBucket > _burstSize) {
            // Don't let the token bucket exceed the maximum
            _tokenBucket = _burstSize;
            // To fill up the token bucket, use resetRateLimiting().  Don't do that here, otherwise
            // changing the rate-limit settings while connected to a server will incorrectly reset
            // the token bucket.
        }

        // Toggle the timer according to whether or not rate limiting is enabled
        // If we're here, either useCustomMessageRate or forceUnlimited is true.  Thus, the logic is
        // _skipMessageRates = ((useCustomMessageRate && unlimitedMessageRate) || forceUnlimited)
        // Override user preferences if called with force unlimited, only used during connect.
        _skipMessageRates = (unlimitedMessageRate() || forceUnlimited);
        if (_skipMessageRates) {
            // If the message queue already contains messages, they need sent before disabling the
            // timer.  Set the timer to a rapid pace and let it disable itself.
            if (!_msgQueue.isEmpty() || !_bulkQueue.isEmpty()) {
                qDebug() << "Outgoing message queue contains messages while disabling rate "
                            "limiting.  Sending remaining queued messages...";
                // Promptly run the timer again to clear the messages.  Rate limiting is disabled,
                // so nothing should cause this to block.. in theory.  However, don't directly call
                // fillBucketAndProcessQueue() in order to keep it on a separate thread.
                //
                // TODO If testing shows this isn't needed, it can be simplified to a direct call.
                // Hesitant to change it without a wide variety of situations to verify behavior.
                _tokenBucketTimer.start(100);
            }
            else {
                // No rate limiting, disable the timer
                _tokenBucketTimer.stop();
            }
        }
        else {
            // Rate limiting enabled, enable the timer
            _tokenBucketTimer.start(_messageDelay);
        }
    }
    else {
        // Custom message rates disabled.  Go for the default.

        _skipMessageRates = false;  // Enable rate-limiting by default
        _messageDelay = 2200;       // This seems to be a safe value (2.2 seconds delay)
        _burstSize = 5;             // 5 messages at once
        if (_tokenBucket > _burstSize) {
            // TokenBucket to avoid sending too much at once.  Don't let the token bucket exceed the
            // maximum.
            _tokenBucket = _burstSize;
            // To fill up the token bucket, use resetRateLimiting().  Don't do that here, otherwise
            // changing the rate-limit settings while connected to a server will incorrectly reset
            // the token bucket.
        }
        // Rate limiting enabled, enable the timer
        _tokenBucketTimer.start(_messageDelay);
    }
}

void CoreNetwork::resetTokenBucket()
{
    // Fill up the token bucket to the maximum
    _tokenBucket = _burstSize;
}

/******** IRCv3 Capability Negotiation ********/

void CoreNetwork::serverCapAdded(const QString& capability)
{
    // Exclude skipped capabilities
    if (skipCaps().contains(capability)) {
        return;
    }

    // Check if it's a known capability; if so, add it to the list
    // Handle special cases first
    if (capability == IrcCap::SASL) {
        // Only request SASL if it's enabled
        if (useSasl()) {
            queueCap(capability);
        }
    }
    else if (IrcCap::knownCaps.contains(capability)) {
        // Handling for general known capabilities
        queueCap(capability);
    }
}

void CoreNetwork::serverCapAcknowledged(const QString& capability)
{
    // This may be called multiple times in certain situations.

    // Handle core-side configuration
    if (capability == IrcCap::AWAY_NOTIFY) {
        // away-notify enabled: no more periodic WHO cycles, the server notifies us instead. Still
        // finish the queued WHOs: behind a bouncer (CAP NEW) this cap can arrive after we joined
        // our channels, and those WHOs are the only way to learn away state, accounts and bots.
        _autoWhoCycleTimer.stop();
        if (_autoWhoQueue.isEmpty())
            _autoWhoTimer.stop();
    }

    // Metadata cap enabled later (CAP NEW); during registration this waits for ISUPPORT
    if (capability == IrcCap::METADATA || capability == IrcCap::METADATA_2)
        metadataSupportAnnounced();

    // Handle capabilities that require further messages sent to the IRC server
    // If you change this list, ALSO change the list in CoreNetwork::capsRequiringConfiguration
    if (capability == IrcCap::SASL) {
        // If SASL mechanisms specified, limit to what's accepted for authentication
        // if the current identity has a cert set, use SASL EXTERNAL
        // FIXME use event
        if (!identityPtr()->sslCert().isNull()) {
            if (saslMaybeSupports(IrcCap::SaslMech::EXTERNAL)) {
                // EXTERNAL authentication supported, send request
                _saslMechanism = IrcCap::SaslMech::EXTERNAL;
                putRawLine(serverEncode("AUTHENTICATE EXTERNAL"));
            }
            else {
                showMessage(NetworkInternalMessage(
                    Message::Error,
                    BufferInfo::StatusBuffer,
                    "",
                    tr("SASL EXTERNAL authentication not supported")
                ));
                sendNextCap();
            }
        }
        else {
            // Prefer SCRAM-SHA-256 (the password never goes to the server) when the server
            // lists it explicitly; fall back to PLAIN if it fails (see retrySaslWithPlain())
            const QStringList mechs = capValue(IrcCap::SASL).toUpper().split(',', Qt::SkipEmptyParts);
            if (!_saslScramFailed && mechs.contains(IrcCap::SaslMech::SCRAM_SHA_256)) {
                _saslMechanism = IrcCap::SaslMech::SCRAM_SHA_256;
                _scramBuffer.clear();
                _scramNonce.clear();
                _scramClientFirstBare.clear();
                _scramServerSignature.clear();
                putRawLine(serverEncode("AUTHENTICATE SCRAM-SHA-256"));
            }
            else if (saslMaybeSupports(IrcCap::SaslMech::PLAIN)) {
                // PLAIN authentication supported, send request
                _saslMechanism = IrcCap::SaslMech::PLAIN;
                putRawLine(serverEncode("AUTHENTICATE PLAIN"));
            }
            else {
                showMessage(NetworkInternalMessage(
                    Message::Error,
                    BufferInfo::StatusBuffer,
                    "",
                    tr("SASL PLAIN authentication not supported")
                ));
                sendNextCap();
            }
        }
    }
}

void CoreNetwork::serverCapRemoved(const QString& capability)
{
    // This may be called multiple times in certain situations.

    // Handle special cases here
    if (capability == IrcCap::AWAY_NOTIFY) {
        // away-notify disabled, enable autoWho according to configuration
        setAutoWhoEnabled(networkConfig()->autoWhoEnabled());
    }
}

void CoreNetwork::queueCap(const QString& capability)
{
    // IRCv3 specs all use lowercase capability names
    QString _capLowercase = capability.toLower();

    if (capsRequiringConfiguration.contains(_capLowercase)) {
        // The capability requires additional configuration before being acknowledged (e.g. SASL),
        // so we should negotiate it separately from all other capabilities.  Otherwise new
        // capabilities will be requested while still configuring the previous one.
        if (!_capsQueuedIndividual.contains(_capLowercase)) {
            _capsQueuedIndividual.append(_capLowercase);
        }
    }
    else {
        // The capability doesn't need any special configuration, so it should be safe to try
        // bundling together with others.  "Should" being the imperative word, as IRC servers can do
        // anything.
        if (!_capsQueuedBundled.contains(_capLowercase)) {
            _capsQueuedBundled.append(_capLowercase);
        }
    }
}

QString CoreNetwork::takeQueuedCaps()
{
    // Clear the record of the most recently negotiated capability bundle.  Does nothing if the list
    // is empty.
    _capsQueuedLastBundle.clear();

    // First, negotiate all the standalone capabilities that require additional configuration.
    if (!_capsQueuedIndividual.empty()) {
        // We have an individual capability available.  Take the first and pass it back.
        return _capsQueuedIndividual.takeFirst();
    }
    else if (!_capsQueuedBundled.empty()) {
        // We have capabilities available that can be grouped.  Try to fit in as many as within the
        // maximum length.
        // See CoreNetwork::maxCapRequestLength

        // Response must have at least one capability regardless of max length for anything to
        // happen.
        QString capBundle = _capsQueuedBundled.takeFirst();
        QString nextCap("");
        while (!_capsQueuedBundled.empty()) {
            // As long as capabilities remain, get the next...
            nextCap = _capsQueuedBundled.first();
            if ((capBundle.length() + 1 + nextCap.length()) <= maxCapRequestLength) {
                // [capability + 1 for a space + this new capability] fit within length limits
                // Add it to formatted list
                capBundle.append(" " + nextCap);
                // Add it to most recent bundle of requested capabilities (simplifies retry logic)
                _capsQueuedLastBundle.append(nextCap);
                // Then remove it from the queue
                _capsQueuedBundled.removeFirst();
            }
            else {
                // We've reached the length limit for a single capability request, stop adding more
                break;
            }
        }
        // Return this space-separated set of capabilities, removing any extra spaces
        return capBundle.trimmed();
    }
    else {
        // No capabilities left to negotiate, return an empty string.
        return QString();
    }
}

void CoreNetwork::retryCapsIndividually()
{
    // The most recent set of capabilities got denied by the IRC server.  As we don't know what got
    // denied, try each capability individually.
    if (_capsQueuedLastBundle.empty()) {
        // No most recently tried capability set, just return.
        return;
        // Note: there's little point in retrying individually requested caps during negotiation.
        // We know the individual capability was the one that failed, and it's not likely it'll
        // suddenly start working within a few seconds.  'cap-notify' provides a better system for
        // handling capability removal and addition.
    }

    // This should be fairly rare, e.g. services restarting during negotiation, so simplicity wins
    // over efficiency.  If this becomes an issue, implement a binary splicing system instead,
    // keeping track of which halves of the group fail, dividing the set each time.

    // Add most recently tried capability set to individual list, re-requesting them one at a time
    _capsQueuedIndividual.append(_capsQueuedLastBundle);
    // Warn of this issue to explain the slower login.  Servers usually shouldn't trigger this.
    showMessage(NetworkInternalMessage(
        Message::Server,
        BufferInfo::StatusBuffer,
        "",
        tr("Could not negotiate some capabilities, retrying individually (%1)...").arg(_capsQueuedLastBundle.join(", "))
    ));
    // Capabilities are already removed from the capability bundle queue via takeQueuedCaps(), no
    // need to remove them here.
    // Clear the most recently tried set to reduce risk that mistakes elsewhere causes retrying
    // indefinitely.
    _capsQueuedLastBundle.clear();
}

void CoreNetwork::beginCapNegotiation()
{
    // Check if any available capabilities have been disabled
    QStringList capsSkipped;
    if (!skipCaps().isEmpty() && !caps().isEmpty()) {
        // Find the entries that are common to skipCaps() and caps().  This represents any
        // capabilities supported by the server that were skipped.

        // Both skipCaps() and caps() are already lowercase
        // std::set_intersection requires sorted lists, and we can't modify the original lists.
        //
        // skipCaps() should already be sorted.  caps() is intentionally not sorted elsewhere so
        // Quassel can show the capabilities in the order transmitted by the network.
        auto sortedCaps = caps();
        sortedCaps.sort();

        // Find the intersection between skipped caps and server-supplied caps
        std::set_intersection(skipCaps().cbegin(), skipCaps().cend(),
                              sortedCaps.cbegin(), sortedCaps.cend(),
                              std::back_inserter(capsSkipped));
    }

    if (!capsPendingNegotiation()) {
        // No capabilities are queued for request, determine the reason why
        QString capStatusMsg;
        if (caps().empty()) {
            // The server doesn't provide any capabilities, but supports CAP LS
            capStatusMsg = tr("No capabilities available");
        }
        else if (capsEnabled().empty()) {
            // The server supports capabilities (caps() is not empty) but Quassel doesn't support
            // anything offered.  This should be uncommon.
            capStatusMsg =
                    tr("None of the capabilities provided by the server are supported (found: %1)")
                    .arg(caps().join(", "));
        }
        else {
            // Quassel has enabled some capabilities, but there are no further capabilities that can
            // be negotiated.
            // (E.g. the user has manually run "/cap ls 302" after initial negotiation.)
            capStatusMsg =
                    tr("No additional capabilities are supported (found: %1; currently enabled: %2)")
                    .arg(caps().join(", "), capsEnabled().join(", "));
        }
        // Inform the user of the situation
        showMessage(NetworkInternalMessage(
            Message::Server,
            BufferInfo::StatusBuffer,
            "",
            capStatusMsg
        ));

        if (!capsSkipped.isEmpty()) {
            // Mention that some capabilities are skipped
            showMessage(NetworkInternalMessage(
                Message::Server,
                BufferInfo::StatusBuffer,
                "",
                tr("Quassel is configured to ignore some capabilities (skipped: %1)").arg(capsSkipped.join(", "))
            ));
        }

        // End any ongoing capability negotiation, allowing connection to continue
        endCapNegotiation();
        return;
    }

    _capNegotiationActive = true;
    showMessage(NetworkInternalMessage(
        Message::Server,
        BufferInfo::StatusBuffer,
        "",
        tr("Ready to negotiate (found: %1)").arg(caps().join(", "))
    ));

    if (!capsSkipped.isEmpty()) {
        // Mention that some capabilities are skipped
        showMessage(NetworkInternalMessage(
            Message::Server,
            BufferInfo::StatusBuffer,
            "",
            tr("Quassel is configured to ignore some capabilities (skipped: %1)").arg(capsSkipped.join(", "))
        ));
    }

    // Build a list of queued capabilities, starting with individual, then bundled, only adding the
    // comma separator between the two if needed (both individual and bundled caps exist).
    QString queuedCapsDisplay = _capsQueuedIndividual.join(", ")
                                + ((!_capsQueuedIndividual.empty() && !_capsQueuedBundled.empty()) ? ", " : "")
                                + _capsQueuedBundled.join(", ");
    showMessage(NetworkInternalMessage(
        Message::Server,
        BufferInfo::StatusBuffer,
        "",
        tr("Negotiating capabilities (requesting: %1)...").arg(queuedCapsDisplay)
    ));

    sendNextCap();
}

void CoreNetwork::capReplyReceived()
{
    _capRequestPending = false;
    _capRequestTimer.stop();
}

void CoreNetwork::requestNewCaps(const QStringList& capabilities)
{
    // Only the ones we actually queued (known, not skipped, not already enabled)
    QStringList requested;
    for (const QString& cap : capabilities) {
        const QString lower = cap.toLower();
        if ((_capsQueuedIndividual.contains(lower) || _capsQueuedBundled.contains(lower)) && !capEnabled(lower))
            requested << lower;
    }
    if (requested.isEmpty())
        return;
    showMessage(NetworkInternalMessage(Message::Server,
                                       BufferInfo::StatusBuffer,
                                       "",
                                       tr("Requesting newly offered capabilities: %1").arg(requested.join(", "))));
    _capNegotiationActive = true;  // print one summary once the queue is empty
    sendNextCap();
}

void CoreNetwork::sendNextCap()
{
    if (_capRequestPending) {
        // One CAP REQ at a time: the reply to the outstanding one continues from here
        return;
    }
    if (capsPendingNegotiation()) {
        // Request the next set of capabilities and remove them from the list
        _capRequestSent = takeQueuedCaps();
        _capRequestPending = true;
        _capRequestTimer.start();
        // Jump the flood-protection queue: right after connecting it holds minutes of JOIN/WHO lines
        putRawLine(serverEncode(QString("CAP REQ :%1").arg(_capRequestSent)), true);
    }
    else {
        // No pending desired capabilities, capability negotiation finished
        // If SASL requested but not available, print a warning
        if (useSasl() && !capEnabled(IrcCap::SASL))
            showMessage(NetworkInternalMessage(
                Message::Error,
                BufferInfo::StatusBuffer,
                "",
                tr("SASL authentication currently not supported by server")
            ));

        if (_capNegotiationActive) {
            showMessage(NetworkInternalMessage(
                Message::Server,
                BufferInfo::StatusBuffer,
                "",
                tr("Capability negotiation finished (enabled: %1)").arg(capsEnabled().join(", "))
            ));
            _capNegotiationActive = false;
        }

        endCapNegotiation();
    }
}

void CoreNetwork::endCapNegotiation()
{
    // If nick registration is already complete, CAP END is not required
    if (!_capInitialNegotiationEnded) {
        putRawLine(serverEncode(QString("CAP END")));
        _capInitialNegotiationEnded = true;
    }
}

/******** AutoWHO ********/

void CoreNetwork::startAutoWhoCycle()
{
    if (!_autoWhoQueue.isEmpty()) {
        _autoWhoCycleTimer.stop();
        return;
    }
    _autoWhoQueue = channels();
}

void CoreNetwork::queueAutoWhoOneshot(const QString& name)
{
    // Prepend so these new channels/nicks are the first to be checked
    // Don't allow duplicates
    if (!_autoWhoQueue.contains(name.toLower())) {
        _autoWhoQueue.prepend(name.toLower());
    }
    if (capEnabled(IrcCap::AWAY_NOTIFY)) {
        // When away-notify is active, the timer's stopped.  Start a new cycle to who this channel.
        setAutoWhoEnabled(true);
    }
}

void CoreNetwork::setAutoWhoDelay(int delay)
{
    _autoWhoTimer.setInterval(delay * 1000);
}

void CoreNetwork::setAutoWhoInterval(int interval)
{
    _autoWhoCycleTimer.setInterval(interval * 1000);
}

void CoreNetwork::setAutoWhoEnabled(bool enabled)
{
    if (enabled && isConnected() && !_autoWhoTimer.isActive())
        _autoWhoTimer.start();
    else if (!enabled) {
        _autoWhoTimer.stop();
        _autoWhoCycleTimer.stop();
    }
}

void CoreNetwork::sendAutoWho()
{
    // Don't send autowho if there are still some pending
    if (_autoWhoPending.count())
        return;

    while (!_autoWhoQueue.isEmpty()) {
        QString chanOrNick = _autoWhoQueue.takeFirst();
        // Check if it's a known channel or nick
        IrcChannel* ircchan = ircChannel(chanOrNick);
        IrcUser* ircuser = ircUser(chanOrNick);
        if (ircchan) {
            // Apply channel limiting rules
            // If using away-notify, don't impose channel size limits in order to capture away
            // state of everyone.  Auto-who won't run on a timer so network impact is minimal.
            if (networkConfig()->autoWhoNickLimit() > 0 && ircchan->ircUsers().count() >= networkConfig()->autoWhoNickLimit()
                && !capEnabled(IrcCap::AWAY_NOTIFY))
                continue;
            _autoWhoPending[chanOrNick.toLower()]++;
        }
        else if (ircuser) {
            // Checking a nick, add it to the pending list
            _autoWhoPending[ircuser->nick().toLower()]++;
        }
        else {
            // Not a channel or a nick, skip it
            qDebug() << "Skipping who polling of unknown channel or nick" << chanOrNick;
            continue;
        }
        if (supports("WHOX")) {
            // Use WHO extended to poll away users and/or user accounts
            // Explicitly only match on nickname ("n"), don't rely on server defaults
            //
            // WHO <nickname> n%chtsunfra,<unique_number>
            //
            // See http://faerion.sourceforge.net/doc/irc/whox.var
            // And https://github.com/quakenet/snircd/blob/master/doc/readme.who
            // And https://github.com/hexchat/hexchat/blob/57478b65758e6b697b1d82ce21075e74aa475efc/src/common/proto-irc.c#L752
            putBulkLine(serverEncode(
                QString("WHO %1 n%chtsunfra,%2")
                    .arg(chanOrNick, QString::number(IrcCap::ACCOUNT_NOTIFY_WHOX_NUM))
            ));
        }
        else {
            // Fall back to normal WHO
            //
            // Note: According to RFC 1459, "WHO <phrase>" can fall back to searching realname,
            // hostmask, etc.  There's nothing we can do about that :(
            //
            // See https://tools.ietf.org/html/rfc1459#section-4.5.1
            putBulkLine(serverEncode(QString("WHO %1").arg(chanOrNick)));
        }
        break;
    }

    if (_autoWhoQueue.isEmpty() && networkConfig()->autoWhoEnabled() && !_autoWhoCycleTimer.isActive() && !capEnabled(IrcCap::AWAY_NOTIFY)) {
        // Timer was stopped, means a new cycle is due immediately
        // Don't run a new cycle if using away-notify; server will notify as appropriate
        _autoWhoCycleTimer.start();
        startAutoWhoCycle();
    }
    else if (capEnabled(IrcCap::AWAY_NOTIFY) && _autoWhoCycleTimer.isActive()) {
        // Don't run another who cycle if away-notify is enabled
        _autoWhoCycleTimer.stop();
    }
}

void CoreNetwork::onSslErrors(const QList<QSslError>& sslErrors)
{
    Server server = usedServer();
    // STS requires a valid certificate
    if (server.sslVerify || stsPolicyPort(server.host)) {
        // Treat the SSL error as a hard error
        QString sslErrorMessage = tr("Encrypted connection couldn't be verified, disconnecting "
                                     "since verification is required");
        if (!sslErrors.empty()) {
            // Add the error reason if known
            sslErrorMessage.append(tr(" (Reason: %1)").arg(sslErrors.first().errorString()));
        }
        showMessage(NetworkInternalMessage(
            Message::Error,
            BufferInfo::StatusBuffer,
            "",
            sslErrorMessage
        ));

        // Disconnect, triggering a reconnect in case it's a temporary issue with certificate
        // validity, network trouble, etc.
        disconnectFromIrc(false, QString("Encrypted connection not verified"), true /* withReconnect */);
    }
    else {
        // Treat the SSL error as a warning, continue to connect anyways
        QString sslErrorMessage = tr("Encrypted connection couldn't be verified, continuing "
                                     "since verification is not required");
        if (!sslErrors.empty()) {
            // Add the error reason if known
            sslErrorMessage.append(tr(" (Reason: %1)").arg(sslErrors.first().errorString()));
        }
        showMessage(NetworkInternalMessage(
            Message::Info,
            BufferInfo::StatusBuffer,
            "",
            sslErrorMessage
        ));

        // Proceed with the connection
        _socket->ignoreSslErrors();
    }
}

void CoreNetwork::checkTokenBucket()
{
    if (_skipMessageRates) {
        if (_msgQueue.empty() && _bulkQueue.empty()) {
            // Message queue emptied; stop the timer and bail out
            _tokenBucketTimer.stop();
            return;
        }
        // Otherwise, we're emptying the queue, continue on as normal
    }

    // Process whatever messages are pending
    fillBucketAndProcessQueue();
}

void CoreNetwork::fillBucketAndProcessQueue()
{
    // If there's less tokens than burst size, refill the token bucket by 1
    if (_tokenBucket < _burstSize) {
        _tokenBucket++;
    }

    // As long as there's tokens available and messages remaining, sending messages from the queue
    while (!_msgQueue.empty() && _tokenBucket > 0) {
        writeToSocket(_msgQueue.takeFirst());
        if (_metricsServer) {
            _metricsServer->messageQueue(userId(), _msgQueue.size());
        }
    }
    // Background requests only when the user's queue is empty, keeping one token spare
    while (_msgQueue.empty() && !_bulkQueue.empty() && bulkTokenAvailable())
        writeToSocket(_bulkQueue.takeFirst());
}

void CoreNetwork::writeToSocket(const QByteArray& data)
{
    // Log the message if enabled and network ID matches or allows all
    if (_debugLogRawIrc && (_debugLogRawNetId == -1 || networkId().toInt() == _debugLogRawNetId)) {
        // Include network ID
        qDebug() << "IRC net" << networkId() << ">>" << data;
    }
    if (!_socket) {
        return;
    }
    _socket->write(data);
    _socket->write("\r\n");
    if (_metricsServer) {
        _metricsServer->transmitDataNetwork(userId(), data.size() + 2);
    }
    if (!_skipMessageRates) {
        // Only subtract from the token bucket if message rate limiting is enabled
        _tokenBucket--;
    }
}

Network::Server CoreNetwork::usedServer() const
{
    Server server = configuredServer();
    if (_stsPort) {
        server.useSsl = true;
        server.port = _stsPort;
    }
    return server;
}

Network::Server CoreNetwork::configuredServer() const
{
    if (_lastUsedServerIndex < serverList().count())
        return serverList()[_lastUsedServerIndex];

    if (!serverList().isEmpty())
        return serverList()[0];

    return Network::Server();
}

void CoreNetwork::requestConnect() const
{
    if (_shuttingDown) {
        return;
    }
    if (connectionState() != Disconnected) {
        qWarning() << "Requesting connect while already being connected!";
        return;
    }
    QMetaObject::invokeMethod(const_cast<CoreNetwork*>(this), "connectToIrc", Qt::QueuedConnection);
}

void CoreNetwork::requestDisconnect() const
{
    if (_shuttingDown) {
        return;
    }
    if (connectionState() == Disconnected) {
        qWarning() << "Requesting disconnect while not being connected!";
        return;
    }
    userInputHandler()->handleQuit(BufferInfo(), QString());
}

void CoreNetwork::requestSetNetworkInfo(const NetworkInfo& info)
{
    Network::Server currentServer = configuredServer();
    setNetworkInfo(info);
    Core::updateNetwork(coreSession()->user(), info);

    // the order of the servers might have changed,
    // so we try to find the previously used server
    _lastUsedServerIndex = 0;
    for (int i = 0; i < serverList().count(); i++) {
        Network::Server server = serverList()[i];
        if (server.host == currentServer.host && server.port == currentServer.port) {
            _lastUsedServerIndex = i;
            break;
        }
    }
}

QList<QList<QByteArray>> CoreNetwork::splitMessage(const QString& cmd,
                                                   const QString& message,
                                                   const std::function<QList<QByteArray>(QString&)>& cmdGenerator)
{
    QString wrkMsg(message);
    QList<QList<QByteArray>> msgsToSend;

    // do while (wrkMsg.size() > 0)
    do {
        // First, check to see if the whole message can be sent at once.  The
        // cmdGenerator function is passed in by the caller and is used to encode
        // and encrypt (if applicable) the message, since different callers might
        // want to use different encoding or encode different values.
        int splitPos = wrkMsg.size();
        QList<QByteArray> initialSplitMsgEnc = cmdGenerator(wrkMsg);
        int initialOverrun = userInputHandler()->lastParamOverrun(cmd, initialSplitMsgEnc);

        if (initialOverrun) {
            // If the message was too long to be sent, first try splitting it along
            // word boundaries with QTextBoundaryFinder.
            QString splitMsg(wrkMsg);
            QTextBoundaryFinder qtbf(QTextBoundaryFinder::Word, splitMsg);
            qtbf.setPosition(initialSplitMsgEnc[1].size() - initialOverrun);
            QList<QByteArray> splitMsgEnc;
            int overrun = initialOverrun;

            while (overrun) {
                splitPos = qtbf.toPreviousBoundary();

                // splitPos==-1 means the QTBF couldn't find a split point at all and
                // splitPos==0 means the QTBF could only find a boundary at the beginning of
                // the string.  Neither one of these works for us.
                if (splitPos > 0) {
                    // If a split point could be found, split the message there, calculate the
                    // overrun, and continue with the loop.
                    splitMsg = splitMsg.left(splitPos);
                    splitMsgEnc = cmdGenerator(splitMsg);
                    overrun = userInputHandler()->lastParamOverrun(cmd, splitMsgEnc);
                }
                else {
                    // If a split point could not be found (the beginning of the message
                    // is reached without finding a split point short enough to send) and we
                    // are still in Word mode, switch to Grapheme mode.  We also need to restore
                    // the full wrkMsg to splitMsg, since splitMsg may have been cut down during
                    // the previous attempt to find a split point.
                    if (qtbf.type() == QTextBoundaryFinder::Word) {
                        splitMsg = wrkMsg;
                        splitPos = splitMsg.size();
                        QTextBoundaryFinder graphemeQtbf(QTextBoundaryFinder::Grapheme, splitMsg);
                        graphemeQtbf.setPosition(initialSplitMsgEnc[1].size() - initialOverrun);
                        qtbf = graphemeQtbf;
                    }
                    else {
                        // If the QTBF fails to find a split point in Grapheme mode, we give up.
                        // This should never happen, but it should be handled anyway.
                        qWarning() << "Unexpected failure to split message!";
                        return msgsToSend;
                    }
                }
            }

            // Once a message of sendable length has been found, remove it from the wrkMsg and
            // add it to the list of messages to be sent.
            wrkMsg.remove(0, splitPos);
            msgsToSend.append(splitMsgEnc);
        }
        else {
            // If the entire remaining message is short enough to be sent all at once, remove
            // it from the wrkMsg and add it to the list of messages to be sent.
            wrkMsg.remove(0, splitPos);
            msgsToSend.append(initialSplitMsgEnc);
        }
    } while (wrkMsg.size() > 0);

    return msgsToSend;
}

bool CoreNetwork::handleStsCapability()
{
    if (!capAvailable("sts"))
        return false;

    // Value is a comma-separated list of key[=value], e.g. "port=6697" or "duration=31536000"
    QHash<QString, QString> keys;
    for (const QString& item : capValue("sts").split(',', Qt::SkipEmptyParts)) {
        keys.insert(item.section('=', 0, 0).trimmed().toLower(), item.section('=', 1).trimmed());
    }

    const QString host = configuredServer().host;
    bool ok = false;

    if (!_socket->isEncrypted()) {
        // Insecure connection: only "port" matters; reconnect with TLS there
        const uint port = keys.value("port").toUInt(&ok);
        if (!ok || port == 0 || port > 65535)
            return false;
        showMessage(NetworkInternalMessage(
            Message::Server,
            BufferInfo::StatusBuffer,
            "",
            tr("This server requires secure connections (STS). Reconnecting with TLS on port %1...").arg(port)
        ));
        _stsUpgradePort = static_cast<quint16>(port);
        disconnectFromIrc(false, QString(), true);
        return true;
    }

    // Secure connection: "duration" (seconds) sets or renews the policy, 0 removes it
    if (!keys.contains("duration"))
        return false;
    const qint64 duration = keys.value("duration").toLongLong(&ok);
    if (!ok || duration < 0)
        return false;
    if (duration == 0)
        removeStsPolicy(host);
    else
        setStsPolicy(host, _socket->peerPort(), QDateTime::currentSecsSinceEpoch() + duration);
    return false;
}

void CoreNetwork::requestMissedHistory(const QString& channel, const QDateTime& joinTime)
{
    if (!capEnabled(IrcCap::CHATHISTORY) || !capEnabled(IrcCap::BATCH) || !capEnabled(IrcCap::SERVER_TIME))
        return;

    // Only for channels we have backlog for, i.e. rejoins after a disconnect
    const BufferInfo info = Core::bufferInfo(userId(), networkId(), BufferInfo::ChannelBuffer, channel, false);
    if (!info.isValid())
        return;
    const std::vector<Message> last = Core::requestMsgs(userId(), info.bufferId(), -1, -1, 1);
    if (last.empty())
        return;

    const QDateTime since = last.front().timestamp().toUTC().addMSecs(1);
    const QDateTime until = joinTime.toUTC();
    if (!since.isValid() || !until.isValid() || since >= until)
        return;

    // ISUPPORT CHATHISTORY=<max messages per request>, 0 = no limit
    int limit = support("CHATHISTORY").toInt();
    if (limit <= 0 || limit > 1000)
        limit = 1000;

    putBulkLine(serverEncode(QStringLiteral("CHATHISTORY BETWEEN %1 timestamp=%2 timestamp=%3 %4")
                                .arg(channel, since.toString(Qt::ISODateWithMs), until.toString(Qt::ISODateWithMs))
                                .arg(limit)));
}

// ---- SASL SCRAM-SHA-256 (RFC 5802 / RFC 7677) ----

namespace {
QByteArray hmacSha256(const QByteArray& key, const QByteArray& data)
{
    return QMessageAuthenticationCode::hash(data, key, QCryptographicHash::Sha256);
}

QByteArray scramEscape(QByteArray name)
{
    return name.replace("=", "=3D").replace(",", "=2C");
}

QHash<char, QByteArray> scramAttributes(const QByteArray& message)
{
    QHash<char, QByteArray> attrs;
    for (const QByteArray& part : message.split(',')) {
        if (part.size() >= 2 && part.at(1) == '=')
            attrs.insert(part.at(0), part.mid(2));
    }
    return attrs;
}
}  // namespace

void CoreNetwork::sendSaslPayload(const QByteArray& data)
{
    // AUTHENTICATE payloads are base64, sent in chunks of 400 bytes; a final
    // exactly-400-byte chunk is followed by "+"
    const QByteArray b64 = data.toBase64();
    if (b64.isEmpty()) {
        putRawLine("AUTHENTICATE +");
        return;
    }
    for (int i = 0; i < b64.size(); i += 400)
        putRawLine("AUTHENTICATE " + b64.mid(i, 400));
    if (b64.size() % 400 == 0)
        putRawLine("AUTHENTICATE +");
}

void CoreNetwork::handleScramChallenge(const QByteArray& payload)
{
    // Collect chunked payloads until a chunk shorter than 400 bytes (or "+")
    if (payload != "+")
        _scramBuffer += payload;
    if (payload != "+" && payload.size() == 400)
        return;
    const QByteArray message = QByteArray::fromBase64(_scramBuffer);
    _scramBuffer.clear();

    auto fail = [this](const QString& reason) {
        showMessage(NetworkInternalMessage(Message::Error, BufferInfo::StatusBuffer, "",
                                           tr("SASL SCRAM-SHA-256 failed: %1").arg(reason)));
        putRawLine("AUTHENTICATE *");  // abort; the server answers 906 and we move on
    };

    if (message.isEmpty() && _scramClientFirstBare.isEmpty()) {
        // Server is ready: send client-first-message "n,,n=<user>,r=<nonce>"
        QByteArray random(18, Qt::Uninitialized);
        for (char& c : random)
            c = static_cast<char>(QRandomGenerator::system()->bounded(256));
        _scramNonce = random.toBase64();
        _scramClientFirstBare = "n=" + scramEscape(saslAccount().toUtf8()) + ",r=" + _scramNonce;
        sendSaslPayload("n,," + _scramClientFirstBare);
        return;
    }

    const QHash<char, QByteArray> attrs = scramAttributes(message);
    if (attrs.contains('e')) {
        fail(QString::fromUtf8(attrs.value('e')));
        return;
    }

    if (_scramServerSignature.isEmpty()) {
        // server-first-message "r=<nonce>,s=<salt>,i=<iterations>"
        const QByteArray nonce = attrs.value('r');
        const QByteArray salt = QByteArray::fromBase64(attrs.value('s'));
        const int iterations = attrs.value('i').toInt();
        if (!nonce.startsWith(_scramNonce) || nonce.size() == _scramNonce.size() || salt.isEmpty() || iterations < 1) {
            fail(tr("invalid server response"));
            return;
        }
        const QByteArray salted = QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256,
                                                                      saslPassword().toUtf8(), salt, iterations, 32);
        const QByteArray clientKey = hmacSha256(salted, "Client Key");
        const QByteArray storedKey = QCryptographicHash::hash(clientKey, QCryptographicHash::Sha256);
        const QByteArray finalWithoutProof = "c=biws,r=" + nonce;  // biws = base64("n,,")
        const QByteArray authMessage = _scramClientFirstBare + "," + message + "," + finalWithoutProof;
        const QByteArray clientSignature = hmacSha256(storedKey, authMessage);
        QByteArray proof = clientKey;
        for (int i = 0; i < proof.size(); ++i)
            proof[i] = static_cast<char>(proof.at(i) ^ clientSignature.at(i));
        _scramServerSignature = hmacSha256(hmacSha256(salted, "Server Key"), authMessage);
        sendSaslPayload(finalWithoutProof + ",p=" + proof.toBase64());
        return;
    }

    // server-final-message "v=<signature>": proves the server knows our credentials
    if (QByteArray::fromBase64(attrs.value('v')) != _scramServerSignature) {
        fail(tr("the server's signature doesn't match"));
        return;
    }
    putRawLine("AUTHENTICATE +");
}

bool CoreNetwork::retrySaslWithPlain()
{
    const bool wasScram = _saslMechanism == IrcCap::SaslMech::SCRAM_SHA_256;
    _scramNonce.clear();
    _scramClientFirstBare.clear();
    _scramServerSignature.clear();
    _scramBuffer.clear();
    if (!wasScram || _saslScramFailed || !saslMaybeSupports(IrcCap::SaslMech::PLAIN))
        return false;
    // Services may lack SCRAM credentials for the account (e.g. old password hashes)
    _saslScramFailed = true;
    _saslMechanism = IrcCap::SaslMech::PLAIN;
    showMessage(NetworkInternalMessage(Message::Server, BufferInfo::StatusBuffer, "",
                                       tr("SASL SCRAM-SHA-256 login failed, trying PLAIN...")));
    putRawLine(serverEncode("AUTHENTICATE PLAIN"));
    return true;
}

// ---- MONITOR ----

void CoreNetwork::sendMonitor(char op, const QStringList& nicks)
{
    // Keep lines short: "MONITOR + a,b,c" in chunks
    QStringList chunk;
    int length = 0;
    auto flush = [&]() {
        if (!chunk.isEmpty())
            putRawLine(serverEncode(QStringLiteral("MONITOR %1 %2").arg(QChar::fromLatin1(op), chunk.join(','))), true);
        chunk.clear();
        length = 0;
    };
    for (const QString& nick : nicks) {
        if (length + nick.size() + 1 > 400)
            flush();
        chunk << nick;
        length += nick.size() + 1;
    }
    flush();
}

QStringList CoreNetwork::monitorList() const
{
    return coreSession()->syncedSettings()->monitorList(networkId());
}

void CoreNetwork::setMonitorList(const QStringList& nicks)
{
    const QString key = SyncedSettings::monitorKey(networkId());
    coreSession()->syncedSettings()->requestSetValue(key, nicks.isEmpty() ? QVariantList{} : QVariantList{QVariant(nicks)});
}

void CoreNetwork::monitorInfo(const QString& text, bool error)
{
    showMessage(NetworkInternalMessage(error ? Message::Error : Message::Server, BufferInfo::StatusBuffer, "", text));
}

bool CoreNetwork::monitorUsable(bool report)
{
    // While disconnected the list can still be edited; it's sent on the next connect
    if (isConnected() && !supports("MONITOR")) {
        if (report)
            monitorInfo(tr("This server doesn't support MONITOR."), true);
        return false;
    }
    return true;
}

void CoreNetwork::monitorCommand(const QString& rawArgs)
{
    QString args = rawArgs.trimmed();
    if (args.isEmpty() || args.compare("L", Qt::CaseInsensitive) == 0 || args.compare("S", Qt::CaseInsensitive) == 0
        || args.compare("list", Qt::CaseInsensitive) == 0) {
        monitorShowList();
        return;
    }
    if (args.compare("C", Qt::CaseInsensitive) == 0 || args.compare("clear", Qt::CaseInsensitive) == 0) {
        monitorClear();
        return;
    }
    const QChar op = args.at(0);
    if (op != '+' && op != '-') {
        monitorInfo(tr("Usage: /monitor [+nick[,nick]] [-nick[,nick]] [clear] — without arguments it shows the watch list."), true);
        return;
    }
    QStringList nicks;
    for (const QString& part : args.mid(1).split(QRegularExpression("[\\s,]+"), Qt::SkipEmptyParts))
        nicks << part;
    if (nicks.isEmpty()) {
        monitorInfo(tr("No nick given."), true);
        return;
    }
    if (op == '+')
        monitorAdd(nicks);
    else
        monitorRemove(nicks);
}

void CoreNetwork::monitorAdd(const QStringList& nicks)
{
    if (!monitorUsable(true))
        return;
    QStringList list = monitorList();
    QSet<QString> present;
    for (const QString& nick : list)
        present.insert(nick.toLower());
    const int limit = isConnected() ? support("MONITOR").toInt() : 0;  // empty or 0: no limit

    QStringList added, already, invalid, overLimit;
    for (const QString& nick : nicks) {
        if (nick.isEmpty() || isChannelName(nick) || nick.contains(QRegularExpression("[!@*?:\\s]"))) {
            invalid << nick;
            continue;
        }
        if (present.contains(nick.toLower())) {
            already << nick;
            continue;
        }
        if (limit > 0 && list.size() >= limit) {
            overLimit << nick;
            continue;
        }
        list << nick;
        present.insert(nick.toLower());
        added << nick;
    }
    if (!added.isEmpty()) {
        setMonitorList(list);
        if (isConnected()) {
            for (const QString& nick : added)
                _monitorAnnounce.insert(nick.toLower());
            sendMonitor('+', added);
        }
        monitorInfo(tr("Now watching: %1").arg(added.join(", ")));
    }
    if (!already.isEmpty())
        monitorInfo(tr("Already watching: %1").arg(already.join(", ")));
    if (!invalid.isEmpty())
        monitorInfo(tr("Not a valid nick: %1").arg(invalid.join(", ")), true);
    if (!overLimit.isEmpty())
        monitorInfo(tr("The watch list is full (this server allows %1), not added: %2").arg(limit).arg(overLimit.join(", ")), true);
}

void CoreNetwork::monitorRemove(const QStringList& nicks)
{
    QStringList list = monitorList();
    QStringList removed, missing;
    for (const QString& nick : nicks) {
        int found = -1;
        for (int i = 0; i < list.size(); ++i) {
            if (list.at(i).compare(nick, Qt::CaseInsensitive) == 0) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            missing << nick;
            continue;
        }
        removed << list.takeAt(found);
    }
    if (!removed.isEmpty()) {
        setMonitorList(list);
        for (const QString& nick : removed) {
            _monitorSeen.remove(nick.toLower());
            _monitorOnline.remove(nick.toLower());
            _monitorAnnounce.remove(nick.toLower());
        }
        if (isConnected() && supports("MONITOR"))
            sendMonitor('-', removed);
        monitorInfo(tr("Stopped watching: %1").arg(removed.join(", ")));
    }
    if (!missing.isEmpty())
        monitorInfo(tr("Not being watched: %1").arg(missing.join(", ")));
}

void CoreNetwork::monitorClear()
{
    const QStringList list = monitorList();
    setMonitorList({});
    _monitorSeen.clear();
    _monitorOnline.clear();
    _monitorAnnounce.clear();
    // Only our nicks: MONITOR C would also drop what other clients of a shared bouncer connection watch
    if (isConnected() && supports("MONITOR") && !list.isEmpty())
        sendMonitor('-', list);
    monitorInfo(tr("The watch list is now empty."));
}

void CoreNetwork::monitorShowList()
{
    const QStringList list = monitorList();
    if (list.isEmpty()) {
        monitorInfo(tr("Not watching anyone. Add a nick with /monitor +nick, or from the Monitor menu."));
        return;
    }
    QStringList online, offline, unknown;
    for (const QString& nick : list) {
        const QString lower = nick.toLower();
        if (!isConnected() || !supports("MONITOR") || !_monitorSeen.contains(lower))
            unknown << nick;  // not connected, or the server hasn't answered yet
        else if (_monitorOnline.contains(lower))
            online << nick;
        else
            offline << nick;
    }
    monitorInfo(tr("Watching %n nick(s):", "", list.size()));
    if (!online.isEmpty())
        monitorInfo(tr("  online: %1").arg(online.join(", ")));
    if (!offline.isEmpty())
        monitorInfo(tr("  offline: %1").arg(offline.join(", ")));
    if (!unknown.isEmpty()) {
        if (isConnected() && supports("MONITOR")) {
            monitorInfo(tr("  waiting for the server: %1").arg(unknown.join(", ")));
            for (const QString& nick : unknown)
                _monitorAnnounce.insert(nick.toLower());
            putRawLine(serverEncode(QStringLiteral("MONITOR S")), true);
        }
        else {
            monitorInfo(tr("  unknown (not connected): %1").arg(unknown.join(", ")));
        }
    }
}

void CoreNetwork::syncMonitorList()
{
    _monitorSeen.clear();
    _monitorOnline.clear();
    _monitorAnnounce.clear();
    if (!supports("MONITOR"))
        return;
    QStringList list = monitorList();
    if (list.isEmpty())
        return;
    const int limit = support("MONITOR").toInt();  // empty or 0: no limit
    if (limit > 0 && list.size() > limit) {
        monitorInfo(tr("The watch list has %1 nicks but this server allows %2; only the first %2 are watched.")
                        .arg(list.size())
                        .arg(limit),
                    true);
        list = list.mid(0, limit);
    }
    sendMonitor('+', list);
    // Behind a bouncer the server may already watch them (no reply to a duplicate +): ask for the status
    putRawLine(serverEncode(QStringLiteral("MONITOR S")), true);
}

void CoreNetwork::handleMonitorStatus(const QStringList& targets, bool online)
{
    QSet<QString> ours;
    for (const QString& nick : monitorList())
        ours.insert(nick.toLower());
    for (const QString& target : targets) {
        const QString nick = nickFromMask(target);
        if (nick.isEmpty() || isMyNick(nick))
            continue;
        const QString lower = nick.toLower();
        if (!ours.contains(lower))
            continue;  // watched by someone else on a shared bouncer connection
        const bool firstReport = !_monitorSeen.contains(lower);
        const bool wasOnline = _monitorOnline.contains(lower);
        const bool announce = _monitorAnnounce.remove(lower);
        _monitorSeen.insert(lower);
        if (online)
            _monitorOnline.insert(lower);
        else
            _monitorOnline.remove(lower);

        // Keep the user known while online, so an open query shows them as online
        IrcUser* user = ircUser(nick);
        if (online && !user)
            newIrcUser(target);
        else if (!online && user && user->channels().isEmpty())
            user->quit();

        // The first report after connecting only sets the state; changes (and just-added nicks) are news
        QString text;
        if (announce)
            text = online ? tr("%1 is online").arg(nick) : tr("%1 is offline").arg(nick);
        else if (!firstReport && wasOnline != online)
            text = online ? tr("%1 is now online").arg(nick) : tr("%1 is now offline").arg(nick);
        if (text.isEmpty())
            continue;
        // In the query if there is one, otherwise in the status buffer
        const bool haveQuery = Core::bufferInfo(userId(), networkId(), BufferInfo::QueryBuffer, nick, false).isValid();
        showMessage(NetworkInternalMessage(Message::Server,
                                           haveQuery ? BufferInfo::QueryBuffer : BufferInfo::StatusBuffer,
                                           haveQuery ? nick : QString(),
                                           text));
    }
}

void CoreNetwork::monitorSupportAnnounced()
{
    // The 005 lines come after 001, i.e. after networkInitialized() already tried (and found no
    // MONITOR support yet). A bouncer that reconnected to the server has an empty server-side list.
    if (isConnected())
        syncMonitorList();
}

void CoreNetwork::handleMonitorListFull(const QStringList& nicks)
{
    for (const QString& nick : nicks)
        _monitorAnnounce.remove(nick.toLower());
}

// ---------------------------------------------------------------------------------------------
// Avatars (IRCv3 metadata)

// The link may leave the size to the client; 128 px is enough for what clients show
static QString cleanAvatarLink(const QString& link, int maxLength)
{
    const QString url = QString(link).replace(QLatin1String("{size}"), QLatin1String("128"));
    const QUrl parsed(url, QUrl::StrictMode);
    if (url.isEmpty() || url.size() > maxLength || !parsed.isValid() || parsed.host().isEmpty()
        || (parsed.scheme() != "https" && parsed.scheme() != "http"))
        return {};
    return url;
}

bool CoreNetwork::metadataUsable() const
{
    return !support("METADATA").isNull() || capEnabled(IrcCap::METADATA) || capEnabled(IrcCap::METADATA_2);
}

void CoreNetwork::sendOwnAvatar()
{
    if (!isConnected() || !metadataUsable() || !identityPtr())
        return;
    // The others get the link in one IRC line together with our hostmask, so it can't be long
    const QString link = identityPtr()->avatarUrl().trimmed();
    static const QRegularExpression unsafe(QStringLiteral("[\\s\\x00-\\x20\\x7f]"));
    const QString wanted = link.contains(unsafe) || cleanAvatarLink(link, 300).isEmpty() ? QString() : link;
    const bool first = !_ownAvatarSent;
    _ownAvatarSent = true;
    // Without a link, leave alone what wasn't set by us
    if (wanted == _ownAvatar && (wanted.isEmpty() || !first))
        return;
    putRawLine(serverEncode(wanted.isEmpty() ? QStringLiteral("METADATA * SET avatar") : QStringLiteral("METADATA * SET avatar :%1").arg(wanted)));
    if (wanted != _ownAvatar) {
        _ownAvatar = wanted;
        Core::setUserSetting(_coreSession->user(), ownAvatarSettingName(networkId()), wanted);
        setAvatar(myNick(), wanted);
    }
}

void CoreNetwork::metadataSupportAnnounced()
{
    if (!_ownAvatarSent)
        sendOwnAvatar();
    // SUB only with the cap: without it (e.g. behind ZNC, which doesn't pass it on) the subscription
    // would be shared by every client of the bouncer, which then sees METADATA lines it can't parse.
    // GET on demand still works without the cap.
    if (!isConnected() || _metadataSubscribed
        || !(capEnabled(IrcCap::METADATA) || capEnabled(IrcCap::METADATA_2)))
        return;
    _metadataSubscribed = true;
    _metadataSubPending = true;
    putRawLine(serverEncode(QStringLiteral("METADATA * SUB avatar")), true);
}

void CoreNetwork::setAvatar(const QString& target, const QString& link)
{
    // Replies to our own SET may name us "*"
    const QString nick = target == QLatin1String("*") ? myNick() : target;
    if (nick.isEmpty() || isChannelName(nick))
        return;
    const QString url = cleanAvatarLink(link, 1024);
    const bool valid = !url.isEmpty();
    const QString key = nick.toLower();
    if (valid ? _avatars.value(key) != url : _avatars.contains(key)) {
        if (valid)
            _avatars[key] = url;
        else
            _avatars.remove(key);
        avatarsChanged();
    }
    if (IrcUser* user = ircUser(nick))
        syncAvatar(user, valid ? url : QString());
}

void CoreNetwork::syncAvatar(IrcUser* user, const QString& url)
{
    if (!user || user->avatarUrl() == url)
        return;
    // Only to clients that know the field (older ones would log "no slot" for every change)
    QSet<Peer*> peers;
    for (Peer* peer : proxy()->peers())
        if (peer->hasFeature(Quassel::Feature::UserAvatars))
            peers.insert(peer);
    proxy()->restrictTargetPeers(peers, [&] { user->setAvatarUrl(url); });
}

void CoreNetwork::renameAvatar(const QString& oldNick, const QString& newNick)
{
    const QString oldKey = oldNick.toLower();
    const QString newKey = newNick.toLower();
    if (oldKey == newKey)
        return;
    if (_avatars.contains(oldKey))
        _avatars[newKey] = _avatars.take(oldKey);
    else
        _avatars.remove(newKey);
    avatarsChanged();
    if (_avatarRequested.remove(oldKey))
        _avatarRequested.insert(newKey);
    else
        _avatarRequested.remove(newKey);
}

QString CoreNetwork::avatarFor(const QString& nick, bool request)
{
    const QString key = nick.toLower();
    auto it = _avatars.constFind(key);
    if (it != _avatars.constEnd()) {
        // Users that joined after their avatar was learnt get it on their next message
        if (IrcUser* user = ircUser(nick))
            syncAvatar(user, *it);
        return *it;
    }
    if (request && isConnected() && !nick.isEmpty() && metadataUsable() && !_avatarRequested.contains(key)) {
        _avatarRequested.insert(key);
        putBulkLine(serverEncode(QStringLiteral("METADATA %1 GET avatar").arg(nick)));
    }
    return {};
}

bool CoreNetwork::isAutoMetadataReply(const QString& target, const QString& key) const
{
    return key.compare(QLatin1String("avatar"), Qt::CaseInsensitive) == 0 || _avatarRequested.contains(target.toLower());
}

bool CoreNetwork::takeMetadataSubEnd()
{
    const bool pending = _metadataSubPending;
    _metadataSubPending = false;
    return pending;
}

void CoreNetwork::loadAvatars()
{
    const QVariantMap map = Core::getUserSetting(_coreSession->user(), avatarSettingName(networkId())).toMap();
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        _avatars.insert(it.key(), it.value().toString());
}

void CoreNetwork::saveAvatars()
{
    QVariantMap map;
    for (auto it = _avatars.constBegin(); it != _avatars.constEnd(); ++it)
        map.insert(it.key(), it.value());
    Core::setUserSetting(_coreSession->user(), avatarSettingName(networkId()), map);
}

void CoreNetwork::avatarsChanged()
{
    if (!_avatarSaveTimer.isActive())
        _avatarSaveTimer.start();
}

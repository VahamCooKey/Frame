#include "SingleInstance.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <QUuid>
#include <algorithm>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
constexpr qint64 kMaxRequestBytes = 4 * 1024 * 1024; // Includes newline.
constexpr int kMaxClients = 16;
constexpr int kRequestLifetimeMs = 5000;
// After replying, the sender hangs up once it has read the reply. Closing our
// end first can discard the unread reply on Windows (DisconnectNamedPipe), so
// the sender would think the window refused and open the file a second time.
constexpr int kReplyLingerMs = 3000;

struct Peer {
    QString memberId;
    QString sessionId;
    bool hasMedia;
    qint64 activatedAt;
    qint64 order;
};

QString socketName(const QString &id) { return QStringLiteral("frame-window-") + id; }

QList<Peer> peers(const QString &directory, const QString &exclude = {})
{
    QList<Peer> members;
    if (directory.isEmpty()) return members;
    const QDir dir(directory);
    for (const QFileInfo &info : dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files)) {
        const QString id = info.completeBaseName();
        if (id == exclude || QUuid::fromString(id).isNull()) continue;
        QLockFile probe(dir.filePath(id + QStringLiteral(".lock")));
        probe.setStaleLockTime(0);
        if (probe.tryLock(0)) {
            // A crashed process left metadata but no live lease. Its UUID
            // socket is never shared by another process.
            QFile::remove(info.absoluteFilePath());
            QLocalServer::removeServer(socketName(id));
            continue;
        }
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly)) continue;
        const QJsonObject record = QJsonDocument::fromJson(file.read(1024)).object();
        const QString session = record.value(QStringLiteral("session")).toString();
        if (!QUuid::fromString(session).isNull())
            members.append({id, session, record.value(QStringLiteral("media")).toBool(true),
                            record.value(QStringLiteral("activated")).toInteger(), record.value(QStringLiteral("order")).toInteger()});
    }
    std::sort(members.begin(), members.end(), [](const Peer &a, const Peer &b) {
        return a.activatedAt > b.activatedAt;
    });
    return members;
}

qint64 serverProcessId(const QLocalSocket &socket)
{
#ifdef Q_OS_WIN
    // QLocalSocket's descriptor is the named-pipe handle on Windows.
    ULONG pid = 0;
    if (GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(socket.socketDescriptor()), &pid))
        return pid;
#else
    Q_UNUSED(socket);
#endif
    return 0;
}

bool forwardRequest(const QVariantMap &request, const QString &serverName, bool requireEmpty, int timeoutMs,
                    const SingleInstance::ForegroundGrant &grant = {})
{
    QJsonObject wire = QJsonObject::fromVariantMap(request);
    wire.insert(QStringLiteral("onlyIfEmpty"), requireEmpty);
    wire.insert(QStringLiteral("expires"), QDateTime::currentMSecsSinceEpoch() + timeoutMs);
    const QByteArray payload = QJsonDocument(wire).toJson(QJsonDocument::Compact) + '\n';
    if (payload.size() > kMaxRequestBytes) return false;
    QLocalSocket socket;
    socket.connectToServer(serverName);
    if (!socket.waitForConnected(timeoutMs)) return false;
    // Before the write: the receiver raises itself as soon as it reads.
    if (grant) grant(serverProcessId(socket));
    socket.write(payload);
    if (!socket.waitForBytesWritten(timeoutMs)) return false;
    QElapsedTimer clock;
    clock.start();
    while (!socket.canReadLine() && clock.elapsed() < timeoutMs) {
        if (!socket.waitForReadyRead(qMax(1, int(timeoutMs - clock.elapsed())))
            && socket.state() != QLocalSocket::ConnectedState) break;
    }
    return socket.canReadLine() && socket.readLine().trimmed() == "ok";
}

}

SingleInstance::SingleInstance(QObject *parent)
    : QObject(parent)
{
}

SingleInstance::~SingleInstance()
{
    close();
}

void SingleInstance::close()
{
    if (m_server) {
        while (QLocalSocket *client = m_server->nextPendingConnection()) {
            client->abort();
            client->deleteLater();
        }
        m_server->close();
    }
    if (m_lease) {
        QFile::remove(QDir(m_directory).filePath(m_memberId + QStringLiteral(".json")));
        m_lease.reset();
    }
    const auto clients = m_clients;
    m_clients.clear();
    for (QLocalSocket *client : clients) {
        client->abort();
        client->deleteLater();
    }
}

QString SingleInstance::defaultServerName()
{
    QString user = qEnvironmentVariable("USERNAME");
    if (user.isEmpty())
        user = qEnvironmentVariable("USER");
    // Local socket names become pipe or file names; keep them plain.
    user.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]")), QStringLiteral("_"));
    return QStringLiteral("frame-player-") + (user.isEmpty() ? QStringLiteral("default") : user);
}

bool SingleInstance::forwardToRunning(const QStringList &files, bool enqueue,
                                      const QString &serverName, int timeoutMs)
{
    return forwardRequest({{QStringLiteral("files"), files}, {QStringLiteral("enqueue"), enqueue}},
                          serverName, false, timeoutMs);
}

bool SingleInstance::listen(const QString &serverName)
{
    if (m_server)
        return m_server->isListening();

    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    m_server->setMaxPendingConnections(kMaxClients);
    if (!m_server->listen(serverName)) {
        qWarning("Cannot listen for external file opens: %ls", qUtf16Printable(m_server->errorString()));
        delete m_server;
        m_server = nullptr;
        return false;
    }

    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *client = m_server->nextPendingConnection()) {
            if (client->state() == QLocalSocket::UnconnectedState || m_clients.size() >= kMaxClients) {
                client->abort();
                client->deleteLater();
                continue;
            }
            m_clients.insert(client);
            client->setReadBufferSize(kMaxRequestBytes);
            auto done = std::make_shared<bool>(false);
            auto *deadline = new QTimer(client);
            deadline->setSingleShot(true);
            deadline->setTimerType(Qt::PreciseTimer);
            auto reject = [this, client, done, deadline] {
                *done = true;
                deadline->stop();
                m_clients.remove(client);
                client->abort();
                client->deleteLater();
            };
            connect(deadline, &QTimer::timeout, this, reject);
            deadline->start(kRequestLifetimeMs);
            connect(client, &QLocalSocket::disconnected, this, [this, client, done, deadline] {
                *done = true;
                deadline->stop();
                m_clients.remove(client);
                client->deleteLater();
            });
            auto process = [this, client, done, deadline, reject] {
                if (*done || !m_clients.contains(client))
                    return;
                if (!client->canReadLine()) {
                    if (client->bytesAvailable() >= kMaxRequestBytes)
                        reject();
                    return;
                }
                // setReadBufferSize does not shrink data buffered before
                // acceptance. Bound the read itself and validate the framing
                // before trimming whitespace or parsing JSON.
                const QByteArray line = client->readLine(kMaxRequestBytes + 1);
                if (line.size() > kMaxRequestBytes || !line.endsWith('\n')) {
                    reject();
                    return;
                }
                *done = true; // Claim before emitting: handlers may run nested event loops.
                deadline->stop();
                const QJsonDocument doc = QJsonDocument::fromJson(line);
                if (doc.isObject()) {
                    const QJsonObject request = doc.object();
                    QStringList files;
                    for (const QJsonValue &value : request.value(QStringLiteral("files")).toArray())
                        files.append(value.toString());
                    const bool enqueue = request.value(QStringLiteral("enqueue")).toBool(true);
                    const qint64 expires = request.value(QStringLiteral("expires")).toInteger();
                    if ((expires > 0 && expires <= QDateTime::currentMSecsSinceEpoch())
                        || (request.value(QStringLiteral("onlyIfEmpty")).toBool() && m_hasMedia)) {
                        client->write("busy\n");
                        client->flush();
                        deadline->start(kReplyLingerMs); // The sender hangs up after reading.
                        return;
                    }
                    if (!files.isEmpty()) setMediaOpen(true); // Reserve the window before acknowledging.
                    client->write("ok\n");
                    client->flush();
                    deadline->start(kReplyLingerMs); // The sender hangs up after reading.
                    // A receiver can close the window and drain deferred
                    // deletions. Let Qt finish dispatching the socket event first.
                    QMetaObject::invokeMethod(this, [this, files, enqueue, options = request.toVariantMap()] {
                        emit openRequested(files, enqueue, options);
                    }, Qt::QueuedConnection);
                } else {
                    reject();
                }
            };
            connect(client, &QLocalSocket::readyRead, this, process);
            const QPointer<SingleInstance> guard(this);
            process(); // Data may already be buffered when accepted.
            if (!guard)
                return;
        }
    });
    return true;
}

bool SingleInstance::routeOrJoin(const QVariantMap &request, bool reuseBusy, bool forceNew,
                                 const QString &registryDirectory)
{
    const QString localSession = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_sessionId = localSession;
    const bool opensMedia = !request.value(QStringLiteral("files")).toStringList().isEmpty();
    m_hasMedia = opensMedia;
    m_directory = registryDirectory.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/windows")
        : registryDirectory;
    m_ownsDefaults = false;
    if (!QDir().mkpath(m_directory)) return false;
    const QDir dir(m_directory);
    QLockFile registry(dir.filePath(QStringLiteral("membership.lock")));
    registry.setStaleLockTime(0);
    if (!registry.tryLock(1500)) {
        qWarning("Window registry unavailable; launching an independent player");
        return false;
    }
    auto members = peers(m_directory);
    const bool requireEmpty = opensMedia && !reuseBusy;
    if (!forceNew && !members.isEmpty()) {
        registry.unlock(); // Never wait on another GUI's socket while holding a registry lock.
        for (const Peer &peer : members) {
            if (requireEmpty && peer.hasMedia) continue;
            if (forwardRequest(request, socketName(peer.memberId), requireEmpty, 1500, m_foregroundGrant)) return true;
        }
        if (!registry.tryLock(1500)) return false;
        members = peers(m_directory);
    }
    m_memberId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_lease = std::make_unique<QLockFile>(dir.filePath(m_memberId + QStringLiteral(".lock")));
    m_lease->setStaleLockTime(0);
    if (!m_lease->tryLock(0) || !listen(socketName(m_memberId))) {
        m_lease.reset();
        return false;
    }
    if (!members.isEmpty()) m_sessionId = members.first().sessionId;
    m_ownsDefaults = members.isEmpty();
    m_order = 1;
    for (const auto &peer : members) m_order = qMax(m_order, peer.order + 1);
    m_activatedAt = QDateTime::currentMSecsSinceEpoch();
    if (!publishState()) {
        close();
        m_ownsDefaults = false;
        m_sessionId = localSession;
    }
    return false;
}

bool SingleInstance::publishState()
{
    if (!m_lease) return false;
    QSaveFile file(QDir(m_directory).filePath(m_memberId + QStringLiteral(".json")));
    const QJsonObject record{{QStringLiteral("media"), m_hasMedia}, {QStringLiteral("session"), m_sessionId},
                             {QStringLiteral("activated"), m_activatedAt}, {QStringLiteral("order"), m_order}};
    const QByteArray bytes = QJsonDocument(record).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        qWarning("Could not publish Frame window state");
        return false;
    }
    return true;
}

bool SingleInstance::hasOtherWindows() const
{
    return !m_lease || !peers(m_directory, m_memberId).isEmpty();
}

bool SingleInstance::hasOtherMedia() const
{
    if (!m_lease) return true;
    const auto others = peers(m_directory, m_memberId);
    return std::any_of(others.begin(), others.end(), [](const Peer &peer) { return peer.hasMedia; });
}

bool SingleInstance::isPrimaryWindow() const
{
    // The standalone fallback still needs to present and finish onboarding.
    // It cannot prove sole ownership of shared defaults or installer safety.
    if (!m_lease) return true;
    const auto others = peers(m_directory, m_memberId);
    return std::none_of(others.begin(), others.end(), [this](const Peer &peer) { return peer.order < m_order; });
}

void SingleInstance::setMediaOpen(bool open)
{
    if (m_hasMedia == open) return;
    m_hasMedia = open;
    publishState();
}

void SingleInstance::activated()
{
    m_activatedAt = QDateTime::currentMSecsSinceEpoch();
    publishState();
}

QStringList SingleInstance::absoluteInputs(const QStringList &files)
{
    QStringList result;
    for (const QString &file : files) {
        if (file.isEmpty()) continue;
        // Preserve URL and file URL spelling. Resolving a relative filename
        // in the launching process is lexical and does not probe the device.
        if (QDir::isAbsolutePath(file) || !QUrl(file).scheme().isEmpty())
            result.append(file);
        else
            result.append(QDir::current().absoluteFilePath(file));
    }
    return result;
}

QStringList SingleInstance::launchArguments(const QVariantMap &request)
{
    QStringList result;
    if (request.value(QStringLiteral("newWindow")).toBool()) result << QStringLiteral("--new-window");
    if (!request.value(QStringLiteral("enqueue"), true).toBool()) result << QStringLiteral("--no-enqueue");
    if (request.value(QStringLiteral("resume")).toBool()) result << QStringLiteral("--resume");
    if (request.value(QStringLiteral("paused")).toBool()) result << QStringLiteral("--paused");
    if (request.contains(QStringLiteral("start")))
        result << QStringLiteral("--start") << request.value(QStringLiteral("start")).toString();
    else if (request.contains(QStringLiteral("startFrame")))
        result << QStringLiteral("--start-frame") << request.value(QStringLiteral("startFrame")).toString();
    return result << QStringLiteral("--") << request.value(QStringLiteral("files")).toStringList();
}

void SingleInstance::preparePlayback(const QString &target, const QVariantMap &request)
{
    m_launchTarget = QDir::fromNativeSeparators(target);
    m_launchOptions = request;
    setMediaOpen(!target.isEmpty());
}

QVariantMap SingleInstance::takePlaybackOptions(const QString &loadedPath)
{
    if (m_launchTarget.isEmpty()) return {};
    const QString path = QDir::fromNativeSeparators(loadedPath);
    const Qt::CaseSensitivity casing =
#ifdef Q_OS_WIN
        QDir::isAbsolutePath(path) ? Qt::CaseInsensitive : Qt::CaseSensitive;
#else
        Qt::CaseSensitive;
#endif
    if (m_launchTarget.compare(path, casing) != 0) return {};
    m_launchTarget.clear();
    return std::exchange(m_launchOptions, {});
}

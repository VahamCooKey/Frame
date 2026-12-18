#pragma once

#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVariantMap>
#include <functional>
#include <memory>

class QLocalServer;
class QLocalSocket;
class QLockFile;

// Local transport and live membership for one user's Frame windows. Each real
// window owns its socket and a crash-recoverable lease until it shuts down.
class SingleInstance : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString sessionId READ sessionId CONSTANT)
    Q_PROPERTY(bool ownsDefaults READ ownsDefaults CONSTANT)
public:
    explicit SingleInstance(QObject *parent = nullptr);
    ~SingleInstance() override;

    // Returns true only if another window accepted this launch. Otherwise we
    // have joined the current session (or started a new one) as a player.
    bool routeOrJoin(const QVariantMap &request, bool reuseBusy, bool forceNew,
                     const QString &registryDirectory = {});
    QString sessionId() const { return m_sessionId; }
    bool ownsDefaults() const { return m_ownsDefaults; }
    bool hasMedia() const { return m_hasMedia; }
    Q_INVOKABLE bool hasOtherMedia() const;
    Q_INVOKABLE bool hasOtherWindows() const;
    Q_INVOKABLE bool isPrimaryWindow() const;
    Q_INVOKABLE void setMediaOpen(bool open);
    void activated();
    Q_INVOKABLE void preparePlayback(const QString &target, const QVariantMap &request);
    QVariantMap takePlaybackOptions(const QString &loadedPath);
    static QStringList launchArguments(const QVariantMap &request);
    static QStringList absoluteInputs(const QStringList &files);

    static QString defaultServerName();
    static bool forwardToRunning(const QStringList &files, bool enqueue,
                                 const QString &serverName = defaultServerName(), int timeoutMs = 1500);
    bool listen(const QString &serverName = defaultServerName());
    void close();
    // Called with the receiving window's process id (0 = unknown) after a
    // forward connects and before the request is written, so the platform
    // can hand that process foreground rights. Must not block.
    using ForegroundGrant = std::function<void(qint64 processId)>;
    void setForegroundGrant(ForegroundGrant grant) { m_foregroundGrant = std::move(grant); }

signals:
    void openRequested(const QStringList &files, bool enqueue, const QVariantMap &request);

private:
    bool publishState();
    QLocalServer *m_server{nullptr};
    QSet<QLocalSocket *> m_clients;
    QString m_directory;
    QString m_memberId;
    QString m_sessionId;
    std::unique_ptr<QLockFile> m_lease;
    bool m_ownsDefaults{true};
    bool m_hasMedia{false};
    qint64 m_activatedAt{0};
    qint64 m_order{0};
    QString m_launchTarget;
    QVariantMap m_launchOptions;
    ForegroundGrant m_foregroundGrant;
};

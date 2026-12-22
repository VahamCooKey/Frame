#pragma once

#include "UpdatePolicy.h"

#include <QFileSystemWatcher>
#include <QObject>
#include <QTimer>
#include <functional>
#include <memory>

class QCryptographicHash;
class QLockFile;
class QNetworkAccessManager;
class QNetworkReply;
class QSaveFile;
class QThread;

class ReleaseChecker final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY statusChanged)
    Q_PROPERTY(QString packageKey READ packageKey NOTIFY statusChanged)
    Q_PROPERTY(bool updateAvailable READ updateAvailable NOTIFY statusChanged)
    Q_PROPERTY(bool readyToInstall READ readyToInstall NOTIFY statusChanged)
    // A newer release exists, but it has no verified package for this
    // installation (for example an unsupported OS or CPU). Offer the
    // releases page instead of a download that cannot happen.
    Q_PROPERTY(bool packageUnavailable READ packageUnavailable NOTIFY statusChanged)
    // A manual download is queued behind a check or another window's
    // transfer; the action has been accepted and will start on its own.
    Q_PROPERTY(bool downloadQueued READ downloadQueued NOTIFY statusChanged)
    // The verified package could not be handed to the system installer (for
    // example no .deb handler). Offer the download page until the next check.
    Q_PROPERTY(bool installLaunchFailed READ installLaunchFailed NOTIFY statusChanged)
    Q_PROPERTY(bool checking READ checking NOTIFY statusChanged)
    Q_PROPERTY(bool installing READ installing NOTIFY statusChanged)
    Q_PROPERTY(bool downloading READ downloading NOTIFY statusChanged)
    Q_PROPERTY(double downloadProgress READ downloadProgress NOTIFY statusChanged)
    Q_PROPERTY(QString mode READ mode NOTIFY modeChanged)
    Q_PROPERTY(QString frequency READ frequency NOTIFY modeChanged)
    Q_PROPERTY(QString lastOffMode READ lastOffMode NOTIFY modeChanged)

public:
    explicit ReleaseChecker(QString currentVersion, QObject *parent = nullptr);
    struct Environment {
        QString settingsFile;
        QString updateDirectory;
        QString format;
        QNetworkAccessManager *network = nullptr;
        std::function<QDateTime()> clock;
        std::function<bool(const QUrl &)> launchLocalInstaller;
        QString installerDefaultsFile;
    };
    ReleaseChecker(QString currentVersion, Environment environment, QObject *parent = nullptr);
    ~ReleaseChecker() override;

    QString status() const { return m_status; }
    QString latestVersion() const;
    QString packageKey() const;
    bool updateAvailable() const;
    bool readyToInstall() const;
    bool packageUnavailable() const;
    bool downloadQueued() const { return m_waiting == Action::Download; }
    bool installLaunchFailed() const;
    // Shows a reason an update action was refused before it reached this
    // object (for example by UpdateHandoff's other-window guard).
    void report(const QString &message) { setStatus(message); }
    bool isPortable() const { return m_env.format == QStringLiteral("win-portable"); }
    void setInstallGuard(std::function<QString()> guard) { m_installGuard = std::move(guard); }
    void setPrepareHandoff(std::function<QString()> prepare) { m_prepareHandoff = std::move(prepare); }
    bool installing() const { return m_installing || m_waiting == Action::Install; }
    bool checking() const;
    bool downloading() const;
    double downloadProgress() const;
    QString mode() const { return m_mode; }
    QString frequency() const { return m_frequency; }
    QString lastOffMode() const { return m_lastOffMode; }

    Q_INVOKABLE void startSession(const QString &sessionId);
    Q_INVOKABLE void configure(const QString &mode, const QString &frequency);
    Q_INVOKABLE void check();
    Q_INVOKABLE void openReleases();
    Q_INVOKABLE void openRepository();
    Q_INVOKABLE QString considerOffer();
    Q_INVOKABLE void remindLater();
    Q_INVOKABLE void silenceVersion();
    Q_INVOKABLE void downloadNow(const QString &expectedPackage = {});
    Q_INVOKABLE void cancelDownload();
    Q_INVOKABLE bool installNow(const QString &expectedPackage = {});
    Q_INVOKABLE void cancelInstall();

signals:
    void statusChanged();
    void modeChanged();
    void portableExitRequested();
    void installFinished(bool launched, bool restarting);

private:
    enum class Job { Idle, Metadata, Package };
    enum class Action { None, Download, Install };
    void setStatus(const QString &message);
    void syncPreferences();
    void refresh();
    bool online();
    bool editState(const std::function<bool(QJsonObject &)> &change);
    QString statePath() const;
    QString packagePath(const FrameUpdate::Asset &asset) const;
    bool staged(const QJsonObject &state, const FrameUpdate::Asset &asset) const;
    qint64 now() const;
    qint64 nextMetadataTime() const;
    bool autoDownloadDue() const;
    void schedule();
    void tick();
    bool takeWorkLease();
    void waitForTransfer(Action action);
    void checkRelease(bool manual);
    void fetchPackage(bool manual, const QString &expectedPackage = {});
    void request(const QUrl &url);
    void readReply();
    void finishReply();
    void finishMetadata();
    void finishPackage();
    void fail(const QString &message, qint64 retryAt = 0);
    void clearJob();
    QString prepareInstallLaunch() const;
    void finishInstall(const QString &message, bool launched = false);
    void installPortable(const QString &file, const FrameUpdate::Asset &asset);
    void markOffer(bool silent);

    QString m_currentVersion;
    Environment m_env;
    QFileSystemWatcher m_watcher;
    QTimer m_wake;
    QTimer m_reload;
    QString m_session;
    QString m_status;
    QString m_mode;
    QString m_frequency;
    QString m_lastOffMode;
    QString m_offeredVersion;
    QString m_offeredAsset;
    QJsonObject m_state;
    std::optional<FrameUpdate::Release> m_release;
    Job m_job = Job::Idle;
    Action m_waiting = Action::None;
    QString m_waitingAsset;
    QString m_launchFailedKey;
    bool m_manual = false;
    bool m_installing = false;
    bool m_installCancelled = false;
    QThread *m_verifier = nullptr;
    std::function<QString()> m_installGuard;
    std::function<QString()> m_prepareHandoff;
    int m_redirects = 0;
    qint64 m_localRetry = 0;
    QNetworkAccessManager *m_network = nullptr;
    QNetworkReply *m_reply = nullptr;
    QByteArray m_metadata;
    std::optional<FrameUpdate::Asset> m_asset;
    std::unique_ptr<QLockFile> m_work;
    std::unique_ptr<QSaveFile> m_file;
    std::unique_ptr<QCryptographicHash> m_hash;
    qint64 m_received = 0;
    int m_percent = -1;
};

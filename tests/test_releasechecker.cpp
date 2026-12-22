#include "core/PortablePackage.h"
#include "core/ReleaseChecker.h"
#include "core/UpdatePolicy.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>
#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#include <QThread>
#endif

using namespace FrameUpdate;

namespace {
const QByteArray payload = "A harmless release test fixture.";
const QString format = QStringLiteral("mac-arm64");

QJsonObject release(QString version = "1.0.0", QString kind = format)
{
    const QString name = packageName(kind, version);
    const QByteArray digest = QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex();
    const QJsonObject asset{{"id", 1001}, {"name", name}, {"size", payload.size()}, {"state", "uploaded"},
        {"digest", QStringLiteral("sha256:") + QString::fromLatin1(digest)},
        {"browser_download_url", QStringLiteral("https://github.com/VahamCooKey/Frame/releases/download/v%1/%2").arg(version, name)}};
    return {{"id", 172}, {"tag_name", "v" + version}, {"draft", false}, {"prerelease", false}, {"assets", QJsonArray{asset}}};
}

struct Response {
    int code;
    QByteArray body;
    QUrl redirect;
    QByteArray retry;
};

class Reply final : public QNetworkReply {
public:
    Reply(const QNetworkRequest &request, Response response, QObject *parent)
        : QNetworkReply(parent), m_body(std::move(response.body))
    {
        setRequest(request);
        setUrl(request.url());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, response.code);
        if (response.redirect.isValid()) setAttribute(QNetworkRequest::RedirectionTargetAttribute, response.redirect);
        if (!response.retry.isEmpty()) setRawHeader("Retry-After", response.retry);
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
        QTimer::singleShot(0, this, [this] {
            if (isFinished()) return;
            emit readyRead();
            if (isFinished()) return;
            setFinished(true);
            emit finished();
        });
    }
    void abort() override { setFinished(true); }
    qint64 bytesAvailable() const override { return m_body.size() - m_position + QNetworkReply::bytesAvailable(); }
protected:
    qint64 readData(char *data, qint64 length) override
    {
        const qint64 count = qMin<qint64>(length, m_body.size() - m_position);
        if (!count) return -1;
        memcpy(data, m_body.constData() + m_position, size_t(count));
        m_position += count;
        return count;
    }
private:
    QByteArray m_body;
    qint64 m_position = 0;
};

class Network final : public QNetworkAccessManager {
public:
    QList<Response> responses;
    QList<QUrl> requests;
protected:
    QNetworkReply *createRequest(Operation, const QNetworkRequest &req, QIODevice *) override
    {
        requests.append(req.url());
        return new Reply(req, responses.isEmpty() ? Response{500, {}, {}, {}} : responses.takeFirst(), this);
    }
};

struct Fixture {
    QTemporaryDir directory;
    Network network;
    QDateTime time = QDateTime::fromString("2027-01-31T12:00:00Z", Qt::ISODate);
    ReleaseChecker::Environment env()
    {
        return {directory.filePath("prefs/frame.ini"), directory.filePath("updates"), format, &network, [this] { return time; }};
    }
    void metadata(const QString &version = "1.0.0")
    {
        network.responses.append(Response{200, QJsonDocument(release(version)).toJson(), {}, {}});
    }
};

void put(const QString &path, const QByteArray &content)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(content), qint64(content.size()));
}
#ifdef Q_OS_WIN
std::unique_ptr<QThread> brieflyHoldFileForReading(const QString &path)
{
    const HANDLE reader = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (reader == INVALID_HANDLE_VALUE) return {};
    std::unique_ptr<QThread> releaseReader(QThread::create([reader] {
        QThread::msleep(15);
        CloseHandle(reader);
    }));
    releaseReader->start();
    return releaseReader;
}
#endif
void portableTree(const QDir &dir, const QByteArray &exe, const QStringList &extra)
{
    put(dir.filePath("frame.exe"), exe);
    put(dir.filePath("frame-portable-update.exe"), "test helper");
    QStringList names{"frame.exe", "frame-portable-update.exe", "frame-portable.files.json"};
    for (const auto &name : extra) { put(dir.filePath(name), name.toUtf8()); names.append(name); }
    put(dir.filePath("frame-portable.files.json"), QJsonDocument(QJsonArray::fromStringList(names)).toJson());
}
} // namespace

class ReleaseCheckerTest final : public QObject {
    Q_OBJECT
private slots:
    void installerDefaultsAndPerUserOverrides()
    {
        Fixture f;
        auto environment = f.env();
        environment.installerDefaultsFile = f.directory.filePath("defaults.ini");
        ReleaseChecker app("0.8.1", environment);
        QCOMPARE(app.mode(), QStringLiteral("automatic"));
        QCOMPARE(app.frequency(), QStringLiteral("daily"));

        const auto writeDefaults = [&](const QString &mode, const QString &frequency) {
            QSettings defaults(environment.installerDefaultsFile, QSettings::IniFormat);
            defaults.setValue("updates/mode", mode);
            defaults.setValue("updates/frequency", frequency);
            defaults.sync();
            QCOMPARE(defaults.status(), QSettings::NoError);
        };
        writeDefaults("offline", "weekly");
        app.startSession("first");
        app.check();
        QCOMPARE(app.mode(), QStringLiteral("offline"));
        QCOMPARE(app.frequency(), QStringLiteral("weekly"));
        QCOMPARE(f.network.requests.size(), 0);

        app.configure("keep", "monthly");
        writeDefaults("notify", "daily");
        ReleaseChecker next("0.8.1", environment);
        QCOMPARE(next.mode(), QStringLiteral("notify"));
        QCOMPARE(next.frequency(), QStringLiteral("monthly"));
        next.configure("offline", "keep");
        writeDefaults("automatic", "weekly");
        ReleaseChecker returning("0.8.1", environment);
        QCOMPARE(returning.mode(), QStringLiteral("offline"));
        QCOMPARE(returning.frequency(), QStringLiteral("monthly"));
        QCOMPARE(returning.lastOffMode(), QStringLiteral("offline"));
    }

    void matchingAndProvenance()
    {
        auto valid = release();
        QVERIFY(parseRelease(valid, format)->asset);
        QCOMPARE(parseRelease(valid, format)->asset->name, QString("Frame-1.0.0-macOS-arm64.pkg"));
        QVERIFY(!parseRelease(valid, "win-setup")->asset);
        QVERIFY(!parseRelease(valid, "unsupported")->asset);
        QVERIFY(newer("1.10.1", "1.9.999"));
        QVERIFY(!newer("1.2.3-test", "1.2.2"));
        QCOMPARE(packageName("win-portable", "2.3.4"), QString("Frame-2.3.4-win-x64.zip"));
        QCOMPARE(packageName("win-setup", "2.3.4"), QString("Frame-Setup-2.3.4.exe"));
        QCOMPARE(packageName("ubuntu-amd64", "2.3.4"), QString("frame_2.3.4_amd64.deb"));
        valid["prerelease"] = true; QVERIFY(!parseRelease(valid, format));
        valid = release(); valid["draft"] = true; QVERIFY(!parseRelease(valid, format));
        valid = release(); valid["tag_name"] = "v1.0.0beta"; QVERIFY(!parseRelease(valid, format));
        for (const auto &field : {"digest", "size", "browser_download_url", "id", "state"}) {
            valid = release();
            auto asset = valid["assets"].toArray().first().toObject();
            asset.remove(field);
            valid["assets"] = QJsonArray{asset};
            QVERIFY2(!parseRelease(valid, format)->asset, field);
        }
        const auto asset = *parseRelease(release(), format)->asset;
        QVERIFY(allowAssetRedirect(asset.url, asset));
        QVERIFY(allowAssetRedirect(QUrl("https://release-assets.githubusercontent.com/object"), asset));
        QVERIFY(!allowAssetRedirect(QUrl("http://release-assets.githubusercontent.com/object"), asset));
        QVERIFY(!allowAssetRedirect(QUrl("https://release-assets.githubusercontent.com.example.invalid/object"), asset));
        QVERIFY(!allowAssetRedirect(QUrl("https://github.com/another/repo"), asset));
    }

    void calendar()
    {
        Fixture f;
        QCOMPARE(nextCheck(f.time,"daily"), f.time.addSecs(86400));
        QCOMPARE(nextCheck(f.time,"weekly"), f.time.addSecs(7 * 86400));
        QCOMPARE(nextCheck(f.time,"monthly").date(), QDate(2027,2,28));
        QCOMPARE(nextCheck(f.time.addYears(1),"monthly").date(), QDate(2028,2,29));
    }

    void reminderIsIndependentOfFrequency()
    {
        Fixture f;
        ReleaseChecker original("0.8.1", f.env());
        original.configure("notify","monthly");
        original.check();
        QCOMPARE(f.network.requests.size(), 0);
        original.startSession("first");
        f.metadata();
        original.check();
        QTRY_VERIFY(original.updateAvailable());
        QCOMPARE(original.considerOffer(), QString());
        ReleaseChecker next("0.8.1", f.env()), other("0.8.1", f.env());
        next.startSession("second"); other.startSession("second");
        QCOMPARE(next.considerOffer(), QString("download"));
        QCOMPARE(other.considerOffer(), QString());
        f.time = f.time.addSecs(86400-1);
        QCOMPARE(next.considerOffer(), QString());
        f.time = f.time.addSecs(1);
        QCOMPARE(other.considerOffer(), QString("download"));
        other.silenceVersion();
        f.time = f.time.addDays(2);
        QCOMPARE(next.considerOffer(), QString());
        QCOMPARE(f.network.requests.size(), 1);
        f.metadata("1.1.0"); next.check();
        QTRY_COMPARE(next.latestVersion(), QString("1.1.0"));
        ReleaseChecker third("0.8.1", f.env()); third.startSession("third");
        QCOMPARE(third.considerOffer(), QString("download"));
    }

    void automaticStagesAcrossSessions()
    {
        Fixture f;
        f.metadata();
        f.network.responses.append({302, {}, QUrl("https://release-assets.githubusercontent.com/test"), {}});
        f.network.responses.append({200, payload, {}, {}});
        ReleaseChecker original("0.8.1", f.env()), peer("0.8.1", f.env());
        original.startSession("first"); peer.startSession("first");
        original.check(); peer.check();
        QTRY_VERIFY(original.readyToInstall());
        QTRY_VERIFY(peer.readyToInstall());
        QCOMPARE(f.network.requests.size(), 3);
        QCOMPARE(original.considerOffer(), QString());
        ReleaseChecker next("0.8.1", f.env()); next.startSession("second");
        QCOMPARE(next.considerOffer(), QString("install"));
        next.remindLater();
        f.time = f.time.addDays(2);
        QCOMPARE(next.considerOffer(), QString());
        int guardCalls = 0;
        int handoffCalls = 0;
        next.setPrepareHandoff([&] {
            ++handoffCalls;
            return QStringLiteral("Test installer launch blocked.");
        });
        next.setInstallGuard([&guardCalls] {
            return ++guardCalls == 1 ? QString() : QStringLiteral("Another window started playback.");
        });
        QVERIFY(next.installNow());
        QTRY_COMPARE(next.status(), QStringLiteral("Another window started playback."));
        QCOMPARE(guardCalls, 2);
        QCOMPARE(handoffCalls, 0);
        QVERIFY(next.readyToInstall());
        next.setInstallGuard({});
        const auto asset = *parseRelease(release(), format)->asset;
        const QString file = f.directory.filePath("updates/" + format + "/packages/" + assetKey(asset) + "/" + asset.name);
        QFile changed(file); QVERIFY(changed.open(QIODevice::ReadWrite)); QCOMPARE(changed.write("X", 1), 1); changed.close();
        QVERIFY(next.installNow());
        QTRY_VERIFY(!next.readyToInstall());
        QCOMPARE(handoffCalls, 0);
    }

    void sameVersionPackageReplacement()
    {
        Fixture f;
        ReleaseChecker publisher("0.8.1", f.env());
        publisher.configure("notify", "weekly");
        publisher.startSession("first");
        f.metadata();
        publisher.check();
        QTRY_VERIFY(publisher.updateAvailable());

        ReleaseChecker next("0.8.1", f.env());
        next.startSession("second");
        QCOMPARE(next.considerOffer(), QString("download"));
        const QString originalKey = next.packageKey();
        auto replacement = release();
        auto asset = replacement["assets"].toArray().first().toObject();
        asset["id"] = asset["id"].toInteger() + 1;
        replacement["assets"] = QJsonArray{asset};
        f.network.responses.append({200, QJsonDocument(replacement).toJson(), {}, {}});
        publisher.check();
        QTRY_VERIFY(!publisher.checking());
        QCOMPARE(publisher.latestVersion(), next.latestVersion());
        QVERIFY(publisher.packageKey() != originalKey);

        next.downloadNow(originalKey);
        QCOMPARE(f.network.requests.size(), 2);
        f.network.responses.append({200, payload, {}, {}});
        next.downloadNow(publisher.packageKey());
        QTRY_VERIFY(next.readyToInstall());
        next.setPrepareHandoff([] { return QStringLiteral("Test installer launch blocked."); });
        QVERIFY(!next.installNow(originalKey));
        QVERIFY(!next.installing());
    }

    void cancelledInstallDoesNotPrepareHandoff_data()
    {
        QTest::addColumn<bool>("queued");
        QTest::addColumn<bool>("goOffline");
        QTest::newRow("verifying") << false << false;
        QTest::newRow("queued") << true << false;
        QTest::newRow("verifying then offline") << false << true;
        QTest::newRow("queued then offline") << true << true;
    }

    void cancelledInstallDoesNotPrepareHandoff()
    {
        QFETCH(bool, queued);
        QFETCH(bool, goOffline);
        Fixture f;
        ReleaseChecker app("0.8.1", f.env());
        app.configure("notify", "weekly");
        app.startSession("one");
        f.metadata();
        app.check();
        QTRY_VERIFY(app.updateAvailable());
        f.network.responses.append({200, payload, {}, {}});
        app.downloadNow();
        QTRY_VERIFY(app.readyToInstall());

        int handoffCalls = 0;
        app.setPrepareHandoff([&] {
            ++handoffCalls;
            return QStringLiteral("Test installer launch blocked.");
        });
        QSignalSpy finished(&app, &ReleaseChecker::installFinished);
        if (queued) {
            f.metadata();
            app.check();
            QVERIFY(app.checking());
        }
        QVERIFY(app.installNow(app.packageKey()));
        QVERIFY(app.installing());
        if (goOffline) app.configure("offline", "weekly");
        else app.cancelInstall();

        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.first().at(0).toBool(), false);
        QCOMPARE(finished.first().at(1).toBool(), false);
        QTRY_VERIFY(!app.checking());
        QVERIFY(!app.installing());
        QVERIFY(app.readyToInstall());
        QCOMPARE(handoffCalls, 0);
    }

#ifdef Q_OS_WIN
    void reminderSurvivesTemporaryWindowsReadHandle()
    {
        Fixture f;
        const auto env = f.env();
        ReleaseChecker first("0.8.1", env);
        first.configure("notify", "monthly");
        first.startSession("first");
        f.metadata();
        first.check();
        QTRY_VERIFY(first.updateAvailable());
        ReleaseChecker next("0.8.1", env);
        next.startSession("second");

        const QString statePath = QDir(env.updateDirectory).filePath(env.format + "/state.json");
        // A reader can briefly prevent Windows from replacing an existing
        // file even though the updater owns its own transaction lock.
        const auto releaseReader = brieflyHoldFileForReading(statePath);
        QVERIFY(releaseReader);
        const QString offer = next.considerOffer();
        QVERIFY(releaseReader->wait(5000));
        QCOMPARE(offer, QStringLiteral("download"));
        QVERIFY(next.considerOffer().isEmpty());
    }

    void portableExtractionChecksSharedState_data()
    {
        QTest::addColumn<bool>("goOffline");
        QTest::newRow("replacement asset") << false;
        QTest::newRow("offline") << true;
    }

    void portableExtractionChecksSharedState()
    {
        QFETCH(bool, goOffline);
        const auto tar = QDir(qEnvironmentVariable("SystemRoot")).filePath("System32/tar.exe");
        if (!QFileInfo(tar).isFile()) QSKIP("Windows system tar is unavailable.");

        Fixture f;
        auto env = f.env();
        env.format = "win-portable";
        ReleaseChecker app("0.8.1", env);
        app.configure("notify", "weekly");
        app.startSession("one");
        f.network.responses.append({200, QJsonDocument(release("1.0.0", env.format)).toJson(), {}, {}});
        app.check();
        QTRY_VERIFY(app.updateAvailable());
        f.network.responses.append({200, payload, {}, {}});
        app.downloadNow();
        QTRY_VERIFY(app.readyToInstall());

        // Change shared state at extractor completion, before the watcher's
        // debounce or the installer's own completion handler can run.
        bool changed = false;
        QProcess *extractor = nullptr;
        connect(&app, &ReleaseChecker::statusChanged, this, [&] {
            if (extractor) return;
            extractor = app.findChild<QProcess *>();
            if (!extractor) return;
            connect(extractor, &QProcess::finished, &app, [&](int, QProcess::ExitStatus) {
                if (goOffline) {
                    const auto reader = brieflyHoldFileForReading(env.settingsFile);
                    QVERIFY(reader);
                    QVERIFY(writePreferences(env.settingsFile, "offline", "keep"));
                    QVERIFY(reader->wait(5000));
                    // Read a distinct file so a cached QSettings value cannot
                    // stand in for a successful write to disk.
                    const QString copy = f.directory.filePath("saved.ini");
                    QVERIFY(QFile::copy(env.settingsFile, copy));
                    const QSettings saved(copy, QSettings::IniFormat);
                    QCOMPARE(saved.value("settings/updates/mode").toString(), QStringLiteral("offline"));
                    QCOMPARE(saved.value("settings/updates/frequency").toString(), QStringLiteral("weekly"));
                } else {
                    const QJsonObject state{{"release", release("2.0.0", env.format)},
                                            {"checked", f.time.toSecsSinceEpoch()}};
                    put(QDir(env.updateDirectory).filePath(env.format + "/state.json"), QJsonDocument(state).toJson());
                }
                changed = true;
            });
        });

        // The digest matches, but these bytes contain no helper or installer.
        QSignalSpy finished(&app, &ReleaseChecker::installFinished);
        QVERIFY(app.installNow(app.packageKey()));
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(changed);
        QVERIFY(!finished.first().at(0).toBool());
        QCOMPARE(app.status(), QStringLiteral("Installation was cancelled."));
        if (goOffline) QCOMPARE(app.mode(), QStringLiteral("offline"));
        else QCOMPARE(app.latestVersion(), QStringLiteral("2.0.0"));
    }
#endif

    void rejectedDownloads()
    {
        for (int failure = 0; failure < 3; ++failure) {
            Fixture f;
            f.metadata();
            if (!failure) f.network.responses.append({302, {}, QUrl("https://example.invalid/file"), {}});
            if (failure == 1) f.network.responses.append({200, QByteArray(payload.size(), 'x'), {}, {}});
            if (failure == 2) f.network.responses.append({200, payload.left(2), {}, {}});
            ReleaseChecker app("0.8.1",f.env());
            app.startSession("one"); app.check();
            QTRY_COMPARE(f.network.requests.size(), 2);
            QTRY_VERIFY(!app.downloading());
            QVERIFY(!app.readyToInstall());
            ReleaseChecker later("0.8.1",f.env()); later.startSession("two");
            QVERIFY(later.considerOffer().isEmpty());
        }
    }

    void interruptDownloadOffline()
    {
        Fixture f;
        ReleaseChecker app("0.8.1", f.env());
        app.configure("notify", "weekly");
        app.startSession("one");
        f.metadata();
        app.check();
        QTRY_VERIFY(app.updateAvailable());
        f.network.responses.append({200, payload, {}, {}});
        app.downloadNow();
        QVERIFY(app.downloading());
        app.configure("offline", "weekly");
        QVERIFY(!app.downloading());
        QCoreApplication::processEvents();
        QVERIFY(!app.readyToInstall());
        QCOMPARE(f.network.requests.size(), 2);
        app.configure("notify", "weekly");
        QTest::qWait(300);
        QCOMPARE(f.network.requests.size(), 2);
        f.network.responses.append({200, payload, {}, {}});
        app.downloadNow();
        QTRY_VERIFY(app.readyToInstall());
        QCOMPARE(f.network.requests.size(), 3);
    }

    void manualActionDuringMetadataCheck()
    {
        Fixture f;
        ReleaseChecker app("0.8.1", f.env());
        app.configure("notify", "daily");
        app.startSession("one");
        f.metadata(); app.check();
        QTRY_VERIFY(app.updateAvailable());
        f.metadata();
        f.network.responses.append({200, payload, {}, {}});
        app.check();
        QVERIFY(app.checking());
        app.downloadNow();
        // Accepted and queued: the UI shows "Waiting…" instead of an idle button.
        QVERIFY(app.downloadQueued());
        QVERIFY(!app.downloading());
        QTRY_VERIFY(app.readyToInstall());
        QVERIFY(!app.downloadQueued());
        QCOMPARE(f.network.requests.size(), 3);

        int guardCalls = 0;
        app.setInstallGuard([&] {
            return ++guardCalls <= 2 ? QString() : QStringLiteral("Viewing started.");
        });
        f.metadata(); app.check();
        QVERIFY(app.checking());
        QVERIFY(app.installNow());
        QTRY_COMPARE(app.status(), QStringLiteral("Viewing started."));
        QCOMPARE(guardCalls, 3);
    }

    // A recheck of a staged release says it is ready to install (the About
    // panel shows this status above its "Install now"). The snooze asserts
    // document that the manual actions never read the pre-playback
    // reminder; the About panel itself is covered by test_updateaction.
    // A package the system installer would not open switches the action to
    // the download page until the next manual check.
    void recheckOfStagedReleaseSaysReadyToInstall()
    {
        Fixture f;
        int opened = 0;
        bool accept = false;
        auto env = f.env();
        env.launchLocalInstaller = [&](const QUrl &url) { ++opened; return accept && url.isLocalFile(); };
        ReleaseChecker app("0.8.1", env);
        app.configure("notify", "daily");
        app.startSession("one");
        ReleaseChecker next("0.8.1", env);
        next.startSession("two");
        f.metadata(); app.check();
        QTRY_VERIFY(app.updateAvailable());
        QVERIFY(!app.readyToInstall());
        QCOMPARE(app.status(), QStringLiteral("Version 1.0.0 is available."));
        QVERIFY(!app.packageUnavailable());
        QCOMPARE(next.considerOffer(), QString("download"));
        next.remindLater();
        QCOMPARE(next.considerOffer(), QString());

        f.network.responses.append({200, payload, {}, {}});
        next.downloadNow(next.packageKey());
        QTRY_VERIFY(next.readyToInstall());
        QCOMPARE(next.status(), QStringLiteral("The update is ready to install."));
        f.metadata(); next.check();
        QTRY_VERIFY(!next.checking());
        QVERIFY(next.readyToInstall());
        QCOMPARE(next.status(), QStringLiteral("Version 1.0.0 is ready to install."));

        QSignalSpy finished(&next, &ReleaseChecker::installFinished);
        QVERIFY(!next.installLaunchFailed());
        QVERIFY(next.installNow(next.packageKey()));
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.first().at(0).toBool(), false);
        QCOMPARE(opened, 1);
        QVERIFY(next.readyToInstall());
        QVERIFY(next.installLaunchFailed());
        f.metadata(); next.check();
        QVERIFY(!next.installLaunchFailed());
        QTRY_VERIFY(!next.checking());

        accept = true;
        QVERIFY(next.installNow(next.packageKey()));
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(finished.last().at(0).toBool(), true);
        QCOMPARE(opened, 2);
        QVERIFY(!next.installLaunchFailed());
    }

    void newerReleaseWithoutPackageOffersReleasesPage()
    {
        Fixture f;
        auto env = f.env();
        env.format = QStringLiteral("unsupported");
        ReleaseChecker app("0.8.1", env);
        app.configure("automatic", "daily");
        app.startSession("one");
        f.metadata(); app.check();
        QTRY_VERIFY(app.packageUnavailable());
        QVERIFY(!app.updateAvailable());
        QVERIFY(!app.readyToInstall());
        QCOMPARE(app.status(), QStringLiteral("Version 1.0.0 has no verified package for this installation."));
        QCOMPARE(f.network.requests.size(), 1);
    }

    void consentOfflineAndBackoff()
    {
        Fixture f;
        ReleaseChecker app("0.8.1",f.env());
        app.configure("offline","weekly"); app.startSession("one");
        app.check(); app.downloadNow(); app.openRepository(); app.openReleases();
        QVERIFY(app.considerOffer().isEmpty());
        QCOMPARE(f.network.requests.size(),0);
        app.configure("notify","weekly");
        f.network.responses.append({429, {}, {}, "120"});
        app.check();
        QTRY_VERIFY(!app.checking());
        app.check();
        QCOMPARE(f.network.requests.size(),1);
        f.time = f.time.addSecs(121);
        f.metadata();
        app.check(); QTRY_VERIFY(app.updateAvailable());
        ReleaseChecker peer("0.8.1",f.env()); peer.startSession("one");
        peer.configure("offline","monthly");
        app.check(); app.downloadNow();
        QCOMPARE(app.mode(),QString("offline"));
        QCOMPARE(app.frequency(),QString("monthly"));
        QCOMPARE(f.network.requests.size(),2);
    }

    void portableFilesAndRollback()
    {
        QTemporaryDir dir;
        const QDir target(dir.filePath("live"));
        const QDir source(dir.filePath("incoming"));
        const QString originalId(32, 'a');
        const QDir original(target.filePath("frame-versions/" + originalId));
        QVERIFY(original.mkpath("."));
        QVERIFY(source.mkpath("."));
        put(target.filePath("frame-portable.ini"), originalId.toLatin1());
        put(target.filePath("frame.exe"), "stable launcher");
        portableTree(original, "old", {"retired.dll"});
        put(target.filePath("notes.txt"), "my root note");
        put(original.filePath("custom.txt"), "my payload note");

        // A terminated helper may have written only part of an inactive
        // generation. The launcher still resolves to the complete old player.
        const QDir partial(target.filePath("frame-versions/" + QString(32, 'b')));
        QVERIFY(partial.mkpath("."));
        portableTree(partial, "partial", {"missing.dll"});
        QVERIFY(QFile::remove(partial.filePath("missing.dll")));
        QCOMPARE(portablePayloadForRoot(target.path()), original.path());
        QCOMPARE(portableRootForExecutable(original.path()), target.path());
        QVERIFY(portableRootForExecutable(target.path()).isEmpty());

        portableTree(source, "new", {"added.dll"});
        QVERIFY(QFile::remove(source.filePath("added.dll")));
        QString error;
        QVERIFY(!applyPortablePackage(source.path(), target.path(), error));
        QCOMPARE(portablePayloadForRoot(target.path()), original.path());
        put(source.filePath("added.dll"), "complete");
        QVERIFY2(applyPortablePackage(source.path(), target.path(), error), qPrintable(error));
        QVERIFY(!partial.exists());
        const QDir installed(portablePayloadForRoot(target.path()));
        QVERIFY(installed.path() != original.path());
        QVERIFY(QFileInfo::exists(installed.filePath("added.dll")));
        QVERIFY(!QFileInfo::exists(installed.filePath("retired.dll")));
        QFile player(installed.filePath("frame.exe"));
        QVERIFY(player.open(QIODevice::ReadOnly));
        QCOMPARE(player.readAll(), "new");
        player.close();
        QVERIFY(QFileInfo::exists(original.filePath("frame.exe")));

        // A failed third update preserves both complete generations.
        portableTree(source, "third", {"notes.txt"});
        QVERIFY(QFile::remove(source.filePath("notes.txt")));
        QVERIFY(!applyPortablePackage(source.path(), target.path(), error));
        QCOMPARE(portablePayloadForRoot(target.path()), installed.path());
        QVERIFY(QFileInfo::exists(original.filePath("frame.exe")));
        QVERIFY(QFileInfo::exists(original.filePath("retired.dll")));

        // Successful publication retires only files owned by the older package.
        put(source.filePath("notes.txt"), "third package note");
        QVERIFY2(applyPortablePackage(source.path(), target.path(), error), qPrintable(error));
        QVERIFY(QFileInfo::exists(installed.filePath("frame.exe")));
        QVERIFY(!QFileInfo::exists(original.filePath("frame.exe")));
        QVERIFY(!QFileInfo::exists(original.filePath("retired.dll")));
        QFile custom(original.filePath("custom.txt"));
        QVERIFY(custom.open(QIODevice::ReadOnly));
        QCOMPARE(custom.readAll(), "my payload note");
        QFile notes(target.filePath("notes.txt"));
        QVERIFY(notes.open(QIODevice::ReadOnly));
        QCOMPARE(notes.readAll(), "my root note");
        QFile launcher(target.filePath("frame.exe"));
        QVERIFY(launcher.open(QIODevice::ReadOnly));
        QCOMPARE(launcher.readAll(), "stable launcher");
    }
};

QTEST_GUILESS_MAIN(ReleaseCheckerTest)
#include "test_releasechecker.moc"

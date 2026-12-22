#include "core/ReleaseChecker.h"
#include "core/SingleInstance.h"
#include "core/UpdateHandoff.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

class TestUpdateHandoff final : public QObject {
    Q_OBJECT
private slots:
    void interruptedAndAcceptedInstallation()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profile.path());
        QSettings prefs(QSettings::IniFormat, QSettings::UserScope, "Frame", "Frame");
        prefs.setValue("settings/updates/mode", "notify");
        prefs.sync();

        const QByteArray payload("fixture, never executed");
        const QByteArray digest = QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex();
        const QString name = "Frame-1.0.0-macOS-arm64.pkg";
        const FrameUpdate::Asset asset{10, name, payload.size(), digest,
            QUrl("https://github.com/VahamCooKey/Frame/releases/download/v1.0.0/" + name)};
        const QString cache = profile.filePath("updates");
        QDir edition(cache + "/mac-arm64");
        const QString key = FrameUpdate::assetKey(asset);
        QVERIFY(edition.mkpath("packages/" + key));
        QFile package(edition.filePath("packages/" + key + "/" + name));
        QVERIFY(package.open(QIODevice::WriteOnly));
        QCOMPARE(package.write(payload), payload.size());
        package.close();
        QFile state(edition.filePath("state.json"));
        QVERIFY(state.open(QIODevice::WriteOnly));
        const QJsonObject seed{{"release", FrameUpdate::encodeRelease({9, "1.0.0", asset})},
                               {"stagedKey", key}, {"checked", QDateTime::currentSecsSinceEpoch()}};
        QVERIFY(state.write(QJsonDocument(seed).toJson()) > 0);
        state.close();

        const QStringList bare{"frame"};
        const QStringList request{"--paused", "--start", "2.5", "--no-enqueue", "--", "moving image.mkv"};
        bool accept = false;
        int launches = 0;
        ReleaseChecker::Environment env{prefs.fileName(), cache, "mac-arm64", nullptr, QDateTime::currentDateTimeUtc};
        env.launchLocalInstaller = [&](const QUrl &url) {
            ++launches;
            return accept && url.toLocalFile() == package.fileName();
        };
        SingleInstance window;
        QVERIFY(!window.routeOrJoin({}, false, true, profile.filePath("windows")));
        ReleaseChecker checker("0.8.1", env);
        checker.startSession(window.sessionId());
        auto handoff = std::make_unique<UpdateHandoff>(checker, window);
        QSignalSpy result(&checker, &ReleaseChecker::installFinished);
        QCoreApplication::setApplicationVersion("1.0.0");

        QVERIFY(handoff->install(request, key).isEmpty());
        QCOMPARE(UpdateHandoff::recover(bare), bare); // Still verifying.
        QTRY_COMPARE(result.count(), 1);
        QCOMPARE(launches, 1);
        QVERIFY(!result.last().at(0).toBool());
        QVERIFY(checker.installLaunchFailed());
        QCOMPARE(UpdateHandoff::recover(bare), bare); // Installer refused the package.

        accept = true;
        QVERIFY(handoff->install(request, key).isEmpty());
        QTRY_COMPARE(result.count(), 2);
        QVERIFY(result.last().at(0).toBool());
        QVERIFY(!checker.installLaunchFailed());
        QCoreApplication::setApplicationVersion("0.8.1");
        QCOMPARE(UpdateHandoff::recover(bare), bare); // The installer-launching window is still open.
        QCoreApplication::setApplicationVersion("1.0.0");
        QCOMPARE(UpdateHandoff::recover(bare), bare + request);
        QCOMPARE(UpdateHandoff::recover(bare), bare);

        QVERIFY(handoff->install(request, key).isEmpty());
        QTRY_COMPARE(result.count(), 3);
        const QStringList explicitFile{"frame", "--", "another video.mkv"};
        QCoreApplication::setApplicationVersion("0.8.1");
        QCOMPARE(UpdateHandoff::recover(explicitFile), explicitFile);
        QCoreApplication::setApplicationVersion("1.0.0");
        QCOMPARE(UpdateHandoff::recover(bare), bare);

        QVERIFY(handoff->install(request, key).isEmpty());
        QTRY_COMPARE(result.count(), 4);
        QCoreApplication::setApplicationVersion("1.1.0"); // An unrelated upgrade does not reopen the old request.
        QCOMPARE(UpdateHandoff::recover(bare), bare);

        QVERIFY(handoff->install(request, key).isEmpty());
        QTRY_COMPARE(result.count(), 5);
        handoff.reset(); // The OS installer was abandoned and the old player exited.
        QCoreApplication::setApplicationVersion("0.8.1");
        QCOMPARE(UpdateHandoff::recover(bare), bare);
        QCoreApplication::setApplicationVersion("1.0.0");
        QCOMPARE(UpdateHandoff::recover(bare), bare);
    }

    // The About panel shows ReleaseChecker.status, not the HUD under it, so
    // a refusal before the checker is reached must land in that status.
    void refusalReachesTheUpdateStatus()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profile.path());
        QSettings prefs(QSettings::IniFormat, QSettings::UserScope, "Frame", "Frame");
        prefs.setValue("settings/updates/mode", "notify");
        prefs.sync();
        ReleaseChecker::Environment env{prefs.fileName(), profile.filePath("updates"), "mac-arm64", nullptr,
                                        QDateTime::currentDateTimeUtc};
        SingleInstance window;
        QVERIFY(!window.routeOrJoin({}, false, true, profile.filePath("windows")));
        ReleaseChecker checker("0.8.1", env);
        checker.startSession(window.sessionId());
        UpdateHandoff handoff(checker, window);
        const QString problem = handoff.install({});
        QCOMPARE(problem, QStringLiteral("The update is not ready to install."));
        QCOMPARE(checker.status(), problem);
    }
};

QTEST_GUILESS_MAIN(TestUpdateHandoff)
#include "test_updatehandoff.moc"

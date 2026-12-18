#include <QtTest>
#include <QSignalSpy>
#include <QThread>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QMutex>
#include <QTimer>

#include <atomic>
#include <memory>
#include <vector>

#include "core/SingleInstance.h"

class TestSingleInstance : public QObject {
    Q_OBJECT

private slots:
    void limits_data();
    void limits();
    void lifecycle();
    void unterminatedRequest();
    void requestDeadline();
    void reentrantClose();
    void nobodyListening();
    void forwardsFilesToListener();
    void windowLifetimes();
    void standaloneStillCompletesWelcome();
    void groupedLaunchAndPreferences();
    void playbackFlagsApplyOnlyToTheirFile();
    void foregroundGrantGoesToReceiver();
};

static QString uniqueName()
{
    return QStringLiteral("frame-test-%1-%2")
        .arg(QCoreApplication::applicationPid())
        .arg(QRandomGenerator::global()->generate());
}

void TestSingleInstance::windowLifetimes()
{
    QTemporaryDir registry;
    QVERIFY(registry.isValid());
    const QVariantMap media{{"files", QStringList{"a.mkv"}}};
    QString initial;
    {
        auto original = std::make_unique<SingleInstance>();
        QVERIFY(!original->routeOrJoin(media, false, false, registry.path()));
        initial = original->sessionId();
        QVERIFY(!initial.isEmpty());
        QVERIFY(original->ownsDefaults());
        QVERIFY(original->isPrimaryWindow());
        SingleInstance second;
        // The default starts a new owner of playback while A is loaded.
        QVERIFY(!second.routeOrJoin(media, false, false, registry.path()));
        QCOMPARE(second.sessionId(), initial);
        QVERIFY(!second.ownsDefaults());
        QVERIFY(!second.isPrimaryWindow());
        QVERIFY(second.hasOtherMedia());
        second.setMediaOpen(false);
        QVERIFY(!original->hasOtherMedia());
        QVERIFY(original->hasOtherWindows());
        original.reset();
        QVERIFY(second.isPrimaryWindow());
        QVERIFY(!second.ownsDefaults()); // closing order cannot overwrite A's restore point
        QVERIFY(!second.hasOtherWindows());
        SingleInstance third;
        QVERIFY(!third.routeOrJoin(media, false, true, registry.path()));
        QCOMPARE(third.sessionId(), initial);
        QVERIFY(second.hasOtherMedia());
    }
    SingleInstance cold;
    QVERIFY(!cold.routeOrJoin({}, false, false, registry.path()));
    QVERIFY(!cold.sessionId().isEmpty() && cold.sessionId() != initial);
    QVERIFY(cold.ownsDefaults());
}

void TestSingleInstance::groupedLaunchAndPreferences()
{
    QTemporaryDir registry;
    SingleInstance empty;
    QVERIFY(!empty.routeOrJoin({}, false, false, registry.path()));
    SingleInstance playing;
    QVERIFY(!playing.routeOrJoin({{"files", QStringList{"A.mkv"}}}, false, true, registry.path()));
    const QStringList paths{QStringLiteral("B two.mkv"), QStringLiteral("C [clip].mkv")};
    const QVariantMap request{{"files", paths}, {"paused", true}, {"startFrame", "19"}, {"enqueue", false}};
    QSignalSpy onEmpty(&empty, &SingleInstance::openRequested);
    QSignalSpy onPlaying(&playing, &SingleInstance::openRequested);
    auto forward = [&](bool reuseBusy) {
        std::atomic<bool> accepted{false};
        std::unique_ptr<QThread> sender(QThread::create([&] {
            SingleInstance launch;
            accepted = launch.routeOrJoin(request, reuseBusy, false, registry.path());
        }));
        sender->start();
        QTRY_VERIFY_WITH_TIMEOUT(sender->isFinished(), 3500);
        QVERIFY(sender->wait(1000));
        QVERIFY(accepted.load());
    };
    forward(false);
    // Delivery is queued after the acknowledgement (a707457), so the sender
    // can finish before the signal arrives: wait for it instead of racing.
    QTRY_COMPARE(onEmpty.size(), 1);
    QCOMPARE(onPlaying.size(), 0);
    const auto received = onEmpty.takeFirst()[2].toMap();
    QCOMPARE(received.value("files").toStringList(), paths);
    QCOMPARE(SingleInstance::launchArguments(received),
             QStringList({"--no-enqueue", "--paused", "--start-frame", "19", "--"}) + paths);
    QVERIFY(empty.hasMedia()); // acceptance reserves the empty window immediately
    QTest::qWait(2);
    playing.activated();
    forward(true);
    QTRY_COMPARE(onPlaying.size(), 1);
    QTest::qWait(50); // let any stray delivery arrive before asserting none did
    QCOMPARE(onEmpty.size(), 0);
}

void TestSingleInstance::standaloneStillCompletesWelcome()
{
    QTemporaryDir dir;
    QFile obstruction(dir.filePath("not-a-directory"));
    QVERIFY(obstruction.open(QIODevice::WriteOnly));
    SingleInstance fallback;
    QVERIFY(!fallback.routeOrJoin({{"files", QStringList{"movie.mkv"}}}, false, false, obstruction.fileName()));
    QVERIFY(fallback.isPrimaryWindow());
    QVERIFY(fallback.hasMedia());
    QVERIFY(!fallback.sessionId().isEmpty());
    QVERIFY(!fallback.ownsDefaults());
    QVERIFY(fallback.hasOtherWindows()); // cannot prove installer exclusivity
}

void TestSingleInstance::playbackFlagsApplyOnlyToTheirFile()
{
    SingleInstance window;
    window.preparePlayback("dir/a.mkv", {{"paused", true}});
    QVERIFY(window.takePlaybackOptions("dir/older.mkv").isEmpty());
    QVERIFY(window.takePlaybackOptions("dir/a.mkv").value("paused").toBool());
    QVERIFY(window.takePlaybackOptions("dir/a.mkv").isEmpty());
    window.preparePlayback("dir/a.mkv", {{"start", 8}});
    window.preparePlayback("dir/b.mkv", {{"start", 19}});
    QVERIFY(window.takePlaybackOptions("dir/a.mkv").isEmpty());
    QCOMPARE(window.takePlaybackOptions("dir/b.mkv").value("start").toInt(), 19);
}

void TestSingleInstance::nobodyListening()
{
    // No server: the caller becomes the instance, and quickly.
    QElapsedTimer clock;
    clock.start();
    QVERIFY(!SingleInstance::forwardToRunning({QStringLiteral("a.mkv")}, true, uniqueName(), 500));
    QVERIFY(clock.elapsed() < 2000);
}

void TestSingleInstance::forwardsFilesToListener()
{
    const QString name = uniqueName();
    SingleInstance server;
    QVERIFY(server.listen(name));
    QSignalSpy spy(&server, &SingleInstance::openRequested);

    // The sender blocks for the acknowledgement without spinning an event
    // loop, so it must run on its own thread, like the second process does.
    std::atomic<bool> delivered{false};
    std::unique_ptr<QThread> sender(QThread::create([&] {
        delivered = SingleInstance::forwardToRunning(
            {QStringLiteral("C:/v/one two.mkv"), QStringLiteral("D:/clips")}, false, name, 2000);
    }));
    sender->start();
    QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 3000);
    QVERIFY(sender->wait(3000));
    QVERIFY(delivered.load());

    const QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).toStringList(),
             QStringList({QStringLiteral("C:/v/one two.mkv"), QStringLiteral("D:/clips")}));
    QCOMPARE(args.at(1).toBool(), false);
}

void TestSingleInstance::limits_data()
{
    QTest::addColumn<int>("size");
    QTest::addColumn<bool>("chunked");
    QTest::addColumn<bool>("accepted");
    constexpr int limit = 4 * 1024 * 1024;
    for (bool chunks : {false, true}) {
        for (int delta : {-1, 0, 1})
            QTest::newRow(qPrintable(QStringLiteral("%1-%2").arg(chunks).arg(delta)))
                << limit + delta << chunks << (delta <= 0);
    }
}

void TestSingleInstance::limits()
{
    QFETCH(int, size);
    QFETCH(bool, chunked);
    QFETCH(bool, accepted);
    SingleInstance server;
    const QString name = uniqueName();
    QVERIFY(server.listen(name));
    QSignalSpy spy(&server, &SingleInstance::openRequested);
    QLocalSocket client;
    client.connectToServer(name);
    QVERIFY(client.waitForConnected(1000));
    QByteArray payload = "{\"files\":[],\"enqueue\":true}";
    payload.append(QByteArray(size - payload.size() - 1, ' '));
    payload.append('\n');
    if (chunked) {
        client.write(payload.left(size / 2));
        client.flush();
        QTest::qWait(50);
        QCOMPARE(spy.count(), 0);
        client.write(payload.mid(size / 2));
    } else {
        client.write(payload);
    }
    client.flush();
    QTRY_VERIFY_WITH_TIMEOUT(client.state() == QLocalSocket::UnconnectedState, 3000);
    QCOMPARE(spy.count(), accepted ? 1 : 0);
    QCOMPARE(client.readAll(), accepted ? QByteArray("ok\n") : QByteArray());
}

void TestSingleInstance::lifecycle()
{
    SingleInstance server;
    const QString name = uniqueName();
    QVERIFY(server.listen(name));
    QSignalSpy spy(&server, &SingleInstance::openRequested);
    // A live listener must never receive an oversized local handoff.
    QVERIFY(!SingleInstance::forwardToRunning({QString(4 * 1024 * 1024, QChar('x'))}, true, name, 100));
    auto connectClient = [&] {
        auto client = std::make_unique<QLocalSocket>();
        client->connectToServer(name);
        if (!client->waitForConnected(1000))
            return std::unique_ptr<QLocalSocket>();
        QCoreApplication::processEvents();
        return client;
    };
    auto pipeline = connectClient();
    QVERIFY(pipeline);
    connect(&server, &SingleInstance::openRequested, &server, [] {
        QCoreApplication::processEvents();
    });
    pipeline->write("{}\n{}\n");
    pipeline->flush();
    QTRY_COMPARE(spy.count(), 1);
    QTRY_VERIFY(pipeline->state() == QLocalSocket::UnconnectedState);
    QTest::qWait(50);
    QCOMPARE(spy.count(), 1);
    std::vector<std::unique_ptr<QLocalSocket>> clients;
    for (int i = 0; i < 16; ++i) {
        clients.push_back(connectClient());
        QVERIFY(clients.back());
        clients.back()->write("{");
        clients.back()->flush();
    }
    auto excess = connectClient();
    QVERIFY(excess);
    QTRY_VERIFY(excess->state() == QLocalSocket::UnconnectedState);
    clients.front()->abort();
    QTest::qWait(50);
    auto reused = connectClient();
    QVERIFY(reused);
    reused->write("{}\n");
    reused->flush();
    QTRY_COMPARE(spy.count(), 2);
    auto closing = connectClient();
    QVERIFY(closing);
    closing->write("{");
    closing->flush();
    QTest::qWait(20);
    server.close();
    closing->write("}\n");
    closing->flush();
    QTRY_VERIFY(closing->state() == QLocalSocket::UnconnectedState);
    for (const auto &client : clients)
        QTRY_VERIFY(client->state() == QLocalSocket::UnconnectedState);
    QCOMPARE(spy.count(), 2);
}

void TestSingleInstance::unterminatedRequest()
{
    SingleInstance server;
    const QString name = uniqueName();
    QVERIFY(server.listen(name));
    QSignalSpy spy(&server, &SingleInstance::openRequested);
    QLocalSocket client;
    client.connectToServer(name);
    QVERIFY(client.waitForConnected(1000));
    client.write(QByteArray(4 * 1024 * 1024, ' '));
    client.flush();
    // Reject when the buffer fills, without waiting for the lifetime limit.
    QTRY_VERIFY_WITH_TIMEOUT(client.state() == QLocalSocket::UnconnectedState, 3000);
    QCOMPARE(spy.count(), 0);
    QVERIFY(client.readAll().isEmpty());
}

void TestSingleInstance::requestDeadline()
{
    SingleInstance server;
    const QString name = uniqueName();
    QVERIFY(server.listen(name));
    QSignalSpy spy(&server, &SingleInstance::openRequested);
    QLocalSocket idle, trickle;
    for (auto *client : {&idle, &trickle}) {
        client->connectToServer(name);
        QVERIFY(client->waitForConnected(1000));
    }
    QElapsedTimer clock;
    clock.start();
    QTimer writer;
    int writes = 0;
    connect(&writer, &QTimer::timeout, &trickle, [&] {
        if (trickle.state() == QLocalSocket::ConnectedState) {
            trickle.write(" ");
            trickle.flush();
            ++writes;
        }
    });
    writer.start(200);
    QTRY_VERIFY_WITH_TIMEOUT(idle.state() == QLocalSocket::UnconnectedState
                            && trickle.state() == QLocalSocket::UnconnectedState, 6500);
    QVERIFY(clock.elapsed() < 6500);
    QVERIFY(writes >= 4);
    QCOMPARE(spy.count(), 0);
    // Expiring requests must leave the listener usable.
    QLocalSocket next;
    next.connectToServer(name);
    QVERIFY(next.waitForConnected(1000));
    next.write("{}\n");
    next.flush();
    QTRY_COMPARE(spy.count(), 1);
    QTRY_VERIFY(next.state() == QLocalSocket::UnconnectedState);
    QCOMPARE(next.readAll(), QByteArray("ok\n"));
}

void TestSingleInstance::reentrantClose()
{
    SingleInstance server;
    const QString name = uniqueName();
    QVERIFY(server.listen(name));
    QSignalSpy spy(&server, &SingleInstance::openRequested);
    bool readObserved = false;
    bool deliveredAfterRead = false;
    connect(&server, &SingleInstance::openRequested, &server, [&] {
        deliveredAfterRead = readObserved;
        server.close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
    });
    QLocalSocket client;
    client.connectToServer(name);
    QVERIFY(client.waitForConnected(1000));
    // Attach after Frame's socket handler. A receiver is allowed to tear
    // down the listener, so it must run after readyRead has unwound.
    QTRY_VERIFY(server.findChild<QLocalSocket *>() != nullptr);
    connect(server.findChild<QLocalSocket *>(), &QLocalSocket::readyRead, &server, [&] {
        readObserved = true;
    });
    client.write("{}\n{}\n");
    client.flush();
    QTRY_COMPARE(spy.count(), 1);
    QTRY_VERIFY(client.state() == QLocalSocket::UnconnectedState);
    QVERIFY(deliveredAfterRead);
    QCOMPARE(client.readAll(), QByteArray("ok\n"));
}

// The sender hands foreground rights to the one window it forwards to, and
// only after that window is connected. Launches that open their own window
// (forced new, or every peer busy) grant nothing.
void TestSingleInstance::foregroundGrantGoesToReceiver()
{
    QTemporaryDir registry;
    SingleInstance playing;
    QVERIFY(!playing.routeOrJoin({{"files", QStringList{"A.mkv"}}}, false, false, registry.path()));
    QSignalSpy onPlaying(&playing, &SingleInstance::openRequested);
    const QVariantMap request{{"files", QStringList{"B.mkv"}}};
    QMutex lock;
    QList<qint64> grants;
    auto launch = [&](bool reuseBusy, bool forceNew) {
        std::atomic<bool> accepted{false};
        std::unique_ptr<QThread> sender(QThread::create([&] {
            SingleInstance second;
            second.setForegroundGrant([&](qint64 pid) { QMutexLocker locked(&lock); grants.append(pid); });
            accepted = second.routeOrJoin(request, reuseBusy, forceNew, registry.path());
        }));
        sender->start();
        // Spin events: the receiver lives on this thread.
        return QTest::qWaitFor([&] { return sender->isFinished(); }, 3500) && sender->wait(1000)
            && accepted.load();
    };
    QVERIFY(!launch(false, false)); // the only peer is busy: own window, no grant
    QVERIFY(!launch(true, true));   // --new-window
    QVERIFY(grants.isEmpty());
    QVERIFY(launch(true, false));   // reuse the busy window
    QTRY_COMPARE(onPlaying.size(), 1);
    QTest::qWait(50);
    QCOMPARE(onPlaying.size(), 1);
    QCOMPARE(grants.size(), 1);
#ifdef Q_OS_WIN
    QCOMPARE(grants.first(), QCoreApplication::applicationPid()); // the pipe server
#endif
}

// No "second listener fails" case: Windows named pipes accept several
// servers on one name, which is why main() only listens after its own
// connection attempt found nobody.

QTEST_MAIN(TestSingleInstance)
#include "test_singleinstance.moc"

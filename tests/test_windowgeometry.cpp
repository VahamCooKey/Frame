// qml/WindowGeometry.js: the window fit / clamp / theater math main.qml uses.
// Loaded through a QML import exactly as main.qml does; no window is shown.
#include <QtTest>
#include <QJSValue>
#include <QQmlComponent>
#include <QQmlEngine>
#include <memory>

namespace {
QVariantMap rect(int x, int y, int width, int height)
{
    return {{QStringLiteral("x"), x}, {QStringLiteral("y"), y},
            {QStringLiteral("width"), width}, {QStringLiteral("height"), height}};
}
QVariantMap toMap(const QVariant &value)
{
    if (value.canConvert<QJSValue>())
        return value.value<QJSValue>().toVariant().toMap();
    return value.toMap();
}
} // namespace

class TestWindowGeometry : public QObject
{
    Q_OBJECT

    QQmlEngine m_engine;
    std::unique_ptr<QObject> m_geometry;

    QVariant invoke(const char *function, const QVariantList &a)
    {
        QVariant result;
        bool ok = false;
        QObject *o = m_geometry.get();
        switch (a.size()) {
        case 2:
            ok = QMetaObject::invokeMethod(o, function, Q_RETURN_ARG(QVariant, result),
                                           Q_ARG(QVariant, a[0]), Q_ARG(QVariant, a[1]));
            break;
        case 3:
            ok = QMetaObject::invokeMethod(o, function, Q_RETURN_ARG(QVariant, result),
                                           Q_ARG(QVariant, a[0]), Q_ARG(QVariant, a[1]),
                                           Q_ARG(QVariant, a[2]));
            break;
        case 5:
            ok = QMetaObject::invokeMethod(o, function, Q_RETURN_ARG(QVariant, result),
                                           Q_ARG(QVariant, a[0]), Q_ARG(QVariant, a[1]),
                                           Q_ARG(QVariant, a[2]), Q_ARG(QVariant, a[3]),
                                           Q_ARG(QVariant, a[4]));
            break;
        }
        if (!ok)
            qFatal("could not call %s", function);
        return result;
    }
    QVariantMap call(const char *function, const QVariantList &args) { return toMap(invoke(function, args)); }
    QSize fit(int videoWidth, int videoHeight, const QVariantMap &area)
    {
        const auto r = call("fit", {videoWidth, videoHeight, area, 480, 360});
        return {r.value("width").toInt(), r.value("height").toInt()};
    }
    QPoint clamp(int x, int y, int width, int height, const QVariantMap &area)
    {
        const auto r = call("clamp", {x, y, width, height, area});
        return {r.value("x").toInt(), r.value("y").toInt()};
    }
    int number(const char *function, const QVariantList &args) { return qRound(invoke(function, args).toDouble()); }
    int theaterTop(int baseY, int caption, const QVariantMap &area) { return number("theaterTop", {baseY, caption, area}); }
    int theaterBaseY(int windowY, int caption) { return number("theaterBaseY", {windowY, caption}); }

private slots:
    void initTestCase()
    {
        const QUrl module = QUrl::fromLocalFile(QStringLiteral(FRAME_TEST_SOURCE_DIR "/qml/WindowGeometry.js"));
        QQmlComponent component(&m_engine);
        component.setData("import QtQml\nimport \"" + module.toString().toUtf8() + "\" as G\n"
            "QtObject {\n"
            "  function fit(w, h, area, mw, mh) { return G.fitSize(w, h, area, mw, mh) }\n"
            "  function clamp(x, y, w, h, area) { return G.clampPosition(x, y, w, h, area) }\n"
            "  function theaterSize(base, dock, vw, vh, area) { return G.theaterSize(base, dock, 104, vw, vh, area, 480) }\n"
            "  function theaterTop(b, c, area) { return G.theaterTop(b, c, area) }\n"
            "  function theaterBaseY(y, c) { return G.theaterBaseY(y, c) }\n"
            "  function reach(x, y, w, area, m) { return G.keepCaptionReachable(x, y, w, area, m) }\n"
            "  function restoreOf(c, n) { return G.isRestoreOf(c, n) }\n"
            "  function refit(f, w, h, now, deadline, held) { return G.shouldRefit(f, w, h, now, deadline, held) }\n"
            "  function best(r, screens) { return G.bestScreen(r, screens, 200, 120) }\n"
            "  function placeOn(r, area) { return G.placeOnArea(r, area) }\n"
            // Theater y tracker driven like main.qml: placements record the
            // value they assign and queue the native notification; user drags
            // queue a genuine value; deliver() replays the queue LATE, in
            // order, firing onY only on a real change (as QML does).
            "  property var echoY: []\n"
            "  property var queued: []\n"
            "  property real baseY: 0\n"
            "  property real winY: 0\n"
            "  property bool theater: false\n"
            "  readonly property int caption: 32\n"
            "  function reset(y) { echoY = []; queued = []; baseY = y; winY = y; theater = false }\n"
            "  function place(area) { const y = G.clampPosition(0, G.theaterTop(baseY, caption, area), 800, 500, area).y;\n"
            "    G.expectEcho(echoY, y); queued.push(y) }\n"
            "  function enter(area) { echoY = []; place(area); theater = true }\n"
            "  function userMove(y) { queued.push(y) }\n"
            "  function deliver() { while (queued.length) { const v = queued.shift();\n"
            "    if (v !== winY) { winY = v; if (theater && !G.consumeEcho(echoY, v)) baseY = G.theaterBaseY(v, caption) } } }\n"
            "  function leave() { theater = false; echoY = []; queued.push(baseY); deliver(); return winY }\n"
            "}\n", QUrl::fromLocalFile(QStringLiteral(FRAME_TEST_SOURCE_DIR "/qml/test.qml")));
        m_geometry.reset(component.create());
        QVERIFY2(m_geometry, qPrintable(component.errorString()));
    }

    // 0.9x of the work area of the window's own screen, one scale on both
    // axes. The first three are the sizes in the user's log on a 2560x1440
    // monitor with a 48 px taskbar.
    void fitCapsAtNinetyPercentOfTheScreen()
    {
        const auto m27q = rect(0, 0, 2560, 1392);
        QCOMPARE(fit(3840, 2160, m27q), QSize(2227, 1253));
        QCOMPARE(fit(1080, 1920, m27q), QSize(705, 1253));
        QCOMPARE(fit(1920, 1080, m27q), QSize(1920, 1080)); // 1:1 when it fits
        QCOMPARE(fit(3840, 2160, rect(0, 0, 2560, 1440)), QSize(2304, 1296));
        QCOMPARE(fit(3840, 2160, rect(0, 0, 1920, 1040)), QSize(1664, 936));
        QCOMPARE(fit(2560, 1440, rect(0, 0, 1920, 1040)), QSize(1664, 936));
        QCOMPARE(fit(1920, 1080, rect(0, 0, 1920, 1040)), QSize(1664, 936));
        // The cap comes from the screen passed in, wherever it sits.
        QCOMPARE(fit(3840, 2160, rect(-1920, -300, 1920, 1040)), QSize(1664, 936));
    }

    void fitNeverGoesBelowTheMinimums()
    {
        QCOMPARE(fit(320, 240, rect(0, 0, 1920, 1040)), QSize(480, 360));
        // Upscaled with one scale, so a 4:3 clip keeps its aspect.
        QCOMPARE(fit(160, 120, rect(0, 0, 1920, 1040)), QSize(480, 360));
        // A tiny screen still gets the window minimums.
        QCOMPARE(fit(3840, 2160, rect(0, 0, 400, 300)), QSize(480, 360));
        // Ultrawide: one scale up to the height minimum, capped by width.
        QCOMPARE(fit(640, 100, rect(0, 0, 2560, 1392)), QSize(2304, 360));
    }

    // The theater video column keeps the clip's aspect even when the screen
    // limits the window, so there are no black bars on either axis.
    void theaterColumnKeepsTheClipAspect()
    {
        const auto screen = rect(0, 0, 1920, 1040);
        const auto size = [&](int base, int dock, int vw, int vh) {
            const auto r = call("theaterSize", {base, dock, vw, vh, screen});
            return QSize(r.value("width").toInt(), r.value("height").toInt());
        };
        QCOMPARE(size(1152, 300, 1920, 1080), QSize(1452, 648 + 104)); // Room to spare.
        QCOMPARE(size(1152, 0, 1920, 1080), QSize(1152, 648 + 104));   // Dock closed.
        for (const auto &clip : {QSize(1920, 804), QSize(1440, 1080), QSize(1080, 1920), QSize(1920, 1080)}) {
            const QSize window = size(1728, 300, clip.width(), clip.height());
            QVERIFY(window.width() <= 1920 && window.height() <= 1040);
            const double column = window.width() - 300, height = window.height() - 104;
            QVERIFY(qAbs(column - height * clip.width() / clip.height()) <= 1.5);
        }
        QCOMPARE(size(400, 0, 1080, 1920).width(), 480); // Never below the minimum.
    }

    // Window sizes are device-independent; the work area handed in is too.
    // A 3840x2160 monitor at 150% is a 2560x1392 logical work area and at
    // 200% a 1920x1032 one: the cap follows the logical area, and a 1080p
    // clip is never shrunk below 1:1 logical when the screen has room.
    void fitUsesLogicalWorkAreaOnHighDpi()
    {
        QCOMPARE(fit(3840, 2160, rect(0, 0, 2560, 1392)), QSize(2227, 1253));
        const QSize at200 = fit(3840, 2160, rect(0, 0, 1920, 1032));
        QVERIFY(at200.width() <= qRound(0.9 * 1920) && at200.height() <= qRound(0.9 * 1032) + 1);
        QVERIFY(qAbs(double(at200.width()) / at200.height() - 16.0 / 9.0) < 0.01);
        QVERIFY(at200.width() > 1600);
        QCOMPARE(fit(1280, 720, rect(0, 0, 1920, 1032)), QSize(1280, 720));
    }

    void clampKeepsTheWindowOnItsOwnScreen()
    {
        // Monitor left of and above the primary: negative origin. The old
        // Math.max(0, ...) clamp threw such windows onto the primary.
        const auto left = rect(-1920, -300, 1920, 1040);
        QCOMPARE(clamp(-1800, -200, 1280, 720, left), QPoint(-1800, -200));
        QCOMPARE(clamp(-500, -200, 1280, 720, left), QPoint(-1920 + 1920 - 1280, -200));
        QCOMPARE(clamp(-1800, -900, 1280, 720, left), QPoint(-1800, -300));
        QCOMPARE(clamp(-1800, 600, 1280, 720, left), QPoint(-1800, -300 + 1040 - 720));
        // Top taskbar: the work area starts at y = 40.
        QCOMPARE(clamp(100, 0, 1280, 720, rect(0, 40, 1920, 1040)), QPoint(100, 40));
        // Secondary to the right of the primary.
        QCOMPARE(clamp(4400, 10, 1664, 936, rect(2560, 0, 1920, 1040)), QPoint(2560 + 1920 - 1664, 10));
        // Larger than the area: the top-left (and the caption) stays on it.
        QCOMPARE(clamp(500, 500, 3000, 2000, rect(0, 0, 1920, 1040)), QPoint(0, 0));
    }

    void dragOutKeepsTheCaptionReachableOnNegativeScreens()
    {
        const auto left = rect(-1920, 0, 1920, 1040);
        auto r = call("reach", {-1900, -50, 1280, left, 40});
        QCOMPARE(r.value("x").toInt(), -1900); // used to snap to -1200
        QCOMPARE(r.value("y").toInt(), 0);
        r = call("reach", {-10, 1030, 1280, left, 40});
        QCOMPARE(r.value("x").toInt(), -40);
        QCOMPARE(r.value("y").toInt(), 1000);
    }

    // The reported upward creep: enter theater, then every new file / size
    // change re-applies the theater rectangle and the y tracker sees the
    // result. The base must round-trip exactly so leaving returns home.
    void theaterReapplyAndLeaveDoNotDrift_data()
    {
        QTest::addColumn<QVariantMap>("area");
        QTest::addColumn<int>("normalY");
        QTest::newRow("primary") << rect(0, 0, 2560, 1392) << 300;
        QTest::newRow("top taskbar") << rect(0, 40, 1920, 1040) << 200;
        QTest::newRow("monitor above") << rect(0, -1080, 1920, 1040) << -900;
    }
    void theaterReapplyAndLeaveDoNotDrift()
    {
        QFETCH(QVariantMap, area);
        QFETCH(int, normalY);
        const int caption = 32;
        int base = normalY;                         // enterTheater
        int y = theaterTop(base, caption, area);
        QCOMPARE(y, normalY - caption);
        for (int i = 0; i < 25; ++i) {
            y = theaterTop(base, caption, area);    // updateTheaterWindow
            base = theaterBaseY(y, caption);        // onYChanged (echo)
        }
        QCOMPARE(y, normalY - caption);
        QCOMPARE(base, normalY);                    // leaveTheater: y = base
    }

    void theaterNearTheTopStaysOnScreenAndSettles()
    {
        const auto area = rect(0, 40, 1920, 1040);
        const int caption = 32;
        int base = 50;                              // caption would land at 18
        int y = theaterTop(base, caption, area);
        QCOMPARE(y, 40);
        int settled = 0;
        for (int i = 0; i < 25; ++i) {
            y = theaterTop(base, caption, area);
            QVERIFY(y >= 40);
            base = theaterBaseY(y, caption);
            if (i == 0) settled = base;
            QCOMPARE(base, settled);                // at most one shift, no ratchet
        }
        QVERIFY(base >= 50 && base - 50 <= caption);
    }

    // Echo tracker (finding 4): no timers; echoes may arrive turns later,
    // several placements may be queued before any is delivered, and a user
    // drag can arrive behind pending echoes.
    void theaterEchoTrackingSurvivesLateAndQueuedEchoes()
    {
        QObject *t = m_geometry.get();
        const auto area = rect(0, 0, 2560, 1392);
        QMetaObject::invokeMethod(t, "reset", Q_ARG(QVariant, 300));
        QMetaObject::invokeMethod(t, "enter", Q_ARG(QVariant, area));
        // Three re-applies (new file, size change, shelf) before any echo.
        for (int i = 0; i < 3; ++i)
            QMetaObject::invokeMethod(t, "place", Q_ARG(QVariant, area));
        QMetaObject::invokeMethod(t, "deliver");
        QCOMPARE(t->property("baseY").toInt(), 300);
        for (int i = 0; i < 25; ++i) {
            QMetaObject::invokeMethod(t, "place", Q_ARG(QVariant, area));
            if (i % 3 == 0)
                QMetaObject::invokeMethod(t, "deliver"); // late, batched
        }
        QMetaObject::invokeMethod(t, "deliver");
        QCOMPARE(t->property("winY").toInt(), 268);
        QCOMPARE(t->property("baseY").toInt(), 300);
        // Two different placements queued in one turn (the screen's top
        // moved): both are ours, neither is a drag.
        QMetaObject::invokeMethod(t, "place", Q_ARG(QVariant, area));
        QMetaObject::invokeMethod(t, "place", Q_ARG(QVariant, rect(0, 280, 2560, 1112)));
        QMetaObject::invokeMethod(t, "deliver");
        QCOMPARE(t->property("baseY").toInt(), 300);
        // A drag behind a pending echo is still a drag.
        QMetaObject::invokeMethod(t, "place", Q_ARG(QVariant, area));
        QMetaObject::invokeMethod(t, "userMove", Q_ARG(QVariant, 500));
        QMetaObject::invokeMethod(t, "deliver");
        QCOMPARE(t->property("baseY").toInt(), 532);
        for (int i = 0; i < 10; ++i) {
            QMetaObject::invokeMethod(t, "place", Q_ARG(QVariant, area));
            QMetaObject::invokeMethod(t, "deliver");
        }
        QVariant left;
        QMetaObject::invokeMethod(t, "leave", Q_RETURN_ARG(QVariant, left));
        QCOMPARE(left.toInt(), 532);
    }

    void theaterEnterLeaveRoundTripsWithoutDrift()
    {
        QObject *t = m_geometry.get();
        const auto area = rect(0, 40, 1920, 1040); // top taskbar
        QMetaObject::invokeMethod(t, "reset", Q_ARG(QVariant, 200));
        for (int round = 0; round < 10; ++round) {
            QMetaObject::invokeMethod(t, "enter", Q_ARG(QVariant, area));
            QMetaObject::invokeMethod(t, "place", Q_ARG(QVariant, area));
            QMetaObject::invokeMethod(t, "deliver");
            QVariant left;
            QMetaObject::invokeMethod(t, "leave", Q_RETURN_ARG(QVariant, left));
            QCOMPARE(left.toInt(), 200);
        }
    }

    // Finding 1: only a restore to the remembered normal rectangle may take
    // a pending fit; a snap (or no remembered rectangle) keeps its size.
    void pendingFitOnlyAfterAPlainRestore()
    {
        const auto normal = rect(300, 200, 705, 1253);
        auto is = [&](const QVariantMap &current, const QVariant &n) {
            QVariant r;
            QMetaObject::invokeMethod(m_geometry.get(), "restoreOf", Q_RETURN_ARG(QVariant, r),
                                      Q_ARG(QVariant, current), Q_ARG(QVariant, n));
            return r.toBool();
        };
        QVERIFY(is(normal, normal));
        QVERIFY(is(rect(301, 199, 705, 1254), normal)); // native rounding
        QVERIFY(!is(rect(0, 0, 1280, 1392), normal));   // Win+Left snap
        QVERIFY(!is(rect(1280, 0, 1280, 696), normal)); // quarter snap
        QVERIFY(!is(normal, QVariant()));
    }

    // Finding 3: one deadline per file, anchored at the first fit; rotation
    // and a resized (or missing) holder never re-fit.
    void refitDeadlineIsAnchoredAndRespectsUserChoices()
    {
        auto refit = [&](const QVariant &fit, int w, int h, double now, double deadline,
                         const QVariant &held) {
            QVariant r;
            QMetaObject::invokeMethod(m_geometry.get(), "refit", Q_RETURN_ARG(QVariant, r),
                                      Q_ARG(QVariant, fit), Q_ARG(QVariant, w), Q_ARG(QVariant, h),
                                      Q_ARG(QVariant, now), Q_ARG(QVariant, deadline),
                                      Q_ARG(QVariant, held));
            return r.toBool();
        };
        const QVariantMap fit{{"videoWidth", 1280}, {"videoHeight", 720}, {"width", 1280}, {"height", 720}};
        const QVariantMap held{{"width", 1280}, {"height", 721}};
        const double t0 = 1000, deadline = t0 + 5000;
        QVERIFY(refit(fit, 3840, 2160, t0 + 4000, deadline, held));
        // A re-fit records a new fit but keeps the file's deadline.
        const QVariantMap refitted{{"videoWidth", 3840}, {"videoHeight", 2160}, {"width", 2227}, {"height", 1253}};
        const QVariantMap heldNow{{"width", 2227}, {"height", 1253}};
        QVERIFY(refit(refitted, 1920, 1080, t0 + 4900, deadline, heldNow));
        QVERIFY(!refit(refitted, 1920, 1080, t0 + 6000, deadline, heldNow));
        QVERIFY(!refit(fit, 720, 1280, t0 + 100, deadline, held));        // rotation
        QVERIFY(!refit(fit, 1280, 720, t0 + 100, deadline, held));        // unchanged
        QVERIFY(!refit(fit, 3840, 2160, t0 + 100, deadline,
                       QVariantMap{{"width", 900}, {"height", 600}}));     // user resized
        QVERIFY(!refit(fit, 3840, 2160, t0 + 100, deadline, QVariant()));  // theater / maximized
        QVERIFY(!refit(QVariant(), 3840, 2160, t0 + 100, deadline, held));   // cancelRefit() (aspect, Alt+0/1/2)
    }

    // Finding 5: the screen with the greatest overlap wins; a restored
    // rectangle is shrunk and moved onto its work area.
    void savedRectUsesTheScreenItOverlapsMost()
    {
        const QVariantList screens{rect(0, 0, 2560, 1440), rect(2560, 0, 1920, 1080)};
        auto best = [&](const QVariantMap &r) {
            QVariant i;
            QMetaObject::invokeMethod(m_geometry.get(), "best", Q_RETURN_ARG(QVariant, i),
                                      Q_ARG(QVariant, r), Q_ARG(QVariant, screens));
            return i.toInt();
        };
        QCOMPARE(best(rect(2300, 100, 1600, 900)), 1); // mostly on the right one
        QCOMPARE(best(rect(1500, 100, 1600, 900)), 0);
        QCOMPARE(best(rect(9000, 100, 800, 600)), -1);
        QCOMPARE(best(rect(2400, 100, 300, 600)), -1); // under 200 px on both
        const auto placed = call("placeOn", {rect(3000, -200, 2500, 1300), rect(2560, 0, 1920, 1040)});
        QCOMPARE(placed.value("x").toInt(), 2560);
        QCOMPARE(placed.value("y").toInt(), 0);
        QCOMPARE(placed.value("width").toInt(), 1920);
        QCOMPARE(placed.value("height").toInt(), 1040);
    }
};

QTEST_GUILESS_MAIN(TestWindowGeometry)
#include "test_windowgeometry.moc"

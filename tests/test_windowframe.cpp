// src/platform/WindowFrameMath.h: the Windows custom-frame hit-testing and
// maximized placement NativeWindowWin32's window procedure uses. Pure math;
// no window is created.
#include <QtTest>

#include "platform/WindowFrameMath.h"

using WindowFrame::Hit;
using WindowFrame::Rect;

class TestWindowFrame : public QObject
{
    Q_OBJECT

private slots:
    void bordersAndCorners_data();
    void bordersAndCorners();
    void maximizedWindowHasNoBorders();
    void maximizeButton();
    void borderWinsOverMaximizeButton();
    void hiddenCaptionHasNoButton();
    void toScreenScalesFromTheWindowOrigin();
    void maximizedIsTheWorkArea();
    void autoHideTaskbarLeavesItsEdge();
    void autoHideIgnoredWhereAVisibleTaskbarIs();
    void maximizePlacementVersusOtherMoves();
    void monitorWithoutTaskbarGetsTheDisplayGuard();
    void captionButtonClick();
    void captionButtonReleaseOffTheButtonCancels();
    void captionButtonLeavingCancelsThePress();
    void captionButtonInterruptionClearsEverything();
};

namespace {
// 1000x600 window at (100, 50).
const Rect kWindow{100, 50, 1100, 650};
// Maximize: the middle of three trailing 46x32 caption buttons.
const Rect kButton{1100 - 92, 50, 1100 - 46, 82};
} // namespace

void TestWindowFrame::bordersAndCorners_data()
{
    QTest::addColumn<int>("x");
    QTest::addColumn<int>("y");
    QTest::addColumn<int>("hit");
    QTest::newRow("top-left") << 100 << 50 << int(Hit::TopLeft);
    QTest::newRow("top-right") << 1099 << 57 << int(Hit::TopRight);
    QTest::newRow("bottom-left") << 107 << 649 << int(Hit::BottomLeft);
    QTest::newRow("bottom-right") << 1099 << 649 << int(Hit::BottomRight);
    QTest::newRow("top") << 600 << 50 << int(Hit::Top);
    QTest::newRow("bottom") << 600 << 642 << int(Hit::Bottom);
    QTest::newRow("left") << 107 << 300 << int(Hit::Left);
    QTest::newRow("right") << 1092 << 300 << int(Hit::Right);
    QTest::newRow("inside the border") << 108 << 58 << int(Hit::Client);
    QTest::newRow("centre") << 600 << 300 << int(Hit::Client);
    QTest::newRow("outside") << 99 << 300 << int(Hit::Client);
    QTest::newRow("right edge is exclusive") << 1100 << 300 << int(Hit::Client);
}

void TestWindowFrame::bordersAndCorners()
{
    QFETCH(int, x);
    QFETCH(int, y);
    QFETCH(int, hit);
    QCOMPARE(int(WindowFrame::hitTest(x, y, kWindow, 8, true, {})), hit);
}

void TestWindowFrame::maximizedWindowHasNoBorders()
{
    // Maximized: the edge is the screen edge; the caption starts at row 0.
    QCOMPARE(WindowFrame::hitTest(100, 50, kWindow, 8, false, {}), Hit::Client);
    QCOMPARE(WindowFrame::hitTest(600, 649, kWindow, 8, false, {}), Hit::Client);
    QCOMPARE(WindowFrame::hitTest(kButton.left, kButton.top, kWindow, 8, false, kButton),
             Hit::MaximizeButton);
}

void TestWindowFrame::maximizeButton()
{
    QCOMPARE(WindowFrame::hitTest(kButton.left + 20, 70, kWindow, 8, true, kButton),
             Hit::MaximizeButton);
    QCOMPARE(WindowFrame::hitTest(kButton.left - 1, 70, kWindow, 8, true, kButton), Hit::Client);
    QCOMPARE(WindowFrame::hitTest(kButton.right, 70, kWindow, 8, true, kButton), Hit::Client);
    QCOMPARE(WindowFrame::hitTest(kButton.left + 20, kButton.bottom, kWindow, 8, true, kButton),
             Hit::Client);
}

void TestWindowFrame::borderWinsOverMaximizeButton()
{
    // The top 8 px over the caption buttons resize, as on native windows.
    QCOMPARE(WindowFrame::hitTest(kButton.left + 20, 57, kWindow, 8, true, kButton), Hit::Top);
    QCOMPARE(WindowFrame::hitTest(kButton.left + 20, 58, kWindow, 8, true, kButton),
             Hit::MaximizeButton);
}

void TestWindowFrame::hiddenCaptionHasNoButton()
{
    QCOMPARE(WindowFrame::hitTest(kButton.left + 20, 70, kWindow, 8, true, Rect{}), Hit::Client);
}

void TestWindowFrame::toScreenScalesFromTheWindowOrigin()
{
    // 150%: logical (954, 0, 46, 32) in a window at physical (100, 50).
    const Rect r = WindowFrame::toScreen(kWindow, 954, 0, 46, 32, 1.5);
    QCOMPARE(r, (Rect{100 + 1431, 50, 100 + 1500, 50 + 48}));
    QVERIFY(WindowFrame::toScreen(kWindow, 10, 10, 0, 32, 1.0).isEmpty());
    // Negative window origin (monitor left of the primary).
    const Rect left = WindowFrame::toScreen(Rect{-1920, 0, -920, 600}, 10, 0, 46, 32, 1.0);
    QCOMPARE(left, (Rect{-1910, 0, -1864, 32}));
}

void TestWindowFrame::maximizedIsTheWorkArea()
{
    const Rect monitor{0, 0, 2560, 1440};
    const Rect work{0, 0, 2560, 1392}; // bottom taskbar
    QCOMPARE(WindowFrame::maximizedRect(monitor, work, 0), work);
    // Taskbar on top, secondary monitor at negative x.
    const Rect monitor2{-1920, 0, 0, 1080};
    const Rect work2{-1920, 48, 0, 1080};
    QCOMPARE(WindowFrame::maximizedRect(monitor2, work2, 0), work2);
}

void TestWindowFrame::autoHideTaskbarLeavesItsEdge()
{
    const Rect monitor{0, 0, 1920, 1080};
    const Rect r = WindowFrame::maximizedRect(monitor, monitor, WindowFrame::EdgeBottom);
    QCOMPARE(r, (Rect{0, 0, 1920, 1080 - WindowFrame::kAutoHideReserve}));
    // Never the exact display size (G-SYNC full-screen classification).
    QVERIFY(!(r == monitor));
    const Rect left = WindowFrame::maximizedRect(monitor, monitor, WindowFrame::EdgeLeft);
    QCOMPARE(left, (Rect{WindowFrame::kAutoHideReserve, 0, 1920, 1080}));
}

void TestWindowFrame::autoHideIgnoredWhereAVisibleTaskbarIs()
{
    const Rect monitor{0, 0, 1920, 1080};
    const Rect work{0, 0, 1920, 1032};
    QCOMPARE(WindowFrame::maximizedRect(monitor, work, WindowFrame::EdgeBottom), work);
}

void TestWindowFrame::maximizePlacementVersusOtherMoves()
{
    const Rect maximized{0, 0, 1920, 1032};
    // Windows' default maximize rect hangs its sizing borders off-screen.
    QVERIFY(WindowFrame::isMaximizePlacement(Rect{-8, -8, 1928, 1040}, maximized));
    // Qt's own correction: work-area size at the monitor origin.
    QVERIFY(WindowFrame::isMaximizePlacement(Rect{0, 0, 1920, 1032}, maximized));
    // Restoring the normal rectangle (e.g. leaving fullscreen while still
    // zoomed) must not be pinned to the work area.
    QVERIFY(!WindowFrame::isMaximizePlacement(Rect{200, 100, 1480, 820}, maximized));
}

void TestWindowFrame::monitorWithoutTaskbarGetsTheDisplayGuard()
{
    // A secondary monitor without a taskbar: the work area is the display.
    // Never maximize to exactly the display size (G-SYNC full-screen
    // classification; Qt would also report the window as FullScreen).
    const Rect monitor{1920, 0, 3840, 1080};
    const Rect r = WindowFrame::maximizedRect(monitor, monitor, 0);
    QCOMPARE(r, (Rect{1920, 0, 3840, 1081}));
    // Qt's work-area-sized correction is still recognised as the maximize,
    // so it is pinned back to the guarded rectangle instead of winning.
    QVERIFY(WindowFrame::isMaximizePlacement(monitor, monitor));
    QVERIFY(WindowFrame::isMaximizePlacement(r, monitor));
}

void TestWindowFrame::captionButtonClick()
{
    WindowFrame::CaptionButton b;
    b.move(true);
    QVERIFY(b.hovered && !b.pressed);
    b.press();
    QVERIFY(b.pressed);
    QVERIFY(b.release(true));
    QVERIFY(b.hovered && !b.pressed);
    // A release without a press (press began elsewhere) is not a click.
    QVERIFY(!b.release(true));
}

void TestWindowFrame::captionButtonReleaseOffTheButtonCancels()
{
    WindowFrame::CaptionButton b;
    b.press();
    QVERIFY(!b.release(false));
    QVERIFY(!b.hovered && !b.pressed);
}

void TestWindowFrame::captionButtonLeavingCancelsThePress()
{
    WindowFrame::CaptionButton b;
    b.press();
    b.move(false);  // dragged off the button
    b.move(true);   // and back
    QVERIFY(b.hovered && !b.pressed);
    QVERIFY(!b.release(true));
}

void TestWindowFrame::captionButtonInterruptionClearsEverything()
{
    WindowFrame::CaptionButton b;
    b.press();
    b.cancel();     // capture change, deactivation, region withdrawn
    QVERIFY(b == WindowFrame::CaptionButton{});
    QVERIFY(!b.release(true));
}

QTEST_APPLESS_MAIN(TestWindowFrame)
#include "test_windowframe.moc"

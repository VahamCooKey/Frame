// Offscreen only: raiseToFront() must restore a minimized window before it
// asks for activation, and must leave a hidden (closing) window alone.
#include <QQuickWindow>
#include <QtTest>

#include "platform/NativeWindowBase.h"

namespace {
// Fakes the platform-only members; raiseToFront() is the base under test.
class FakeNative final : public NativeWindowBase {
public:
    void setFullscreenWindow(bool, int, int, int, int) override {}
    QString openMediaFileDialog() const override { return {}; }
    QStringList openMediaFilesDialog() const override { return {}; }
    QString openShaderFileDialog() const override { return {}; }
    QString openSubtitleFileDialog() const override { return {}; }
    QString openFolderDialog() const override { return {}; }
    bool animationsEnabled() const override { return false; }
    void setPlaybackActive(bool, bool) override {}
};
}

class TestRaiseToFront final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("offscreen"));
    }
    void restoresBeforeActivating()
    {
        QQuickWindow window;
        window.setGeometry(0, 0, 160, 90);
        FakeNative native;
        native.attach(&window);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        // Offscreen activates on show and minimizing does not deactivate, so
        // hand activation to another window first to see a real transition.
        QQuickWindow other;
        other.setGeometry(200, 0, 160, 90);
        other.show();
        QVERIFY(QTest::qWaitForWindowExposed(&other));
        other.requestActivate();
        QTRY_VERIFY(other.isActive());
        QVERIFY(!window.isActive());
        window.setWindowStates(Qt::WindowMinimized);
        QTRY_VERIFY(window.windowStates() & Qt::WindowMinimized);
        bool minimizedWhenActive = false;
        connect(&window, &QWindow::activeChanged, this, [&] {
            if (window.isActive()) minimizedWhenActive = window.windowStates() & Qt::WindowMinimized;
        });
        native.raiseToFront("test");
        QVERIFY(!(window.windowStates() & Qt::WindowMinimized)); // restored synchronously
        QTRY_VERIFY(window.isActive());
        QVERIFY(!minimizedWhenActive);
    }
    void leavesClosingWindowAlone()
    {
        QQuickWindow window;
        FakeNative native;
        native.attach(&window);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.close();
        window.setWindowStates(Qt::WindowMinimized);
        native.raiseToFront("test");
        QVERIFY(!window.isVisible());
        QVERIFY(window.windowStates() & Qt::WindowMinimized);
    }
};

QTEST_MAIN(TestRaiseToFront)
#include "test_raisetofront.moc"

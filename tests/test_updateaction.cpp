// The update action shared by Settings → Updates and the About panel
// (right-click → Check for updates), and the About panel's update section
// itself (AboutUpdateSection.qml, the file main.qml's aboutBox shows). Loaded
// with a stand-in ReleaseChecker in a hidden window on Qt's offscreen
// platform; nothing is shown.
#include <QtTest>
#include <QFile>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <memory>

class FakeChecker final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString mode MEMBER mode NOTIFY changed)
    Q_PROPERTY(QString latestVersion MEMBER latestVersion NOTIFY changed)
    Q_PROPERTY(QString packageKey MEMBER packageKey NOTIFY changed)
    Q_PROPERTY(bool updateAvailable MEMBER updateAvailable NOTIFY changed)
    Q_PROPERTY(bool packageUnavailable MEMBER packageUnavailable NOTIFY changed)
    Q_PROPERTY(bool readyToInstall MEMBER readyToInstall NOTIFY changed)
    Q_PROPERTY(bool downloading MEMBER downloading NOTIFY changed)
    Q_PROPERTY(double downloadProgress MEMBER downloadProgress NOTIFY changed)
    Q_PROPERTY(bool installing MEMBER installing NOTIFY changed)
    Q_PROPERTY(bool downloadQueued MEMBER downloadQueued NOTIFY changed)
    Q_PROPERTY(bool installLaunchFailed MEMBER installLaunchFailed NOTIFY changed)
    Q_PROPERTY(bool checking MEMBER checking NOTIFY changed)
    Q_PROPERTY(QString status MEMBER status NOTIFY changed)
public:
    QString mode = QStringLiteral("notify");
    QString latestVersion = QStringLiteral("1.2.0");
    QString packageKey = QStringLiteral("key-1");
    bool updateAvailable = false;
    bool packageUnavailable = false;
    bool readyToInstall = false;
    bool downloading = false;
    double downloadProgress = -1;
    bool installing = false;
    bool downloadQueued = false;
    bool installLaunchFailed = false;
    bool checking = false;
    QString status;
    QStringList calls;
    void set(std::initializer_list<std::pair<const char *, QVariant>> values)
    {
        for (const auto &[name, value] : values) QVERIFY(setProperty(name, value));
        emit changed();
    }
    Q_INVOKABLE void downloadNow(const QString &expected = {}) { calls << QStringLiteral("download:") + expected; }
    Q_INVOKABLE void cancelDownload() { calls << QStringLiteral("cancel"); }
    Q_INVOKABLE void openReleases() { calls << QStringLiteral("releases"); }
    Q_INVOKABLE bool installNow(const QString & = {}) { calls << QStringLiteral("bypass"); return false; }
    Q_INVOKABLE void check() { calls << QStringLiteral("check"); }
    // What UpdateHandoff::install does with a refusal (ReleaseChecker::report).
    Q_INVOKABLE void report(const QString &message) { status = message; emit changed(); }
signals:
    void changed();
};

class TestUpdateAction : public QObject {
    Q_OBJECT
    QTemporaryDir m_module;
    FakeChecker m_checker;
    QQmlEngine *m_engine = nullptr;
    std::unique_ptr<QObject> m_root;
    QQuickItem *m_action = nullptr;
    QQuickItem *m_section = nullptr;

    QQuickItem *sectionItem(const char *name) const
    {
        return m_section->findChild<QQuickItem *>(QLatin1String(name));
    }
    QString label() const { return m_action->property("label").toString(); }
    bool relevant() const { return m_action->property("relevant").toBool(); }
    QStringList installs() const { return m_root->property("installs").toStringList(); }
    void activate() { QVERIFY(QMetaObject::invokeMethod(m_action, "press")); }
    void reset()
    {
        m_checker.calls.clear();
        m_root->setProperty("installs", QStringList());
        m_root->setProperty("refusal", QString());
        m_section->setWidth(400);
        m_checker.set({{"mode", "notify"}, {"updateAvailable", false}, {"packageUnavailable", false},
                       {"readyToInstall", false}, {"downloading", false}, {"downloadProgress", -1.0},
                       {"installing", false}, {"downloadQueued", false}, {"installLaunchFailed", false},
                       {"checking", false}, {"status", QString()}});
    }

private slots:
    void initTestCase()
    {
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("offscreen"));
        QVERIFY(m_module.isValid());
        // The component and the controls it draws with, as a local module.
        for (const char *name : {"UpdateAction.qml", "AboutUpdateSection.qml", "FlatButton.qml", "Colors.qml", "Fonts.qml"})
            QVERIFY(QFile::copy(QStringLiteral(FRAME_QML_DIR "/") + QLatin1String(name), m_module.filePath(QLatin1String(name))));
        QFile qmldir(m_module.filePath("qmldir"));
        QVERIFY(qmldir.open(QIODevice::WriteOnly));
        qmldir.write("singleton Colors 1.0 Colors.qml\nsingleton Fonts 1.0 Fonts.qml\n"
                     "FlatButton 1.0 FlatButton.qml\nUpdateAction 1.0 UpdateAction.qml\n"
                     "AboutUpdateSection 1.0 AboutUpdateSection.qml\n");
        qmldir.close();
        // Stands in for main.qml: installs go through installFrameUpdate,
        // whose UpdateHandoff reports a refusal to the checker's status.
        QFile harness(m_module.filePath("Harness.qml"));
        QVERIFY(harness.open(QIODevice::WriteOnly));
        harness.write("import QtQuick\nimport QtQuick.Window\n"
                      "Window {\n  width: 480; height: 360; visible: false\n"
                      "  property var installs: []\n"
                      "  property string refusal: ''\n"
                      "  function installFrameUpdate(args, expectedPackage) {\n"
                      "    installs = installs.concat([JSON.stringify(args) + '|' + (expectedPackage || '')])\n"
                      "    if (refusal !== '') { ReleaseChecker.report(refusal); return false }\n"
                      "    return true }\n"
                      "  UpdateAction { objectName: 'action' }\n"
                      "  AboutUpdateSection { objectName: 'section'; y: 60; width: 400 }\n}\n");
        harness.close();

        m_engine = new QQmlEngine(this);
        m_engine->rootContext()->setContextProperty(QStringLiteral("ReleaseChecker"), &m_checker);
        QQmlComponent component(m_engine, QUrl::fromLocalFile(m_module.filePath("Harness.qml")));
        m_root.reset(component.create());
        QVERIFY2(m_root, qPrintable(component.errorString()));
        QVERIFY(qobject_cast<QQuickWindow *>(m_root.get()));
        QVERIFY(!qobject_cast<QQuickWindow *>(m_root.get())->isVisible());
        m_action = m_root->findChild<QQuickItem *>(QStringLiteral("action"));
        QVERIFY(m_action);
        m_section = m_root->findChild<QQuickItem *>(QStringLiteral("section"));
        QVERIFY(m_section);
    }

    void cleanupTestCase() { m_root.reset(); }

    void init() { reset(); }

    void nothingToOfferIsHidden()
    {
        QVERIFY(!relevant());
        QVERIFY(!m_action->property("visible").toBool());
        activate();
        QVERIFY(m_checker.calls.isEmpty());
        QVERIFY(installs().isEmpty());
    }

    void fullyOfflineOffersNothing()
    {
        m_checker.set({{"mode", "offline"}, {"updateAvailable", true}, {"readyToInstall", true}});
        QVERIFY(!relevant());
        QVERIFY(!m_action->isEnabled());
        activate();
        QVERIFY(m_checker.calls.isEmpty());
        QVERIFY(installs().isEmpty());
    }

    void availableDownloadsTheShownPackage_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("notify") << "notify";
        QTest::newRow("automatic") << "automatic";
    }
    void availableDownloadsTheShownPackage()
    {
        QFETCH(QString, mode);
        m_checker.set({{"mode", mode}, {"updateAvailable", true}});
        QVERIFY(relevant());
        QVERIFY(m_action->isEnabled());
        QCOMPARE(label(), QStringLiteral("Download now"));
        QCOMPARE(m_action->property("heading").toString(), QStringLiteral("Update download"));
        QCOMPARE(m_action->property("detail").toString(), QStringLiteral("Frame 1.2.0"));
        activate();
        QCOMPARE(m_checker.calls, QStringList{QStringLiteral("download:key-1")});
    }

    void downloadingShowsProgressAndCancels()
    {
        m_checker.set({{"updateAvailable", true}, {"downloading", true}, {"downloadProgress", 0.426}});
        QCOMPARE(label(), QStringLiteral("Cancel download"));
        QCOMPARE(m_action->property("detail").toString(), QStringLiteral("42% downloaded"));
        activate();
        QCOMPARE(m_checker.calls, QStringList{QStringLiteral("cancel")});
    }

    void readyInstallsThroughTheWindowHandoff()
    {
        m_checker.set({{"updateAvailable", true}, {"readyToInstall", true}});
        QCOMPARE(label(), QStringLiteral("Install now"));
        QCOMPARE(m_action->property("heading").toString(), QStringLiteral("Ready to install"));
        activate();
        // installFrameUpdate([]) adds --resume for the playing video and
        // applies the other-window guard; never ReleaseChecker.installNow.
        QCOMPARE(installs(), QStringList{QStringLiteral("[]|key-1")});
        QVERIFY(m_checker.calls.isEmpty());
    }

    void installingIsInert()
    {
        m_checker.set({{"updateAvailable", true}, {"readyToInstall", true}, {"installing", true}});
        QVERIFY(relevant());
        QCOMPARE(label(), QStringLiteral("Preparing…"));
        QVERIFY(!m_action->isEnabled());
        activate();
        QVERIFY(installs().isEmpty());
        QVERIFY(m_checker.calls.isEmpty());
    }

    void unsupportedPackageOpensTheDownloadPage()
    {
        m_checker.set({{"packageUnavailable", true}});
        QVERIFY(relevant());
        QCOMPARE(label(), QStringLiteral("Open download page"));
        QCOMPARE(m_action->property("heading").toString(), QStringLiteral("Update available"));
        activate();
        QCOMPARE(m_checker.calls, QStringList{QStringLiteral("releases")});
    }

    void queuedDownloadShowsItWasAccepted()
    {
        m_checker.set({{"updateAvailable", true}, {"downloadQueued", true}});
        QCOMPARE(label(), QStringLiteral("Waiting…"));
        QVERIFY(!m_action->isEnabled());
        activate();
        QVERIFY(m_checker.calls.isEmpty());
    }

    void installerThatWouldNotOpenOffersTheDownloadPage()
    {
        m_checker.set({{"updateAvailable", true}, {"readyToInstall", true}, {"installLaunchFailed", true}});
        QCOMPARE(label(), QStringLiteral("Open download page"));
        activate();
        QCOMPARE(m_checker.calls, QStringList{QStringLiteral("releases")});
        QVERIFY(installs().isEmpty());
    }

    // ---- The About panel section (right-click → Check for updates) ----

    void aboutCheckLeadsToDownloadAndInstall()
    {
        auto *check = sectionItem("aboutUpdateButton");
        auto *button = sectionItem("aboutUpdateActionButton");
        auto *row = sectionItem("aboutUpdateActionRow");
        QVERIFY(check && button && row);
        QVERIFY(!row->isVisible());
        QVERIFY(check->property("primary").toBool());
        QVERIFY(QMetaObject::invokeMethod(check, "press"));
        QCOMPARE(m_checker.calls, QStringList{QStringLiteral("check")});
        m_checker.calls.clear();

        // The bug: the check found an update but the panel had no button.
        m_checker.set({{"updateAvailable", true}, {"status", QStringLiteral("Version 1.2.0 is available.")}});
        QVERIFY(row->isVisible());
        QVERIFY(button->isVisible());
        QVERIFY(button->isEnabled());
        QVERIFY(button->property("primary").toBool());
        QVERIFY(!check->property("primary").toBool());
        QCOMPARE(button->property("label").toString(), QStringLiteral("Download now"));
        QVERIFY(row->height() >= 34);
        QVERIFY(QMetaObject::invokeMethod(button, "press"));
        QCOMPARE(m_checker.calls, QStringList{QStringLiteral("download:key-1")});

        m_checker.set({{"readyToInstall", true}});
        QCOMPARE(button->property("label").toString(), QStringLiteral("Install now"));
        QVERIFY(QMetaObject::invokeMethod(button, "press"));
        QCOMPARE(installs(), QStringList{QStringLiteral("[]|key-1")});
    }

    void aboutShowsAnInstallRefusalInThePanel()
    {
        // The HUD sits under the panel, so the refusal must reach the
        // panel's own status line.
        const QString refusal = QStringLiteral("Finish playback in the other Frame window before installing.");
        m_root->setProperty("refusal", refusal);
        m_checker.set({{"updateAvailable", true}, {"readyToInstall", true},
                       {"status", QStringLiteral("Version 1.2.0 is ready to install.")}});
        QVERIFY(QMetaObject::invokeMethod(sectionItem("aboutUpdateActionButton"), "press"));
        auto *status = sectionItem("aboutUpdateStatus");
        QVERIFY(status && status->isVisible());
        QCOMPARE(status->property("text").toString(), refusal);
    }

    void aboutNeverShowsTwoDownloadPageButtons_data()
    {
        QTest::addColumn<bool>("launchFailed");
        QTest::newRow("no package") << false;
        QTest::newRow("installer would not open") << true;
    }
    void aboutNeverShowsTwoDownloadPageButtons()
    {
        QFETCH(bool, launchFailed);
        if (launchFailed) m_checker.set({{"updateAvailable", true}, {"readyToInstall", true}, {"installLaunchFailed", true}});
        else m_checker.set({{"packageUnavailable", true}});
        QVERIFY(!sectionItem("aboutUpdateActionRow")->isVisible());
        QVERIFY(sectionItem("aboutReleasesButton")->property("primary").toBool());
        QVERIFY(!sectionItem("aboutUpdateButton")->property("primary").toBool());
    }

    void aboutStacksTheActionWhenNarrow()
    {
        // Mini player: a 240 px window gives the panel 152 px inside.
        m_section->setWidth(152);
        m_checker.set({{"updateAvailable", true}, {"downloading", true}, {"downloadProgress", 0.5}});
        auto *row = sectionItem("aboutUpdateActionRow");
        auto *button = sectionItem("aboutUpdateActionButton");
        auto *detail = sectionItem("aboutUpdateDetail");
        QVERIFY(row->property("stacked").toBool());
        QCOMPARE(button->width(), 152.0);
        QCOMPARE(button->x(), 0.0);
        QCOMPARE(detail->width(), 152.0);
        QVERIFY(button->y() >= detail->height());
        QVERIFY(row->height() >= button->y() + button->height());
        m_section->setWidth(400);
        QVERIFY(!row->property("stacked").toBool());
        QVERIFY(detail->width() > 60);
        QCOMPARE(button->x() + button->width(), 400.0);
    }

    void aboutRevealsTheOutcomeOfACheck()
    {
        QTest::qWait(0); // Drop reveals queued by earlier cases.
        QSignalSpy revealed(m_section, SIGNAL(revealRequested(QQuickItem*)));
        QVERIFY(revealed.isValid());
        m_checker.set({{"status", QStringLiteral("Checking GitHub Releases…")}, {"checking", true}});
        QTRY_COMPARE(revealed.size(), 1);
        QCOMPARE(revealed.last().at(0).value<QQuickItem *>(), sectionItem("aboutUpdateStatus"));
        m_checker.set({{"status", QStringLiteral("Version 1.2.0 is available.")}, {"checking", false},
                       {"updateAvailable", true}});
        QTRY_COMPARE(revealed.size(), 2);
        QCOMPARE(revealed.last().at(0).value<QQuickItem *>(), sectionItem("aboutUpdateActionRow"));
        // Download progress does not keep pulling the panel around.
        m_checker.set({{"downloading", true}, {"downloadProgress", 0.1}});
        QTRY_COMPARE(revealed.size(), 3);
        m_checker.set({{"downloadProgress", 0.2}, {"status", QStringLiteral("Downloading… 20%")}});
        QTest::qWait(50);
        QCOMPARE(revealed.size(), 3);
    }

    void mainWindowUsesTheAboutSection()
    {
        // main.qml's aboutBox must show this section and reveal it after a
        // right-click check; removing either should fail here.
        QFile main(QStringLiteral(FRAME_QML_DIR "/main.qml"));
        QVERIFY(main.open(QIODevice::ReadOnly));
        const QString source = QString::fromUtf8(main.readAll());
        const qsizetype about = source.indexOf(QStringLiteral("id: aboutBox"));
        QVERIFY(about >= 0);
        const qsizetype section = source.indexOf(QStringLiteral("AboutUpdateSection {"), about);
        QVERIFY(section > about);
        QVERIFY(source.indexOf(QStringLiteral("id: aboutUpdates"), section) > section);
        const qsizetype handler = source.indexOf(QStringLiteral("name === \"app-check-updates\""));
        QVERIFY(handler >= 0);
        const qsizetype nextHandler = source.indexOf(QStringLiteral("} else if (name ==="), handler + 1);
        const QString body = source.mid(handler, nextHandler - handler);
        QVERIFY(body.contains(QStringLiteral("aboutBox.visible = true")));
        QVERIFY(body.contains(QStringLiteral("ReleaseChecker.check()")));
        QVERIFY(body.contains(QStringLiteral("aboutUpdates.revealUpdate")));
    }
};

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    TestUpdateAction test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_updateaction.moc"

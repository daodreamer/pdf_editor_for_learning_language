#include "testsupport.h"
#include "apphub.h"
#include "documenttabs.h"
#include "pdfworker.h"
#include "shellstate.h"
#include "singleinstance.h"

#include <QElapsedTimer>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <memory>

// Tabs, several windows and handing files to a running instance (docs/ARCHITECTURE.md
// "标签页与多窗口").
class TabsTests : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> caseWorkspace;
    static QUrl fixture(const char* name) { return QUrl::fromLocalFile(QStringLiteral(LANGLERN_FIXTURES "/") + QString::fromLatin1(name)); }
    // An application hub whose windows are Main.qml, as in main.cpp.
    struct App {
        AppHub hub;
        QQmlApplicationEngine engine;
        App() {
            hub.setWindowFactory([this](ShellState* tab, std::optional<QPointF> position) { return load(tab, position); });
        }
        QQuickWindow* load(ShellState* tab, std::optional<QPointF> position = std::nullopt) {
            engine.setInitialProperties({{"shell", QVariant::fromValue(tab)}, {"hub", QVariant::fromValue(&hub)}});
            const auto before = engine.rootObjects().size();
            engine.loadFromModule("Langlern.Shell", "Main");
            if (engine.rootObjects().size() <= before) return nullptr;
            auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().last());
            if (window && position) window->setPosition(position->toPoint());
            if (window) window->show();
            return window;
        }
        // Closes every window the way the user would; the tabs save and close in the background.
        bool closeAll() {
            for (auto* window : hub.windows()) window->close();
            QElapsedTimer timer; timer.start();
            while (hub.windowCount() > 0 && timer.elapsed() < 15000) QTest::qWait(20);
            return hub.windowCount() == 0;
        }
    };
private slots:
    void init() { caseWorkspace = std::make_unique<QTemporaryDir>(); setTestEnvironment("LANGLERN_WORKSPACE_DIR", caseWorkspace->path()); }

    // Every tab's PDFium work runs on the one shared thread; closing one tab leaves the others
    // working, and the thread ends with the last document.
    void tabsSharePdfiumThread() {
        QCOMPARE(PdfThread::users(), 0);
        {
            auto first = std::make_unique<ShellState>();
            ShellState second;
            QCOMPARE(PdfThread::users(), 2);
            first->selectFile(fixture("text.pdf"));
            second.selectFile(fixture("scan.pdf"));
            QTRY_VERIFY_WITH_TIMEOUT(first->pageCount() > 0 && !first->pageImage().isNull(), 10000);
            QTRY_VERIFY_WITH_TIMEOUT(second.pageCount() > 0 && !second.pageImage().isNull(), 10000);
            QSignalSpy closed(first.get(), &ShellState::documentClosed);
            first->beginShutdown();
            QTRY_VERIFY_WITH_TIMEOUT(first->shutdownComplete(), 10000);
            QVERIFY(!closed.isEmpty());
            first.reset();
            QCOMPARE(PdfThread::users(), 1);
            // The remaining document still renders after the other one closed.
            second.setRenderWidth(900);
            QTRY_VERIFY_WITH_TIMEOUT(!second.busy() && second.pageImage().width() >= 900, 10000);
        }
        QCOMPARE(PdfThread::users(), 0);
    }

    void tabModelKeepsFrontTab() {
        ShellState a, b, c;
        DocumentTabs tabs;
        QSignalSpy current(&tabs, &DocumentTabs::currentChanged);
        tabs.insert(0, &a, true);
        tabs.insert(-1, &b, false);
        QCOMPARE(tabs.count(), 2);
        QCOMPARE(tabs.current(), &a);
        QVERIFY(a.foreground()); QVERIFY(!b.foreground());
        tabs.insert(0, &c, false); // inserted before the front tab: the same tab stays in front
        QCOMPARE(tabs.current(), &a); QCOMPARE(tabs.currentIndex(), 1);
        tabs.move(1, 2);
        QCOMPARE(tabs.current(), &a); QCOMPARE(tabs.currentIndex(), 2); QCOMPARE(tabs.at(1), &b);
        tabs.setCurrentIndex(1);
        QVERIFY(b.foreground()); QVERIFY(!a.foreground());
        QCOMPARE(tabs.take(1), &b); // the right neighbour comes forward
        QCOMPARE(tabs.current(), &a); QVERIFY(a.foreground());
        QCOMPARE(tabs.take(1), &a); // at the end: the left one
        QCOMPARE(tabs.current(), &c);
        QCOMPARE(tabs.take(0), &c);
        QCOMPARE(tabs.currentIndex(), -1); QCOMPARE(tabs.current(), nullptr);
        QVERIFY(current.size() >= 5);
    }

    void backgroundTabKeepsOnlyVisiblePages() {
        ShellState shell;
        shell.selectFile(fixture("scan.pdf"));
        shell.updateViewport(0, 700, 1000, 1);
        QTRY_VERIFY_WITH_TIMEOUT(shell.pageCount() > 0 && !shell.busy(), 10000);
        const auto budget = shell.model().config.cpuBytes;
        shell.setForeground(false);
        QVERIFY(shell.model().config.cpuBytes <= ReadingConfig::backgroundCpuBytes);
        QVERIFY(!shell.pageImage().isNull()); // the page on screen stays for an instant switch back
        shell.setForeground(true);
        QCOMPARE(shell.model().config.cpuBytes, budget);
    }

    // A PDF goes to the tab already showing it, else the empty front tab, else a new tab.
    void openRoutesToTabs() {
        App app;
        auto* window = app.load(app.hub.createShell());
        QVERIFY(window && showTestWindow(window));
        auto* tabs = app.hub.tabsOf(window);
        QVERIFY(tabs);
        auto* strip = findItem(window->contentItem(), "tabStrip");
        QVERIFY(strip && !strip->isVisible()); // one tab: no strip

        app.hub.openUrl(fixture("text.pdf"));
        QCOMPARE(tabs->count(), 1); // the empty first tab took it
        QTRY_VERIFY_WITH_TIMEOUT(tabs->at(0)->pageCount() > 0, 10000);

        app.hub.openUrl(fixture("scan.pdf"));
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(tabs->at(1)->pageCount() > 0, 10000);
        QVERIFY(strip->isVisible());
        QVERIFY(!tabs->at(0)->foreground() && tabs->at(1)->foreground());
        QCOMPARE(window->title(), QStringLiteral("scan.pdf — LinguaPDF"));

        // Same file again (another spelling of its path): back to its tab, no third tab.
        app.hub.openUrl(QUrl::fromLocalFile(QStringLiteral(LANGLERN_FIXTURES "/../fixtures/text.pdf")));
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 0);

        // Closing a tab saves it and closes its document; the state object goes away afterwards.
        QPointer<ShellState> closing = tabs->at(1);
        app.hub.closeTab(tabs, 1);
        QCOMPARE(tabs->count(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(closing.isNull(), 10000);
        // The last tab only closes its document; the window stays on the library.
        app.hub.closeTab(tabs, 0);
        QCOMPARE(tabs->count(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(tabs->at(0)->selectedUrl().isEmpty(), 10000);
        QVERIFY(app.closeAll());
    }

    // Dragging a tab out of the window makes a second window with the same document state (no
    // reopening); dropping it on the first window brings it back as a tab there.
    void tabMovesBetweenWindows() {
        App app;
        auto* first = app.load(app.hub.createShell());
        QVERIFY(first && showTestWindow(first));
        auto* tabs = app.hub.tabsOf(first);
        app.hub.openUrl(fixture("text.pdf"));
        app.hub.openUrl(fixture("scan.pdf"));
        QCOMPARE(tabs->count(), 2);
        ShellState* moved = tabs->at(1);
        QTRY_VERIFY_WITH_TIMEOUT(moved->pageCount() > 0 && !moved->busy(), 10000);
        moved->goToPage(2);
        const int page = moved->currentPage();
        const auto session = moved->sessionId();

        // Released on the desktop beside the strip: a new window there. (Hosted runners have small
        // screens, so the point stays on screen; over the tab's own window it splits off as well.)
        const QRect screen = first->screen()->availableGeometry();
        const QPointF outside = screen.topLeft() + QPointF(screen.width() * 0.5, screen.height() * 0.4);
        QVERIFY(app.hub.dropTab(tabs, 1, outside));
        QCOMPARE(app.hub.windowCount(), 2);
        QCOMPARE(tabs->count(), 1);
        QQuickWindow* second = nullptr;
        for (auto* window : app.hub.windows()) if (window != first) second = window;
        QVERIFY(second);
        QVERIFY(QTest::qWaitForWindowExposed(second));
        auto* secondTabs = app.hub.tabsOf(second);
        QCOMPARE(secondTabs->count(), 1);
        QCOMPARE(secondTabs->current(), moved);
        QCOMPARE(moved->sessionId(), session); // same open document, not reloaded
        QVERIFY(moved->foreground());
        QTest::qWait(200); // the new window's view reports its viewport
        QVERIFY2(moved->currentPage() == page, qPrintable(QStringLiteral("page %1, expected %2 of %3").arg(moved->currentPage()).arg(page).arg(moved->pageCount())));

        // The only tab of a window has nothing to split off.
        QVERIFY(!app.hub.dropTab(secondTabs, 0, outside + QPointF(50, 0)));

        // Dropped over the first window: it joins its tabs and the empty second window closes.
        // The second window is moved off the first window's centre so the release point is over the
        // first window only.
        const QPointF overFirst = first->frameGeometry().center();
        second->setPosition(first->frameGeometry().bottomRight() + QPoint(40, 40));
        QTRY_VERIFY(!second->frameGeometry().contains(overFirst.toPoint()));
        // With two windows even a window's only tab shows its strip, so it can be dragged back.
        auto* secondStrip = findItem(second->contentItem(), "tabStrip");
        QVERIFY(secondStrip && secondStrip->isVisible());
        QVERIFY(findItem(first->contentItem(), "tabStrip")->isVisible());
        // While dragged over the first window, that window shows where the tab will go.
        app.hub.dragTab(secondTabs, overFirst);
        QVERIFY(tabs->dropHover()); QVERIFY(!secondTabs->dropHover());
        QVERIFY(findItem(first->contentItem(), "tabDropHint")->isVisible());
        app.hub.dragTab(secondTabs, QPointF(second->frameGeometry().center()));
        QVERIFY(!tabs->dropHover()); // back over its own window: no target
        app.hub.dragTab(secondTabs, overFirst);
        QVERIFY(app.hub.dropTab(secondTabs, 0, overFirst));
        QVERIFY(!tabs->dropHover()); // the drop clears the hint
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->current(), moved);
        QPointer<ShellState> alive = moved;
        QTRY_COMPARE_WITH_TIMEOUT(app.hub.windowCount(), 1, 5000);
        QVERIFY(alive);
        QTRY_VERIFY(findItem(first->contentItem(), "tabStrip")->isVisible()); // two tabs again
        QCOMPARE(tabs->current(), moved);
        QCOMPARE(moved->sessionId(), session);
        QVERIFY(app.closeAll());
    }

    // Reordering with the mouse inside the strip.
    void dragReordersTabs() {
        App app;
        auto* window = app.load(app.hub.createShell());
        QVERIFY(window && showTestWindow(window));
        auto* tabs = app.hub.tabsOf(window);
        app.hub.newTab(tabs);
        app.hub.newTab(tabs);
        QCOMPARE(tabs->count(), 3);
        ShellState* firstTab = tabs->at(0);
        QTRY_VERIFY(findItem(window->contentItem(), "tab2"));
        auto* from = findItem(window->contentItem(), "tab0");
        auto* to = findItem(window->contentItem(), "tab2");
        QVERIFY(from && to);
        const QPoint start = from->mapToScene(QPointF(20, from->height() / 2)).toPoint();
        const QPoint end = to->mapToScene(QPointF(to->width() - 50, to->height() / 2)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
        for (int i = 1; i <= 10; ++i) QTest::mouseMove(window, start + (end - start) * i / 10, 10);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
        QCOMPARE(tabs->at(2), firstTab);
        QCOMPARE(tabs->current(), firstTab);
        QCOMPARE(app.hub.windowCount(), 1); // a move inside the strip never detaches
        QVERIFY(app.closeAll());
    }

    void closingWindowClosesEveryTab() {
        App app;
        auto* window = app.load(app.hub.createShell());
        QVERIFY(window && showTestWindow(window));
        auto* tabs = app.hub.tabsOf(window);
        app.hub.openUrl(fixture("text.pdf"));
        app.hub.openUrl(fixture("scan.pdf"));
        QPointer<ShellState> a = tabs->at(0), b = tabs->at(1);
        QTRY_VERIFY_WITH_TIMEOUT(a->storageReady() && b->storageReady(), 10000);
        QVERIFY(app.closeAll());
        QTRY_VERIFY_WITH_TIMEOUT(a.isNull() && b.isNull(), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(PdfThread::users(), 0, 5000);
    }

    void theThemeIsOneForAllTabs() {
        AppHub hub;
        auto* a = hub.createShell();
        auto* b = hub.createShell();
        a->setThemeMode(2);
        QCOMPARE(b->themeMode(), 2);
        QCOMPARE(hub.createShell()->themeMode(), 2);
    }

    void secondInstanceHandsOverFiles() {
        const auto name = QStringLiteral("LinguaPDF-test-%1").arg(QCoreApplication::applicationPid());
        SingleInstance receiver(name);
        QVERIFY(receiver.listen());
        SingleInstance other(name);
        QVERIFY(!other.listen()); // one receiving instance at a time
        QSignalSpy received(&receiver, &SingleInstance::filesReceived);
        const QStringList files{QStringLiteral(LANGLERN_FIXTURES "/text.pdf"), QStringLiteral(LANGLERN_FIXTURES "/scan.pdf")};
        bool forwarded = false;
        // The receiver answers from its event loop, so the blocking client runs on its own thread.
        auto* thread = QThread::create([&] { forwarded = SingleInstance::forward(name, {files, false}, 5000); });
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(thread->isFinished(), 10000);
        delete thread;
        QVERIFY(forwarded);
        QCOMPARE(received.size(), 1);
        QCOMPARE(received.first().first().toStringList(), files);
        QVERIFY(!SingleInstance::forward(name + QStringLiteral("-none"), {files, false}, 200)); // nobody listens
        // Taskbar jump list task: a new window in the running instance.
        QSignalSpy windows(&receiver, &SingleInstance::newWindowRequested);
        auto* windowThread = QThread::create([&] { forwarded = SingleInstance::forward(name, {{}, true}, 5000); });
        windowThread->start();
        QTRY_VERIFY_WITH_TIMEOUT(windowThread->isFinished(), 10000);
        delete windowThread;
        QVERIFY(forwarded);
        QCOMPARE(windows.size(), 1);
        QCOMPARE(received.size(), 1); // no files in that request
    }

    void instanceMessagesAreChecked() {
        const QStringList files{QStringLiteral(LANGLERN_FIXTURES "/text.pdf")};
        QCOMPARE(SingleInstance::decode(SingleInstance::encode({files, false})).files, files);
        const auto window = SingleInstance::decode(SingleInstance::encode({{}, true}));
        QVERIFY(window.newWindow && window.files.isEmpty());
        QVERIFY(SingleInstance::decode("garbage").isEmpty());
        QVERIFY(SingleInstance::decode(R"({"open":["relative.pdf"]})").isEmpty());
        QVERIFY(SingleInstance::decode(R"({"open":[1]})").isEmpty());
        QVERIFY(SingleInstance::decode(R"({"open":[],"window":"yes"})").isEmpty());
    }

    // The fixed real textbook (AGENTS.md) next to another document: both open as tabs, switching
    // shows the kept page at once, and the background tab gives up its extra cache.
    void realTextbookInTabs() {
        const auto path = realTextbookPath();
        if (path.isEmpty()) QSKIP("Real textbook NOT executed: set LANGLERN_REAL_PDF to the fixed acceptance PDF");
        App app;
        auto* window = app.load(app.hub.createShell());
        QVERIFY(window && showTestWindow(window));
        auto* tabs = app.hub.tabsOf(window);
        QElapsedTimer timer; timer.start();
        app.hub.openUrl(QUrl::fromLocalFile(path));
        QTRY_VERIFY_WITH_TIMEOUT(tabs->at(0)->pageCount() > 0 && !tabs->at(0)->busy(), 60000);
        const auto firstVisible = timer.elapsed();
        ShellState* book = tabs->at(0);
        book->goToPage(40);
        QTRY_VERIFY_WITH_TIMEOUT(book->currentPage() == 40 && !book->busy(), 30000);
        const auto cacheInFront = book->model().cpuBytes();
        app.hub.openUrl(fixture("text.pdf"));
        QCOMPARE(tabs->count(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(tabs->at(1)->pageCount() > 0 && !tabs->at(1)->busy(), 10000);
        QVERIFY(!book->foreground());
        QVERIFY(book->model().config.cpuBytes <= ReadingConfig::backgroundCpuBytes);
        // Behind another tab the book starts no PDFium work of its own.
        QSignalSpy backgroundRenders(book, &ShellState::renderStarted);
        tabs->at(1)->goToPage(1);
        QTest::qWait(500);
        QCOMPARE(backgroundRenders.size(), 0);
        const auto cacheBehind = book->model().cpuBytes();
        timer.restart();
        tabs->setCurrentIndex(0);
        QVERIFY(!book->pageImage().isNull()); // its page is still there on switching back
        QTRY_VERIFY_WITH_TIMEOUT(!book->busy(), 30000);
        qInfo("real_textbook_tabs pages=%d first_open_ms=%lld switch_back_ready_ms=%lld page=%d cache_front_kib=%lld cache_behind_kib=%lld",
              book->pageCount(), firstVisible, timer.elapsed(), book->currentPage(), cacheInFront / 1024, cacheBehind / 1024);
        QCOMPARE(book->currentPage(), 40);
        QVERIFY(app.closeAll());
    }
};

LANGLERN_TEST_SUITE(TabsTests, "tabs")
#include "tabs_tests.moc"

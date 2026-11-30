#include "apphub.h"
#include "documenttabs.h"
#include "legacydata.h"
#include "shellstate.h"
#include "singleinstance.h"
#include "appiconmenu.h"

#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QFont>
#include <QIcon>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFileOpenEvent>
#include <QKeyEvent>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QStandardPaths>
#include <QTimer>
#include <QtQml/QQmlExtensionPlugin>
#include <functional>
#include <memory>

Q_IMPORT_QML_PLUGIN(LanglernShellPlugin)

namespace {
class FileOpenFilter : public QObject {
public:
    explicit FileOpenFilter(std::function<void(const QString&)> open) : open_(std::move(open)) {}
protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::FileOpen) {
            const auto path = static_cast<QFileOpenEvent*>(event)->file();
            if (!path.isEmpty()) open_(path);
            return true;
        }
        return QObject::eventFilter(watched, event);
    }
private:
    std::function<void(const QString&)> open_;
};
}

int main(int argc, char* argv[]) {
    QElapsedTimer clock;
    clock.start();
    QGuiApplication app(argc, argv);
    // Data lives in <AppLocalData>/LinguaPDF (no organization level). Versions before 1.0
    // used "Langlern/Langlern"; move it once so existing practice data stays visible.
    app.setApplicationName(QStringLiteral("LinguaPDF"));
    app.setApplicationVersion(QStringLiteral(LINGUAPDF_VERSION));
    if(!qEnvironmentVariableIsSet("LANGLERN_WORKSPACE_DIR")) {
        const auto legacy=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)+QStringLiteral("/Langlern/Langlern");
        const auto moved=migrateLegacyData(legacy,QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
        if(!moved.detail.isEmpty()) qInfo().noquote() << "legacy_data:" << moved.detail;
        if(moved.useLegacy) {
            app.setOrganizationName(QStringLiteral("Langlern"));
            app.setApplicationName(QStringLiteral("Langlern"));
        }
    }
    // Title bar, taskbar and Alt+Tab use this window icon; Explorer uses the .rc icon.
    // The startup log reports how many sizes really loaded so packaging can verify it.
    int loadedIconSizes = 0;
    {
        QIcon icon;
        for (const int size : {16, 24, 32, 48, 64, 128, 256}) {
            const auto path = QStringLiteral(":/icons/linguapdf-%1.png").arg(size);
            if (QImage(path).isNull()) continue;
            icon.addFile(path, QSize(size, size));
            ++loadedIconSizes;
        }
        app.setWindowIcon(icon);
    }
#ifdef Q_OS_WIN
    app.setFont(QFont(QStringLiteral("Microsoft YaHei UI")));
#endif
    QQuickStyle::setStyle(QStringLiteral("Basic"));
#ifdef Q_OS_WIN
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
#elif defined(Q_OS_MACOS)
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Metal);
#endif
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("LinguaPDF — offline PDF reader for language practice"));
    parser.addPositionalArgument(QStringLiteral("pdf"), QStringLiteral("Local PDFs to open (in a running LinguaPDF unless --new-instance)"), QStringLiteral("[pdf...]"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({QStringLiteral("startup-probe"), QStringLiteral("Measure a synthetic Qt input roundtrip after the first frame")});
    parser.addOption({QStringLiteral("quit-after-ready"), QStringLiteral("Exit after startup probe (requires --startup-probe)")});
    parser.addOption({QStringLiteral("new-instance"), QStringLiteral("Open the PDFs in a new LinguaPDF instance instead of the running one")});
    parser.addOption({QStringLiteral("new-window"), QStringLiteral("Open a new window in the running LinguaPDF (taskbar jump list)")});
    parser.process(app);
    const bool probe = parser.isSet(QStringLiteral("startup-probe"));
    if (parser.isSet(QStringLiteral("quit-after-ready")) && !probe) return 2;
    QStringList files;
    for (const auto& argument : parser.positionalArguments())
        files.append(QDir::cleanPath(QFileInfo(argument).absoluteFilePath()));
    // PDFs opened while LinguaPDF runs become tabs of the running instance; started without PDFs
    // (or with --new-instance) this process is an instance of its own.
    const auto instanceName = SingleInstance::defaultName();
    const SingleInstance::Request handOver{files, parser.isSet(QStringLiteral("new-window"))};
    if (!probe && !parser.isSet(QStringLiteral("new-instance")) && SingleInstance::forward(instanceName, handOver)) return 0;
    const auto log = [&clock](const QString& event, QJsonObject fields = {}) {
        fields.insert(QStringLiteral("event"), event);
        fields.insert(QStringLiteral("main_ms"), static_cast<double>(clock.nsecsElapsed()) / 1e6);
        fields.insert(QStringLiteral("build_type"), QStringLiteral(LANGLERN_BUILD_TYPE));
        qInfo().noquote() << QJsonDocument(fields).toJson(QJsonDocument::Compact);
    };
    log(QStringLiteral("application_ready"), {{QStringLiteral("qt"), QString::fromLatin1(qVersion())},
                                              {QStringLiteral("window_icon_sizes"), loadedIconSizes}});
    AppHub hub;
    ShellState& shell = *hub.createShell();
    QQmlApplicationEngine engine;
    log(QStringLiteral("engine_ready"));
    const auto loadWindow = [&engine, &hub](ShellState* tab, bool probeEnabled) -> QQuickWindow* {
        engine.setInitialProperties({{QStringLiteral("shell"), QVariant::fromValue(tab)},
                                     {QStringLiteral("hub"), QVariant::fromValue(&hub)},
                                     {QStringLiteral("probeEnabled"), probeEnabled}});
        const auto before = engine.rootObjects().size();
        engine.loadFromModule(QStringLiteral("Langlern.Shell"), QStringLiteral("Main"));
        if (engine.rootObjects().size() <= before) return nullptr;
        return qobject_cast<QQuickWindow*>(engine.rootObjects().last());
    };
    // Later windows: a tab dragged out (placed under the pointer) or ⌘N / Ctrl+N.
    hub.setWindowFactory([loadWindow](ShellState* tab, std::optional<QPointF> position) -> QQuickWindow* {
        auto* created = loadWindow(tab, false);
        if (!created) return nullptr;
        if (position) created->setPosition((*position - QPointF(120, 18)).toPoint());
        created->show();
        created->requestActivate();
        return created;
    });
    auto* window = loadWindow(&shell, probe);
    if (!window) return 1;
    log(QStringLiteral("qml_ready"));
    bool firstFrame = true;
    bool acknowledged = false;
    QObject::connect(window, &QQuickWindow::frameSwapped, &app, [&] {
        if (!firstFrame) return;
        firstFrame = false;
        log(QStringLiteral("first_frame_submitted"), {
            {QStringLiteral("graphics_api"), static_cast<int>(window->rendererInterface()->graphicsApi())},
            {QStringLiteral("dpr"), window->devicePixelRatio()}});
        if (probe) {
            // Window shortcuts ignore keys until the window is active. macOS may activate it only
            // after the first frame, so a key sent earlier is dropped; send it once active.
            const auto sendProbeKey = [window] {
                QCoreApplication::postEvent(window, new QKeyEvent(QEvent::KeyPress, Qt::Key_F6, Qt::NoModifier));
                QCoreApplication::postEvent(window, new QKeyEvent(QEvent::KeyRelease, Qt::Key_F6, Qt::NoModifier));
            };
            if (window->isActive()) {
                sendProbeKey();
            } else {
                auto connection = std::make_shared<QMetaObject::Connection>();
                *connection = QObject::connect(window, &QWindow::activeChanged, window, [window, connection, sendProbeKey] {
                    if (!window->isActive()) return;
                    QObject::disconnect(*connection);
                    sendProbeKey();
                });
            }
        }
    }, Qt::QueuedConnection);
    QObject::connect(&shell, &ShellState::startupAcknowledged, &app, [&] {
        acknowledged = true;
        log(QStringLiteral("interactive_proxy"));
        if (parser.isSet(QStringLiteral("quit-after-ready"))) app.quit();
    });
    if (probe) {
        QTimer::singleShot(10000, &app, [&] {
            // Window shortcuts need the window to be active; record it so a timeout caused by the
            // desktop withholding focus (macOS cooperative activation) is distinguishable.
            if (!acknowledged) {
                log(QStringLiteral("probe_timeout"), {{QStringLiteral("window_active"), window->isActive()},
                    {QStringLiteral("focus_window"), QGuiApplication::focusWindow() != nullptr}});
                app.exit(3);
            }
        });
    }
    log(QStringLiteral("window_show_requested"));
    window->show();
    if (!files.isEmpty()) QTimer::singleShot(0, &hub, [&hub, files] { hub.openFiles(files); });
    // Finder "Open With" / dragging a PDF onto the Dock icon arrives as QFileOpenEvent on macOS.
    FileOpenFilter fileOpen([&hub](const QString& path) {
        QTimer::singleShot(0, &hub, [&hub, path] { hub.openFiles({path}); });
    });
    app.installEventFilter(&fileOpen);
    // PDFs another LinguaPDF process was asked to open. The receiving instance is the first one
    // started; when it quits, the next instance the user activates takes over.
    SingleInstance instance(instanceName);
    QObject::connect(&instance, &SingleInstance::filesReceived, &hub, [&hub](const QStringList& received) { hub.openFiles(received); });
    QObject::connect(&instance, &SingleInstance::newWindowRequested, &hub, &AppHub::newWindow);
    // Right-click on the Dock / taskbar icon: "New window".
    // Its title follows the interface language (Settings → English / 中文).
    if (!probe) {
        auto english = std::make_shared<std::optional<bool>>();
        const auto install = [&hub, english] {
            const bool now = hub.workspace()->english();
            if (*english == now) return;
            *english = now;
            installAppIconMenu(now ? QStringLiteral("New Window") : QStringLiteral("新建窗口"), [&hub] { hub.newWindow(); });
        };
        QTimer::singleShot(0, &hub, install);
        QObject::connect(hub.workspace(), &WorkspaceState::preferencesChanged, &hub, install);
    }
    if (!probe) {
        QTimer::singleShot(0, &instance, [&instance] { instance.listen(); });
        QObject::connect(&app, &QGuiApplication::applicationStateChanged, &instance, [&instance](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive && !instance.listening()) instance.listen();
        });
    }
    log(QStringLiteral("window_show_returned"));
    return app.exec();
}

#pragma once
// Process-wide owner of documents and windows (docs/ARCHITECTURE.md "标签页与多窗口"):
// - every tab's ShellState (moved between windows without reopening the document);
// - the one WorkspaceState (library, word book, preferences) all windows share, so two windows
//   never write the same library file from separate copies;
// - where a PDF opens: the tab that already shows it, else the empty front tab, else a new tab in
//   the most recently used window;
// - tab drag and drop between windows and onto the desktop (a new window).
// UI thread only.
#include <QList>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QStringList>
#include <QUrl>
#include <functional>
#include <optional>
#include <QtQml/qqmlregistration.h>

#include <QQuickWindow>
#include "documenttabs.h"
#include "shellstate.h"
#include "workspacestate.h"

class AppHub : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by the application")
    Q_PROPERTY(WorkspaceState* workspace READ workspace CONSTANT)
    Q_PROPERTY(int windowCount READ windowCount NOTIFY windowsChanged)
public:
    // Creates a window showing `shell` in its only tab, placed at `position` (screen coordinates)
    // when one is given. main.cpp loads Main.qml; tests may load it the same way.
    using WindowFactory = std::function<QQuickWindow*(ShellState* shell, std::optional<QPointF> position)>;
    explicit AppHub(QObject* parent = nullptr);
    ~AppHub() override;
    void setWindowFactory(WindowFactory factory) { factory_ = std::move(factory); }
    WorkspaceState* workspace() const { return workspace_; }
    int windowCount() const { return int(windows_.size()); }
    // A new, empty tab state owned by the hub, in the application's current theme.
    Q_INVOKABLE ShellState* createShell();
    Q_INVOKABLE void registerWindow(QQuickWindow* window, DocumentTabs* tabs);
    Q_INVOKABLE void openUrl(const QUrl& url, DocumentTabs* preferred = nullptr, int page = 0);
    void openFiles(const QStringList& paths); // file manager, command line, second instance
    // Empty tab after the front one in `tabs`.
    Q_INVOKABLE ShellState* newTab(DocumentTabs* tabs);
    // Closes a tab: practice is saved and the document closed in the background. The last tab of
    // a window only closes its document (the window stays on the library).
    Q_INVOKABLE void closeTab(DocumentTabs* tabs, int index);
    Q_INVOKABLE void newWindow();
    // A tab released at `global` (screen coordinates) after a drag that left its tab strip:
    // over another LinguaPDF window it joins that window's tabs; anywhere else it becomes a new
    // window there (unless it is its window's only tab). Returns whether the tab moved.
    Q_INVOKABLE bool dropTab(DocumentTabs* from, int index, QPointF global);
    // While a tab of `from` is dragged at `global`, the window it would join shows it
    // (DocumentTabs::dropHover). A null `from` ends the drag and clears every hint.
    Q_INVOKABLE void dragTab(DocumentTabs* from, QPointF global);
    // Windows close their tabs themselves (each tab saves first); the hub then deletes the window
    // and the states that were in it.
    Q_INVOKABLE void windowClosed(QQuickWindow* window);
    QList<QQuickWindow*> windows() const;
    DocumentTabs* tabsOf(QQuickWindow* window) const;
signals:
    void windowsChanged();
private:
    struct Window { QPointer<QQuickWindow> window; QPointer<DocumentTabs> tabs; };
    Window* find(QQuickWindow* window);
    Window* recent();
    // The other window a tab of `source` released at `point` would join, if any.
    std::optional<Window> dropTarget(QQuickWindow* source, QPoint point) const;
    void activate(const Window& window, int tab);
    void retire(ShellState* shell);
    void syncTheme(ShellState* source);
    WindowFactory factory_;
    WorkspaceState* workspace_ = nullptr;
    QList<Window> windows_; // most recently active first
    int themeMode_ = 0;
};

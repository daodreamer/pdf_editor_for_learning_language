#include "apphub.h"
#include "documenttabs.h"
#include "shellstate.h"
#include "workspacestate.h"

#include <QQmlEngine>
#include <QQuickWindow>

AppHub::AppHub(QObject* parent) : QObject(parent), workspace_(new WorkspaceState(this)) {
    QQmlEngine::setObjectOwnership(workspace_, QQmlEngine::CppOwnership);
}

AppHub::~AppHub() = default; // child ShellStates close their documents in their destructors

ShellState* AppHub::createShell() {
    auto* shell = new ShellState(this);
    QQmlEngine::setObjectOwnership(shell, QQmlEngine::CppOwnership);
    shell->setThemeMode(themeMode_);
    connect(shell, &ShellState::themeChanged, this, [this, shell] { syncTheme(shell); });
    return shell;
}

void AppHub::syncTheme(ShellState* source) {
    // Theme is one choice for the whole application, whichever tab changed it.
    themeMode_ = source->themeMode();
    for (auto* shell : findChildren<ShellState*>(Qt::FindDirectChildrenOnly)) shell->setThemeMode(themeMode_);
}

AppHub::Window* AppHub::find(QQuickWindow* window) {
    for (auto& entry : windows_) if (entry.window == window) return &entry;
    return nullptr;
}

AppHub::Window* AppHub::recent() {
    for (auto& entry : windows_) if (entry.window && entry.tabs && entry.window->isVisible()) return &entry;
    for (auto& entry : windows_) if (entry.window && entry.tabs) return &entry;
    return nullptr;
}

QList<QQuickWindow*> AppHub::windows() const {
    QList<QQuickWindow*> list;
    for (const auto& entry : windows_) if (entry.window) list.append(entry.window);
    return list;
}

DocumentTabs* AppHub::tabsOf(QQuickWindow* window) const {
    for (const auto& entry : windows_) if (entry.window == window) return entry.tabs;
    return nullptr;
}

void AppHub::registerWindow(QQuickWindow* window, DocumentTabs* tabs) {
    if (!window || !tabs || find(window)) return;
    windows_.prepend({window, tabs});
    connect(window, &QWindow::activeChanged, this, [this, window] {
        if (!window->isActive()) return;
        // Most recently used first: files opened from outside go to this window.
        for (int i = 0; i < windows_.size(); ++i)
            if (windows_[i].window == window) { windows_.move(i, 0); break; }
    });
    connect(window, &QObject::destroyed, this, [this] {
        windows_.removeIf([](const Window& entry) { return !entry.window; });
        emit windowsChanged();
    });
    emit windowsChanged();
}

void AppHub::activate(const Window& entry, int tab) {
    if (!entry.window || !entry.tabs) return;
    if (tab >= 0) entry.tabs->setCurrentIndex(tab);
    if (entry.window->visibility() == QWindow::Minimized) entry.window->showNormal();
    else entry.window->show();
    entry.window->raise();
    entry.window->requestActivate();
}

void AppHub::openUrl(const QUrl& url, DocumentTabs* preferred, int page) {
    if (!url.isLocalFile() || url.toLocalFile().isEmpty()) return;
    // A document is open in one tab at most: its practice data is locked by that tab.
    for (const auto& entry : std::as_const(windows_)) {
        if (!entry.tabs) continue;
        if (const int index = entry.tabs->indexOfUrl(url); index >= 0) {
            activate(entry, index);
            entry.tabs->requestOpen(entry.tabs->at(index), url, page);
            return;
        }
    }
    // Copies, not pointers into windows_: activating a window reorders the list.
    std::optional<Window> target;
    for (const auto& entry : std::as_const(windows_)) if (preferred && entry.tabs == preferred) target = entry;
    if (!target) if (const auto* entry = recent()) target = *entry;
    if (!target) {
        if (!factory_) return;
        auto* shell = createShell();
        auto* window = factory_(shell, std::nullopt);
        if (auto* tabs = tabsOf(window)) tabs->requestOpen(shell, url, page);
        return;
    }
    ShellState* shell = target->tabs->current();
    if (!shell || !shell->selectedUrl().isEmpty() || shell->scanning() || shell->shutdownComplete()) {
        shell = createShell();
        target->tabs->insert(target->tabs->currentIndex() + 1, shell, true);
    }
    activate(*target, target->tabs->indexOf(shell));
    target->tabs->requestOpen(shell, url, page);
}

void AppHub::openFiles(const QStringList& paths) {
    for (const auto& path : paths) if (!path.isEmpty()) openUrl(QUrl::fromLocalFile(path));
}

ShellState* AppHub::newTab(DocumentTabs* tabs) {
    if (!tabs) return nullptr;
    auto* shell = createShell();
    tabs->insert(tabs->currentIndex() + 1, shell, true);
    return shell;
}

void AppHub::closeTab(DocumentTabs* tabs, int index) {
    ShellState* shell = tabs ? tabs->at(index) : nullptr;
    if (!shell) return;
    if (!shell->selectedUrl().isEmpty())
        workspace_->updateProgress(shell->selectedUrl(), shell->pageCount(), shell->currentPage());
    if (tabs->count() == 1) { shell->clearSelection(); return; }
    tabs->take(index);
    retire(shell);
}

void AppHub::retire(ShellState* shell) {
    if (!shell || shell->parent() != this) return; // a test's own state stays with the test
    if (shell->shutdownComplete()) { shell->deleteLater(); return; }
    connect(shell, &ShellState::shutdownChanged, shell, [shell] { if (shell->shutdownComplete()) shell->deleteLater(); });
    shell->beginShutdown(); // saves practice first, then closes the document on the PDFium thread
}

void AppHub::newWindow() {
    if (!factory_) return;
    // Cascaded from the window in use, at its size.
    std::optional<QPointF> position;
    QSize size;
    if (const auto* entry = recent(); entry && entry->window) {
        position = QPointF(entry->window->position() + QPoint(32 + 120, 32 + 18));
        size = entry->window->size();
    }
    auto* window = factory_(createShell(), position);
    if (window && size.isValid()) window->resize(size);
}

bool AppHub::dropTab(DocumentTabs* from, int index, QPointF global) {
    Window* source = nullptr;
    for (auto& entry : windows_) if (entry.tabs == from) source = &entry;
    ShellState* shell = from ? from->at(index) : nullptr;
    if (!source || !source->window || !shell) return false;
    dragTab(nullptr, {});
    // Copies, not pointers into windows_: activating a window reorders the list.
    const QPointer<QQuickWindow> sourceWindow = source->window;
    const QPoint point = global.toPoint();
    const auto target = dropTarget(sourceWindow, point);
    if (target) {
        from->take(index);
        target->tabs->insert(-1, shell, true);
        activate(*target, -1);
        if (from->count() == 0 && sourceWindow) sourceWindow->close();
        return true;
    }
    // The window's only tab: nothing to split off (the user moves the window itself).
    if (from->count() < 2 || !factory_) return false;
    const QSize size = sourceWindow->size();
    from->take(index);
    if (auto* window = factory_(shell, global)) window->resize(size);
    return true;
}

std::optional<AppHub::Window> AppHub::dropTarget(QQuickWindow* source, QPoint point) const {
    // Over the dragged tab's own window nothing behind it counts. Several windows under the
    // point: the most recently used one (windows_ order), which is the one most likely on top.
    if (!source || source->frameGeometry().contains(point)) return std::nullopt;
    for (const auto& entry : windows_) {
        if (entry.window == source || !entry.window || !entry.tabs || !entry.window->isVisible()) continue;
        if (entry.window->frameGeometry().contains(point)) return entry;
    }
    return std::nullopt;
}

void AppHub::dragTab(DocumentTabs* from, QPointF global) {
    QQuickWindow* source = nullptr;
    for (const auto& entry : std::as_const(windows_)) if (from && entry.tabs == from) source = entry.window;
    const auto target = source ? dropTarget(source, global.toPoint()) : std::nullopt;
    for (const auto& entry : std::as_const(windows_))
        if (entry.tabs) entry.tabs->setDropHover(target && entry.tabs == target->tabs);
}

void AppHub::windowClosed(QQuickWindow* window) {
    Window* entry = find(window);
    if (!entry) return;
    QList<ShellState*> shells;
    if (entry->tabs) while (entry->tabs->count() > 0) shells.append(entry->tabs->take(0));
    windows_.removeIf([window](const Window& item) { return item.window == window; });
    emit windowsChanged();
    // The window (and the tab UI bound to these states) goes first.
    window->deleteLater();
    for (auto* shell : shells) retire(shell);
}

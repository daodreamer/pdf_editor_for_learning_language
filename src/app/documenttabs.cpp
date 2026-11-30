#include "documenttabs.h"
#include "shellstate.h"

#include <QFileInfo>
#include <QQmlEngine>
#include <algorithm>

DocumentTabs::DocumentTabs(QObject* parent) : QAbstractListModel(parent) {}

QVariant DocumentTabs::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= tabs_.size()) return {};
    ShellState* shell = tabs_[index.row()];
    if (!shell) return {};
    switch (role) {
    case ShellRole: return QVariant::fromValue(shell);
    case TitleRole: return shell->selectedName();
    case UrlRole: return shell->selectedUrl();
    case LoadingRole: return shell->busy() || shell->transitioning();
    default: return {};
    }
}

QHash<int, QByteArray> DocumentTabs::roleNames() const {
    return {{ShellRole, "shell"}, {TitleRole, "title"}, {UrlRole, "url"}, {LoadingRole, "loading"}};
}

void DocumentTabs::setCurrentIndex(int index) {
    if (tabs_.isEmpty()) index = -1;
    else index = std::clamp(index, 0, int(tabs_.size()) - 1);
    if (index == current_) return;
    current_ = index;
    updateForeground();
    emit currentChanged();
}

ShellState* DocumentTabs::current() const { return at(current_); }
ShellState* DocumentTabs::at(int index) const {
    return index >= 0 && index < tabs_.size() ? tabs_[index].data() : nullptr;
}
int DocumentTabs::indexOf(ShellState* shell) const {
    for (int i = 0; i < tabs_.size(); ++i) if (shell && tabs_[i] == shell) return i;
    return -1;
}

bool DocumentTabs::sameFile(const QUrl& a, const QUrl& b) {
    if (!a.isLocalFile() || !b.isLocalFile()) return false;
    const QFileInfo left(a.toLocalFile()), right(b.toLocalFile());
    if (left.absoluteFilePath() == right.absoluteFilePath()) return true;
    const auto canonicalLeft = left.canonicalFilePath(), canonicalRight = right.canonicalFilePath();
    return !canonicalLeft.isEmpty() && canonicalLeft == canonicalRight;
}

int DocumentTabs::indexOfUrl(const QUrl& url) const {
    for (int i = 0; i < tabs_.size(); ++i)
        if (tabs_[i] && sameFile(tabs_[i]->selectedUrl(), url)) return i;
    return -1;
}

void DocumentTabs::watch(ShellState* shell) {
    // Title and loading state of the tab follow its document.
    const auto refresh = [this, shell] {
        const int row = indexOf(shell);
        if (row >= 0) emit dataChanged(index(row), index(row), {TitleRole, UrlRole, LoadingRole});
    };
    connect(shell, &ShellState::selectionChanged, this, refresh);
    connect(shell, &ShellState::storageChanged, this, refresh);
    // A shell deleted elsewhere (hub shutdown) must not stay behind as an empty tab.
    connect(shell, &QObject::destroyed, this, [this] {
        for (int i = 0; i < tabs_.size(); ++i) if (!tabs_[i]) { take(i); return; }
    });
}

void DocumentTabs::insert(int index, ShellState* shell, bool activate) {
    if (!shell || indexOf(shell) >= 0) return;
    // at() hands the state to QML; without this the JavaScript GC could take ownership and delete
    // it (a test's stack object or a hub-owned one).
    QQmlEngine::setObjectOwnership(shell, QQmlEngine::CppOwnership);
    if (index < 0 || index > tabs_.size()) index = int(tabs_.size());
    beginInsertRows({}, index, index);
    tabs_.insert(index, shell);
    endInsertRows();
    watch(shell);
    emit countChanged();
    if (activate || current_ < 0) {
        current_ = index;
        updateForeground();
        emit currentChanged();
    } else {
        if (index <= current_) ++current_; // same tab stays in front
        shell->setForeground(false);
    }
}

ShellState* DocumentTabs::take(int index) {
    if (index < 0 || index >= tabs_.size()) return nullptr;
    ShellState* shell = tabs_[index];
    if (shell) disconnect(shell, nullptr, this, nullptr);
    const int before = current_;
    beginRemoveRows({}, index, index);
    tabs_.removeAt(index);
    endRemoveRows();
    // Closing the front tab brings its right neighbour forward (the left one at the end).
    if (tabs_.isEmpty()) current_ = -1;
    else if (index < current_) --current_;
    else if (index == current_) current_ = std::min(current_, int(tabs_.size()) - 1);
    emit countChanged();
    if (index == before || current_ != before) {
        updateForeground();
        emit currentChanged();
    }
    return shell;
}

void DocumentTabs::move(int from, int to) {
    if (from < 0 || from >= tabs_.size() || to < 0 || to >= tabs_.size() || from == to) return;
    // Qt's move destination is the row index *before* the move.
    if (!beginMoveRows({}, from, from, {}, to > from ? to + 1 : to)) return;
    ShellState* front = current();
    tabs_.move(from, to);
    endMoveRows();
    const int now = indexOf(front);
    if (now != current_) { current_ = now; emit currentChanged(); }
}

void DocumentTabs::requestOpen(ShellState* shell, const QUrl& url, int page) {
    if (indexOf(shell) >= 0) emit openRequested(shell, url, page);
}

void DocumentTabs::updateForeground() {
    for (int i = 0; i < tabs_.size(); ++i)
        if (tabs_[i]) tabs_[i]->setForeground(i == current_);
}

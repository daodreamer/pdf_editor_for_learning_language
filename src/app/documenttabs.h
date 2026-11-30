#pragma once
// Tabs of one window (docs/ARCHITECTURE.md "标签页与多窗口"). Each tab is one ShellState: its own
// document session, page cache, annotations and storage. The model never owns a ShellState — the
// AppHub (or a test) does — so a tab can move to another window with its state intact.
#include <QAbstractListModel>
#include <QList>
#include <QPointer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include "shellstate.h"

class DocumentTabs : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentChanged)
    Q_PROPERTY(ShellState* current READ current NOTIFY currentChanged)
    // A tab from another window is being dragged over this window: releasing it here merges it.
    Q_PROPERTY(bool dropHover READ dropHover NOTIFY dropHoverChanged)
public:
    enum Role { ShellRole = Qt::UserRole + 1, TitleRole, UrlRole, LoadingRole };
    explicit DocumentTabs(QObject* parent = nullptr);
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(tabs_.size()); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    int count() const { return int(tabs_.size()); }
    int currentIndex() const { return current_; }
    void setCurrentIndex(int index);
    ShellState* current() const;
    bool dropHover() const { return dropHover_; }
    void setDropHover(bool hover) { if (hover != dropHover_) { dropHover_ = hover; emit dropHoverChanged(); } }
    Q_INVOKABLE ShellState* at(int index) const;
    Q_INVOKABLE int indexOf(ShellState* shell) const;
    // Tab whose document is `url` (same file, also through another spelling of its path), or -1.
    Q_INVOKABLE int indexOfUrl(const QUrl& url) const;
    // index < 0 or past the end appends. The tab in front becomes the inserted one when `activate`.
    Q_INVOKABLE void insert(int index, ShellState* shell, bool activate = true);
    // Removes the tab and returns its shell (still alive; the caller decides its fate).
    Q_INVOKABLE ShellState* take(int index);
    Q_INVOKABLE void move(int from, int to);
    // Asks the window to load `url` into the tab of `shell` (the window owns the per-tab UI that
    // remembers the page to resume at). page: 1-based, 0 = where the document was left.
    void requestOpen(ShellState* shell, const QUrl& url, int page);
    static bool sameFile(const QUrl& a, const QUrl& b);
signals:
    void countChanged();
    void currentChanged();
    void openRequested(ShellState* shell, const QUrl& url, int page);
    void dropHoverChanged();
private:
    void updateForeground();
    void watch(ShellState* shell);
    QList<QPointer<ShellState>> tabs_;
    int current_ = -1;
    bool dropHover_ = false;
};

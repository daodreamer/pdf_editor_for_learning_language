#pragma once
#include "searchworker.h"
#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <functional>

// UI-thread side of full-text search (docs/ARCHITECTURE.md "全文搜索"): the query, the results in
// page order, the current hit and its highlight. Searches run on the search and PDFium threads;
// batches of a superseded search (other generation) are dropped here.
class DocumentSearch : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by ShellState")
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(bool accentSensitive READ accentSensitive WRITE setAccentSensitive NOTIFY queryChanged)
    Q_PROPERTY(bool open READ isOpen WRITE setOpen NOTIFY openChanged)
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(int count READ count NOTIFY stateChanged)
    Q_PROPERTY(int currentIndex READ currentIndex NOTIFY currentChanged)
    Q_PROPERTY(int searchedPages READ searchedPages NOTIFY stateChanged)
    Q_PROPERTY(int unrecognizedPages READ unrecognizedPages NOTIFY stateChanged)
    Q_PROPERTY(int totalPages READ totalPages NOTIFY stateChanged)
    Q_PROPERTY(bool capped READ capped NOTIFY stateChanged)
    Q_PROPERTY(QString status READ status NOTIFY stateChanged)
    Q_PROPERTY(QString note READ note NOTIFY stateChanged)
    // Changes whenever the highlight of any page changes; QML bindings depend on it.
    Q_PROPERTY(int version READ version NOTIFY highlightsChanged)
public:
    enum Role { Page = Qt::UserRole + 1, Before, Match, After, Current };
    // What a search needs from the document session (ShellState provides it).
    struct Backend {
        std::function<bool(SearchJob&)> prepare; // session, order, stored pages, reader; false: no document
        std::function<void(SearchJob)> submit;
        std::function<void()> cancel;            // stops both lanes
        std::function<int()> currentPage;        // zero-based
        std::function<bool()> ocrPending;        // scanned pages may still be recognised in the background
    };
    explicit DocumentSearch(QObject* parent = nullptr);
    void setBackend(Backend backend) { backend_ = std::move(backend); }

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(hits_.size()); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString query() const { return query_; }
    void setQuery(const QString& query);
    bool accentSensitive() const { return options_.accents; }
    void setAccentSensitive(bool on);
    bool isOpen() const { return open_; }
    void setOpen(bool open);
    bool running() const { return running_; }
    int count() const { return int(hits_.size()); }
    int currentIndex() const { return current_; }
    int searchedPages() const { return searched_; }
    int unrecognizedPages() const { return unrecognized_; }
    int totalPages() const { return total_; }
    bool capped() const { return capped_; }
    QString status() const;
    QString note() const;
    int version() const { return version_; }
    const TextSearch::Hit& hit(int index) const { return hits_.at(index); }
    quint64 generation() const { return generation_; }
    // Milliseconds from the start of the current search to its first hit / its end; -1 before.
    double firstHitMs() const { return firstHitMs_; }
    double finishedMs() const { return finishedMs_; }
    int firstHitPage() const { return firstHitPage_; } // zero-based page of the first hit to arrive

    Q_INVOKABLE void search();   // now, without the typing pause
    Q_INVOKABLE void next();     // Enter / ⌘G / F3
    Q_INVOKABLE void previous(); // Shift+Enter / ⇧⌘G / Shift+F3
    Q_INVOKABLE void activate(int index);
    // Highlight bands of a page (normalized page coordinates): every other hit, and the current one.
    Q_INVOKABLE QVariantList rectangles(int page) const;
    Q_INVOKABLE QVariantList currentRectangles(int page) const;

    void accept(quint64 session, quint64 generation, const SearchBatch& batch);
    // Document closed or switched: stop, drop every result (the query text stays).
    void reset();
    // The searchable sources changed (OCR store opened): run the shown query again.
    void refresh();
signals:
    void queryChanged();
    void openChanged();
    void stateChanged();
    void currentChanged();
    void highlightsChanged();
    // Scroll so `area` (normalized coordinates of `page`) is in view.
    void revealRequested(int page, QRectF area);
private:
    void stop();
    void clearHits();
    void step(int direction);
    QPair<int,int> pageRange(int page) const;
    void bump() { ++version_; emit highlightsChanged(); }
    Backend backend_;
    QTimer debounce_;
    QString query_;
    TextSearch::Options options_;
    bool open_ = false, running_ = false, capped_ = false, searchedOnce_ = false;
    quint64 generation_ = 0, session_ = 0;
    QList<TextSearch::Hit> hits_; // page order, then character order
    int current_ = -1;
    int searched_ = 0, unrecognized_ = 0, failed_ = 0, total_ = 0;
    int pendingStep_ = 0, anchorPage_ = 0; // Enter pressed before any hit arrived
    int version_ = 0;
    QElapsedTimer clock_;
    double firstHitMs_ = -1, finishedMs_ = -1;
    int firstHitPage_ = -1;
};

#pragma once
#include "ocrbookstore.h"
#include "readingconfig.h"
#include "textsearch.h"
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <atomic>
#include <mutex>
#include <optional>

// One search, as the UI thread hands it to the search thread.
struct SearchJob {
    quint64 session = 0;
    quint64 generation = 0;
    TextSearch::Query query;
    QList<int> order;               // every page, nearest the reader first
    QSet<int> stored;               // pages with whole-page OCR in the book store
    std::optional<OcrBookReader> reader;
    int maxHits = SearchConfig::maxHits;
};
// Results since the previous batch of the same search; counts are increments.
struct SearchBatch {
    QList<TextSearch::Hit> hits;
    int searched = 0;      // pages with text that were searched
    int unrecognized = 0;  // pages with neither a text layer nor stored OCR (unrecognised scans)
    int failed = 0;        // pages that could not be read
    bool finished = false;
    bool capped = false;   // stopped at maxHits
};
Q_DECLARE_METATYPE(SearchBatch)

// Search thread (docs/ARCHITECTURE.md "全文搜索"). Reads stored OCR pages itself (any thread may
// read the book store) and asks for PDF text layers through needText, which ShellState forwards
// to the PDFium thread; those arrive in acceptText. PDF text layers stay in an LRU cache of
// SearchConfig::nativeTextBytes for the document session, so refining a query does not touch
// PDFium again. Nothing here calls PDFium.
class SearchWorker final : public QObject {
    Q_OBJECT
public:
    explicit SearchWorker(QObject* parent = nullptr);
    void submit(SearchJob job); // any thread; replaces an unfinished search
    void cancel();              // any thread; the running search stops at the next page
    // Search thread only (tests and diagnostics).
    qint64 cacheBytes() const { return cacheBytes_; }
    int cachedPages() const { return int(cache_.size()); }
public slots:
    void acceptText(quint64 session, quint64 generation, int page, TextSnapshot text);
signals:
    void batch(quint64 session, quint64 generation, SearchBatch batch);
    void needText(quint64 session, quint64 generation, QList<int> pages);
private:
    void run();
    bool live() const { return job_ && latest_.load() == job_->generation; }
    void process(int page, const TextPage& text);
    void finishIfDone();
    void flush();
    void remember(int page, TextSnapshot text);
    std::mutex mutex_;
    std::optional<SearchJob> pending_;
    bool scheduled_ = false;
    std::atomic<quint64> latest_{0};
    // Search thread state.
    std::optional<SearchJob> job_;
    QSet<int> waiting_;
    int remaining_ = 0, hits_ = 0;
    bool sentHits_ = false; // the first hits of a search go out at once, later ones in batches
    SearchBatch out_;
    QElapsedTimer sinceFlush_;
    QTimer* flushTimer_ = nullptr;
    quint64 cacheSession_ = 0;
    QHash<int, TextSnapshot> cache_;
    QList<int> lru_; // least recently used first
    qint64 cacheBytes_ = 0;
};

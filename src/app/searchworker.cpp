#include "searchworker.h"
#include <QCoreApplication>
#include <QThread>

SearchWorker::SearchWorker(QObject* parent) : QObject(parent), flushTimer_(new QTimer(this)) {
    qRegisterMetaType<SearchBatch>();
    qRegisterMetaType<TextSnapshot>();
    flushTimer_->setSingleShot(true);
    connect(flushTimer_, &QTimer::timeout, this, &SearchWorker::flush);
}
void SearchWorker::submit(SearchJob job) {
    std::lock_guard lock(mutex_);
    latest_.store(job.generation);
    pending_ = std::move(job);
    if (!scheduled_) {
        scheduled_ = true;
        QMetaObject::invokeMethod(this, &SearchWorker::run, Qt::QueuedConnection);
    }
}
void SearchWorker::cancel() {
    std::lock_guard lock(mutex_);
    latest_.store(0); // generations start at 1
    pending_.reset();
}
void SearchWorker::run() {
    Q_ASSERT(QThread::currentThread() == thread() && QThread::currentThread() != qApp->thread());
    {
        std::lock_guard lock(mutex_);
        scheduled_ = false;
        job_ = std::move(pending_);
        pending_.reset();
    }
    flushTimer_->stop();
    if (!live()) { job_.reset(); return; }
    if (job_->session != cacheSession_) { cache_.clear(); lru_.clear(); cacheBytes_ = 0; cacheSession_ = job_->session; }
    out_ = {}; hits_ = 0; sentHits_ = false; waiting_.clear();
    remaining_ = int(job_->order.size());
    sinceFlush_.start();
    // PDF text layers not yet cached go to the PDFium thread first, so both lanes run at once.
    QList<int> missing;
    for (int p : std::as_const(job_->order)) if (!job_->stored.contains(p) && !cache_.contains(p)) missing.append(p);
    if (!missing.isEmpty()) {
        waiting_ = QSet<int>(missing.begin(), missing.end());
        emit needText(job_->session, job_->generation, missing);
    }
    const auto order = job_->order; // job_ may end (cap) inside the loop
    for (int p : order) {
        if (!live()) return;
        if (job_->stored.contains(p)) {
            const auto record = job_->reader ? job_->reader->page(p) : std::nullopt;
            if (record && record->text) process(p, *record->text);
            else { ++out_.failed; --remaining_; } // removed or damaged since the store was opened
        } else if (const auto it = cache_.constFind(p); it != cache_.cend()) {
            lru_.removeOne(p); lru_.append(p);
            process(p, **it);
        } else continue; // on its way from PDFium
        finishIfDone();
        if (!job_) return;
        if (sinceFlush_.elapsed() >= SearchConfig::batchMs || (!sentHits_ && !out_.hits.isEmpty())) flush();
    }
    if (job_ && !out_.hits.isEmpty()) flush();
}
void SearchWorker::acceptText(quint64 session, quint64 generation, int page, TextSnapshot text) {
    // Every layer read is kept for the session, also one a newer search no longer waits for.
    if (session == cacheSession_ && text && text->error.isEmpty()) remember(page, text);
    if (!live() || generation != job_->generation || !waiting_.remove(page)) return;
    if (!text) { ++out_.failed; --remaining_; }
    else process(page, *text);
    finishIfDone();
    if (!job_) return;
    if (sinceFlush_.elapsed() >= SearchConfig::batchMs || (!sentHits_ && !out_.hits.isEmpty())) flush();
    else if (!flushTimer_->isActive()) flushTimer_->start(SearchConfig::batchMs);
}
void SearchWorker::process(int page, const TextPage& text) {
    --remaining_;
    if (!text.error.isEmpty()) { ++out_.failed; return; }
    if (text.characters.isEmpty()) { ++out_.unrecognized; return; }
    ++out_.searched;
    auto found = TextSearch::find(text, page, job_->query, job_->maxHits - hits_);
    hits_ += int(found.size());
    out_.hits.append(std::move(found));
    if (hits_ >= job_->maxHits) out_.capped = true;
}
void SearchWorker::finishIfDone() {
    if (!job_ || (remaining_ > 0 && !out_.capped)) return;
    out_.finished = true;
    flush();
    job_.reset();
    waiting_.clear();
}
void SearchWorker::flush() {
    flushTimer_->stop();
    if (!job_) return;
    if (!out_.hits.isEmpty()) sentHits_ = true;
    emit batch(job_->session, job_->generation, std::exchange(out_, {}));
    sinceFlush_.restart();
}
void SearchWorker::remember(int page, TextSnapshot text) {
    const qint64 bytes = text->bytes();
    if (bytes > SearchConfig::nativeTextBytes) return;
    if (const auto old = cache_.take(page)) { cacheBytes_ -= old->bytes(); lru_.removeOne(page); }
    while (!lru_.isEmpty() && cacheBytes_ + bytes > SearchConfig::nativeTextBytes) {
        const int victim = lru_.takeFirst();
        cacheBytes_ -= cache_.take(victim)->bytes();
    }
    cache_.insert(page, std::move(text));
    lru_.append(page);
    cacheBytes_ += bytes;
}

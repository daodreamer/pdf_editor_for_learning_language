#include "documentsearch.h"
#include <algorithm>

namespace {
bool before(const TextSearch::Hit& a, const TextSearch::Hit& b) { return a.page != b.page ? a.page < b.page : a.first < b.first; }
QRectF united(const QList<QRectF>& bands) {
    QRectF area;
    for (const auto& b : bands) area = area.isNull() ? b : area.united(b);
    return area;
}
}

DocumentSearch::DocumentSearch(QObject* parent) : QAbstractListModel(parent) {
    qRegisterMetaType<SearchBatch>();
    debounce_.setSingleShot(true);
    debounce_.setInterval(SearchConfig::debounceMs);
    connect(&debounce_, &QTimer::timeout, this, &DocumentSearch::search);
}
QHash<int, QByteArray> DocumentSearch::roleNames() const {
    return {{Page, "page"}, {Before, "before"}, {Match, "match"}, {After, "after"}, {Current, "current"}};
}
QVariant DocumentSearch::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= hits_.size()) return {};
    const auto& hit = hits_[index.row()];
    switch (role) {
    case Page: return hit.page + 1;
    case Before: return hit.before;
    case Match: return hit.match;
    case After: return hit.after;
    case Current: return index.row() == current_;
    default: return {};
    }
}
void DocumentSearch::setQuery(const QString& query) {
    if (query == query_) return;
    query_ = query;
    emit queryChanged();
    // New input voids the running search at once; the next one starts after a typing pause.
    stop();
    clearHits();
    if (TextSearch::compile(query_, options_).isEmpty()) { debounce_.stop(); emit stateChanged(); return; }
    debounce_.start();
    emit stateChanged();
}
void DocumentSearch::setAccentSensitive(bool on) {
    if (options_.accents == on) return;
    options_.accents = on;
    emit queryChanged();
    if (open_ && !query_.trimmed().isEmpty()) search();
}
void DocumentSearch::setOpen(bool open) {
    if (open_ == open) return;
    open_ = open;
    emit openChanged();
    if (!open_) { debounce_.stop(); stop(); clearHits(); searchedOnce_ = false; emit stateChanged(); }
    else if (!query_.trimmed().isEmpty()) search();
}
void DocumentSearch::stop() {
    ++generation_; // batches of the old search no longer match
    if (running_ && backend_.cancel) backend_.cancel();
    running_ = false;
    pendingStep_ = 0;
}
void DocumentSearch::clearHits() {
    const bool had = !hits_.isEmpty() || current_ >= 0;
    if (!hits_.isEmpty()) { beginResetModel(); hits_.clear(); endResetModel(); }
    current_ = -1;
    searched_ = unrecognized_ = failed_ = total_ = 0;
    capped_ = false;
    firstHitMs_ = finishedMs_ = -1;
    firstHitPage_ = -1;
    if (had) { emit currentChanged(); bump(); }
}
void DocumentSearch::search() {
    debounce_.stop();
    const int step = pendingStep_;
    stop();
    clearHits();
    searchedOnce_ = false;
    SearchJob job;
    job.query = TextSearch::compile(query_, options_);
    if (job.query.isEmpty() || !open_ || !backend_.prepare || !backend_.prepare(job)) { emit stateChanged(); return; }
    job.generation = generation_;
    session_ = job.session;
    total_ = int(job.order.size());
    running_ = true;
    searchedOnce_ = true;
    pendingStep_ = step;
    clock_.start();
    qInfo("search_start generation=%llu pages=%d stored=%lld chars=%lld", generation_, total_, qint64(job.stored.size()), qint64(job.query.folded.size()));
    backend_.submit(std::move(job));
    emit stateChanged();
}
void DocumentSearch::accept(quint64 session, quint64 generation, const SearchBatch& batch) {
    if (generation != generation_ || session != session_ || !running_) return;
    searched_ += batch.searched; unrecognized_ += batch.unrecognized; failed_ += batch.failed;
    if (!batch.hits.isEmpty()) {
        if (firstHitMs_ < 0) {
            firstHitMs_ = clock_.nsecsElapsed() / 1e6;
            firstHitPage_ = batch.hits.first().page;
            qInfo("search_first_hit generation=%llu ms=%.3f page=%d", generation_, firstHitMs_, batch.hits.first().page);
        }
        // Batches arrive nearest-first from two lanes; the list stays in page order.
        for (const auto& hit : batch.hits) {
            const int row = int(std::upper_bound(hits_.begin(), hits_.end(), hit, before) - hits_.begin());
            beginInsertRows({}, row, row);
            hits_.insert(row, hit);
            endInsertRows();
            if (current_ >= row) ++current_;
        }
        if (current_ >= 0) emit currentChanged();
        bump();
    }
    if (batch.capped) capped_ = true;
    if (batch.finished || batch.capped) {
        running_ = false;
        finishedMs_ = clock_.nsecsElapsed() / 1e6;
        if (backend_.cancel) backend_.cancel(); // capped: the PDFium lane may still be reading
        qInfo("search_done generation=%llu ms=%.3f hits=%lld searched=%d unrecognized=%d failed=%d capped=%d", generation_, finishedMs_,
              qint64(hits_.size()), searched_, unrecognized_, failed_, int(capped_));
    }
    // Enter before the first results: go to the first hit after the reader once one is known.
    if (pendingStep_ != 0 && !hits_.isEmpty()) {
        int target = -1;
        if (pendingStep_ > 0) { for (int i = 0; i < hits_.size() && target < 0; ++i) if (hits_[i].page >= anchorPage_) target = i; }
        else for (int i = int(hits_.size()) - 1; i >= 0 && target < 0; --i) if (hits_[i].page <= anchorPage_) target = i;
        if (target < 0 && !running_) target = pendingStep_ > 0 ? 0 : int(hits_.size()) - 1;
        if (target >= 0) { pendingStep_ = 0; activate(target); }
    }
    if (!running_) pendingStep_ = 0;
    emit stateChanged();
}
void DocumentSearch::step(int direction) {
    if (debounce_.isActive()) search(); // Enter right after typing searches at once
    const int page = backend_.currentPage ? backend_.currentPage() : 0;
    if (hits_.isEmpty()) {
        if (running_) { pendingStep_ = direction; anchorPage_ = page; }
        return;
    }
    int target = -1;
    if (current_ >= 0) target = (current_ + direction + int(hits_.size())) % int(hits_.size());
    else if (direction > 0) {
        for (int i = 0; i < hits_.size() && target < 0; ++i) if (hits_[i].page >= page) target = i;
        if (target < 0) target = 0;
    } else {
        for (int i = int(hits_.size()) - 1; i >= 0 && target < 0; --i) if (hits_[i].page <= page) target = i;
        if (target < 0) target = int(hits_.size()) - 1;
    }
    activate(target);
}
void DocumentSearch::next() { step(1); }
void DocumentSearch::previous() { step(-1); }
void DocumentSearch::activate(int index) {
    if (index < 0 || index >= hits_.size()) return;
    const int old = current_;
    current_ = index;
    if (old >= 0 && old < hits_.size()) emit dataChanged(this->index(old), this->index(old), {Current});
    emit dataChanged(this->index(index), this->index(index), {Current});
    emit currentChanged();
    emit stateChanged();
    bump();
    const auto& hit = hits_[index];
    emit revealRequested(hit.page, united(hit.bands));
}
QPair<int,int> DocumentSearch::pageRange(int page) const {
    TextSearch::Hit key; key.page = page; key.first = -1;
    const auto first = std::lower_bound(hits_.begin(), hits_.end(), key, before);
    auto last = first;
    while (last != hits_.end() && last->page == page) ++last;
    return {int(first - hits_.begin()), int(last - hits_.begin())};
}
QVariantList DocumentSearch::rectangles(int page) const {
    QVariantList result;
    const auto [first, last] = pageRange(page);
    for (int i = first; i < last; ++i) if (i != current_) for (const auto& b : hits_[i].bands) result.append(b);
    return result;
}
QVariantList DocumentSearch::currentRectangles(int page) const {
    QVariantList result;
    if (current_ >= 0 && current_ < hits_.size() && hits_[current_].page == page)
        for (const auto& b : hits_[current_].bands) result.append(b);
    return result;
}
QString DocumentSearch::status() const {
    if (TextSearch::compile(query_, options_).isEmpty()) return {};
    if (!searchedOnce_ && !debounce_.isActive()) return tr("打开文档后可搜索");
    if (debounce_.isActive() || (running_ && hits_.isEmpty())) return tr("正在搜索… 已检索 %1 / %2 页").arg(searched_ + unrecognized_ + failed_).arg(total_);
    if (hits_.isEmpty()) return tr("未找到“%1”").arg(query_.trimmed());
    QString text = current_ >= 0 ? tr("第 %1 / %2 处").arg(current_ + 1).arg(hits_.size()) : tr("共 %1 处").arg(hits_.size());
    if (running_) text += tr(" · 已检索 %1 / %2 页").arg(searched_ + unrecognized_ + failed_).arg(total_);
    if (capped_) text += tr(" · 结果过多，只显示前 %1 处").arg(hits_.size());
    return text;
}
QString DocumentSearch::note() const {
    if (!searchedOnce_ || unrecognized_ + failed_ == 0) return {};
    QString text;
    if (unrecognized_ > 0) {
        text = tr("%1 页扫描页尚未识别文字，不在结果中").arg(unrecognized_);
        if (backend_.ocrPending && backend_.ocrPending()) text += tr("；后台识别完成后可再次搜索");
    }
    if (failed_ > 0) text += (text.isEmpty() ? QString() : QStringLiteral("；")) + tr("%1 页无法读取").arg(failed_);
    return text;
}
void DocumentSearch::reset() {
    debounce_.stop();
    stop();
    clearHits();
    searchedOnce_ = false;
    emit stateChanged();
}
void DocumentSearch::refresh() {
    if (open_ && !TextSearch::compile(query_, options_).isEmpty()) search();
}

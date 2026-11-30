#pragma once
#include <QtGlobal>

struct ReadingConfig {
    qint64 cpuBytes = 128 * 1024 * 1024;
    qint64 gpuBytes = 64 * 1024 * 1024;
    // CPU page cache of a tab behind another one (it keeps its visible pages beyond this).
    static constexpr qint64 backgroundCpuBytes = 16 * 1024 * 1024;
    static constexpr int maxDimension = 8192;
    static constexpr int previewWidth = 480;
    static constexpr int metadataBatch = 32;
    static constexpr int metadataSliceMs = 4;
    static constexpr int neighbors = 1;
    static constexpr int viewportDelayMs = 16;
    static constexpr qint64 textBytes = 16 * 1024 * 1024;
    static constexpr int textCharacters = 65536;
    static constexpr int selectionPages = 128;
    // Overlapping selection bands are split into disjoint pieces only up to this count per page.
    static constexpr int selectionDisjointBands = 256;
    static constexpr int textDeviceSize = 1 << 24;
    static constexpr int ocrWidth = 2400;
    static constexpr qint64 ocrImageBytes = 32 * 1024 * 1024;
    static constexpr double margin = 20;
    static constexpr double gap = 16;
};

// Whole-book background OCR (docs/OCR_SELECTION.md). One page at a time, after every foreground
// request, only once the user has left the document alone for idleMs.
struct OcrBookConfig {
    static constexpr int idleMs = 1500;
    static constexpr qint64 bookBytes = 256 * 1024 * 1024;   // one document, all profiles
    static constexpr qint64 totalBytes = 1024LL * 1024 * 1024; // every document; LRU by last use
    static constexpr int profilesPerBook = 2;                 // e.g. fra and fra+eng kept side by side
    static constexpr bool enabledByDefault = true;
};

// Full-text search (docs/ARCHITECTURE.md "全文搜索"). Measured on the fixed textbook: a stored
// OCR page reads, verifies and decodes in ~0.18 ms, so pages are scanned on every search with
// no index; PDFium text pages (~2 ms each) are cached on the search thread within a budget.
struct SearchConfig {
    static constexpr int debounceMs = 200;             // typing pause before a search starts
    static constexpr int maxHits = 5000;               // results kept per search; the search stops there
    static constexpr int pdfSliceMs = 8;               // longest PDFium text slice before a render may run
    static constexpr int batchMs = 16;                 // results reach the UI at most this often
    static constexpr qint64 nativeTextBytes = 32 * 1024 * 1024; // cached PDF text layers (LRU)
};

// Word-book review (docs/WORD_REVIEW.md). Scheduling is FSRS-6 with its published default
// weights; the remaining values are product choices, kept here so tests and docs share them.
struct ReviewConfig {
    static constexpr int maxWords = 5000;
    static constexpr double desiredRetention = 0.9;
    static constexpr int maxIntervalDays = 365;
    // Learning steps for new words and relearning steps after "forgot", in seconds.
    static constexpr int learningSteps[] = {60, 600};
    static constexpr int relearningSteps[] = {600};
    // A review day starts at this local hour, so evening reviews count toward the same day.
    static constexpr int dayStartHour = 4;
    // When nothing else is left, learning cards due within this many seconds are shown early.
    static constexpr int learnAheadSeconds = 20 * 60;
    static constexpr int defaultNewPerDay = 20;
    static constexpr int defaultReviewsPerDay = 200;
    static constexpr int maxPerDay = 9999;
    // Characters of an example sentence; longer sentences are cut around the word.
    static constexpr int sentenceLimit = 400;
};

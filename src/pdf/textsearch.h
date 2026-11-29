#pragma once
#include "textpage.h"
#include <QList>
#include <QMetaType>
#include <QRectF>
#include <QString>

// Full-text search over one page of characters (PDF text layer or OCR), pure and thread-safe:
// the PDFium thread uses it for native pages, the search thread for stored OCR pages
// (docs/ARCHITECTURE.md, "全文搜索").
//
// Matching rules:
// - case-insensitive (Unicode case folding), and accent-insensitive unless `accents` is set
//   ("eleve" finds "élève"); compatibility forms fold too (ﬁ→fi, full-width→ASCII, œ→oe);
// - any run of spaces and line breaks is one space; a line break between two CJK characters,
//   or a space OCR put between them, is nothing, so Chinese matches as a plain substring;
// - a hyphen (or PDFium's soft-hyphen marker) at the end of a line joins the two halves:
//   "élève" finds "élè-⏎ve", and "porte-monnaie" still finds "porte-⏎monnaie".
namespace TextSearch {
struct Options {
    bool accents = false; // true: "eleve" does not find "élève"
    bool operator==(const Options&) const = default;
};
// A folded query; empty when the text has nothing searchable.
struct Query {
    QString folded;
    Options options;
    bool isEmpty() const { return folded.isEmpty(); }
};
Query compile(const QString& text, Options options = {});
QString fold(const QString& text, Options options = {}); // the folded form, for tests and diagnostics

// Searchable form of a page: folded text plus, for every UTF-16 unit, the character index it
// came from. U+00AD in `text` marks a line-end hyphen (matches '-' or nothing).
struct PageText {
    QString text;
    QList<int> source;
};
PageText prepare(const TextPage& page, Options options);

struct Hit {
    int page = -1;
    int first = -1, last = -1;   // character indices in the page, inclusive
    QString before, match, after; // context as printed (original case/accents, one line)
    QList<QRectF> bands;         // highlight, normalized display coordinates of the page
};
// Hits on one page in reading order, at most `limit`. Non-overlapping.
QList<Hit> find(const TextPage& page, int number, const Query& query, int limit);
}
Q_DECLARE_METATYPE(TextSearch::Hit)

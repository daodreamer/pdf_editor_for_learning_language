#pragma once
// Word-book text helpers: PDF line joining, the example sentence around a looked-up word,
// highlighting the word inside it, and CSV / Anki export. Pure functions (docs/WORD_REVIEW.md).
#include <QPair>
#include <QString>
#include <QVariantList>

namespace WordBook {

// Selection or page text as running text: PDF line wraps become spaces, a soft/generated hyphen
// at a line end joins the parts, a visible one is kept ("peut-être"); blank lines and lines that
// open with a dialogue dash or list mark stay on their own line. Shared with DeepL translation.
QString joinPdfLines(const QString& text);

// The sentence of `text` (raw PDF/OCR text with line breaks) containing UTF-16 offset `anchor`.
// Lines are joined first; sentence ends are . ! ? … (with closing quotes) before an upper-case
// start, except after common abbreviations (M., Mme, p., etc.) and initials. Longer than `limit`:
// a window of about `limit` characters around the anchor, cut at spaces, marked with "…".
QString sentenceAround(const QString& text, int anchor, int limit);

// Start and length of the word in `context`: the selected form first, then the lemma, ignoring
// case and accents, at word boundaries; then a word starting with the lemma's stem
// ("aller" → "allions" is not found, but "parler" → "parlions" is). {-1, 0} when absent.
QPair<int,int> highlightRange(const QString& context, const QString& form, const QString& lemma);
// HTML-escaped context with the highlighted range wrapped in `open`…`close` (for Qt StyledText
// or Anki). Plain escaped text when nothing matches.
QString highlighted(const QString& context, const QString& form, const QString& lemma,
                    const QString& open, const QString& close);

// v1 lookup cards appended "\n（原文：<form>）" to the meaning; splits it off. Returns the form
// and removes the suffix from `meaning`, or returns empty and leaves it unchanged.
QString takeLegacyForm(QString& meaning);

// Export of the word list. CSV: RFC 4180, UTF-8 with BOM (Excel), all user fields.
// Anki: tab-separated with #separator/#html/#tags headers; fields word, meaning, example
// (word in bold), source, tags.
QByteArray exportCsv(const QVariantList& words);
QByteArray exportAnki(const QVariantList& words);

}

#pragma once
#include "textpage.h"
#include <QList>
#include <QRectF>

// Highlight geometry shared by the text selection and search hits: one band per visual line
// over the characters first..last (PDFium/OCR character indices, inclusive), in the page's
// normalized display coordinates (after rotation and crop), disjoint so a translucent fill
// never paints a pixel twice.
namespace TextBands {
QList<QRectF> bands(const TextPage& page, int first, int last);
// Widens [first,last] so it never ends inside one glyph that PDFium split into several
// characters with identical bounds (ligature, surrogate pair, combining sequence).
void widenToGlyphs(const TextPage& page, int& first, int& last);
}

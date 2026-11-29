#include "textsearch.h"
#include "textbands.h"
#include <array>

namespace {
constexpr QChar soft(0x00AD);      // line-end hyphen in prepared text: matches '-' or nothing
constexpr int contextChars = 40;   // context on each side of a hit, before trimming to a word

bool lineBreak(char32_t c) { return c == U'\r' || c == U'\n' || c == 0x2028 || c == 0x2029 || c == 0x0B || c == 0x0C; }
bool space(char32_t c) { return c == U' ' || c == U'\t' || c == 0x00A0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200B) || c == 0x202F || c == 0x205F; }
// PDFium reports a hyphen it recognised at a line end as U+0002; U+00AD is the soft hyphen.
bool softHyphen(char32_t c) { return c == 0x0002 || c == 0x00AD; }
bool hyphen(char32_t c) { return c == U'-' || c == 0x2010 || c == 0x2011; }
bool cjk(char32_t c) {
    return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F)
        || (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
}
bool letter(char32_t c) { return c && QChar::isLetter(c); }

QString foldSlow(char32_t c, bool accents) {
    QString s = QString::fromUcs4(&c, 1).normalized(QString::NormalizationForm_KD).toCaseFolded();
    if (!accents) s.removeIf([](QChar u) { return u.category() == QChar::Mark_NonSpacing; });
    return s;
}
// Latin-1 and Latin Extended-A/B fold through a table built once (French text is mostly here).
struct FoldTable {
    std::array<QString, 0x250> plain, accented;
    FoldTable() {
        for (char32_t c = 0; c < 0x250; ++c) { plain[c] = foldSlow(c, false); accented[c] = foldSlow(c, true); }
    }
};
const FoldTable& table() { static const FoldTable folds; return folds; }

// Appends the folded form of one visible character.
void foldInto(char32_t c, bool accents, QString& out) {
    if (c < 0x80) { out += QChar(char16_t(c >= 'A' && c <= 'Z' ? c + 32 : c)); return; }
    switch (c) {
    case 0x0152: case 0x0153: out += QLatin1String("oe"); return; // œ: "coeur" finds "cœur"
    case 0x00C6: case 0x00E6: out += QLatin1String("ae"); return;
    case 0x00DF: case 0x1E9E: out += QLatin1String("ss"); return; // full case folding, which Qt's is not
    case 0x2018: case 0x2019: case 0x201B: case 0x02BC: case 0x2032: out += u'\''; return;
    case 0x2010: case 0x2011: out += u'-'; return;
    default: break;
    }
    if (c < 0x250) { out += accents ? table().accented[c] : table().plain[c]; return; }
    // Han ideographs and kana fold to themselves; skip the normalizer for them.
    if ((c >= 0x3040 && c <= 0x30FF) || (c >= 0x3400 && c <= 0x9FFF) || (c >= 0x20000 && c <= 0x2FFFF)) { out += QString::fromUcs4(&c, 1); return; }
    out += foldSlow(c, accents);
}

// Builds the searchable text of any character sequence (page or query).
template<typename Source>
TextSearch::PageText build(qsizetype count, Source at, bool accents, bool keepSoft) {
    TextSearch::PageText out;
    out.text.reserve(count);
    out.source.reserve(count);
    bool pendingSpace = false, joined = false;
    int spaceSource = -1, hyphenAt = -1;
    char32_t previous = 0;
    bool letterBeforeHyphen = false;
    const auto append = [&](QChar unit, int index) { out.text += unit; out.source.append(index); };
    for (int i = 0; i < count; ++i) {
        const char32_t c = at(i);
        if (c == 0 || c > 0x10FFFF) continue;
        if (lineBreak(c)) {
            const qsizetype last = out.text.size() - 1;
            if (last >= 0 && out.text[last] == soft) { joined = true; pendingSpace = false; }
            else if (keepSoft && hyphenAt == last && last >= 0 && letterBeforeHyphen) {
                out.text[last] = soft; joined = true; pendingSpace = false; // "élè-⏎ve"
            } else if (!joined) { pendingSpace = true; if (spaceSource < 0) spaceSource = i; }
            hyphenAt = -1;
            continue;
        }
        if (space(c)) { if (!joined) { pendingSpace = true; if (spaceSource < 0) spaceSource = i; } continue; }
        if (softHyphen(c)) {
            if (keepSoft && !out.text.isEmpty()) append(soft, i);
            hyphenAt = -1;
            continue;
        }
        if (pendingSpace && !out.text.isEmpty() && !(cjk(previous) && cjk(c))) append(u' ', spaceSource);
        pendingSpace = false; joined = false; spaceSource = -1;
        const qsizetype before = out.text.size();
        foldInto(c, accents, out.text);
        for (qsizetype k = before; k < out.text.size(); ++k) out.source.append(i);
        if (hyphen(c)) { hyphenAt = int(out.text.size()) - 1; letterBeforeHyphen = letter(previous); }
        else hyphenAt = -1;
        previous = c;
    }
    return out;
}

QString display(const TextPage& page, int from, int to) {
    QString text;
    bool pendingSpace = false;
    for (int i = std::max(0, from); i <= to && i < page.characters.size(); ++i) {
        const char32_t c = page.characters[i].unicode;
        if (c == 0 || c > 0x10FFFF) continue;
        if (lineBreak(c) || space(c)) {
            // A line ending in a hyphen keeps the hyphen and joins the next line.
            if (!text.endsWith(u'-')) pendingSpace = true;
            continue;
        }
        if (pendingSpace && !text.isEmpty()) text += u' ';
        pendingSpace = false;
        text += softHyphen(c) ? QString(u'-') : QString::fromUcs4(&c, 1);
    }
    return text;
}
}

TextSearch::Query TextSearch::compile(const QString& text, Options options) {
    const auto units = text.toUcs4();
    auto built = build(units.size(), [&](int i) { return char32_t(units[i]); }, options.accents, false);
    Query query;
    query.folded = built.text.trimmed();
    query.options = options;
    return query;
}

QString TextSearch::fold(const QString& text, Options options) { return compile(text, options).folded; }

TextSearch::PageText TextSearch::prepare(const TextPage& page, Options options) {
    return build(page.characters.size(), [&](int i) { return page.characters[i].unicode; }, options.accents, true);
}

QList<TextSearch::Hit> TextSearch::find(const TextPage& page, int number, const Query& query, int limit) {
    QList<Hit> hits;
    if (query.isEmpty() || limit <= 0 || page.characters.isEmpty()) return hits;
    const auto prepared = prepare(page, query.options);
    const QChar* t = prepared.text.constData();
    const qsizetype n = prepared.text.size();
    const QChar* q = query.folded.constData();
    const qsizetype m = query.folded.size();
    for (qsizetype s = 0; s < n && hits.size() < limit;) {
        if (t[s] != q[0]) { ++s; continue; }
        qsizetype j = 0, k = s;
        while (j < m && k < n) {
            if (t[k] == soft) { if (q[j] == u'-') ++j; ++k; continue; }
            if (t[k] != q[j]) break;
            ++j; ++k;
        }
        // Accent-sensitive: "e" must not end inside a decomposed "é" (e + combining accent).
        if (j < m || (query.options.accents && k < n && t[k].category() == QChar::Mark_NonSpacing)) { ++s; continue; }
        Hit hit;
        hit.page = number;
        hit.first = prepared.source[s];
        hit.last = prepared.source[k - 1];
        TextBands::widenToGlyphs(page, hit.first, hit.last);
        hit.bands = TextBands::bands(page, hit.first, hit.last);
        hit.match = display(page, hit.first, hit.last);
        hit.before = display(page, hit.first - contextChars, hit.first - 1);
        hit.after = display(page, hit.last + 1, hit.last + contextChars);
        // Whole words at the cut edges where there is a space to cut at.
        if (hit.first - contextChars > 0) {
            if (const auto cut = hit.before.indexOf(u' '); cut >= 0 && cut < hit.before.size() - 1) hit.before = hit.before.mid(cut + 1);
            hit.before.prepend(QChar(0x2026));
        }
        if (hit.last + contextChars < page.characters.size() - 1) {
            if (const auto cut = hit.after.lastIndexOf(u' '); cut > 0) hit.after.truncate(cut);
            hit.after.append(QChar(0x2026));
        }
        // A space between the context and the hit belongs to the context.
        const auto gap = [&](int a, int b) {
            for (int i = std::max(0, a); i <= b && i < page.characters.size(); ++i)
                if (lineBreak(page.characters[i].unicode) || space(page.characters[i].unicode)) return true;
            return false;
        };
        if (!hit.before.isEmpty() && hit.first > 0 && gap(hit.first - 1, hit.first - 1)) hit.before += u' ';
        if (!hit.after.isEmpty() && gap(hit.last + 1, hit.last + 1) && !hit.match.endsWith(u'-')) hit.after.prepend(u' ');
        hits.append(std::move(hit));
        s = k;
    }
    return hits;
}

// Full-text search: folding and matching rules, highlight geometry against the selection's,
// search over a native text layer and over stored whole-book OCR, cancellation and stale
// results, keyboard flow in the real UI, and the fixed real textbook. Opt-in measurements and
// the benchmark feed docs/ARCHITECTURE.md "全文搜索" (benchmarks/run-search.py).
// fpdfview.h includes <windows.h> on Windows; keep its min/max macros away from std::min/max.
#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "testsupport.h"
#include "shellstate.h"
#include "textsearch.h"
#include "textbands.h"
#include "ocrbookstore.h"
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPdfWriter>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <chrono>
#include <mutex>
#include <fpdfview.h>
#include <fpdf_text.h>
#include <cpp/fpdf_scopers.h>
#ifdef Q_OS_MACOS
#include <mach/mach.h>
#include <sys/resource.h>
#endif

namespace {
// Characters laid out left to right; '\n' starts a new line (invisible, like OCR output).
TextPage page(const QString& content) {
    TextPage page; page.ocr = true;
    double x = 0.1, y = 0.1;
    for (auto u : content.toUcs4()) {
        if (u == U'\n') { page.characters.append({U'\n', {}, false}); x = 0.1; y += 0.03; continue; }
        const bool visible = u != U' ';
        page.characters.append({char32_t(u), visible ? QRectF(x, y, 0.01, 0.02) : QRectF(), visible});
        x += 0.011;
    }
    return page;
}
QStringList matches(const QString& content, const QString& query, TextSearch::Options options = {}) {
    QStringList result;
    for (const auto& hit : TextSearch::find(page(content), 0, TextSearch::compile(query, options), 100)) result << hit.match;
    return result;
}
TextSearch::Options accents() { TextSearch::Options o; o.accents = true; return o; }
QByteArray hexHash(const QString& path) {
    QFile file(path); if (!file.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256); hash.addData(&file); return hash.result().toHex();
}
// A text-layer book: every page has `lines(page)` as separate drawn lines.
QString makeTextBook(const QString& path, int pages, const std::function<QStringList(int)>& lines) {
    QPdfWriter writer(path); writer.setResolution(72); writer.setPageSize(QPageSize(QPageSize::A4));
    QPainter painter(&writer); painter.setFont(QFont("Arial", 11));
    for (int p = 0; p < pages; ++p) {
        if (p) writer.newPage();
        const auto text = lines(p);
        for (int i = 0; i < text.size(); ++i) painter.drawText(60, 80 + i * 18, text[i]);
    }
    return path;
}
// Image-only pages: no text layer at all.
QString makeScanBook(const QString& path, int pages) {
    QPdfWriter writer(path); writer.setResolution(72); writer.setPageSize(QPageSize(QPageSize::A5));
    QPainter painter(&writer);
    for (int p = 0; p < pages; ++p) {
        if (p) writer.newPage();
        QImage image(200, 280, QImage::Format_RGB32); image.fill(QColor(250 - p, 250, 250));
        painter.drawImage(painter.viewport(), image);
    }
    return path;
}
bool waitDone(DocumentSearch* search, int ms = 30000) {
    QElapsedTimer timer; timer.start();
    while (search->running() || search->status().startsWith(QStringLiteral("正在搜索"))) {
        if (timer.elapsed() > ms) return false;
        QTest::qWait(10);
    }
    return true;
}
// Copies a directory tree (an OCR book store) into the isolated workspace.
bool copyTree(const QString& from, const QString& to) {
    QDir source(from);
    if (!source.exists() || !QDir().mkpath(to)) return false;
    for (const auto& info : source.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        const auto target = to + '/' + info.fileName();
        if (info.isDir() ? !copyTree(info.absoluteFilePath(), target) : (!QFile::exists(target) && !QFile::copy(info.absoluteFilePath(), target))) return false;
    }
    return true;
}
void openDocument(ShellState& shell, const QString& path) {
    shell.selectFile(QUrl::fromLocalFile(path));
    QTRY_VERIFY_WITH_TIMEOUT(shell.storageReady() && shell.pageCount() > 0, 20000);
}
void shutdown(ShellState& shell) { shell.beginShutdown(); QTRY_VERIFY_WITH_TIMEOUT(shell.shutdownComplete(), 30000); }
// Whole-process figures (all threads, GUI, PDFium): not search-only resources.
QJsonObject processSample() {
    QJsonObject row;
#ifdef Q_OS_MACOS
    task_vm_info_data_t vm{}; mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&vm), &count) == KERN_SUCCESS) {
        row["resident_bytes"] = double(vm.resident_size); row["footprint_bytes"] = double(vm.phys_footprint);
    }
    rusage usage{}; getrusage(RUSAGE_SELF, &usage);
    row["cpu_seconds"] = usage.ru_utime.tv_sec + usage.ru_utime.tv_usec / 1e6 + usage.ru_stime.tv_sec + usage.ru_stime.tv_usec / 1e6;
    row["peak_resident_bytes"] = double(usage.ru_maxrss);
#endif
    return row;
}
QJsonObject stats(QList<double> v) {
    std::sort(v.begin(), v.end());
    const auto pct = [&](double p) { return v.isEmpty() ? 0.0 : v[std::max(0, int(std::ceil(p * v.size())) - 1)]; };
    return {{"frames", v.size()}, {"p50_ms", pct(.5)}, {"p95_ms", pct(.95)}, {"p99_ms", pct(.99)}, {"max_ms", pct(1)},
        {"over_16_67", int(std::count_if(v.begin(), v.end(), [](double t) { return t > 16.67; }))}};
}
}

class SearchTests : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> workspace_;
    const QString text_ = LANGLERN_FIXTURE("text.pdf");
private slots:
    void init() {
        workspace_ = std::make_unique<QTemporaryDir>();
        setTestEnvironment("LANGLERN_WORKSPACE_DIR", workspace_->path());
    }

    // ---- Matching rules (pure) ----
    void caseAndAccentFolding() {
        const auto text = QStringLiteral("L'ÉLÈVE et l'élève, puis élève décomposé.");
        // Default: case- and accent-insensitive, precomposed or decomposed alike.
        QCOMPARE(matches(text, "eleve").size(), 3);
        QCOMPARE(matches(text, QStringLiteral("ÉLÈVE")).size(), 3);
        QCOMPARE(matches(text, QStringLiteral("élève")).first(), QStringLiteral("ÉLÈVE"));
        QCOMPARE(matches(text, "decompose"), QStringList{QStringLiteral("décomposé")});
        // Accent-sensitive: still case-insensitive; a plain e no longer finds é.
        QVERIFY(matches(text, "eleve", accents()).isEmpty());
        QCOMPARE(matches(text, QStringLiteral("élève"), accents()).size(), 3);
        QCOMPARE(matches(text, QStringLiteral("ÉLÈVE"), accents()).size(), 3);
        QVERIFY(matches(text, QStringLiteral("élevé"), accents()).isEmpty());
        QVERIFY(matches(QStringLiteral("e\u0301"), "e", accents()).isEmpty()); // not the base of a decomposed é
        QCOMPARE(matches(QStringLiteral("e\u0301"), "e").size(), 1);
        // Compatibility forms and typography: ligatures, œ, curly apostrophe, full-width, ß.
        QCOMPARE(matches(QStringLiteral("le cœur bat"), "coeur").size(), 1);
        QCOMPARE(matches(QStringLiteral("le cœur bat"), QStringLiteral("cœur")).size(), 1);
        QCOMPARE(matches(QStringLiteral("une ﬁn"), "fin").size(), 1);
        QCOMPARE(matches(QStringLiteral("aujourd’hui"), "aujourd'hui").size(), 1);
        QCOMPARE(matches(QStringLiteral("ＢＯＮＪＯＵＲ"), "bonjour").size(), 1);
        QCOMPARE(matches(QStringLiteral("Straße"), "strasse").size(), 1);
        QCOMPARE(TextSearch::fold(QStringLiteral("  Élève   Été ")), QStringLiteral("eleve ete"));
        QVERIFY(TextSearch::compile("   ").isEmpty());
        // Non-overlapping, in reading order.
        QCOMPARE(matches("aaaa", "aa").size(), 2);
    }
    void lineBreaksAndHyphens() {
        // A word hyphenated across lines is found whole and with or without accents.
        QCOMPARE(matches(QStringLiteral("un élè-\nve sérieux"), QStringLiteral("élève")), QStringList{QStringLiteral("élè-ve")});
        QCOMPARE(matches(QStringLiteral("un élè-\nve sérieux"), "eleve").size(), 1);
        QCOMPARE(matches(QStringLiteral("un élè-  \n  ve"), "eleve").size(), 1); // spaces around the break
        // A compound split at its hyphen still matches with the hyphen (and without it).
        QCOMPARE(matches(QStringLiteral("le porte-\nmonnaie"), "porte-monnaie").size(), 1);
        QCOMPARE(matches(QStringLiteral("le porte-\nmonnaie"), "portemonnaie").size(), 1);
        // A hyphen inside a line is a real hyphen.
        QVERIFY(matches(QStringLiteral("le porte-monnaie"), "portemonnaie").isEmpty());
        QCOMPARE(matches(QStringLiteral("le porte-monnaie"), "porte-monnaie").size(), 1);
        // PDFium's line-end hyphen marker and the soft hyphen.
        QCOMPARE(matches(QStringLiteral("élè\u0002\r\nve"), "eleve").size(), 1);
        QCOMPARE(matches(QStringLiteral("élè­ve"), "eleve").size(), 1);
        // Phrases across a plain line break, and any run of spaces, are one space.
        QCOMPARE(matches(QStringLiteral("Je dis bonjour\nà tout le monde"), QStringLiteral("bonjour à tout")).size(), 1);
        QCOMPARE(matches(QStringLiteral("Je dis bonjour\r\nà tout"), "bonjour a").size(), 1);
        QCOMPARE(matches(QStringLiteral("bonjour     monde"), "bonjour  monde").size(), 1);
        QVERIFY(matches(QStringLiteral("bonjourmonde"), "bonjour monde").isEmpty());
        // A digit range broken after a dash is not a hyphenated word.
        QVERIFY(matches(QStringLiteral("pages 12-\n14"), "1214").isEmpty());
    }
    void chineseSubstrings() {
        QCOMPARE(matches(QStringLiteral("我们学习中文练习册"), QStringLiteral("文练")).size(), 1);
        QCOMPARE(matches(QStringLiteral("中文\n练习"), QStringLiteral("中文练习")).size(), 1); // no space between CJK lines
        QCOMPARE(matches(QStringLiteral("中 文 练 习"), QStringLiteral("中文练习")).size(), 1); // OCR spaces
        QCOMPARE(matches(QStringLiteral("课文：Bonjour 中文"), QStringLiteral("bonjour 中文")).size(), 1);
        QCOMPARE(matches(QStringLiteral("第一课 第二课"), QStringLiteral("课")).size(), 2);
    }
    void hitGeometryAndContext() {
        const auto two = page(QStringLiteral("Avant la fin de la ligne un élè-\nve arrive ensuite avec le reste de la phrase qui continue longtemps."));
        const auto hits = TextSearch::find(two, 4, TextSearch::compile("eleve arrive"), 10);
        QCOMPARE(hits.size(), 1);
        const auto& hit = hits.first();
        QCOMPARE(hit.page, 4);
        QCOMPARE(hit.match, QStringLiteral("élè-ve arrive"));
        QVERIFY(hit.before.endsWith(QStringLiteral("un ")));
        QVERIFY(hit.after.startsWith(QStringLiteral(" ensuite")));
        QVERIFY(hit.after.endsWith(QChar(0x2026)));
        // One band per line, the same geometry the text selection paints for that range.
        QCOMPARE(hit.bands.size(), 2);
        QCOMPARE(hit.bands, TextBands::bands(two, hit.first, hit.last));
        for (const auto& b : hit.bands) QVERIFY(QRectF(0, 0, 1, 1).contains(b));
        QVERIFY(hit.bands[0].bottom() <= hit.bands[1].top() + 1e-9);
        QVERIFY(TextSearch::find(two, 0, TextSearch::compile("eleve"), 0).isEmpty()); // limit honoured
    }

    // ---- Native text layer through ShellState and the PDFium lane ----
    void nativeRotationZoomAndSelectionGeometry() {
        ShellState shell;
        shell.updateViewport(0, 700, 1000, 1.5);
        openDocument(shell, text_);
        auto* search = shell.search();
        search->setOpen(true);
        search->setQuery("hello world");
        search->search();
        QVERIFY(waitDone(search));
        QCOMPARE(search->count(), 8); // one per page: four rotations x two user units
        QCOMPARE(search->searchedPages(), 8);
        QCOMPARE(search->unrecognizedPages(), 0);
        auto* selection = shell.textSelection();
        for (int i = 0; i < search->count(); ++i) {
            const auto& hit = search->hit(i);
            QCOMPARE(hit.page, i); // page order
            QCOMPARE(hit.match, QStringLiteral("Hello World"));
            // The hit band equals the selection's band over the same characters on that page.
            shell.goToPage(hit.page + 1);
            QTRY_VERIFY_WITH_TIMEOUT(selection->snapshot(hit.page), 10000);
            const auto data = selection->snapshot(hit.page);
            QCOMPARE(hit.bands, TextBands::bands(*data, hit.first, hit.last));
            const auto start = data->characters[hit.first].box.center(), end = data->characters[hit.last].box.center();
            selection->begin(hit.page, start.x(), start.y(), 0, 0); selection->extend(hit.page, end.x(), end.y());
            QCOMPARE(selection->text(), QStringLiteral("Hello World"));
            QVariantList bands; for (const auto& b : hit.bands) bands.append(b);
            QCOMPARE(selection->rectangles(hit.page), bands);
            selection->clear();
            // Rotation: the highlight sits where the rotated "Hello World" is (text_tests checks
            // the glyph); vertical text keeps one band per glyph, so compare their union.
            QRectF band; for (const auto& b : hit.bands) band = band.isNull() ? b : band.united(b);
            const int p = hit.page;
            if (p % 4 == 0) QVERIFY(band.left() < 0.08 && band.top() < 0.08 && band.width() > band.height());
            if (p % 4 == 1) QVERIFY(band.right() > 0.9 && band.top() < 0.08 && band.height() > band.width());
            if (p % 4 == 2) QVERIFY(band.right() > 0.9 && band.bottom() > 0.9 && band.width() > band.height());
            if (p % 4 == 3) QVERIFY(band.left() < 0.1 && band.bottom() > 0.9 && band.height() > band.width());
        }
        // Chinese, ligature and combining characters of the text layer.
        search->setQuery(QStringLiteral("中文")); search->search(); QVERIFY(waitDone(search)); QCOMPARE(search->count(), 8);
        search->setQuery("fi"); search->search(); QVERIFY(waitDone(search)); QCOMPARE(search->count(), 8);
        search->setQuery("e"); search->setAccentSensitive(true); search->search(); QVERIFY(waitDone(search));
        const int plainE = search->count();
        search->setAccentSensitive(false); QVERIFY(waitDone(search));
        QVERIFY(search->count() > plainE); // the é counts once accents are folded
        // Zoom: normalized bands do not change; reveal puts the hit inside the viewport at any zoom.
        search->setQuery("second line"); search->search(); QVERIFY(waitDone(search));
        QCOMPARE(search->count(), 8);
        const auto before = search->hit(5).bands;
        for (double zoom : {2.0, 0.5, 3.0}) {
            shell.setZoom(zoom);
            QCOMPARE(search->hit(5).bands, before);
            const auto area = before.first();
            const auto origin = shell.revealArea(5, area);
            const double y = shell.pageTop(5) + area.top() * shell.pageHeight(5);
            const double x = shell.pageLeft(5) + area.left() * shell.pageWidth();
            QVERIFY2(y >= origin.y() && y + area.height() * shell.pageHeight(5) <= origin.y() + 700, qPrintable(QString::number(zoom)));
            QVERIFY(x >= origin.x() - 1 && x + area.width() * shell.pageWidth() <= origin.x() + 1000 + 1);
            QCOMPARE(shell.currentPage(), 6);
        }
        // Next / previous wrap around; the current hit has its own highlight.
        shell.setZoom(1);
        shell.goToPage(3);
        QSignalSpy reveal(search, &DocumentSearch::revealRequested);
        search->next();
        QCOMPARE(search->currentIndex(), 2); // first hit at or after the reader's page
        QCOMPARE(reveal.size(), 1);
        QCOMPARE(reveal.last()[0].toInt(), 2);
        QVERIFY(!search->currentRectangles(2).isEmpty());
        QVERIFY(search->rectangles(2).isEmpty()); // the current hit is not drawn twice
        QCOMPARE(search->rectangles(4).size(), 1); // unrotated page: one band (rotated 90/270 pages keep one per glyph)
        search->previous(); search->previous(); search->previous();
        QCOMPARE(search->currentIndex(), 7);
        search->next();
        QCOMPARE(search->currentIndex(), 0);
        QCOMPARE(search->status(), QStringLiteral("第 1 / 8 处"));
        search->setOpen(false);
        QCOMPARE(search->count(), 0);
        QVERIFY(search->currentRectangles(0).isEmpty());
        shutdown(shell);
    }
    void nativeHyphenatedLines() {
        const auto path = makeTextBook(workspace_->filePath("hyphen.pdf"), 2, [](int p) {
            return p == 0 ? QStringList{QStringLiteral("Aujourd'hui l'élè-"), QStringLiteral("ve étudie le porte-"), QStringLiteral("monnaie du français.")}
                          : QStringList{QStringLiteral("Rien ici.")};
        });
        ShellState shell;
        openDocument(shell, path);
        auto* search = shell.search();
        search->setOpen(true);
        for (const auto& [query, expected] : {std::pair{QStringLiteral("eleve etudie"), 1}, {QStringLiteral("élève"), 1},
                 {QStringLiteral("porte-monnaie"), 1}, {QStringLiteral("du francais"), 1}, {QStringLiteral("rien ici"), 1}}) {
            search->setQuery(query); search->search();
            QVERIFY(waitDone(search));
            QVERIFY2(search->count() == expected, qPrintable(query + " " + QString::number(search->count())));
        }
        search->setQuery("eleve");
        search->search(); QVERIFY(waitDone(search));
        QCOMPARE(search->hit(0).bands.size(), 2); // two lines, two bands
        shutdown(shell);
    }
    void cancellationStaleResultsAndDocumentSwitch() {
        // 160 text pages: long enough that a search is still running when the next input comes.
        const auto path = makeTextBook(workspace_->filePath("long.pdf"), 160, [](int p) {
            QStringList lines;
            for (int i = 0; i < 40; ++i) lines << QStringLiteral("alpha page %1 ligne %2 beta%3").arg(p + 1).arg(i).arg(p % 2 ? QStringLiteral(" gamma") : QString());
            return lines;
        });
        ShellState shell;
        openDocument(shell, path);
        auto* search = shell.search();
        search->setOpen(true);
        // Nearest pages first: from page 80 the first hit is on page 80.
        shell.goToPage(80);
        search->setQuery("ligne 3 beta gamma");
        search->search();
        QTRY_VERIFY_WITH_TIMEOUT(search->firstHitPage() >= 0, 10000);
        const int firstPage = search->firstHitPage();
        QVERIFY2(std::abs(firstPage - 79) <= 1, qPrintable(QString::number(firstPage)));
        // New input voids the running search at once; only results for the new text arrive.
        const auto oldGeneration = search->generation();
        search->setQuery("ligne 7 beta gamma");
        QVERIFY(search->generation() != oldGeneration);
        QCOMPARE(search->count(), 0);
        QVERIFY(!search->running()); // waiting for the typing pause
        SearchBatch stale; TextSearch::Hit ghost; ghost.page = 1; ghost.match = "ghost"; stale.hits << ghost;
        search->accept(shell.sessionId(), oldGeneration, stale); // a late batch of the old search
        QCOMPARE(search->count(), 0);
        QVERIFY(waitDone(search));
        QCOMPARE(search->count(), 80); // odd pages carry "gamma"
        for (int i = 0; i < search->count(); ++i) QVERIFY(search->hit(i).match.startsWith(QStringLiteral("ligne 7")));
        // Repeating a search reads cached text layers: no PDFium lane needed, same results.
        search->search(); QVERIFY(waitDone(search)); QCOMPARE(search->count(), 80);
        // Switching documents mid-search stops it and drops everything of the old document.
        search->setQuery("alpha");
        search->search();
        QTRY_VERIFY_WITH_TIMEOUT(search->count() > 0, 10000);
        const auto oldSession = shell.sessionId();
        openDocument(shell, text_);
        QVERIFY(shell.sessionId() != oldSession);
        QCOMPARE(search->count(), 0);
        QTest::qWait(300);
        QCOMPARE(search->count(), 0);
        QVERIFY(!search->running());
        search->search(); QVERIFY(waitDone(search));
        QCOMPARE(search->count(), 0); // "alpha" is not in text.pdf
        // Closing the document leaves nothing to search.
        shell.clearSelection();
        search->search();
        QVERIFY(!search->running());
        QCOMPARE(search->count(), 0);
        shutdown(shell);
    }
    void storedOcrAndUnrecognizedScans() {
        // A scanned book (no text layer): pages 0 and 2 are in the whole-book OCR store.
        const auto path = makeScanBook(workspace_->filePath("scan-book.pdf"), 4);
        const auto models = OcrBook::modelDirectory();
        QString error;
        const auto profile = OcrBook::profile("fra", models, &error);
        if (profile.isEmpty()) QSKIP(qPrintable("OCR models unavailable; stored-OCR search NOT executed: " + error));
        const auto identity = hexHash(path);
        {
            OcrBookStore store(OcrBook::defaultRoot(), {OcrBookConfig::bookBytes, OcrBookConfig::totalBytes, OcrBookConfig::profilesPerBook});
            QVERIFY(store.open(identity, profile, "fra", 4).error.isEmpty());
            const QTransform toPdf(420, 0, 0, -595, 0, 595);
            const auto ocr = [](const QString& text) { auto p = std::make_shared<TextPage>(page(text)); return TextSnapshot(p); };
            QVERIFY(store.write({0, false, ocr(QStringLiteral("Leçon 1 : l'élève dit bonjour.\n中文 练习")), toPdf}, &error));
            QVERIFY(store.write({2, false, ocr(QStringLiteral("Un autre élè-\nve répond.")), toPdf}, &error));
        }
        ShellState shell;
        openDocument(shell, path);
        QTRY_VERIFY_WITH_TIMEOUT(shell.ocrBookReady(), 15000);
        QCOMPARE(shell.ocrBookDone(), 2);
        auto* search = shell.search();
        search->setOpen(true);
        search->setQuery("eleve");
        search->search();
        QVERIFY(waitDone(search));
        QCOMPARE(search->count(), 2);
        QCOMPARE(search->hit(0).page, 0);
        QCOMPARE(search->hit(1).page, 2);
        QCOMPARE(search->hit(1).match, QStringLiteral("élè-ve"));
        QCOMPARE(search->searchedPages(), 2);
        QCOMPARE(search->unrecognizedPages(), 2);
        QVERIFY2(search->note().contains(QStringLiteral("2 页扫描页尚未识别文字")), qPrintable(search->note()));
        search->setQuery(QStringLiteral("中文练习")); search->search(); QVERIFY(waitDone(search));
        QCOMPARE(search->count(), 1);
        // Another OCR language is another profile: none of these pages, results gone.
        shell.setOcrLanguage("eng");
        QCOMPARE(search->count(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(shell.ocrBookReady(), 15000);
        QVERIFY(waitDone(search));
        QCOMPARE(search->count(), 0);
        QCOMPARE(search->unrecognizedPages(), 4);
        shutdown(shell);
    }

    // ---- Real UI: keyboard flow ----
    void keyboardFlow() {
        ShellState shell;
        QQmlApplicationEngine engine;
        engine.setInitialProperties({{"shell", QVariant::fromValue(&shell)}});
        engine.loadFromModule("Langlern.Shell", "Main");
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0)); QVERIFY(window);
        QVERIFY(showTestWindow(window));
        shell.selectFile(QUrl::fromLocalFile(text_));
        QTRY_VERIFY_WITH_TIMEOUT(shell.storageReady() && shell.pageCount() == 8 && !shell.busy(), 20000);
        QQuickItem* field = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((field = findItem(window->contentItem(), "searchField")), 10000);
        // QML shortcuts fire only in the focus window.
        window->requestActivate(); QVERIFY2(QTest::qWaitForWindowActive(window), "Test window could not become active (desktop focus held elsewhere)");
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier); // ⌘F on macOS, Ctrl+F on Windows
        QTRY_VERIFY(shell.search()->isOpen());
        QTRY_VERIFY(field->hasActiveFocus());
        for (const char c : QByteArray("second")) QTest::keyClick(window, c);
        QCOMPARE(shell.search()->query(), QStringLiteral("second"));
        QTest::keyClick(window, Qt::Key_Return); // searches at once, then goes to the first hit
        QTRY_VERIFY_WITH_TIMEOUT(shell.search()->currentIndex() == 0, 10000);
        QCOMPARE(shell.search()->count(), 8);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(shell.search()->currentIndex(), 1);
        QTRY_COMPARE(shell.currentPage(), 2);
        QTest::keyClick(window, Qt::Key_Return, Qt::ShiftModifier);
        QTest::keyClick(window, Qt::Key_Return, Qt::ShiftModifier);
        QTRY_COMPARE(shell.search()->currentIndex(), 7); // wrapped to the last hit
        QTRY_COMPARE(shell.currentPage(), 8);
        // Highlight layers on the page sheets, separate from the page image.
        QQuickItem* current = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            std::function<QQuickItem*(QQuickItem*)> find = [&](QQuickItem* item) -> QQuickItem* {
                if (item->objectName() == "searchCurrentHit" && !item->property("rectangles").toList().isEmpty()) return item;
                for (auto* child : item->childItems()) if (auto* f = find(child)) return f;
                return nullptr;
            };
            return (current = find(window->contentItem())) != nullptr;
        }(), 5000);
        QVERIFY(current->isVisible());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!shell.search()->isOpen());
        QVERIFY(!current->isVisible());
        QCOMPARE(shell.search()->count(), 0);
        // Reopening keeps the text and searches it again.
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
        QTRY_VERIFY(shell.search()->isOpen());
        QTRY_COMPARE_WITH_TIMEOUT(shell.search()->count(), 8, 10000);
        shutdown(shell);
    }

    // ---- Fixed real textbook (AGENTS.md) ----
    void realTextbook() {
        const auto path = realTextbookPath();
        if (path.isEmpty()) QSKIP("Fixed real textbook unavailable; real textbook search NOT executed");
        const auto before = hexHash(path);
        // A copy of a full-book OCR store of this textbook makes the French words searchable;
        // without one every page is an unrecognised scan and the panel says so.
        const auto store = qEnvironmentVariable("LANGLERN_SEARCH_OCR_STORE");
        if (!store.isEmpty()) {
            QVERIFY(copyTree(store, OcrBook::defaultRoot()));
        }
        ShellState shell;
        openDocument(shell, path);
        QTRY_VERIFY_WITH_TIMEOUT(shell.ocrBookReady(), 30000);
        auto* search = shell.search();
        search->setOpen(true);
        shell.goToPage(34);
        search->setQuery("bonjour"); search->search();
        QVERIFY(waitDone(search, 60000));
        QCOMPARE(search->totalPages(), shell.pageCount());
        if (shell.ocrBookDone() == 0) {
            QCOMPARE(search->count(), 0);
            QCOMPARE(search->unrecognizedPages(), shell.pageCount());
            QVERIFY(search->note().contains(QStringLiteral("尚未识别")));
            qInfo("real_textbook_search no OCR store: %d pages unrecognized (French word hits NOT checked)", search->unrecognizedPages());
        } else {
            for (const auto& word : {QStringLiteral("bonjour"), QStringLiteral("eleve"), QStringLiteral("français"), QStringLiteral("leçon")}) {
                search->setQuery(word); search->search();
                QVERIFY(waitDone(search, 60000));
                QVERIFY2(search->count() > 0, qPrintable(word));
                QVERIFY(search->searchedPages() + search->unrecognizedPages() <= shell.pageCount());
                QCOMPARE(search->searchedPages(), shell.ocrBookDone());
                for (int i = 0; i < std::min(search->count(), 20); ++i)
                    QVERIFY2(TextSearch::fold(search->hit(i).match) == TextSearch::fold(word), qPrintable(search->hit(i).match));
                qInfo("real_textbook_search word=%s hits=%d first_hit_ms=%.3f done_ms=%.3f", qPrintable(word), search->count(), search->firstHitMs(), search->finishedMs());
            }
            search->setAccentSensitive(true);
            search->setQuery("eleve"); search->search(); QVERIFY(waitDone(search, 60000));
            const int strict = search->count();
            search->setAccentSensitive(false); QVERIFY(waitDone(search, 60000));
            QVERIFY(search->count() > strict);
        }
        shutdown(shell);
        QCOMPARE(hexHash(path), before);
    }

    // ---- Opt-in measurements (benchmarks/run-search.py); skipped in CTest ----
    void measureScanCost() {
        // LANGLERN_SEARCH_MEASURE_STORE=<ocr-books-v1>/<identity>/<profile>: per-page costs.
        const auto store = qEnvironmentVariable("LANGLERN_SEARCH_MEASURE_STORE");
        if (store.isEmpty()) QSKIP("Opt-in measurement");
        QDir profile(store), identity(store); identity.cdUp(); QDir root(identity.absolutePath()); root.cdUp();
        OcrBookReader reader(root.absolutePath(), identity.dirName().toLatin1(), profile.dirName().toLatin1());
        const auto pages = reader.pages();
        QVERIFY(!pages.isEmpty());
        for (const auto& word : {QStringLiteral("bonjour"), QStringLiteral("eleve"), QStringLiteral("français"), QStringLiteral("zzzz")}) {
            QElapsedTimer total; total.start();
            qint64 readNs = 0, findNs = 0, chars = 0; int hits = 0;
            for (int p : pages) {
                QElapsedTimer t; t.start();
                const auto record = reader.page(p);
                readNs += t.nsecsElapsed(); t.restart();
                if (!record || !record->text) continue;
                chars += record->text->characters.size();
                hits += int(TextSearch::find(*record->text, p, TextSearch::compile(word), 5000).size());
                findNs += t.nsecsElapsed();
            }
            qInfo().noquote() << QJsonDocument(QJsonObject{{"source", "ocr-store"}, {"query", word}, {"pages", pages.size()}, {"chars", chars},
                {"hits", hits}, {"read_ms", readNs / 1e6}, {"find_ms", findNs / 1e6}, {"total_ms", total.nsecsElapsed() / 1e6}}).toJson(QJsonDocument::Compact);
        }
        // Native text layer: PDFium cost per page on a synthetic text PDF (no ShellState alive).
        const int nativePages = std::max(20, qEnvironmentVariableIntValue("LANGLERN_SEARCH_MEASURE_NATIVE_PAGES"));
        const auto path = makeTextBook(workspace_->filePath("native.pdf"), nativePages, [](int p) {
            QStringList lines; for (int i = 0; i < 50; ++i) lines << QStringLiteral("Ligne %1 : l'élève étudie le français à l'école, page %2.").arg(i).arg(p + 1);
            return lines;
        });
        FPDF_InitLibrary();
        {
            ScopedFPDFDocument document(FPDF_LoadDocument(path.toUtf8().constData(), nullptr));
            QVERIFY(document);
            qint64 loadNs = 0, extractNs = 0, findNs = 0, chars = 0;
            for (int p = 0; p < FPDF_GetPageCount(document.get()); ++p) {
                QElapsedTimer t; t.start();
                ScopedFPDFPage pdfPage(FPDF_LoadPage(document.get(), p));
                ScopedFPDFTextPage text(FPDFText_LoadPage(pdfPage.get()));
                loadNs += t.nsecsElapsed(); t.restart();
                TextPage extracted;
                const int count = FPDFText_CountChars(text.get());
                for (int i = 0; i < count; ++i) {
                    double l = 0, r = 0, b = 0, top = 0;
                    TextCharacter c; c.unicode = char32_t(FPDFText_GetUnicode(text.get(), i));
                    if (FPDFText_GetCharBox(text.get(), i, &l, &r, &b, &top)) { c.box = QRectF(l / 600, 1 - top / 850, (r - l) / 600, (top - b) / 850); c.visible = true; }
                    extracted.characters.append(c);
                }
                chars += count;
                extractNs += t.nsecsElapsed(); t.restart();
                TextSearch::find(extracted, p, TextSearch::compile("zzzz"), 5000);
                findNs += t.nsecsElapsed();
            }
            qInfo().noquote() << QJsonDocument(QJsonObject{{"source", "pdfium-native-synthetic"}, {"pages", nativePages}, {"chars", chars},
                {"load_ms", loadNs / 1e6}, {"extract_ms", extractNs / 1e6}, {"find_ms", findNs / 1e6}}).toJson(QJsonDocument::Compact);
        }
        FPDF_DestroyLibrary();
    }
    void benchmarkRealTextbook() {
        // benchmarks/run-search.py: one process per run, isolated workspace holding a copy of
        // the textbook's full OCR store. Records first-hit / full-book times per word, then
        // scroll frame times with searches running back to back ("search") or none ("idle").
        const auto tracePath = qEnvironmentVariable("LANGLERN_SEARCH_TRACE");
        const auto mode = qEnvironmentVariable("LANGLERN_SEARCH_BENCH");
        if (tracePath.isEmpty() || (mode != "search" && mode != "idle")) QSKIP("Opt-in benchmark (run-search.py)");
        const auto path = realTextbookPath();
        QVERIFY2(!path.isEmpty(), "LANGLERN_REAL_PDF required");
        const int seconds = std::max(6, qEnvironmentVariableIntValue("LANGLERN_SEARCH_SECONDS"));
        // A copy of the textbook's full-book OCR store goes into this run's isolated workspace.
        const auto store = qEnvironmentVariable("LANGLERN_SEARCH_OCR_STORE");
        QVERIFY2(!store.isEmpty() && copyTree(store, OcrBook::defaultRoot()), "LANGLERN_SEARCH_OCR_STORE required");
        QFile trace(tracePath); QVERIFY(trace.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QElapsedTimer clock; clock.start();
        const auto record = [&](QJsonObject row) { row["elapsed_ms"] = clock.nsecsElapsed() / 1e6; trace.write(QJsonDocument(row).toJson(QJsonDocument::Compact) + "\n"); trace.flush(); };
        ShellState shell;
        QQmlApplicationEngine engine;
        engine.setInitialProperties({{"shell", QVariant::fromValue(&shell)}});
        engine.loadFromModule("Langlern.Shell", "Main");
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0)); QVERIFY(window);
        QVERIFY(showTestWindow(window));
        shell.selectFile(QUrl::fromLocalFile(path));
        QQuickItem* viewport = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((viewport = findItem(window->contentItem(),"pdfViewport")), 60000);
        QTRY_VERIFY_WITH_TIMEOUT(shell.storageReady() && !shell.busy() && shell.ocrBookReady(), 60000);
        shell.setOcrBookEnabled(false); // no background OCR competing with the measurement
        shell.goToPage(34);
        QTRY_VERIFY_WITH_TIMEOUT(!shell.busy(), 30000);
        auto* search = shell.search();
        search->setOpen(true);
        record({{"event", "begin"}, {"mode", mode}, {"pages", shell.pageCount()}, {"stored", shell.ocrBookDone()},
            {"dpr", window->devicePixelRatio()}, {"screen_hz", window->screen()->refreshRate()}});
        const QStringList words{QStringLiteral("bonjour"), QStringLiteral("eleve"), QStringLiteral("français"), QStringLiteral("leçon"),
            QStringLiteral("aujourd'hui"), QStringLiteral("zzzz")};
        if (mode == "search") for (const auto& word : words) {
            search->setQuery(word); search->search();
            QVERIFY(waitDone(search, 60000));
            auto row = processSample();
            row["event"] = "word"; row["query"] = word; row["hits"] = search->count(); row["first_hit_ms"] = search->firstHitMs();
            row["done_ms"] = search->finishedMs(); row["searched"] = search->searchedPages(); row["unrecognized"] = search->unrecognizedPages();
            row["first_page"] = search->firstHitPage() + 1; // page of the first hit to arrive (0: none)
            record(row);
        }
        // Scrolling one viewport height per second; in "search" mode a new full-book search starts
        // whenever the previous one ends, cycling through the words.
        struct Frames { std::mutex mutex; QList<double> list; qint64 previous = 0; };
        auto frames = std::make_shared<Frames>();
        const auto frameConnection = connect(window, &QQuickWindow::frameSwapped, &shell, [frames] {
            const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            std::lock_guard lock(frames->mutex);
            if (frames->previous) frames->list.append((now - frames->previous) / 1e6);
            frames->previous = now;
        }, Qt::DirectConnection);
        int searches = 0, overlapped = 0, wordIndex = 0;
        QElapsedTimer scroll; scroll.start();
        qint64 previousStep = scroll.nsecsElapsed();
        int direction = 1;
        QEventLoop loop;
        const auto pump = connect(window, &QQuickWindow::frameSwapped, &loop, [&] {
            const auto now = scroll.nsecsElapsed();
            const double stepMs = std::min(100.0, (now - previousStep) / 1e6); previousStep = now;
            if (scroll.elapsed() >= qint64(seconds) * 1000) { loop.quit(); return; }
            if (mode == "search") {
                if (search->running()) ++overlapped;
                else { search->setQuery(words[wordIndex++ % words.size()]); search->search(); ++searches; }
            }
            const double maxY = std::max(0.0, shell.contentHeight() - viewport->height());
            double y = viewport->property("contentY").toDouble() + direction * stepMs * viewport->height() / 1000;
            if (y < 0 || y > maxY) direction = -direction;
            viewport->setProperty("contentY", std::clamp(y, 0.0, maxY));
            window->update();
        }, Qt::QueuedConnection);
        window->update();
        loop.exec();
        disconnect(pump); disconnect(frameConnection);
        auto end = processSample(); end["event"] = "end"; end["searches"] = searches; end["frames_while_searching"] = overlapped;
        { std::lock_guard lock(frames->mutex); end["scroll"] = stats(frames->list); QJsonArray raw; for (double t : frames->list) raw.append(t); end["scroll_raw_ms"] = raw; }
        record(end);
        shutdown(shell);
    }
};
LANGLERN_TEST_SUITE(SearchTests, "search")
#include "search_tests.moc"

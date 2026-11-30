#pragma once
#include <QImage>
#include <QObject>
#include <QSizeF>
#include <QList>
#include "readingconfig.h"
#include "textpage.h"
#include "pagegeometry.h"
#include "annotationdata.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

struct PdfRequest {
    quint64 session = 0;
    quint64 revision = 0;
    QString path;
    int page = 0;
    int width = 1200;
    qint64 maxBytes = 64 * 1024 * 1024;
    int metadataStart = -1;
    bool skipPreview = false;
    bool previewOnly = false;
    bool textOnly = false;
    bool ocrOnly = false;
    // Whole-book background step (with ocrOnly): read the text layer first and render the OCR
    // image only when the page has no characters, so one PDFium job covers one page.
    bool ocrProbe = false;
    // Also find printed tick boxes (once per page: the result does not depend on zoom).
    bool detectBoxes = false;
};
struct PdfFrame {
    quint64 session = 0;
    quint64 revision = 0;
    int page = 0;
    int pages = 0;
    QSizeF points;
    QImage image;
    PageGeometry geometry;
    QString errorCode;
    QString error;
    bool preview = false;
    bool limited = false;
    int metadataStart = -1;
    QList<QSizeF> sizes;
    TextSnapshot text;
    bool textOnly = false;
    bool ocrOnly = false;
    bool ocrProbe = false;
    bool nativeText = false; // ocrProbe: the page has a text layer, no image rendered
    QList<QRectF> answerLines;
    bool answerLinesReady = false;
    // Printed tick boxes, from a dedicated render at CheckBoxes::pixelsPerPoint.
    QList<QRectF> checkBoxes;
    bool checkBoxesReady = false;
    bool boxesOnly = false; // follows the page frame; carries no image
};
Q_DECLARE_METATYPE(PdfFrame)
// Text layers for full-text search (docs/ARCHITECTURE.md "全文搜索"): a lane below every render
// request on the same PDFium thread, run in short slices so a render waits at most one slice.
struct PdfTextJob {
    quint64 session = 0;
    quint64 generation = 0;
    QList<int> pages; // in the order wanted (nearest the reader first)
};

class QThread;
// The one PDFium thread of the process (AGENTS.md §6). Every open document (one PdfWorker per tab)
// is moved onto it, so its event loop runs all PDFium calls of all tabs one at a time; nothing
// calls PDFium concurrently. UI thread only. The first acquire starts the thread; the last release
// stops and joins it (deferred deletes of workers still run then).
class PdfThread {
public:
    static QThread* acquire();
    static void release();
    static int users(); // for tests and diagnostics
};

class PdfWorker final : public QObject {
    Q_OBJECT
public:
    explicit PdfWorker(QObject* parent = nullptr);
    ~PdfWorker() override;
    void submit(PdfRequest request);
    void shutdown();
    void cancel(quint64 revision);
    void exportPdf(quint64 session, QString source, QString target, QByteArray identity, AnnotationSnapshot snapshot);
    void optimizeScan(quint64 session, QString target, QByteArray identity, QVariantMap options);
    void cancelScan() { scanCancelled_.store(true); }
    // Replaces any earlier text job; only an open document of `session` is read (never opened
    // for search). Each page is reported once through textExtracted.
    void extractText(PdfTextJob job);
    void cancelText(); // the running text job stops after its current page
signals:
    void exportProgress(quint64 session, int page, int pages);
    void exportFinished(quint64 session, quint64 revision, QString error);
    void scanProgress(quint64 session, int page, int pages);
    void scanFinished(quint64 session, QString target, QString error);
    void frameReady(PdfFrame frame);
    // text: characters of the page (empty: no text layer); null when the page cannot be read.
    void textExtracted(quint64 session, quint64 generation, int page, TextSnapshot text);
    void nativeClosed(quint64 session, int handles);
    void requestStarted(quint64 revision);
    void requestFinished(quint64 revision);
    void discarded(quint64 revision);
    void stopped();
private:
    void drain();
    bool current(quint64 revision) const;
    void execute(const PdfRequest& request);
    void textSlice(PdfTextJob job);
    struct Engine;
    std::unique_ptr<Engine> engine_;
    std::mutex mutex_;
    std::optional<PdfRequest> pending_;
    std::optional<PdfTextJob> textJob_;
    std::atomic<quint64> textLatest_{0};
    std::atomic<quint64> latest_{0};
    std::atomic<bool> stopping_{false};
    bool scheduled_ = false;
    std::atomic<bool> scanCancelled_{false};
};

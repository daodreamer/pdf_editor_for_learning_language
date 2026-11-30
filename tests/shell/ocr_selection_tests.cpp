#include "testsupport.h"
#include "shellstate.h"
#include "inkinput.h"
#include "offlineservices.h"
#include "naturalspeech.h"
#include "workspacestate.h"
#include <QClipboard>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QStyleHints>
#include <QTest>
#include <QTimer>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <mmsystem.h>
#endif

namespace {
QString content(const TextSnapshot& text) {
    QString result;for(const auto& c:text->characters)result+=QString::fromUcs4(&c.unicode,1);return result;
}
int indexOf(const TextSnapshot& text,const QString& word) {
    const auto chars=word.toUcs4();
    for(int i=0;i+chars.size()<=text->characters.size();++i) {
        bool match=true;for(int j=0;j<chars.size();++j)match&=text->characters[i+j].unicode==chars[j];
        if(match)return i;
    }
    return -1;
}
QPoint pagePoint(QQuickItem* viewport,ShellState& shell,int page,QPointF p) {
    return viewport->mapToScene(QPointF(shell.pageLeft(page)+p.x()*shell.pageWidth()-viewport->property("contentX").toDouble(),
        shell.pageTop(page)+p.y()*shell.pageHeight(page)-viewport->property("contentY").toDouble())).toPoint();
}
QByteArray fileHash(const QString& path) {
    QFile file(path);if(!file.open(QIODevice::ReadOnly))return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);hash.addData(&file);return hash.result();
}
struct Worker {
    QThread thread;
    OcrWorker* worker;
    explicit Worker(const QString& root):worker(new OcrWorker(root)) {
        worker->moveToThread(&thread);QObject::connect(&thread,&QThread::finished,worker,&QObject::deleteLater);thread.start();
    }
    ~Worker() {worker->invalidate(999999);thread.quit();thread.wait();}
};
}

class OcrSelectionTests : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> workspace_;
private slots:
    void init() {workspace_=std::make_unique<QTemporaryDir>();setTestEnvironment("LANGLERN_WORKSPACE_DIR",workspace_->path());}
    void characterSelectionCacheAndMissingModel() {
        Worker worker(workspace_->filePath("ocr-cache"));QSignalSpy ready(worker.worker,&OcrWorker::finished);
        QImage image(1500,550,QImage::Format_ARGB32);image.fill(Qt::white);
        QPainter painter(&image);painter.setFont(QFont("Arial",44));painter.setPen(Qt::black);
        painter.drawText(QRect(60,50,1380,440),Qt::AlignLeft,QStringLiteral("Bonjour, voici un texte français.\nNous étudions pendant l'été.\nUne phrase pour lire et copier."));painter.end();
        worker.worker->submit({1,1,0,"test-identity","fra",image});
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(),1,30000);
        const auto text=qvariant_cast<TextSnapshot>(ready.last()[3]);QVERIFY2(text->error.isEmpty(),qPrintable(text->error));
        QVERIFY(content(text).contains(QStringLiteral("été")));
        const int start=indexOf(text,"Bonjour");QVERIFY2(start>=0,qPrintable(content(text)));
        TextSelection selection;selection.put(0,text);
        const auto a=text->characters[start+1].box.center(),b=text->characters[start+5].box.center();
        selection.begin(0,a.x(),a.y(),0,0);selection.extend(0,b.x(),b.y());
        QCOMPARE(selection.text(),QStringLiteral("onjou"));selection.copy();QCOMPARE(QGuiApplication::clipboard()->text(),selection.text());
        TextSelection waiting;auto pending=std::make_shared<TextPage>();pending->pending=true;pending->ocr=true;waiting.put(0,pending);
        waiting.begin(0,a.x(),a.y(),0,0);waiting.expandWord();QVERIFY(!waiting.ready());waiting.put(0,text);QCOMPARE(waiting.text(),QStringLiteral("Bonjour"));
        for(const auto& c:text->characters)if(c.visible)QVERIFY(QRectF(0,0,1,1).contains(c.box));
        {
            // Selecting all three OCR lines paints one continuous band per line,
            // covering word spaces and every glyph, not scattered glyph outlines.
            int firstVisible=-1,lastVisible=-1;
            for(int i=0;i<text->characters.size();++i)if(text->characters[i].visible){if(firstVisible<0)firstVisible=i;lastVisible=i;}
            TextSelection all;all.put(0,text);
            const auto p=text->characters[firstVisible].box.center(),q=text->characters[lastVisible].box.center();
            all.begin(0,p.x(),p.y(),0,0);all.extend(0,q.x(),q.y());QVERIFY(all.ready());
            const auto bands=all.rectangles(0);
            QCOMPARE(bands.size(),3);
            for(int i=0;i<bands.size();++i)for(int j=i+1;j<bands.size();++j)QVERIFY(!bands[i].toRectF().intersects(bands[j].toRectF()));
            for(int i=1;i<bands.size();++i)QVERIFY(bands[i].toRectF().top()>=bands[i-1].toRectF().center().y());
            for(int i=firstVisible;i<=lastVisible;++i) {
                const auto& c=text->characters[i];if(!c.visible)continue;
                bool covered=false;for(const auto& band:bands)covered=covered||band.toRectF().contains(c.box);
                QVERIFY2(covered,qPrintable(QStringLiteral("glyph %1 outside its selection band").arg(i)));
            }
            const auto space=text->characters[indexOf(text,"voici")-1];QCOMPARE(space.unicode,U' ');
            const auto before=text->characters[indexOf(text,"voici")-2].box,after=text->characters[indexOf(text,"voici")].box;
            QVERIFY(bands.first().toRectF().contains(QPointF((before.right()+after.left())/2,after.center().y())));
        }
        worker.worker->submit({1,2,0,"test-identity","fra",image});
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(),2,30000);QVERIFY(ready.last()[4].toBool());
        QCOMPARE(content(qvariant_cast<TextSnapshot>(ready.last()[3])),content(text));
        const auto models=workspace_->filePath(QStringLiteral("中文模型目录"));QVERIFY(QDir().mkpath(models));
        QVERIFY(QFile::copy(QCoreApplication::applicationDirPath()+"/tessdata/fra.traineddata",models+"/fra.traineddata"));
        {
        TestEnvironmentRestore restoreModels("LANGLERN_TESSDATA");
        QVERIFY(setTestEnvironment("LANGLERN_TESSDATA",workspace_->path()));
        worker.worker->submit({1,3,0,"test-identity","fra",image});
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(),3,30000);
        QVERIFY(qvariant_cast<TextSnapshot>(ready.last()[3])->error.contains(QStringLiteral("缺少")));
        QVERIFY(setTestEnvironment("LANGLERN_TESSDATA",models));
        QCOMPARE(qEnvironmentVariable("LANGLERN_TESSDATA"),models);
        worker.worker->submit({1,4,0,"unicode-models","fra",image});
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(),4,30000);
        const auto unicode=qvariant_cast<TextSnapshot>(ready.last()[3]);QVERIFY2(unicode->error.isEmpty(),qPrintable(unicode->error));
        QVERIFY(content(unicode).contains("Bonjour"));
        }
        worker.worker->submit({1,5,0,"old-identity","fra",image});worker.worker->invalidate(6);
        worker.worker->submit({2,7,0,"new-identity","eng",image});
        QTRY_VERIFY_WITH_TIMEOUT(!ready.isEmpty() && ready.last()[0].toULongLong()==2,30000);
        QCOMPARE(ready.last()[1].toULongLong(),quint64(7));
    }
    void automaticDoubleDragAndSingleDrag() {
        ShellState shell;QQmlApplicationEngine engine;QStringList warnings;
        connect(&engine,&QQmlEngine::warnings,this,[&](const QList<QQmlError>& errors){for(const auto& e:errors)warnings.append(e.toString());});
        engine.setInitialProperties({{"shell",QVariant::fromValue(&shell)}});engine.loadFromModule("Langlern.Shell","Main");
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));QVERIFY(window);
        QVERIFY(showTestWindow(window));
        shell.selectFile(QUrl::fromLocalFile(QStringLiteral(LANGLERN_FIXTURES)+"/text.pdf"));
        QTRY_VERIFY(shell.storageReady());QTRY_VERIFY(shell.textSelection()->snapshot(0));QTRY_VERIFY(!shell.busy());QTest::qWait(100);
        auto* viewport=findItem(window->contentItem(),"pdfViewport");QVERIFY(viewport);
        auto* input=qobject_cast<InkInput*>(findItem(window->contentItem(),"inkInput"));QVERIFY(input);
        const auto data=shell.textSelection()->snapshot(0);const int h=indexOf(data,"Hello World");QVERIFY(h>=0);
        const auto start=pagePoint(viewport,shell,0,data->characters[h].box.center());
        const auto finish=pagePoint(viewport,shell,0,data->characters[h+10].box.center());
        // The second press is a double click by its (synthetic) timestamp, but the first click's
        // word lookup waits on a real timer of one double-click interval; a stalled CI machine can
        // let it fire first. Widen the interval for this gesture only.
        auto* hints=QGuiApplication::styleHints();const int interval=hints->mouseDoubleClickInterval();
        hints->setMouseDoubleClickInterval(std::max(interval,2000));
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,start,1);
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start,1);
        hints->setMouseDoubleClickInterval(interval);
        { QElapsedTimer t; t.start(); while(!input->selectingText() && t.elapsed()<3000) QTest::qWait(20); }
        if(!input->selectingText()) {
            // Diagnostics for CI: what covers the double-clicked point, and what the first click did.
            QStringList covering;
            std::function<void(QQuickItem*)> walk=[&](QQuickItem* item) {
                if(!item->isVisible()) return;
                if(item!=window->contentItem() && item->mapRectToScene(item->boundingRect()).contains(start) && (!item->objectName().isEmpty() || item->property("blocksInkInput").toBool()))
                    covering.append(item->objectName()+(item->property("blocksInkInput").toBool()?"[blocks]":""));
                for(auto* child:item->childItems()) walk(child);
            };
            walk(window->contentItem());
            auto* card=window->findChild<QObject*>("lookupCard");
            qInfo()<<"double_drag_missing start"<<start<<"window"<<window->size()<<"active"<<window->isActive()<<"mode"<<input->mode()
                <<"selection"<<shell.textSelection()->text()<<"notes"<<shell.annotations()->snapshot().size()<<"ink"<<shell.annotations()->inkSnapshot().size()
                <<"card"<<(card?card->property("visible").toBool():false)<<"covering"<<covering.join(',');
        }
        QVERIFY(input->selectingText());
        // A layout change mid-gesture (CI windows still settling their size) keeps the selection going.
        emit shell.layoutChanged();
        QVERIFY(input->selectingText());
        // The text cursor holds for the whole drag (hover is suspended while pressed).
        QVERIFY(QGuiApplication::overrideCursor());QCOMPARE(QGuiApplication::overrideCursor()->shape(),Qt::IBeamCursor);
        QTest::mouseMove(window,finish,20);
        QVERIFY(QGuiApplication::overrideCursor());QCOMPARE(QGuiApplication::overrideCursor()->shape(),Qt::IBeamCursor);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,finish);
        QTRY_VERIFY(!QGuiApplication::overrideCursor());
        QTRY_COMPARE(shell.textSelection()->text(),QStringLiteral("Hello World"));
        QVERIFY(shell.annotations()->inkSnapshot().isEmpty());QVERIFY(shell.annotations()->snapshot().isEmpty());
        // The selection toolbar is a popup: its items join the scene only once it opens.
        QQuickItem* copy=nullptr;QTRY_VERIFY((copy=findItem(window->contentItem(),"copyPageSelection")) && copy->isVisible());
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(copy));
        QTRY_COMPARE(QGuiApplication::clipboard()->text(),QStringLiteral("Hello World"));QCOMPARE(shell.textSelection()->text(),QStringLiteral("Hello World"));
        QTest::keyClick(window,Qt::Key_Escape);QVERIFY(!shell.textSelection()->ready());
        // A single press and drag over the same page text must still draw in automatic mode.
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start);
        QTest::mouseMove(window,finish,20);QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,finish);
        QTRY_COMPARE(shell.annotations()->inkSnapshot().size(),1);QVERIFY(!shell.textSelection()->ready());
        const auto out=qEnvironmentVariable("LANGLERN_OCR_ARTIFACT_DIR");
        if(!out.isEmpty())QVERIFY(window->grabWindow().save(out+"/automatic-gesture.png"));
        QVERIFY2(warnings.isEmpty(),qPrintable(warnings.join('\n')));window->close();QTRY_VERIFY(shell.shutdownComplete());
    }
    void regionResultDoesNotStealNewSelection() {
        ShellState shell;shell.selectFile(QUrl::fromLocalFile(QStringLiteral(LANGLERN_FIXTURES)+"/text.pdf"));
        QTRY_VERIFY(shell.storageReady());QTRY_VERIFY(shell.textSelection()->snapshot(1));
        const auto native=shell.textSelection()->snapshot(1);const int start=indexOf(native,"Hello World");QVERIFY(start>=0);
        const auto a=native->characters[start].box.center(),b=native->characters[start+10].box.center();
        shell.recognizeRegion(shell.pageLeft(0)+.02*shell.pageWidth(),shell.pageTop(0)+.02*shell.pageHeight(0),
            shell.pageLeft(0)+.9*shell.pageWidth(),shell.pageTop(0)+.4*shell.pageHeight(0));
        QVERIFY(shell.beginTextSelection(shell.pageLeft(1)+a.x()*shell.pageWidth(),shell.pageTop(1)+a.y()*shell.pageHeight(1)));
        shell.extendTextSelection(shell.pageLeft(1)+b.x()*shell.pageWidth(),shell.pageTop(1)+b.y()*shell.pageHeight(1));
        QCOMPARE(shell.textSelection()->text(),QStringLiteral("Hello World"));
        QTRY_VERIFY_WITH_TIMEOUT(shell.textSelection()->snapshot(0) && shell.textSelection()->snapshot(0)->ocr && !shell.textSelection()->snapshot(0)->pending,30000);
        QCOMPARE(shell.textSelection()->text(),QStringLiteral("Hello World"));
        shell.recognizeRegion(shell.pageLeft(0)+.02*shell.pageWidth(),shell.pageTop(0)+.02*shell.pageHeight(0),
            shell.pageLeft(0)+.9*shell.pageWidth(),shell.pageTop(0)+.4*shell.pageHeight(0));
        shell.textSelection()->clear();
        QTRY_VERIFY_WITH_TIMEOUT(shell.textSelection()->snapshot(0) && !shell.textSelection()->snapshot(0)->pending,30000);
        QVERIFY(!shell.textSelection()->ready());shell.beginShutdown();QTRY_VERIFY(shell.shutdownComplete());
    }
    void editorDragCopyAndReadPreserveFocus() {
        ShellState shell;QQmlApplicationEngine engine;QStringList warnings;
        connect(&engine,&QQmlEngine::warnings,this,[&](const QList<QQmlError>& errors){for(const auto& e:errors)warnings.append(e.toString());});
        engine.setInitialProperties({{"shell",QVariant::fromValue(&shell)}});engine.loadFromModule("Langlern.Shell","Main");
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));QVERIFY(window);QVERIFY(showTestWindow(window));
        shell.selectFile(QUrl::fromLocalFile(QStringLiteral(LANGLERN_FIXTURES)+"/scan.pdf"));QTRY_VERIFY(shell.storageReady());QTRY_VERIFY(shell.annotations()->geometry(0).valid);QTRY_VERIFY(!shell.busy());
        shell.annotations()->create(0,.25,.25);
        auto* editor=findItem(window->contentItem(),"annotationEditor");QVERIFY(editor);editor->forceActiveFocus();
        const auto phrase=QStringLiteral("Bonjour été 中文 answer");QGuiApplication::clipboard()->setText(phrase);QTest::keyClick(window,Qt::Key_V,Qt::ControlModifier);
        QTRY_COMPARE(editor->property("text").toString(),phrase);QTest::qWait(60);
        QRectF first,last;
        QVERIFY(QMetaObject::invokeMethod(editor,"positionToRectangle",Q_RETURN_ARG(QRectF,first),Q_ARG(int,1)));
        QVERIFY(QMetaObject::invokeMethod(editor,"positionToRectangle",Q_RETURN_ARG(QRectF,last),Q_ARG(int,6)));
        const auto start=editor->mapToScene(first.center()).toPoint(),end=editor->mapToScene(last.center()).toPoint();
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start);QTest::mouseMove(window,end,30);QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,end);
        QTRY_COMPARE(editor->property("selectedText").toString(),QStringLiteral("onjou"));
        auto* copy=findItem(window->contentItem(),"copyEditorSelection");auto* speak=findItem(window->contentItem(),"speakEditorSelection");QVERIFY(copy && speak);QTRY_VERIFY(copy->isVisible());
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(copy));
        QCOMPARE(QGuiApplication::clipboard()->text(),QStringLiteral("onjou"));QVERIFY(editor->hasActiveFocus());
        QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(copy));
        QVERIFY(editor->hasActiveFocus());QVERIFY(!shell.textSelection()->ready());
        QCOMPARE(editor->property("selectedText").toString(),QStringLiteral("onjou"));
        auto* service=engine.rootObjects().first()->findChild<OfflineServices*>();QVERIFY(service);QSignalSpy speech(service,&OfflineServices::speechChanged);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(speak));QVERIFY(!speech.isEmpty());
        QVERIFY(editor->hasActiveFocus());QCOMPARE(editor->property("selectedText").toString(),QStringLiteral("onjou"));
        service->stopSpeaking();
        const auto out=qEnvironmentVariable("LANGLERN_OCR_ARTIFACT_DIR");
        if(!out.isEmpty())QVERIFY(window->grabWindow().save(out+"/editor-selection.png"));
        window->setWidth(660);QTest::qWait(100);QTRY_VERIFY(copy->isVisible());
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(copy));QVERIFY(editor->hasActiveFocus());
        if(!out.isEmpty())QVERIFY(window->grabWindow().save(out+"/editor-selection-narrow.png"));
        QTest::keyClick(window,Qt::Key_X);QTRY_COMPARE(editor->property("text").toString(),QStringLiteral("Bx" "r été 中文 answer"));
        QTest::keyClick(window,Qt::Key_Z,Qt::ControlModifier);QTRY_COMPARE(editor->property("text").toString(),phrase);
        {
            // Typed text offers the same lookup / DeepL actions as a PDF selection, on one row.
            window->setWidth(1200);QTest::qWait(100);
            editor->forceActiveFocus();QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
            QTRY_COMPARE(editor->property("selectedText").toString(),phrase);QTRY_VERIFY(copy->isVisible());
            auto* lookup=findItem(window->contentItem(),"lookupEditorSelection");auto* translate=findItem(window->contentItem(),"translateEditorSelection");QVERIFY(lookup && translate);QTRY_VERIFY(translate->isVisible());QTRY_VERIFY(lookup->isVisible());
            QCOMPARE(lookup->y(),copy->y());QCOMPARE(lookup->y(),findItem(window->contentItem(),"formatColor5")->y());
            if(!out.isEmpty())QVERIFY(window->grabWindow().save(out+"/editor-phrase.png"));
            QVERIFY(QMetaObject::invokeMethod(editor,"select",Q_ARG(int,0),Q_ARG(int,7)));
            QTRY_COMPARE(editor->property("selectedText").toString(),QStringLiteral("Bonjour"));QTRY_VERIFY(!translate->isVisible());
            auto* card=window->findChild<QObject*>("lookupCard");QVERIFY(card);QVERIFY(!card->property("visible").toBool());
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(lookup));
            QTRY_VERIFY(card->property("visible").toBool());
            QCOMPARE(service->lookupWord(),QStringLiteral("Bonjour"));
            QCOMPARE(card->property("context").toString(),phrase);QCOMPARE(card->property("page").toInt(),1);
            if(!out.isEmpty())QVERIFY(window->grabWindow().save(out+"/editor-lookup.png"));
            QVERIFY(QMetaObject::invokeMethod(card,"close"));QTRY_VERIFY(!card->property("visible").toBool());
        }
        window->setHeight(480);
        auto* settings=window->findChild<QObject*>("ocrSettingsPopup");QVERIFY(settings);QVERIFY(QMetaObject::invokeMethod(settings,"open"));
        QTRY_VERIFY(settings->property("visible").toBool());QTRY_VERIFY(settings->property("height").toDouble()<=window->height()-32);
        if(!out.isEmpty())QVERIFY(window->grabWindow().save(out+"/ocr-settings-small.png"));
        QVERIFY(QMetaObject::invokeMethod(settings,"close"));
        QVERIFY2(warnings.isEmpty(),qPrintable(warnings.join('\n')));window->close();QTRY_VERIFY(shell.shutdownComplete());
    }
    void speechVoicesPauseStopAndMissingLanguage() {
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
        QSKIP("System speech backend is not implemented on this platform");
#endif
        OfflineServices service;QSignalSpy initialized(&service,&OfflineServices::speechChanged);QTRY_VERIFY_WITH_TIMEOUT(!initialized.isEmpty(),10000);
        if(service.speechVoices().isEmpty())QSKIP("No installed SAPI voices; actual speech validation NOT executed");
        QStringList locales;for(const auto& entry:service.speechVoices())locales.append(entry.toMap()["locale"].toString());
        qInfo("system_speech_locales=%s",qPrintable(locales.join(',')));
#ifdef Q_OS_WIN
        if(waveOutGetNumDevs()==0)QSKIP("No audio output device; real speech playback validation NOT executed");
#endif
        QVariantMap first;
        for(const auto& entry:service.speechVoices())if(!entry.toMap()["id"].toString().startsWith("natural:")){first=entry.toMap();break;}
        if(first.isEmpty())QSKIP("No installed SAPI voices; native system speech validation NOT executed");
        service.setSpeechLocale(first["locale"].toString());service.setSpeechVoice(first["id"].toString());
        service.speak(QString(5000,'a'));QVERIFY(service.speaking());service.toggleSpeechPause();QVERIFY(service.speechPaused());
        QTest::qWait(150);QVERIFY2(service.speaking(),qPrintable(service.status()));service.toggleSpeechPause();QVERIFY(!service.speechPaused());
        service.setSpeechRate(1.5);QCOMPARE(service.speechRate(),1.5);service.stopSpeaking();QVERIFY(!service.speaking());
        service.setSpeechLocale("zz-ZZ");service.speak("no matching voice");QTRY_VERIFY(!service.speaking());
        QVERIFY2(service.status().contains(QStringLiteral("离线声音")),qPrintable(service.status()));
    }
    void realTextbookOcrLookupAndSpeech() {
        // One open and one page OCR of the real textbook (page 34) drive every real-page
        // check: OCR selection/copy, selection bands, word double-click, French lookup card,
        // natural speech buttons, region OCR and session invalidation. Optional parts that
        // depend on locally installed data report "NOT executed" instead of skipping it all.
        const auto path=realTextbookPath();
        if(path.isEmpty())QSKIP("Fixed real textbook unavailable; real textbook OCR validation NOT executed");
        const bool dictionary=!qEnvironmentVariable("LANGLERN_FR_DICTIONARY").isEmpty()||QFileInfo::exists(QDir(QCoreApplication::applicationDirPath()).filePath("dictionary/fr-wiktionary.sqlite"));
#ifdef Q_OS_WIN
        const bool speech=NaturalSpeech::installed() && waveOutGetNumDevs()>0;
#elif defined(Q_OS_MACOS)
        const bool speech=NaturalSpeech::installed();
#else
        const bool speech=false;
#endif
        const auto hash=fileHash(path);QVERIFY(!hash.isEmpty());
        ShellState shell;QQmlApplicationEngine engine;QStringList warnings;
        connect(&engine,&QQmlEngine::warnings,this,[&](const QList<QQmlError>& errors){for(const auto& e:errors)warnings.append(e.toString());});
        engine.setInitialProperties({{"shell",QVariant::fromValue(&shell)}});engine.loadFromModule("Langlern.Shell","Main");
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));QVERIFY(window);QVERIFY(showTestWindow(window));
        auto* service=window->findChild<OfflineServices*>();QVERIFY(service);service->setLookupLanguage("fr");
        shell.selectFile(QUrl::fromLocalFile(path));QTRY_VERIFY_WITH_TIMEOUT(shell.storageReady(),30000);QTRY_VERIFY_WITH_TIMEOUT(shell.pageCount()>34,30000);
        shell.goToPage(34);QTRY_VERIFY_WITH_TIMEOUT(!shell.busy(),30000);
        QElapsedTimer timer;timer.start();
        QTimer heartbeat;heartbeat.setInterval(10);qint64 lastTick=0,maxGap=0;int ticks=0;
        connect(&heartbeat,&QTimer::timeout,this,[&]{const auto now=timer.elapsed();maxGap=std::max(maxGap,now-lastTick);lastTick=now;++ticks;});heartbeat.start();
        shell.recognizeCurrentPage();
        QTRY_VERIFY_WITH_TIMEOUT(shell.textSelection()->snapshot(33) && shell.textSelection()->snapshot(33)->ocr && !shell.textSelection()->snapshot(33)->pending,60000);
        const auto data=shell.textSelection()->snapshot(33);QVERIFY2(data->error.isEmpty(),qPrintable(data->error));QVERIFY(data->characters.size()>100);
        qInfo("real_textbook_ocr_ms=%lld chars=%lld",timer.elapsed(),qint64(data->characters.size()));
        heartbeat.stop();qInfo("real_textbook_ui_timer_max_gap_ms=%lld ticks=%d",maxGap,ticks);QVERIFY(ticks>5);QVERIFY(maxGap<250);
        auto* viewport=findItem(window->contentItem(),"pdfViewport");QVERIFY(viewport);
        const auto at=[&](int index){return pagePoint(viewport,shell,33,data->characters[index].box.center());};
        const auto drag=[&](QPoint a,QPoint b){
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,a,1);QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,a,1);
            QTest::mouseMove(window,b,30);QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,b);
        };
        const auto doubleClick=[&](QPoint p){
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,p,1);QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,p,1);
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,p);
        };
        int first=-1,last=-1;for(int i=0;i<data->characters.size();++i)if(data->characters[i].visible){if(first<0)first=i;last=i;if(last-first>=8)break;}
        QVERIFY(first>=0 && last>first);
        drag(at(first),at(last));
        QTRY_VERIFY(shell.textSelection()->ready());shell.textSelection()->copy();QCOMPARE(QGuiApplication::clipboard()->text(),shell.textSelection()->text());
        const auto out=qEnvironmentVariable("LANGLERN_OCR_ARTIFACT_DIR");
        if(!out.isEmpty()){QVERIFY(window->grabWindow().save(out+"/real-textbook-selection.png"));QFile text(out+"/real-textbook-ocr.txt");QVERIFY(text.open(QIODevice::WriteOnly|QIODevice::NewOnly));text.write(content(data).toUtf8());}
        {
            // A multi-line paragraph: translucent bands must never overlap (double-painted
            // overlaps showed as darker blotches) and must cover every glyph.
            int lineEnd=first,visible=0;
            for(int i=first;i<data->characters.size()&&visible<300;++i)if(data->characters[i].visible){lineEnd=i;++visible;}
            QTest::keyClick(window,Qt::Key_Escape);
            drag(at(first),at(lineEnd));
            QTRY_VERIFY(shell.textSelection()->ready());QVERIFY(shell.textSelection()->text().count(u'\n')>=2);
            const auto bands=shell.textSelection()->rectangles(33);
            QVERIFY(bands.size()>=3);
            for(int i=0;i<bands.size();++i)for(int j=i+1;j<bands.size();++j)
                QVERIFY2(!bands[i].toRectF().intersects(bands[j].toRectF()),"selection bands overlap on the real textbook page");
            for(int i=first;i<=lineEnd;++i){const auto& c=data->characters[i];if(!c.visible)continue;
                bool covered=false;for(const auto& r:bands)covered=covered||r.toRectF().intersects(c.box);QVERIFY(covered);}
            if(!out.isEmpty()){QTest::qWait(100);QVERIFY(window->grabWindow().save(out+"/real-textbook-multiline-selection.png"));}
            // Translation: the toolbar offers DeepL; the link carries the paragraph with PDF line wraps joined.
            auto* translate=findItem(window->contentItem(),"translatePageSelection");QVERIFY(translate);
            window->requestActivate();QVERIFY(QTest::qWaitForWindowActive(window));QTRY_VERIFY(translate->isVisible());
            QCOMPARE(shell.documentLanguage(),QStringLiteral("fr"));
            const auto selected=shell.textSelection()->text();
            const auto link=service->translationUrl(selected,shell.documentLanguage()).toEncoded();
            const QByteArray prefix("https://www.deepl.com/translator#fr/zh-hans/");
            QVERIFY2(link.startsWith(prefix),link.constData());
            const auto body=QUrl::fromPercentEncoding(link.mid(prefix.size()));
            QCOMPARE(body,OfflineServices::translationText(selected));
            QVERIFY2(body.count(u'\n')<selected.count(u'\n'),qPrintable(body));
            QVERIFY(!body.contains(QStringLiteral("  ")));
            if(!out.isEmpty()){QFile file(out+"/real-textbook-translation.txt");QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::NewOnly));file.write(selected.toUtf8()+"\n----\n"+body.toUtf8()+"\n");}
        }
        // Repeated double-click without a drag must preserve a whole word.
        QTest::keyClick(window,Qt::Key_Escape);
        const int word=indexOf(data,"expérience");QVERIFY(word>=0);
        doubleClick(at(word+3));
        QTRY_COMPARE(shell.textSelection()->text(),QStringLiteral("expérience"));
        {
            // A single word offers lookup but not DeepL translation.
            window->requestActivate();QVERIFY(QTest::qWaitForWindowActive(window));
            auto* lookupIcon=findItem(window->contentItem(),"lookupPageSelection");QVERIFY(lookupIcon);QTRY_VERIFY(lookupIcon->isVisible());
            auto* translate=findItem(window->contentItem(),"translatePageSelection");QVERIFY(translate);QVERIFY(!translate->isVisible());
        }
        QTest::keyClick(window,Qt::Key_Escape);
        if(!dictionary) qInfo("French dictionary not installed; real textbook lookup validation NOT executed");
        else {
            // "rentrera" (future of rentrer): double-click selects the word, the book icon looks it up.
            // Selection actions only appear in the active window; a desktop in use elsewhere can keep it inactive.
            window->requestActivate();QVERIFY2(QTest::qWaitForWindowActive(window),"Test window could not become active (desktop focus held elsewhere)");
            const int verb=indexOf(data,"rentrera");QVERIFY(verb>=0);
            const auto inWord=at(verb+3);
            doubleClick(inWord);
            QTRY_COMPARE(shell.textSelection()->text(),QStringLiteral("rentrera"));
            // Popups are QObjects (not items) parented to the declaring item; overlay coordinates equal scene coordinates.
            auto* card=window->findChild<QObject*>("lookupCard");QVERIFY(card);
            if(!card->property("visible").toBool()) {
                auto* icon=findItem(window->contentItem(),"lookupPageSelection");QVERIFY(icon);QTRY_VERIFY(icon->isVisible());
                QVERIFY(icon->width()<=36);  // compact entry point
                QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(icon));
            }
            QTRY_VERIFY(service->lookupFound());
            const auto entry=service->lookupEntries().first().toMap();
            QCOMPARE(entry["lemma"].toString(),QStringLiteral("rentrer"));
            QVERIFY2(entry["analyses"].toStringList().contains(QStringLiteral("直陈式 简单将来时 · il/elle")),qPrintable(entry["analyses"].toStringList().join('|')));
            QTRY_VERIFY(card->property("visible").toBool());
            auto* lemma=findItem(window->contentItem(),"lookupLemma");QVERIFY(lemma);QTRY_COMPARE(lemma->property("text").toString(),QStringLiteral("rentrer"));
            auto* analysis=findItem(window->contentItem(),"lookupAnalysis");QVERIFY(analysis);QVERIFY(analysis->isVisible());
            QVERIFY(analysis->property("text").toString().startsWith(QStringLiteral("rentrera")));
            auto* external=findItem(window->contentItem(),"lookupExternal");QVERIFY(external);QVERIFY(external->isVisible());
            QCOMPARE(card->property("externalUrl").toUrl(),QUrl("https://www.frdic.com/dicts/fr/rentrer"));
            // The card stays inside the window and does not cover the selected word.
            const QRectF cardRect(card->property("x").toDouble(),card->property("y").toDouble(),card->property("width").toDouble(),card->property("height").toDouble());
            QVERIFY(QRectF(0,0,window->width(),window->height()).contains(cardRect));QVERIFY(!cardRect.contains(inWord));
            if(!out.isEmpty())QVERIFY(window->grabWindow().save(out+"/real-textbook-lookup-meaning.png"));
            auto* tab=findItem(window->contentItem(),"lookupConjugationTab");QVERIFY(tab);QVERIFY(tab->isVisible());
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(tab));
            auto* grid=findItem(window->contentItem(),"lookupConjugationGrid");QVERIFY(grid);QTRY_VERIFY(grid->isVisible());
            QTRY_COMPARE(card->property("tenseIndex").toInt(),5);  // opens on 简单将来时, the tense containing "rentrera"
            // rentrer takes avoir or être: the passé composé shows both auxiliaries, each with its own elision.
            const auto composed=entry["conjugation"].toList().value(1).toMap();QCOMPARE(composed["name"].toString(),QStringLiteral("passé composé"));
            const auto firstRow=composed["rows"].toList().value(0).toMap();
            QCOMPARE(firstRow["person"].toString(),QStringLiteral("j'/je"));QCOMPARE(firstRow["form"].toString(),QStringLiteral("ai rentré / suis rentré(e)"));
            // Picking a tense chip is remembered for later lookups (learners practise one tense at a time).
            auto* workspace=window->findChild<WorkspaceState*>();QVERIFY(workspace);QVERIFY(workspace->lookupTense().isEmpty());
            // Popup content hangs off the overlay: walk the visual tree, not QObject children.
            QQuickItem* chip=nullptr;
            std::function<void(QQuickItem*)> walk=[&](QQuickItem* item) {
                if(chip) return;
                if(item->isVisible() && item->property("tip").toString()==QStringLiteral("passé composé")) { chip=item; return; }
                for(auto* child:item->childItems()) walk(child);
            };
            walk(window->contentItem());
            // The card is still settling its position as the table grows; the click handler is what matters here.
            QVERIFY(chip);QVERIFY(QMetaObject::invokeMethod(chip,"clicked"));
            QTRY_COMPARE(card->property("tenseIndex").toInt(),1);
            auto* tenseName=findItem(window->contentItem(),"lookupTenseName");QVERIFY(tenseName);QTRY_COMPARE(tenseName->property("text").toString(),QStringLiteral("passé composé"));
            QCOMPARE(workspace->lookupTense(),QStringLiteral("passé composé"));
            QTest::keyClick(window,Qt::Key_Escape);QTRY_VERIFY(!card->property("visible").toBool());
            QTest::keyClick(window,Qt::Key_Escape);
            // The same future form again: the conjugation now opens on passé composé, not on the future.
            doubleClick(inWord);QTRY_COMPARE(shell.textSelection()->text(),QStringLiteral("rentrera"));
            if(!card->property("visible").toBool()) {
                auto* icon=findItem(window->contentItem(),"lookupPageSelection");QVERIFY(icon);QTRY_VERIFY(icon->isVisible());
                QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(icon));
            }
            QTRY_VERIFY(card->property("visible").toBool());QTRY_VERIFY(service->lookupFound());
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(tab));QTRY_VERIFY(grid->isVisible());
            QTRY_COMPARE(card->property("tenseIndex").toInt(),1);QTRY_COMPARE(tenseName->property("text").toString(),QStringLiteral("passé composé"));
            workspace->setLookupTense(QString());
            QTest::keyClick(window,Qt::Key_Escape);QTRY_VERIFY(!card->property("visible").toBool());
            QTest::keyClick(window,Qt::Key_Escape);
        }
        if(!speech) qInfo("Natural French voice or audio output unavailable; real textbook speech buttons NOT executed");
        else {
            QTRY_VERIFY(!service->speechVoices().isEmpty());
            QStringList natural;for(const auto& value:service->speechVoices())if(value.toMap()["id"].toString().startsWith("natural:fr:"))natural.append(value.toMap()["id"].toString());
            QCOMPARE(natural,QStringList({QStringLiteral("natural:fr:male"),QStringLiteral("natural:fr:female")}));
            QCOMPARE(service->frenchVoice(),QStringLiteral("male"));
            auto* voiceBox=window->findChild<QQuickItem*>(QStringLiteral("speechVoice"));QVERIFY(voiceBox);
            QTRY_VERIFY(voiceBox->property("currentText").toString().contains(QStringLiteral("男声")));
            drag(at(first),at(std::min(first+75,int(data->characters.size())-1)));
            QTRY_VERIFY(shell.textSelection()->ready());const auto selected=shell.textSelection()->text();QVERIFY(selected.size()>20);
            auto* button=findItem(window->contentItem(),"speakPageSelection");QVERIFY(button);QTRY_VERIFY(button->isVisible());QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(button));
            QTRY_VERIFY(service->speaking());QTRY_VERIFY_WITH_TIMEOUT(!service->speechLoading(),30000);QVERIFY2(service->speaking(),qPrintable(service->status()));QCOMPARE(shell.textSelection()->text(),selected);QTest::qWait(500);service->stopSpeaking();
            // Switching to the female voice in settings updates the choice shown and the saved preference.
            service->setFrenchVoice(QStringLiteral("female"));
            QTRY_VERIFY(voiceBox->property("currentText").toString().contains(QStringLiteral("女声")));
            auto* workspace=window->findChild<WorkspaceState*>();QVERIFY(workspace);QTRY_COMPARE(workspace->frenchVoice(),QStringLiteral("female"));
            shell.createTextBox(shell.pageLeft(33)+.63*shell.pageWidth(),shell.pageTop(33)+.25*shell.pageHeight(33));
            auto* editor=findItem(window->contentItem(),"annotationEditor");QVERIFY(editor);editor->forceActiveFocus();
            QGuiApplication::clipboard()->setText(QStringLiteral("Bonjour, je parle français."));QTest::keyClick(window,Qt::Key_V,Qt::ControlModifier);
            QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);QTRY_VERIFY(!editor->property("selectedText").toString().isEmpty());
            button=findItem(window->contentItem(),"speakEditorSelection");QVERIFY(button);QTRY_VERIFY(button->isVisible());QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(button));
            QTRY_VERIFY(service->speaking());QTRY_VERIFY_WITH_TIMEOUT(!service->speechLoading(),30000);QVERIFY2(service->speaking(),qPrintable(service->status()));QVERIFY(editor->hasActiveFocus());QTest::qWait(500);
            const auto speechOut=qEnvironmentVariable("LANGLERN_SPEECH_ARTIFACT_DIR");if(!speechOut.isEmpty())QVERIFY(window->grabWindow().save(speechOut+"/real-textbook-speech.png"));
            service->stopSpeaking();QTRY_VERIFY(!service->speaking());
            shell.finishTextEditing();QTest::keyClick(window,Qt::Key_Escape);
        }
        // Recognize a selected column region and verify its character coordinates stay on that region.
        shell.recognizeRegion(shell.pageLeft(33)+.04*shell.pageWidth(),shell.pageTop(33)+.19*shell.pageHeight(33),
            shell.pageLeft(33)+.5*shell.pageWidth(),shell.pageTop(33)+.29*shell.pageHeight(33));
        QTRY_VERIFY_WITH_TIMEOUT(shell.textSelection()->snapshot(33) && shell.textSelection()->snapshot(33)!=data && shell.textSelection()->snapshot(33)->ocr && !shell.textSelection()->snapshot(33)->pending,60000);
        const auto region=shell.textSelection()->snapshot(33);QVERIFY2(region->error.isEmpty(),qPrintable(region->error));
        QVERIFY(region->region.width()<.5);QVERIFY(region->characters.size()<data->characters.size());QVERIFY(shell.textSelection()->ready());
        for(const auto& c:region->characters)if(c.visible)QVERIFY(region->region.adjusted(-.001,-.001,.001,.001).contains(c.box));
        if(!out.isEmpty())QVERIFY(window->grabWindow().save(out+"/real-textbook-region.png"));
        shell.setZoom(.6);QCOMPARE(shell.textSelection()->snapshot(33),region);
        shell.recognizeCurrentPage();shell.selectFile(QUrl::fromLocalFile(LANGLERN_FIXTURE("text.pdf")));
        QTRY_VERIFY_WITH_TIMEOUT(shell.textSelection()->snapshot(0),30000);QTest::qWait(1000);
        QVERIFY(!shell.textSelection()->snapshot(0)->ocr);QVERIFY(!shell.textSelection()->snapshot(33));QCOMPARE(fileHash(path),hash);
        QVERIFY2(warnings.isEmpty(),qPrintable(warnings.join('\n')));window->close();QTRY_VERIFY(!service->speaking());QTRY_VERIFY(shell.shutdownComplete());
    }
};
LANGLERN_TEST_SUITE(OcrSelectionTests,"ocr")
#include "ocr_selection_tests.moc"

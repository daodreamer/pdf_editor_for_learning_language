// Word book: FSRS scheduling with injected time, v1 → v2 migration, daily limits, example
// sentences, highlighting, export, and the add → review → jump flow in the real window.
#include "testsupport.h"
#include "readingconfig.h"
#include "reviewscheduler.h"
#include "shellstate.h"
#include "wordbook.h"
#include "workspacestate.h"
#include "offlineservices.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>
#include <cmath>

namespace {
// 2026-11-28 10:00 UTC, a Saturday; review days start at 04:00 UTC in these tests.
QDateTime at(int day,int hour,int minute=0) {
    return QDateTime(QDate(2026,11,28).addDays(day),QTime(hour,minute),QTimeZone::UTC);
}
Review::Card reviewCard(double stability,double difficulty,const QDateTime& last) {
    Review::Card c; c.state=Review::State::Review; c.stability=stability; c.difficulty=difficulty;
    c.lastReview=last.toSecsSinceEpoch(); c.interval=int(stability); c.reps=3; c.lastGrade=3;
    c.due=Review::dayStart(Review::dayNumber(last)+c.interval,last);
    return c;
}
QPoint pagePoint(QQuickItem* viewport,ShellState& shell,int page,QPointF p) {
    return viewport->mapToScene(QPointF(shell.pageLeft(page)+p.x()*shell.pageWidth()-viewport->property("contentX").toDouble(),
        shell.pageTop(page)+p.y()*shell.pageHeight(page)-viewport->property("contentY").toDouble())).toPoint();
}
int find(const TextSnapshot& text,const QString& word) {
    const auto chars=word.toUcs4();
    for(int i=0;i+chars.size()<=text->characters.size();++i) {
        bool match=true;for(int j=0;j<chars.size();++j)match&=text->characters[i+j].unicode==chars[j];
        if(match)return i;
    }
    return -1;
}
QByteArray fileHash(const QString& path) {
    QFile file(path);if(!file.open(QIODevice::ReadOnly))return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);hash.addData(&file);return hash.result();
}
}

class WordBookTests : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> root_;
    QString library() const { return root_->filePath("library-v1.json"); }
    void writeLibrary(const QVariantMap& data) {
        QFile file(library());QVERIFY(file.open(QIODevice::WriteOnly));file.write(QJsonDocument::fromVariant(data).toJson());
    }
    QVariantMap readLibrary() {
        QFile file(library());if(!file.open(QIODevice::ReadOnly))return {};
        return QJsonDocument::fromJson(file.readAll()).toVariant().toMap();
    }
private slots:
    void init() { root_=std::make_unique<QTemporaryDir>();setTestEnvironment("LANGLERN_WORKSPACE_DIR",root_->path()); }

    void fsrsFormulas() {
        QCOMPARE(Review::initialStability(1),0.212);QCOMPARE(Review::initialStability(3),2.3065);
        QVERIFY(std::abs(Review::initialDifficulty(3)-(6.4133-std::exp(0.8334*2)+1))<1e-9);
        QVERIFY(Review::initialDifficulty(1)>Review::initialDifficulty(2) && Review::initialDifficulty(2)>Review::initialDifficulty(3));
        // Stability is the interval at 90 % recall.
        QVERIFY(std::abs(Review::retrievability(10,10)-0.9)<1e-9);
        QVERIFY(Review::retrievability(30,10)<0.9 && Review::retrievability(0,10)==1.0);
        QCOMPARE(Review::nextInterval(10),10);QCOMPARE(Review::nextInterval(0.2),1);QCOMPARE(Review::nextInterval(5000),ReviewConfig::maxIntervalDays);
    }
    void learningSteps() {
        const auto t=at(0,10);
        Review::Card fresh;
        const auto again=Review::grade(fresh,Review::Again,t,1);
        QCOMPARE(again.state,Review::State::Learning);QCOMPARE(again.due,t.toSecsSinceEpoch()+60);QCOMPARE(again.reps,1);
        const auto hard=Review::grade(fresh,Review::Hard,t,1);
        QCOMPARE(hard.due,t.toSecsSinceEpoch()+330);   // between the 1 and 10 minute steps
        auto good=Review::grade(fresh,Review::Good,t,1);
        QCOMPARE(good.state,Review::State::Learning);QCOMPARE(good.step,1);QCOMPARE(good.due,t.toSecsSinceEpoch()+600);
        QCOMPARE(good.stability,2.3065);QCOMPARE(good.interval,0);
        // The second "remembered" the same day graduates: due at the start of a later review day.
        good=Review::grade(good,Review::Good,t.addSecs(600),2);
        QCOMPARE(good.state,Review::State::Review);QVERIFY(good.interval>=1 && good.interval<=3);
        QCOMPARE(good.due,Review::dayStart(Review::dayNumber(t)+good.interval,t));
        QCOMPARE(QDateTime::fromSecsSinceEpoch(good.due,QTimeZone::UTC).time(),QTime(4,0));
        // "Forgot" during learning goes back to the first step.
        const auto back=Review::grade(Review::grade(fresh,Review::Good,t,1),Review::Again,t.addSecs(600),1);
        QCOMPARE(back.step,0);QCOMPARE(back.due,t.addSecs(660).toSecsSinceEpoch());QVERIFY(back.difficulty>good.difficulty);
    }
    void reviewGrowthLapseAndOverdue() {
        const auto last=at(-10,10),now=at(0,10);
        const auto card=reviewCard(10,5,last);
        const auto good=Review::grade(card,Review::Good,now,7),hard=Review::grade(card,Review::Hard,now,7);
        QVERIFY2(good.stability>10 && good.interval>10,qPrintable(QString::number(good.stability)));
        QVERIFY(hard.stability<good.stability && hard.stability>10);
        QVERIFY(good.difficulty<card.difficulty+1e-9 && hard.difficulty>card.difficulty);
        // Forgetting a 10-day word keeps more memory than a brand-new word, and counts a lapse.
        const auto lapse=Review::grade(card,Review::Again,now,7);
        QCOMPARE(lapse.state,Review::State::Relearning);QCOMPARE(lapse.lapses,1);QCOMPARE(lapse.due,now.toSecsSinceEpoch()+600);
        QVERIFY(lapse.stability>Review::initialStability(Review::Again) && lapse.stability<card.stability);
        const auto relearned=Review::grade(lapse,Review::Good,now.addSecs(600),8);
        QCOMPARE(relearned.state,Review::State::Review);QVERIFY(relearned.interval>=1 && relearned.interval<10);
        // Remembered although 30 days late: a longer interval than on time.
        const auto late=Review::grade(reviewCard(10,5,at(-30,10)),Review::Good,now,7);
        QVERIFY2(late.stability>good.stability,qPrintable(QString("%1 %2").arg(late.stability).arg(good.stability)));
        // Reviewed early (2 days): a smaller gain than on time.
        const auto early=Review::grade(reviewCard(10,5,at(-2,10)),Review::Good,now,7);
        QVERIFY(early.stability<good.stability && early.stability>=10);
    }
    void dayBoundaryAndFuzz() {
        // 03:59 still belongs to the previous review day.
        QCOMPARE(Review::dayNumber(at(1,3,59)),Review::dayNumber(at(0,22)));
        QCOMPARE(Review::dayNumber(at(1,4)),Review::dayNumber(at(0,22))+1);
        // An evening review with a 1-day interval is due next morning, not next evening.
        auto c=reviewCard(1,5,at(-1,22));
        c=Review::grade(c,Review::Hard,at(0,22),3);
        if(c.interval==1) QCOMPARE(QDateTime::fromSecsSinceEpoch(c.due,QTimeZone::UTC),at(1,4));
        // Fuzz: none below 3 days, otherwise inside py-fsrs's band, and the same seed gives the same day.
        QCOMPARE(Review::fuzzInterval(2,0.99),2);
        QCOMPARE(Review::fuzzInterval(10,0.0),8);QCOMPARE(Review::fuzzInterval(10,0.9999),12);
        const auto a=Review::grade(reviewCard(10,5,at(-10,10)),Review::Good,at(0,10),Review::seed("id",3));
        const auto b=Review::grade(reviewCard(10,5,at(-10,10)),Review::Good,at(0,10),Review::seed("id",3));
        QCOMPARE(a.interval,b.interval);
        QSet<int> days;for(int i=0;i<40;++i)days.insert(Review::grade(reviewCard(10,5,at(-10,10)),Review::Good,at(0,10),Review::seed(QString::number(i),3)).interval);
        QVERIFY2(days.size()>1,"words reviewed together must not all land on one day");
    }
    void legacyLibraryMigrates() {
        const qint64 reviewDue=at(2,9).toSecsSinceEpoch(),forgotDue=at(0,9,50).toSecsSinceEpoch();
        const QVariantList words{
            QVariantMap{{"word","rentrer"},{"meaning","回家\n（原文：rentrera）"},{"context","Il rentrera demain."},{"source","书.pdf"},{"page",34},{"url","file:///book.pdf"},{"grade",0},{"due",0},{"interval",0}},
            QVariantMap{{"word","weekend"},{"meaning","周末"},{"context","What did you do last weekend?"},{"source","书.pdf"},{"page",3},{"url",""},{"grade",3},{"due",reviewDue},{"interval",6}},
            QVariantMap{{"word","chat"},{"meaning","猫"},{"context","Le chat dort."},{"source","书.pdf"},{"page",5},{"url",""},{"grade",1},{"due",forgotDue},{"interval",0}},
            QVariantMap{{"word",""},{"meaning","dropped"}}};
        writeLibrary({{"version",1},{"words",words},{"paper",true}});
        const auto original=fileHash(library());
        QStringList ids;
        {
            WorkspaceState state;state.setClockForTesting([] { return at(0,10); });
            QVERIFY2(state.error().isEmpty(),qPrintable(state.error()));QVERIFY(state.paper());
            const auto list=state.words();QCOMPARE(list.size(),3);
            const auto fresh=list[0].toMap(),review=list[1].toMap(),forgot=list[2].toMap();
            QCOMPARE(fresh["state"].toInt(),int(Review::State::New));QCOMPARE(fresh["form"].toString(),QStringLiteral("rentrera"));
            QCOMPARE(fresh["meaning"].toString(),QStringLiteral("回家"));QCOMPARE(fresh["lang"].toString(),QStringLiteral("fr"));
            QCOMPARE(review["state"].toInt(),int(Review::State::Review));QCOMPARE(review["due"].toLongLong(),reviewDue);
            QCOMPARE(review["stability"].toDouble(),6.0);QCOMPARE(review["lang"].toString(),QStringLiteral("en"));
            QCOMPARE(review["lastReview"].toLongLong(),reviewDue-6*86400);
            QCOMPARE(forgot["state"].toInt(),int(Review::State::Relearning));QCOMPARE(forgot["due"].toLongLong(),forgotDue);
            for(const auto& w:list){QVERIFY(!w.toMap()["id"].toString().isEmpty());ids<<w.toMap()["id"].toString();}
            // Today: the relearning card is due (09:50), the review is not, the new word is within the limit.
            QCOMPARE(state.dueCount(),2);QCOMPARE(state.nextCard(),ids[2]);
            QVERIFY(!QFile::exists(library()+".bak"));   // nothing written until something changes
            state.setPaper(false);
        }
        QCOMPARE(fileHash(library()+".bak"),original);
        QCOMPARE(readLibrary()["version"].toInt(),2);
        WorkspaceState restored;restored.setClockForTesting([] { return at(0,10); });
        QVERIFY(restored.error().isEmpty());QCOMPARE(restored.words().size(),3);
        for(int i=0;i<3;++i)QCOMPARE(restored.words()[i].toMap()["id"].toString(),ids[i]);
        QCOMPARE(restored.words()[1].toMap()["due"].toLongLong(),reviewDue);
    }
    void futureLibraryIsNotOverwritten() {
        writeLibrary({{"version",3},{"words",QVariantList{}}});
        const auto before=fileHash(library());
        { WorkspaceState state;QVERIFY(!state.error().isEmpty());state.addWord("mot","","","",1);state.setPaper(true); }
        QCOMPARE(fileHash(library()),before);
    }
    void dailyLimitsAndQueueOrder() {
        QDateTime now=at(0,10);
        {
            WorkspaceState state;state.setClockForTesting([&] { return now; });
            for(int i=0;i<5;++i){now=now.addSecs(1);QCOMPARE(state.addWord(QStringLiteral("mot%1").arg(i),"","","",1),int(WorkspaceState::Added));}
            QCOMPARE(state.addWord("MOT1","","","",1),int(WorkspaceState::Duplicate));
            QCOMPARE(state.addWord("mot1","","","",1,"","en"),int(WorkspaceState::Added));   // other language
            state.removeWord(state.findWord("mot1","en"));
            state.setNewPerDay(2);QCOMPARE(state.dueCount(),2);
            QCOMPARE(state.reviewToday()["newWords"].toInt(),2);QCOMPARE(state.reviewToday()["newTotal"].toInt(),5);
            // Oldest new word first.
            QCOMPARE(state.word(state.nextCard())["word"].toString(),QStringLiteral("mot0"));
            state.grade(state.nextCard(),Review::Good);
            QCOMPARE(state.word(state.nextCard())["word"].toString(),QStringLiteral("mot1"));
            state.grade(state.nextCard(),Review::Again);
            // Limit reached: the learning cards are shown early (learn-ahead) instead of more new words.
            QCOMPARE(state.reviewToday()["newDone"].toInt(),2);QCOMPARE(state.reviewToday()["newWords"].toInt(),0);
            QCOMPARE(state.dueCount(),0);
            QCOMPARE(state.word(state.nextCard())["word"].toString(),QStringLiteral("mot1"));   // due in 1 min before mot0 (10 min)
            now=now.addSecs(61);QCOMPARE(state.dueCount(),1);   // learning steps ignore the limits
            state.grade(state.nextCard(),Review::Good);
            // Finish both learning cards: they become reviews for a later day.
            now=now.addSecs(700);
            while(!state.nextCard().isEmpty() && state.word(state.nextCard())["state"].toInt()!=int(Review::State::New)) state.grade(state.nextCard(),Review::Good);
            QCOMPARE(state.reviewToday()["learning"].toInt()+state.reviewToday()["learningLater"].toInt(),0);
            QVERIFY(state.nextCard().isEmpty());
            QCOMPARE(state.reviewToday()["done"].toInt(),2);   // learning steps are not extra cards
            state.setReviewsPerDay(1);
        }
        // Restart a week later: limits are kept, today's counters start again, reviews come before new words.
        now=at(7,9);
        WorkspaceState state;state.setClockForTesting([&] { return now; });
        QCOMPARE(state.newPerDay(),2);QCOMPARE(state.reviewsPerDay(),1);
        QCOMPARE(state.reviewToday()["newDone"].toInt(),0);
        QCOMPARE(state.reviewToday()["reviewsDue"].toInt(),2);QCOMPARE(state.reviewToday()["reviews"].toInt(),1);
        QCOMPARE(state.word(state.nextCard())["state"].toInt(),int(Review::State::Review));
        state.grade(state.nextCard(),Review::Good);
        QCOMPARE(state.reviewToday()["reviewsDone"].toInt(),1);QCOMPARE(state.reviewToday()["reviews"].toInt(),0);
        QCOMPARE(state.word(state.nextCard())["state"].toInt(),int(Review::State::New));
        QCOMPARE(state.wordList(2).size(),3);QCOMPARE(state.wordList(1).size(),1);QCOMPARE(state.wordList(0).size(),5);
    }
    void capacityLimitIsVisible() {
        QVariantList words;for(int i=0;i<ReviewConfig::maxWords;++i)words.append(QVariantMap{{"word",QStringLiteral("w%1").arg(i)},{"grade",0},{"due",0},{"interval",0}});
        writeLibrary({{"version",2},{"words",words}});
        WorkspaceState state;QCOMPARE(state.words().size(),ReviewConfig::maxWords);
        QCOMPARE(state.addWord("extra","","","",1),int(WorkspaceState::Full));QVERIFY(!state.error().isEmpty());
        QCOMPARE(state.words().size(),ReviewConfig::maxWords);
    }
    void exampleSentence() {
        const auto around=[](const QString& text,const QString& word) { return WordBook::sentenceAround(text,int(text.indexOf(word)),ReviewConfig::sentenceLimit); };
        QCOMPARE(around("Bonjour. Je m’appelle Paul et j’ai\nvingt ans. Et toi ?","vingt"),QStringLiteral("Je m’appelle Paul et j’ai vingt ans."));
        QCOMPARE(around("C’est peut-\nêtre vrai. Oui.","être"),QStringLiteral("C’est peut-être vrai."));
        QCOMPARE(around("Il faut appren­\r\ndre le français. Bien.","appren"),QStringLiteral("Il faut apprendre le français."));
        QCOMPARE(around("Il faut appren\u0002\r\ndre le français.","dre"),QStringLiteral("Il faut apprendre le français."));
        QCOMPARE(around("M. Dupont habite à Paris. Il travaille.","Dupont"),QStringLiteral("M. Dupont habite à Paris."));
        QCOMPARE(around("Il travaille. M. Dupont habite à Paris.","Paris"),QStringLiteral("M. Dupont habite à Paris."));
        QCOMPARE(around("« Tu viens ? » demande-t-il. Non.","viens"),QStringLiteral("« Tu viens ? » demande-t-il."));
        QCOMPARE(around("Elle dit : « Je pars ! » Puis elle sort.","pars"),QStringLiteral("Elle dit : « Je pars ! »"));
        QCOMPARE(around("— Salut !\n— Ça va ?","va"),QStringLiteral("— Ça va ?"));
        QCOMPARE(around("1. Lisez\nle texte.\n2. Répondez aux questions.","texte"),QStringLiteral("1. Lisez le texte."));
        QCOMPARE(around("Unité 3\n\nOn va au cinéma ce soir ?","cinéma"),QStringLiteral("On va au cinéma ce soir ?"));
        QCOMPARE(around("Né en 2004. Il vit à Lyon.","Lyon"),QStringLiteral("Il vit à Lyon."));
        // A short title line above the paragraph is not part of the sentence (real textbook p. 34)…
        QCOMPARE(around("Une grande chance\nL’étudiante bordelaise rentrera en France le 25 juin prochain, avec\nmaintenant des amis.","rentrera"),
                 QStringLiteral("L’étudiante bordelaise rentrera en France le 25 juin prochain, avec maintenant des amis."));
        // …but a wrapped line before a capitalised name still is.
        QCOMPARE(around("Il habite avec\nMarie à Paris.","Paris"),QStringLiteral("Il habite avec Marie à Paris."));
        QCOMPARE(around("Vraies ou fausses ? b Observez vos réponses.","Observez"),QStringLiteral("b Observez vos réponses."));
        QCOMPARE(around("Il a un chat. à Paris.","Paris"),QStringLiteral("Il a un chat. à Paris."));
        QString longText;for(int i=0;i<120;++i)longText+=QStringLiteral("mot%1 ").arg(i);
        longText+=QStringLiteral("cible ");for(int i=0;i<120;++i)longText+=QStringLiteral("suite%1 ").arg(i);
        const auto cut=around(longText,"cible");
        QVERIFY(cut.contains(QStringLiteral("cible")));QVERIFY(cut.startsWith(u'…') && cut.endsWith(u'…'));
        QVERIFY2(cut.size()<=ReviewConfig::sentenceLimit+2,qPrintable(QString::number(cut.size())));
        // DeepL keeps the same line joining.
        QCOMPARE(OfflineServices::translationText(QStringLiteral("C’est peut-\nêtre l’appren­\ndre ?")),QStringLiteral("C’est peut-être l’apprendre ?"));
    }
    void highlightInSentence() {
        using R=QPair<int,int>;
        QCOMPARE(WordBook::highlightRange("Nous allions à la plage.","allions","aller"),R(5,7));
        QCOMPARE(WordBook::highlightRange("Il ÉTAIT là.","etait","être"),R(3,5));
        QCOMPARE(WordBook::highlightRange("Nous parlons français.","","parler"),R(5,7));
        QCOMPARE(WordBook::highlightRange("Une grande maison.","","grand"),R(4,6));
        QCOMPARE(WordBook::highlightRange("Le château est vieux.","chat","chat"),R(-1,0));
        QCOMPARE(WordBook::highlightRange("Aujourd’hui","aujourd'hui",""),R(0,11));
        QCOMPARE(WordBook::highlighted("a < b chat","chat","","[","]"),QStringLiteral("a &lt; b [chat]"));
        QCOMPARE(WordBook::highlighted("rien","chat","chat","[","]"),QStringLiteral("rien"));
        QString meaning=QStringLiteral("回家\n（原文：rentrera）");QCOMPARE(WordBook::takeLegacyForm(meaning),QStringLiteral("rentrera"));QCOMPARE(meaning,QStringLiteral("回家"));
        QString plain=QStringLiteral("我的笔记");QVERIFY(WordBook::takeLegacyForm(plain).isEmpty());QCOMPARE(plain,QStringLiteral("我的笔记"));
    }
    void exportFiles() {
        WorkspaceState state;state.setClockForTesting([] { return at(0,10); });
        state.addWord("aller","去, 走\n\"常用\"","Nous allions\tà la plage.","你好法语 3.pdf",34,"allions","fr");
        const auto csvPath=root_->filePath("words.csv"),ankiPath=root_->filePath("words.txt");
        QVERIFY(state.exportWords(QUrl::fromLocalFile(csvPath),"csv").isEmpty());
        QVERIFY(state.exportWords(QUrl::fromLocalFile(ankiPath),"anki").isEmpty());
        QVERIFY(!state.exportWords(QUrl::fromLocalFile(root_->filePath("missing/dir/x.csv")),"csv").isEmpty());
        QFile csv(csvPath);QVERIFY(csv.open(QIODevice::ReadOnly));const auto csvBytes=csv.readAll();
        QVERIFY(csvBytes.startsWith("\xEF\xBB\xBFword,form,meaning,example,language,source,page,added,due\r\n"));
        QVERIFY(QString::fromUtf8(csvBytes).contains(QStringLiteral("\"aller\",\"allions\",\"去, 走\n\"\"常用\"\"\",\"Nous allions\tà la plage.\",\"fr\",\"你好法语 3.pdf\",34,")));
        QFile anki(ankiPath);QVERIFY(anki.open(QIODevice::ReadOnly));
        const auto lines=QString::fromUtf8(anki.readAll()).split(u'\n',Qt::SkipEmptyParts);
        QCOMPARE(lines.mid(0,4),QStringList({"#separator:tab","#html:true","#columns:Word\tMeaning\tExample\tSource\tTags","#tags column:5"}));
        QCOMPARE(lines.size(),5);
        const auto fields=lines[4].split(u'\t');QCOMPARE(fields.size(),5);
        QCOMPARE(fields[0],QStringLiteral("aller"));QCOMPARE(fields[1],QStringLiteral("去, 走<br>&quot;常用&quot;"));
        QCOMPARE(fields[2],QStringLiteral("Nous <b>allions</b> à la plage."));
        QCOMPARE(fields[3],QStringLiteral("你好法语 3 · p.34"));QCOMPARE(fields[4],QStringLiteral("LinguaPDF 你好法语_3"));
    }
    // AGENTS.md acceptance: the fixed real textbook, page 34 (scanned; OCR text layer).
    void realTextbookAddReviewRestart() {
        const auto path=realTextbookPath();
        if(path.isEmpty()) QSKIP("Real textbook NOT executed: set LANGLERN_REAL_PDF to the fixed acceptance PDF");
        const auto hash=fileHash(path);
        const auto out=qEnvironmentVariable("LANGLERN_WORDBOOK_ARTIFACT_DIR");
        QString wordId;
        {
            ShellState shell;QQmlApplicationEngine engine;QStringList warnings;
            connect(&engine,&QQmlEngine::warnings,this,[&](const QList<QQmlError>& errors){for(const auto& e:errors)warnings.append(e.toString());});
            engine.setInitialProperties({{"shell",QVariant::fromValue(&shell)}});engine.loadFromModule("Langlern.Shell","Main");
            auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));QVERIFY(window);
            window->resize(1280,860);QVERIFY(showTestWindow(window));
            auto* workspace=window->findChild<WorkspaceState*>();QVERIFY(workspace);
            auto* service=window->findChild<OfflineServices*>();QVERIFY(service);service->setLookupLanguage("fr");
            shell.selectFile(QUrl::fromLocalFile(path));QTRY_VERIFY_WITH_TIMEOUT(shell.storageReady(),30000);QTRY_VERIFY_WITH_TIMEOUT(shell.pageCount()>34,30000);
            shell.goToPage(34);QTRY_VERIFY_WITH_TIMEOUT(!shell.busy(),30000);
            shell.recognizeCurrentPage();
            QTRY_VERIFY_WITH_TIMEOUT(shell.textSelection()->snapshot(33) && shell.textSelection()->snapshot(33)->ocr && !shell.textSelection()->snapshot(33)->pending,60000);
            const auto data=shell.textSelection()->snapshot(33);QVERIFY(data->characters.size()>100);
            auto* viewport=findItem(window->contentItem(),"pdfViewport");QVERIFY(viewport);
            if(!out.isEmpty()) {
                // Diagnostic sample: the example sentence for every 12th word start on the page.
                QString text;QList<int> starts;
                for(int i=0;i<data->characters.size();++i) {
                    const auto c=data->characters[i].unicode;
                    if(QChar::isLetter(c) && (i==0 || !QChar::isLetter(data->characters[i-1].unicode)))starts.append(int(text.size()));
                    if(data->characters[i].visible||c==U' '||c==U'\r'||c==U'\n'||c==0x2||c==0xAD)text+=QString::fromUcs4(&c,1);
                }
                QFile sample(out+"/real-sentences.txt");QVERIFY(sample.open(QIODevice::WriteOnly|QIODevice::NewOnly));
                for(int k=0;k<starts.size();k+=12)
                    sample.write((text.mid(starts[k],12).simplified()+" → "+WordBook::sentenceAround(text,starts[k],ReviewConfig::sentenceLimit)+"\n").toUtf8());
            }
            const int verb=find(data,"rentrera");QVERIFY(verb>=0);
            const auto point=pagePoint(viewport,shell,33,data->characters[verb+3].box.center());
            window->requestActivate();QVERIFY2(QTest::qWaitForWindowActive(window),"Test window could not become active");
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,point,1);QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,point,1);
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,point);
            QTRY_COMPARE(shell.textSelection()->text(),QStringLiteral("rentrera"));
            auto* card=window->findChild<QObject*>("lookupCard");QVERIFY(card);
            if(!card->property("visible").toBool()) {
                auto* icon=findItem(window->contentItem(),"lookupPageSelection");QVERIFY(icon);QTRY_VERIFY(icon->isVisible());
                QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(icon));
            }
            QTRY_VERIFY(card->property("visible").toBool());QTRY_VERIFY(!service->lookupBusy());
            const auto sentence=card->property("context").toString();
            qInfo("real_textbook_sentence=%s",qPrintable(sentence));
            QVERIFY(sentence.contains(QStringLiteral("rentrera")));
            QVERIFY2(sentence.size()>QStringLiteral("rentrera").size()+10,qPrintable(sentence));
            QVERIFY2(!sentence.contains(u'\n') || sentence.count(u'\n')<2,qPrintable(sentence));
            if(!out.isEmpty())QVERIFY(window->grabWindow().save(out+"/real-lookup.png"));
            auto* add=findItem(window->contentItem(),"lookupAddWord");QVERIFY(add);QTRY_VERIFY(add->isVisible());
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(add));
            QTRY_COMPARE(workspace->words().size(),1);
            const auto saved=workspace->words()[0].toMap();wordId=saved["id"].toString();
            QCOMPARE(saved["page"].toInt(),34);QCOMPARE(saved["lang"].toString(),QStringLiteral("fr"));QCOMPARE(saved["context"].toString(),sentence);
            if(service->lookupFound()) { QCOMPARE(saved["word"].toString(),QStringLiteral("rentrer"));QCOMPARE(saved["form"].toString(),QStringLiteral("rentrera")); }
            else qInfo("French dictionary not installed; lemma check NOT executed (saved %s)",qPrintable(saved["word"].toString()));
            QVERIFY(workspace->contextHtml(saved,"#000000").contains(QStringLiteral("<b><font color=\"#000000\">rentrera</font></b>")));
            // Review round with the keyboard: reveal, "remembered", then back to the page.
            shell.goToPage(10);QTRY_COMPARE(shell.currentPage(),10);
            auto* frame=findItem(window->contentItem(),"workspaceFrame");QVERIFY(frame);frame->setProperty("screen","words");
            QQuickItem* page=nullptr;QTRY_VERIFY((page=findItem(window->contentItem(),"wordBookPage")));
            QTRY_COMPARE(page->property("selectedId").toString(),wordId);
            window->requestActivate();QVERIFY(QTest::qWaitForWindowActive(window));
            QTest::keyClick(window,Qt::Key_Space);QTRY_VERIFY(page->property("revealed").toBool());
            if(!out.isEmpty()){QTest::qWait(150);QVERIFY(window->grabWindow().save(out+"/real-review-card.png"));}
            QTest::keyClick(window,Qt::Key_3);
            QTRY_COMPARE(workspace->reviewToday()["done"].toInt(),1);
            QTRY_COMPARE(page->property("selectedId").toString(),wordId);   // 10-minute step, shown early
            if(!out.isEmpty()){QTest::qWait(150);QVERIFY(window->grabWindow().save(out+"/real-review-next.png"));}
            QTest::keyClick(window,Qt::Key_O);
            QTRY_COMPARE(frame->property("screen").toString(),QStringLiteral("reader"));QTRY_COMPARE(shell.currentPage(),34);
            QVERIFY2(warnings.isEmpty(),qPrintable(warnings.join('\n')));
            window->close();QTRY_VERIFY(shell.shutdownComplete());
        }
        // Restart: the word, its example and the review progress come back from disk.
        WorkspaceState restored;
        QVERIFY(restored.error().isEmpty());QCOMPARE(restored.words().size(),1);
        const auto word=restored.word(wordId);
        QCOMPARE(word["page"].toInt(),34);QCOMPARE(word["state"].toInt(),int(Review::State::Learning));QCOMPARE(word["reps"].toInt(),1);
        QVERIFY(word["context"].toString().contains(QStringLiteral("rentrera")));
        QCOMPARE(restored.reviewToday()["newDone"].toInt(),1);
        QCOMPARE(fileHash(path),hash);   // the textbook stays read-only
    }
    // Lookup on the right page of a two-page spread → add → review with keys → jump back.
    void addReviewAndJumpInWindow() {
        const auto fixture=QStringLiteral(LANGLERN_FIXTURES)+"/text.pdf";
        ShellState shell;QQmlApplicationEngine engine;QStringList warnings;
        connect(&engine,&QQmlEngine::warnings,this,[&](const QList<QQmlError>& errors){for(const auto& e:errors)warnings.append(e.toString());});
        engine.setInitialProperties({{"shell",QVariant::fromValue(&shell)}});engine.loadFromModule("Langlern.Shell","Main");
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));QVERIFY(window);
        window->resize(1280,860);QVERIFY(showTestWindow(window));
        auto* workspace=window->findChild<WorkspaceState*>();QVERIFY(workspace);
        shell.selectFile(QUrl::fromLocalFile(fixture));QTRY_VERIFY(shell.storageReady());QTRY_VERIFY(!shell.busy());
        shell.setDoublePage(true);QTRY_VERIFY(!shell.busy());QTest::qWait(200);
        auto* viewport=findItem(window->contentItem(),"pdfViewport");QVERIFY(viewport);
        QTRY_VERIFY(shell.textSelection()->snapshot(1));
        const auto data=shell.textSelection()->snapshot(1);
        int word=-1;for(int i=0;i+1<data->characters.size();++i)if(data->characters[i].visible && QChar::isLetter(data->characters[i].unicode) && QChar::isLetter(data->characters[i+1].unicode)){word=i;break;}
        QVERIFY(word>=0);
        QVERIFY(shell.pageLeft(1)>shell.pageLeft(0));   // page 2 is the right page
        const auto point=pagePoint(viewport,shell,1,data->characters[word].box.center());
        window->requestActivate();QVERIFY(QTest::qWaitForWindowActive(window));
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,point,1);QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,point,1);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,point);
        QTRY_VERIFY(shell.textSelection()->ready());
        QCOMPARE(shell.textSelection()->anchorPage(),1);
        auto* card=window->findChild<QObject*>("lookupCard");QVERIFY(card);
        if(!card->property("visible").toBool()) {
            auto* icon=findItem(window->contentItem(),"lookupPageSelection");QVERIFY(icon);QTRY_VERIFY(icon->isVisible());
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(icon));
        }
        QTRY_VERIFY(card->property("visible").toBool());QCOMPARE(card->property("page").toInt(),2);
        auto* add=findItem(window->contentItem(),"lookupAddWord");QVERIFY(add);QTRY_VERIFY(add->isVisible());
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(add));
        QTRY_COMPARE(workspace->words().size(),1);QTRY_VERIFY(!card->property("visible").toBool());
        const auto saved=workspace->words()[0].toMap();
        QCOMPARE(saved["page"].toInt(),2);QVERIFY(!saved["context"].toString().isEmpty());QCOMPARE(saved["url"].toString(),QUrl::fromLocalFile(fixture).toString());
        // A second add of the same word offers to update the example instead.
        QMetaObject::invokeMethod(card,"show",Q_ARG(QString,saved["word"].toString()),Q_ARG(QString,QStringLiteral("Nouvelle phrase.")),Q_ARG(int,2),Q_ARG(QPointF,QPointF(300,300)));
        QTRY_VERIFY(card->property("visible").toBool());
        QTRY_VERIFY(add->isVisible());QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(add));
        QTRY_COMPARE(card->property("addResult").toInt(),int(WorkspaceState::Duplicate));
        auto* update=findItem(window->contentItem(),"lookupUpdateWord");QVERIFY(update);QTRY_VERIFY(update->isVisible());
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,itemCenter(update));
        QTRY_COMPARE(workspace->words()[0].toMap()["context"].toString(),QStringLiteral("Nouvelle phrase."));
        QCOMPARE(workspace->words().size(),1);
        // Review with the keyboard only, then jump back from page 6 to the saved page 2.
        shell.setDoublePage(false);shell.goToPage(6);QTRY_COMPARE(shell.currentPage(),6);
        auto* frame=findItem(window->contentItem(),"workspaceFrame");QVERIFY(frame);
        frame->setProperty("screen","words");
        QQuickItem* page=nullptr;QTRY_VERIFY((page=findItem(window->contentItem(),"wordBookPage")));
        QTRY_COMPARE(page->property("selectedId").toString(),saved["id"].toString());
        window->requestActivate();QVERIFY(QTest::qWaitForWindowActive(window));
        QTest::keyClick(window,Qt::Key_Space);QTRY_VERIFY(page->property("revealed").toBool());
        auto* good=findItem(window->contentItem(),"grade3");QVERIFY(good);QTRY_VERIFY(good->property("text").toString().contains(QStringLiteral("分钟")));
        QTest::keyClick(window,Qt::Key_3);
        QTRY_COMPARE(workspace->reviewToday()["done"].toInt(),1);
        QCOMPARE(workspace->words()[0].toMap()["state"].toInt(),int(Review::State::Learning));
        // Learning card due in 10 minutes is shown again early since nothing else is left.
        QTRY_COMPARE(page->property("selectedId").toString(),saved["id"].toString());
        QVERIFY(!page->property("revealed").toBool());
        auto* context=findItem(window->contentItem(),"reviewContext");QVERIFY(context);
        QVERIFY(context->property("text").toString().contains(QStringLiteral("Nouvelle phrase.")));
        QTest::keyClick(window,Qt::Key_O);
        QTRY_COMPARE(frame->property("screen").toString(),QStringLiteral("reader"));
        QTRY_COMPARE(shell.currentPage(),2);
        // A missing book is reported instead of opening nothing.
        workspace->setDocument(QUrl::fromLocalFile(root_->filePath("gone.pdf")).toString());
        workspace->addWord("absent","","phrase","gone.pdf",1);
        frame->setProperty("screen","words");QTRY_VERIFY((page=findItem(window->contentItem(),"wordBookPage"))&&page->isVisible());
        QVERIFY(QMetaObject::invokeMethod(page,"selectCard",Q_ARG(QString,workspace->findWord("absent",""))));
        QVERIFY(QMetaObject::invokeMethod(page,"openCard"));
        QVERIFY(page->property("sourceError").toString().contains(QStringLiteral("gone.pdf")));
        QCOMPARE(frame->property("screen").toString(),QStringLiteral("words"));
        QVERIFY2(warnings.isEmpty(),qPrintable(warnings.join('\n')));
        window->close();QTRY_VERIFY(shell.shutdownComplete());
    }
};
LANGLERN_TEST_SUITE(WordBookTests,"wordbook")
#include "wordbook_tests.moc"

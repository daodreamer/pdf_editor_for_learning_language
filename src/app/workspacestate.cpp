#include "workspacestate.h"
#include "aiprompt.h"
#include "inkstroke.h"
#include "languagedetect.h"
#include "reviewscheduler.h"
#include "wordbook.h"
#include <QSet>
#include <QUuid>
#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>
#include <utility>
#include <cmath>
#include <QElapsedTimer>

static double textSizeValue(const QVariant& v) {
    bool ok=false; const double size=std::round(v.toDouble(&ok));
    return ok && std::isfinite(size) ? std::clamp(size,AnnotationConfig::minTextSize,AnnotationConfig::maxTextSize) : AnnotationConfig::defaultTextSize;
}
static QString textColorValue(const QVariant& v) {
    const QColor color(v.toString());
    return color.isValid() ? color.name(QColor::HexRgb) : QStringLiteral("#1e468c");
}
// Short language codes and system source ids only; anything else in the file is dropped.
static QVariantMap inputChoicesValue(const QVariant& v) {
    QVariantMap result; const auto map=v.toMap();
    for(auto it=map.begin();it!=map.end() && result.size()<32;++it) {
        const auto id=it.value().toString();
        if(it.key().size()<=8 && !it.key().isEmpty() && !id.isEmpty() && id.size()<=256) result.insert(it.key(),id);
    }
    return result;
}
static QStringList inputNoticesValue(const QVariant& v) {
    QStringList result;
    for(const auto& value:v.toList()) if(const auto code=value.toString(); !code.isEmpty() && code.size()<=8 && !result.contains(code) && result.size()<32) result.append(code);
    return result;
}
static QString aiTargetValue(const QVariant& v) {
    return v.toString()==QLatin1String("chatgpt") ? QStringLiteral("chatgpt") : QStringLiteral("claude");
}
static QString lookupTenseValue(const QVariant& v) {
    const auto value=v.toString().trimmed();
    return value.size()<=64 ? value : QString();
}
static QString aiPromptLanguageValue(const QVariant& v) {
    const auto value=v.toString();
    return value==QLatin1String("system") || AiPrompt::supported(value) ? value : QStringLiteral("app");
}
static double inkWidthValue(const QVariant& v) {
    bool ok=false; const double width=std::round(v.toDouble(&ok)*2)/2; // slider step 0.5 pt
    return ok && std::isfinite(width) ? std::clamp(width,AnnotationConfig::minInkWidth,AnnotationConfig::maxInkWidth) : AnnotationConfig::defaultInkWidth;
}
static int perDayValue(const QVariant& v,int fallback) {
    bool ok=false; const int n=v.toInt(&ok);
    return ok ? std::clamp(n,0,ReviewConfig::maxPerDay) : fallback;
}
static QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
static QString wordLanguage(const QVariant& v) {
    const auto code=v.toString().trimmed().toLower();
    return code.size()>=2 && code.size()<=8 ? code : QString();
}
// One stored word, validated. v1 words gain an id, language, form and FSRS state (their due date
// is kept); invalid entries return an empty map and are dropped.
static QVariantMap wordValue(const QVariant& value,bool legacy,int index,int count,QSet<QString>& ids) {
    const auto in=value.toMap();
    const auto text=in.value("word").toString().trimmed();
    if(text.isEmpty()) return {};
    if(!legacy) {
        // Version 2: keep the stored map (implicitly shared) unless a field needs repair.
        QVariantMap word=in;
        QString id=in.value("id").toString();
        if(id.isEmpty() || id.size()>64 || ids.contains(id)) word.insert("id",id=newId());
        ids.insert(id);
        if(wordLanguage(in.value("lang")).isEmpty()) word.insert("lang",QStringLiteral("fr"));
        const auto card=Review::fromMap(in);
        if(in.value("state").toInt()!=int(card.state) || in.value("due").toLongLong()!=card.due || !in.contains("stability") || !in.contains("difficulty"))
            Review::toMap(card,word);
        return word;
    }
    QVariantMap word;
    QString meaning=in.value("meaning").toString();
    QString form=in.value("form").toString().trimmed();
    if(legacy) form=WordBook::takeLegacyForm(meaning);
    QString id=in.value("id").toString();
    if(id.isEmpty() || id.size()>64 || ids.contains(id)) id=newId();
    ids.insert(id);
    QString lang=wordLanguage(in.value("lang"));
    if(lang.isEmpty()) {
        // v1 kept no language; the dictionaries are French (default) and English.
        const auto evidence=languageEvidence(in.value("context").toString()+u' '+text);
        lang=evidence.latinScore(4)>evidence.latinScore(0)?QStringLiteral("en"):QStringLiteral("fr");
    }
    word.insert("id",id); word.insert("word",text); word.insert("form",form); word.insert("lang",lang);
    word.insert("meaning",meaning); word.insert("context",in.value("context").toString());
    word.insert("source",in.value("source").toString()); word.insert("page",std::max(0,in.value("page").toInt()));
    word.insert("url",in.value("url").toString());
    // v1 had no creation time; keep the list order (newest first) for "oldest new word first".
    word.insert("added",legacy?qint64(count-index):std::max<qint64>(0,in.value("added").toLongLong()));
    Review::toMap(legacy?Review::fromLegacy(in):Review::fromMap(in),word);
    return word;
}
WorkspaceState::WorkspaceState(QObject* parent):QObject(parent),textSize_(AnnotationConfig::defaultTextSize),inkWidth_(AnnotationConfig::defaultInkWidth),
    newPerDay_(ReviewConfig::defaultNewPerDay),reviewsPerDay_(ReviewConfig::defaultReviewsPerDay) {
    QElapsedTimer initialization;initialization.start();
    auto root=qEnvironmentVariable("LANGLERN_WORKSPACE_DIR");
    if(root.isEmpty()) root=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    path_=QDir(root).filePath("library-v1.json");
    QFile file(path_);
    if(file.exists()) {
        if(file.open(QIODevice::ReadOnly) && file.size()<=8*1024*1024) {
            QJsonParseError failure;
            const auto doc=QJsonDocument::fromJson(file.readAll(),&failure);
            const auto data=doc.toVariant().toMap();
            const int version=data.value("version").toInt();
            if(failure.error==QJsonParseError::NoError && (version==1 || version==2)) {
                books_=data.value("books").toList();
                const auto stored=data.value("words").toList();
                QElapsedTimer wordsTimer;wordsTimer.start();
                QSet<QString> ids;
                for(int i=0;i<stored.size() && words_.size()<ReviewConfig::maxWords;++i)
                    if(auto word=wordValue(stored[i],version==1,i,int(stored.size()),ids); !word.isEmpty()) words_.append(word);
                backupPending_=version==1 && !stored.isEmpty();
                if(qEnvironmentVariableIsSet("LANGLERN_STARTUP_DETAIL"))qInfo("library_words_ms=%.3f words=%lld version=%d",wordsTimer.nsecsElapsed()/1e6,qint64(words_.size()),version);
                newPerDay_=perDayValue(data.value("newPerDay"),ReviewConfig::defaultNewPerDay);
                reviewsPerDay_=perDayValue(data.value("reviewsPerDay"),ReviewConfig::defaultReviewsPerDay);
                const auto today=data.value("reviewDay").toMap();
                reviewDay_=today.value("day").toLongLong(); todayNew_=std::max(0,today.value("new").toInt()); todayReviews_=std::max(0,today.value("reviews").toInt());
                bookmarks_=data.value("bookmarks").toMap();
                layout_=qBound(0,data.value("layout").toInt(),2); toolbar_=qBound(0,data.value("toolbar").toInt(),2);
                paper_=data.value("paper").toBool();
                nightDim_=data.value("nightDim",true).toBool();
                english_=data.value("english").toBool();
                lookupLanguage_=data.value("lookupLanguage").toString()==QLatin1String("en")?QStringLiteral("en"):QStringLiteral("fr");
                frenchVoice_=data.value("frenchVoice").toString()==QLatin1String("female")?QStringLiteral("female"):QStringLiteral("male");
                if(data.contains("textSize")) textSize_=textSizeValue(data.value("textSize"));
                if(data.contains("inkWidth")) inkWidth_=inkWidthValue(data.value("inkWidth"));
                if(data.contains("textColor")) textColor_=textColorValue(data.value("textColor"));
                textBold_=data.value("textBold").toBool(); textItalic_=data.value("textItalic").toBool();
                checkMark_=qBound(0,data.value("checkMark").toInt(),2);
                ocrBook_=data.value("ocrBook",OcrBookConfig::enabledByDefault).toBool();
                inputSwitching_=data.value("inputSwitching",true).toBool();
                inputChoices_=inputChoicesValue(data.value("inputChoices"));
                inputNoticesOff_=inputNoticesValue(data.value("inputNoticesOff"));
                aiTarget_=aiTargetValue(data.value("aiTarget"));
                aiPromptLanguage_=aiPromptLanguageValue(data.value("aiPromptLanguage"));
                lookupTense_=lookupTenseValue(data.value("lookupTense"));
            } else error_=tr("书架数据无法读取，原文件已保留。本次不自动覆盖。");
        } else error_=tr("书架数据无法读取，原文件已保留。本次不自动覆盖。");
    }
    writer_=new QObject;
    loadBlocked_=!error_.isEmpty();accepted_=snapshot();
    writer_->moveToThread(&writerThread_);
    connect(&writerThread_,&QThread::finished,writer_,&QObject::deleteLater);
    writerThread_.setObjectName("Library storage"); writerThread_.start();
    timer_.setSingleShot(true); timer_.setInterval(400);
    connect(&timer_,&QTimer::timeout,this,&WorkspaceState::save);
    reviewTimer_.setSingleShot(true);
    connect(&reviewTimer_,&QTimer::timeout,this,[this] { emit reviewChanged(); scheduleReviewTimer(); });
    scheduleReviewTimer();
    if(qEnvironmentVariableIsSet("LANGLERN_STARTUP_DETAIL"))qInfo("library_construct_ms=%.3f",initialization.nsecsElapsed()/1e6);
}
WorkspaceState::~WorkspaceState() {
    if(timer_.isActive()) save();
    QMetaObject::invokeMethod(writer_,[]{},Qt::BlockingQueuedConnection);
    writerThread_.quit(); writerThread_.wait();
}
void WorkspaceState::save() {
    if(loadBlocked_) return;
    const auto bytes=QJsonDocument::fromVariant(snapshot()).toJson(QJsonDocument::Compact);
    const auto path=path_;
    const bool backup=std::exchange(backupPending_,false);
    QMetaObject::invokeMethod(writer_,[this,path,bytes,backup] {
        QString error;
        if(!QDir().mkpath(QFileInfo(path).absolutePath())) error=tr("无法创建书架数据目录");
        // First write after migrating a version-1 file: keep the original beside it.
        const auto copy=path+QStringLiteral(".bak");
        if(error.isEmpty() && backup && !QFile::exists(copy) && !QFile::copy(path,copy)) {
            QMetaObject::invokeMethod(this,[this] { backupPending_=true; error_=tr("无法备份旧版生词本数据，本次未保存。"); emit changed(); },Qt::QueuedConnection);
            return;
        }
        QSaveFile file(path);
        if(error.isEmpty() && (!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()))
            error=tr("书架保存失败：%1").arg(file.errorString());
        if(!error.isEmpty()) QMetaObject::invokeMethod(this,[this,error] { error_=error; emit changed(); },Qt::QueuedConnection);
    },Qt::QueuedConnection);
}
QVariantMap WorkspaceState::snapshot() const {
    return {{"version",2},{"books",books_},{"words",words_},{"bookmarks",bookmarks_},{"layout",layout_},{"toolbar",toolbar_},{"paper",paper_},{"nightDim",nightDim_},{"english",english_},{"lookupLanguage",lookupLanguage_},{"frenchVoice",frenchVoice_},{"textSize",textSize_},{"inkWidth",inkWidth_},
        {"textColor",textColor_},{"textBold",textBold_},{"textItalic",textItalic_},{"checkMark",checkMark_},{"ocrBook",ocrBook_},
        {"inputSwitching",inputSwitching_},{"inputChoices",inputChoices_},{"inputNoticesOff",inputNoticesOff_},
        {"aiTarget",aiTarget_},{"aiPromptLanguage",aiPromptLanguage_},{"lookupTense",lookupTense_},
        {"newPerDay",newPerDay_},{"reviewsPerDay",reviewsPerDay_},
        {"reviewDay",QVariantMap{{"day",reviewDay_},{"new",todayNew_},{"reviews",todayReviews_}}}};
}
void WorkspaceState::scheduleSave() {
    const auto candidate=snapshot();
    if(QJsonDocument::fromVariant(candidate).toJson(QJsonDocument::Compact).size()>8*1024*1024) {
        books_=accepted_.value("books").toList();words_=accepted_.value("words").toList();bookmarks_=accepted_.value("bookmarks").toMap();
        layout_=accepted_.value("layout").toInt();toolbar_=accepted_.value("toolbar").toInt();paper_=accepted_.value("paper").toBool();nightDim_=accepted_.value("nightDim",true).toBool();
        english_=accepted_.value("english").toBool();lookupLanguage_=accepted_.value("lookupLanguage",QStringLiteral("fr")).toString();
        frenchVoice_=accepted_.value("frenchVoice",QStringLiteral("male")).toString();
        textSize_=textSizeValue(accepted_.value("textSize"));inkWidth_=inkWidthValue(accepted_.value("inkWidth"));
        textColor_=textColorValue(accepted_.value("textColor"));textBold_=accepted_.value("textBold").toBool();
        textItalic_=accepted_.value("textItalic").toBool();checkMark_=qBound(0,accepted_.value("checkMark").toInt(),2);
        ocrBook_=accepted_.value("ocrBook",OcrBookConfig::enabledByDefault).toBool();
        inputSwitching_=accepted_.value("inputSwitching",true).toBool();inputChoices_=inputChoicesValue(accepted_.value("inputChoices"));
        inputNoticesOff_=inputNoticesValue(accepted_.value("inputNoticesOff"));
        aiTarget_=aiTargetValue(accepted_.value("aiTarget"));aiPromptLanguage_=aiPromptLanguageValue(accepted_.value("aiPromptLanguage"));lookupTense_=lookupTenseValue(accepted_.value("lookupTense"));
        newPerDay_=perDayValue(accepted_.value("newPerDay"),ReviewConfig::defaultNewPerDay);reviewsPerDay_=perDayValue(accepted_.value("reviewsPerDay"),ReviewConfig::defaultReviewsPerDay);
        {const auto today=accepted_.value("reviewDay").toMap();reviewDay_=today.value("day").toLongLong();todayNew_=today.value("new").toInt();todayReviews_=today.value("reviews").toInt();}
        emit reviewChanged();
        error_=tr("书架数据已达到 8 MiB 上限，本次修改未保存。请删除不再需要的生词或笔记。");emit changed();emit preferencesChanged();return;
    }
    accepted_=candidate;if(!loadBlocked_)error_.clear();timer_.start();
}
void WorkspaceState::updateProgress(const QUrl& file,int pages,int page) {
    for(const auto& value:books_) {const auto book=value.toMap();if(book.value("url").toString()==file.toString()){remember(file,book.value("title").toString(),pages,page);return;}}
}
void WorkspaceState::setDocument(QString path) { if(document_==path)return; document_=std::move(path); emit changed(); }
void WorkspaceState::setLayout(int v) { v=qBound(0,v,2); if(layout_==v)return;layout_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setToolbar(int v) { v=qBound(0,v,2);if(toolbar_==v)return;toolbar_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setPaper(bool v) { if(paper_==v)return;paper_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setNightDim(bool v) { if(nightDim_==v)return;nightDim_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setEnglish(bool v) { if(english_==v)return;english_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setFrenchVoice(QString v) { v=v==QLatin1String("female")?QStringLiteral("female"):QStringLiteral("male");if(frenchVoice_==v)return;frenchVoice_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setLookupLanguage(QString v) { v=v==QLatin1String("en")?QStringLiteral("en"):QStringLiteral("fr");if(lookupLanguage_==v)return;lookupLanguage_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::remember(const QUrl& file,const QString& title,int pages,int page) {
    if(!file.isLocalFile() || pages<1)return;
    const auto url=file.toString();
    int old=-1;
    for(int i=0;i<books_.size();++i) if(books_[i].toMap().value("url").toString()==url) {old=i;break;}
    auto book=old>=0?books_[old].toMap():QVariantMap{};
    if(old==0 && book.value("page").toInt()==page && book.value("pages").toInt()==pages)return;
    if(old>=0)books_.removeAt(old);
    book.insert("url",url);book.insert("title",title);book.insert("pages",pages);book.insert("page",page);
    books_.prepend(book);while(books_.size()>100)books_.removeLast();
    emit changed();scheduleSave();
}
void WorkspaceState::forget(const QUrl& file) {
    for(int i=0;i<books_.size();++i) if(books_[i].toMap().value("url").toString()==file.toString()) {books_.removeAt(i);emit changed();scheduleSave();return;}
}
QVariantList WorkspaceState::bookmarks() const { return bookmarks_.value(document_).toList(); }
QVariantList WorkspaceState::bookmarksFor(const QString& url) const { return url.isEmpty()?bookmarks():bookmarks_.value(url).toList(); }
bool WorkspaceState::bookmarked(int page) const { return bookmarks().contains(page); }
void WorkspaceState::toggleBookmark(int page) { toggleBookmarkFor(document_,page); }
void WorkspaceState::toggleBookmarkFor(const QString& url,int page) {
    if(url.isEmpty() || page<1)return;
    auto list=bookmarks_.value(url).toList();if(list.contains(page))list.removeAll(page);else list.append(page);
    std::sort(list.begin(),list.end(),[](const QVariant& a,const QVariant& b){return a.toInt()<b.toInt();});
    bookmarks_[url]=list;emit changed();scheduleSave();
}
QDateTime WorkspaceState::now() const { return clock_?clock_():QDateTime::currentDateTime(); }
void WorkspaceState::setClockForTesting(std::function<QDateTime()> clock) { clock_=std::move(clock); emit reviewChanged(); scheduleReviewTimer(); }
int WorkspaceState::todayNew() const { return reviewDay_==Review::dayNumber(now())?todayNew_:0; }
int WorkspaceState::todayReviews() const { return reviewDay_==Review::dayNumber(now())?todayReviews_:0; }
int WorkspaceState::dueCount() const {
    const auto q=Review::queue(words_,now(),reviewsPerDay_-todayReviews(),newPerDay_-todayNew());
    return q.learningDue+q.reviewsShown+q.newShown;
}
QVariantMap WorkspaceState::reviewToday() const {
    const int fresh=todayNew(),reviews=todayReviews();
    const auto q=Review::queue(words_,now(),reviewsPerDay_-reviews,newPerDay_-fresh);
    return {{"done",fresh+reviews},{"newDone",fresh},{"reviewsDone",reviews},{"learning",q.learningDue},{"learningLater",q.learningLater},
        {"reviews",q.reviewsShown},{"reviewsDue",q.reviewsDue},{"newWords",q.newShown},{"newTotal",q.newCards},{"remaining",q.remaining()},
        {"newLeft",std::max(0,newPerDay_-fresh)},{"reviewsLeft",std::max(0,reviewsPerDay_-reviews)},{"nextLearning",q.nextLearning}};
}
void WorkspaceState::setNewPerDay(int v) { v=std::clamp(v,0,ReviewConfig::maxPerDay);if(newPerDay_==v)return;newPerDay_=v;emit preferencesChanged();emit reviewChanged();scheduleSave(); }
void WorkspaceState::setReviewsPerDay(int v) { v=std::clamp(v,0,ReviewConfig::maxPerDay);if(reviewsPerDay_==v)return;reviewsPerDay_=v;emit preferencesChanged();emit reviewChanged();scheduleSave(); }
void WorkspaceState::scheduleReviewTimer() {
    // Wakes the review page when a learning card falls due (or enters the learn-ahead window)
    // and at the start of the next review day; no polling.
    reviewTimer_.stop();
    if(words_.isEmpty()) return;
    const auto current=now();const qint64 secs=current.toSecsSinceEpoch();
    qint64 wake=Review::dayStart(Review::dayNumber(current)+1,current);
    const auto q=Review::queue(words_,current,0,0);
    for(const qint64 at:{q.nextLearning-ReviewConfig::learnAheadSeconds,q.nextLearning}) if(q.nextLearning>0 && at>secs) wake=std::min(wake,at);
    reviewTimer_.start(int(std::clamp<qint64>(wake-secs,1,86400)*1000));
}
void WorkspaceState::wordsChanged() { emit changed(); emit reviewChanged(); scheduleReviewTimer(); scheduleSave(); }
int WorkspaceState::indexOf(const QString& id) const {
    if(id.isEmpty()) return -1;
    for(int i=0;i<words_.size();++i) if(words_[i].toMap().value("id").toString()==id) return i;
    return -1;
}
QString WorkspaceState::findWord(const QString& word,const QString& lang) const {
    const auto text=word.trimmed();const auto code=lang.isEmpty()?lookupLanguage_:lang;
    for(const auto& value:words_) {
        const auto map=value.toMap();
        if(map.value("lang").toString()==code && map.value("word").toString().compare(text,Qt::CaseInsensitive)==0) return map.value("id").toString();
    }
    return {};
}
QVariantMap WorkspaceState::word(const QString& id) const { const int i=indexOf(id); return i<0?QVariantMap{}:words_[i].toMap(); }
int WorkspaceState::addWord(QString word,QString meaning,QString context,QString source,int page,QString form,QString lang) {
    word=word.trimmed().left(200);if(word.isEmpty())return Invalid;
    lang=wordLanguage(lang);if(lang.isEmpty())lang=lookupLanguage_;
    if(!findWord(word,lang).isEmpty())return Duplicate;
    if(words_.size()>=ReviewConfig::maxWords){error_=tr("生词本已达到 %1 个上限，请删除不再需要的生词后再加入。").arg(ReviewConfig::maxWords);emit changed();return Full;}
    form=form.trimmed().left(200);if(form.compare(word,Qt::CaseInsensitive)==0)form.clear();
    QVariantMap entry{{"id",newId()},{"word",word},{"form",form},{"lang",lang},{"meaning",meaning.left(4000)},{"context",context.trimmed().left(4000)},
        {"source",source.left(1024)},{"page",std::max(0,page)},{"url",document_},{"added",now().toSecsSinceEpoch()}};
    Review::toMap(Review::Card{},entry);
    words_.prepend(entry);
    wordsChanged();
    return Added;
}
void WorkspaceState::updateWordContext(const QString& id,QString context,QString source,int page,QString form) {
    const int i=indexOf(id);if(i<0)return;
    auto word=words_[i].toMap();
    word["context"]=context.trimmed().left(4000);word["source"]=source.left(1024);word["page"]=std::max(0,page);word["url"]=document_;
    form=form.trimmed().left(200);word["form"]=form.compare(word.value("word").toString(),Qt::CaseInsensitive)==0?QString():form;
    words_[i]=word;wordsChanged();
}
void WorkspaceState::editMeaning(const QString& id,QString meaning) {
    const int i=indexOf(id);if(i<0)return;
    auto word=words_[i].toMap();meaning=meaning.left(4000);if(word.value("meaning").toString()==meaning)return;
    word["meaning"]=meaning;words_[i]=word;emit changed();scheduleSave();
}
void WorkspaceState::grade(const QString& id,int rating) {
    const int i=indexOf(id);if(i<0||rating<Review::Again||rating>Review::Good)return;
    auto word=words_[i].toMap();
    const auto current=now();
    auto card=Review::fromMap(word);
    const auto before=card.state;
    card=Review::grade(card,rating,current,Review::seed(id,card.reps));
    Review::toMap(card,word);words_[i]=word;
    const qint64 day=Review::dayNumber(current);
    if(reviewDay_!=day){reviewDay_=day;todayNew_=0;todayReviews_=0;}
    if(before==Review::State::New)++todayNew_;else if(before==Review::State::Review)++todayReviews_;
    wordsChanged();
}
void WorkspaceState::removeWord(const QString& id) { const int i=indexOf(id);if(i<0)return;words_.removeAt(i);wordsChanged(); }
QVariantList WorkspaceState::gradePreview(const QString& id) const {
    const int i=indexOf(id);if(i<0)return {};
    const auto current=now();const auto card=Review::fromMap(words_[i].toMap());
    QVariantList result;
    for(int rating=Review::Again;rating<=Review::Good;++rating) {
        const auto next=Review::grade(card,rating,current,Review::seed(id,card.reps));
        result.append(QVariantMap{{"seconds",next.due-current.toSecsSinceEpoch()},{"days",next.interval}});
    }
    return result;
}
bool WorkspaceState::sourceAvailable(const QString& url) const { const QUrl file(url); return file.isLocalFile() && QFileInfo::exists(file.toLocalFile()); }
QString WorkspaceState::nextCard() const {
    const int i=Review::nextCard(words_,now(),reviewsPerDay_-todayReviews(),newPerDay_-todayNew());
    return i<0?QString():words_[i].toMap().value("id").toString();
}
QVariantList WorkspaceState::wordList(int filter) const {
    if(filter!=1 && filter!=2) return words_;
    const auto current=now();const qint64 secs=current.toSecsSinceEpoch(),tomorrow=Review::dayStart(Review::dayNumber(current)+1,current);
    QVariantList result;
    for(const auto& value:words_) {
        const auto word=value.toMap();const int state=word.value("state").toInt();const qint64 due=word.value("due").toLongLong();
        const bool include=filter==2?state==int(Review::State::New)
            :state==int(Review::State::Review)?due<tomorrow:state!=int(Review::State::New)&&due<=secs;
        if(include)result.append(value);
    }
    return result;
}
QString WorkspaceState::contextHtml(const QVariantMap& word,const QString& color) const {
    const auto c=QColor(color).isValid()?QColor(color).name():QStringLiteral("#1e468c");
    return WordBook::highlighted(word.value("context").toString(),word.value("form").toString(),word.value("word").toString(),
        QStringLiteral("<b><font color=\"%1\">").arg(c),QStringLiteral("</font></b>"));
}
QString WorkspaceState::exportWords(const QUrl& file,const QString& format) const {
    if(!file.isLocalFile())return tr("请选择本机文件。");
    const auto bytes=format==QLatin1String("anki")?WordBook::exportAnki(words_):WordBook::exportCsv(words_);
    QSaveFile out(file.toLocalFile());
    if(!out.open(QIODevice::WriteOnly)||out.write(bytes)!=bytes.size()||!out.commit())return tr("导出失败：%1").arg(out.errorString());
    return {};
}
void WorkspaceState::setTextSize(double v) { if(!std::isfinite(v))return;v=textSizeValue(v);if(textSize_==v)return;textSize_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setTextColor(QString v) { v=textColorValue(v);if(textColor_==v)return;textColor_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setTextBold(bool v) { if(textBold_==v)return;textBold_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setTextItalic(bool v) { if(textItalic_==v)return;textItalic_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setAiTarget(QString v) { v=aiTargetValue(v);if(aiTarget_==v)return;aiTarget_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setLookupTense(QString v) { v=lookupTenseValue(v);if(lookupTense_==v)return;lookupTense_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setAiPromptLanguage(QString v) { v=aiPromptLanguageValue(v);if(aiPromptLanguage_==v)return;aiPromptLanguage_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setOcrBook(bool v) { if(ocrBook_==v)return;ocrBook_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setCheckMark(int v) { v=qBound(0,v,2);if(checkMark_==v)return;checkMark_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setInkWidth(double v) { if(!std::isfinite(v))return;v=inkWidthValue(v);if(inkWidth_==v)return;inkWidth_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setInputSwitching(bool v) { if(inputSwitching_==v)return;inputSwitching_=v;emit preferencesChanged();scheduleSave(); }
void WorkspaceState::setInputChoice(const QString& language,const QString& id) {
    if(language.isEmpty() || language.size()>8 || id.size()>256) return;
    if(id.isEmpty() ? !inputChoices_.contains(language) : inputChoices_.value(language).toString()==id) return;
    if(id.isEmpty()) inputChoices_.remove(language); else inputChoices_.insert(language,id);
    emit preferencesChanged();scheduleSave();
}
void WorkspaceState::silenceInputNotice(const QString& language) {
    if(language.isEmpty() || language.size()>8 || inputNoticesOff_.contains(language)) return;
    inputNoticesOff_.append(language);emit preferencesChanged();scheduleSave();
}

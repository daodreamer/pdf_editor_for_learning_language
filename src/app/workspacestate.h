#pragma once
#include "readingconfig.h"
#include <QObject>
#include <QVariantList>
#include <QStringList>
#include <QUrl>
#include <QThread>
#include <QTimer>
#include <QDateTime>
#include <functional>
#include <QtQml/qqmlregistration.h>

class WorkspaceState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariantList books READ books NOTIFY changed)
    Q_PROPERTY(QVariantList words READ words NOTIFY changed)
    Q_PROPERTY(QVariantList bookmarks READ bookmarks NOTIFY changed)
    Q_PROPERTY(QString document READ document WRITE setDocument NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    // Cards to review now within today's limits (learning steps, reviews, new words).
    Q_PROPERTY(int dueCount READ dueCount NOTIFY reviewChanged)
    // Today's progress: done, newDone, reviewsDone, learning, learningLater, reviews, newWords,
    // remaining, newLeft, reviewsLeft (docs/WORD_REVIEW.md).
    Q_PROPERTY(QVariantMap reviewToday READ reviewToday NOTIFY reviewChanged)
    Q_PROPERTY(int newPerDay READ newPerDay WRITE setNewPerDay NOTIFY preferencesChanged)
    Q_PROPERTY(int reviewsPerDay READ reviewsPerDay WRITE setReviewsPerDay NOTIFY preferencesChanged)
    Q_PROPERTY(int layout READ layout WRITE setLayout NOTIFY preferencesChanged)
    Q_PROPERTY(int toolbar READ toolbar WRITE setToolbar NOTIFY preferencesChanged)
    Q_PROPERTY(bool paper READ paper WRITE setPaper NOTIFY preferencesChanged)
    Q_PROPERTY(bool nightDim READ nightDim WRITE setNightDim NOTIFY preferencesChanged)
    Q_PROPERTY(bool english READ english WRITE setEnglish NOTIFY preferencesChanged)
    Q_PROPERTY(QString lookupLanguage READ lookupLanguage WRITE setLookupLanguage NOTIFY preferencesChanged)
    Q_PROPERTY(QString frenchVoice READ frenchVoice WRITE setFrenchVoice NOTIFY preferencesChanged)
    Q_PROPERTY(double textSize READ textSize WRITE setTextSize NOTIFY preferencesChanged)
    Q_PROPERTY(double inkWidth READ inkWidth WRITE setInkWidth NOTIFY preferencesChanged)
    // Typing-tool defaults for new answers and the tick-box mark (0 auto, 1 tick, 2 cross).
    Q_PROPERTY(QString textColor READ textColor WRITE setTextColor NOTIFY preferencesChanged)
    Q_PROPERTY(bool textBold READ textBold WRITE setTextBold NOTIFY preferencesChanged)
    Q_PROPERTY(bool textItalic READ textItalic WRITE setTextItalic NOTIFY preferencesChanged)
    Q_PROPERTY(int checkMark READ checkMark WRITE setCheckMark NOTIFY preferencesChanged)
    // Whole-book background OCR of scanned documents (OcrBookConfig::enabledByDefault).
    Q_PROPERTY(bool ocrBook READ ocrBook WRITE setOcrBook NOTIFY preferencesChanged)
    // Input source follows the document language; per-language source picks (language → system
    // source id, absent = automatic); languages whose missing-keyboard notice the user turned off.
    Q_PROPERTY(bool inputSwitching READ inputSwitching WRITE setInputSwitching NOTIFY preferencesChanged)
    Q_PROPERTY(QVariantMap inputChoices READ inputChoices NOTIFY preferencesChanged)
    Q_PROPERTY(QStringList inputNoticesOff READ inputNoticesOff NOTIFY preferencesChanged)
    // "Ask AI": last chat service ("claude" / "chatgpt") and the prompt language choice: "app"
    // (interface language, default), "system" or a language code (AiPrompt::languages()).
    Q_PROPERTY(QString aiTarget READ aiTarget WRITE setAiTarget NOTIFY preferencesChanged)
    // Conjugation tense (French name) last picked in the lookup card; empty = follow the selected form.
    Q_PROPERTY(QString lookupTense READ lookupTense WRITE setLookupTense NOTIFY preferencesChanged)
    Q_PROPERTY(QString aiPromptLanguage READ aiPromptLanguage WRITE setAiPromptLanguage NOTIFY preferencesChanged)
public:
    explicit WorkspaceState(QObject* parent=nullptr);
    ~WorkspaceState() override;
    QVariantList books() const { return books_; }
    QVariantList words() const { return words_; }
    QVariantList bookmarks() const;
    QString document() const { return document_; }
    QString error() const { return error_; }
    int dueCount() const;
    QVariantMap reviewToday() const;
    int newPerDay() const { return newPerDay_; }
    int reviewsPerDay() const { return reviewsPerDay_; }
    void setNewPerDay(int value);
    void setReviewsPerDay(int value);
    // Tests inject time (and its time zone); the default is the local system clock.
    void setClockForTesting(std::function<QDateTime()> clock);
    int layout() const { return layout_; }
    int toolbar() const { return toolbar_; }
    bool paper() const { return paper_; }
    bool nightDim() const { return nightDim_; }
    bool english() const { return english_; }
    QString lookupLanguage() const { return lookupLanguage_; }
    QString frenchVoice() const { return frenchVoice_; }
    double textSize() const { return textSize_; }
    double inkWidth() const { return inkWidth_; }
    QString textColor() const { return textColor_; }
    bool textBold() const { return textBold_; }
    bool textItalic() const { return textItalic_; }
    int checkMark() const { return checkMark_; }
    bool ocrBook() const { return ocrBook_; }
    void setOcrBook(bool value);
    bool inputSwitching() const { return inputSwitching_; }
    void setInputSwitching(bool value);
    QVariantMap inputChoices() const { return inputChoices_; }
    // Empty id goes back to automatic.
    Q_INVOKABLE void setInputChoice(const QString& language,const QString& id);
    QStringList inputNoticesOff() const { return inputNoticesOff_; }
    Q_INVOKABLE void silenceInputNotice(const QString& language);
    QString aiTarget() const { return aiTarget_; }
    void setAiTarget(QString value);
    QString lookupTense() const { return lookupTense_; }
    void setLookupTense(QString value);
    QString aiPromptLanguage() const { return aiPromptLanguage_; }
    void setAiPromptLanguage(QString value);
    void setTextColor(QString value);
    void setTextBold(bool value);
    void setTextItalic(bool value);
    void setCheckMark(int value);
    void setDocument(QString path);
    void setLayout(int value);
    void setToolbar(int value);
    void setPaper(bool value);
    void setNightDim(bool value);
    void setEnglish(bool value);
    void setLookupLanguage(QString value);
    void setFrenchVoice(QString value);
    void setTextSize(double value);
    void setInkWidth(double value);
    Q_INVOKABLE void remember(const QUrl& file, const QString& title, int pages, int page);
    Q_INVOKABLE void updateProgress(const QUrl& file,int pages,int page);
    Q_INVOKABLE void forget(const QUrl& file);
    Q_INVOKABLE bool bookmarked(int page) const;
    Q_INVOKABLE void toggleBookmark(int page);
    // Bookmarks of one document (its file URL), whatever `document` is: windows and tabs share one
    // WorkspaceState, so each reader asks for its own document.
    Q_INVOKABLE QVariantList bookmarksFor(const QString& url) const;
    Q_INVOKABLE void toggleBookmarkFor(const QString& url,int page);
    enum AddResult { Added = 0, Duplicate = 1, Full = 2, Invalid = 3 };
    Q_ENUM(AddResult)
    // word is the dictionary form (lemma), form the text as selected, lang the dictionary language
    // ("fr"/"en"; empty = current lookup language). Duplicates: same word and language, any case.
    Q_INVOKABLE int addWord(QString word, QString meaning, QString context, QString source, int page,
                            QString form = QString(), QString lang = QString());
    // Replaces the example sentence and source of an existing word (lookup of a duplicate).
    Q_INVOKABLE void updateWordContext(const QString& id, QString context, QString source, int page, QString form);
    Q_INVOKABLE QString findWord(const QString& word, const QString& lang) const;
    Q_INVOKABLE QVariantMap word(const QString& id) const;
    Q_INVOKABLE void editMeaning(const QString& id, QString meaning);
    Q_INVOKABLE void grade(const QString& id, int rating);
    Q_INVOKABLE void removeWord(const QString& id);
    // For ratings 1, 2, 3: {seconds until due, days (0 = learning step)} (button hints).
    Q_INVOKABLE QVariantList gradePreview(const QString& id) const;
    Q_INVOKABLE bool sourceAvailable(const QString& url) const;
    // Next card to study now, or empty (Review::nextCard order and today's limits).
    Q_INVOKABLE QString nextCard() const;
    // filter 0 all, 1 to review now, 2 new.
    Q_INVOKABLE QVariantList wordList(int filter) const;
    // Example sentence as StyledText with the word in bold `color`.
    Q_INVOKABLE QString contextHtml(const QVariantMap& word, const QString& color) const;
    // format "csv" or "anki". Returns an error message, empty on success.
    Q_INVOKABLE QString exportWords(const QUrl& file, const QString& format) const;
signals:
    void changed();
    void preferencesChanged();
    void reviewChanged();
private:
    QDateTime now() const;
    int indexOf(const QString& id) const;
    void wordsChanged();
    void scheduleReviewTimer();
    int todayNew() const;
    int todayReviews() const;
    void save();
    void scheduleSave();
    QVariantMap snapshot() const;
    QVariantList books_, words_;
    QVariantMap bookmarks_;
    QString document_, error_, path_;
    int layout_=0, toolbar_=0;
    bool paper_=false;
    bool nightDim_=true;
    bool english_=false;
    QString lookupLanguage_=QStringLiteral("fr");
    QString frenchVoice_=QStringLiteral("male");
    double textSize_, inkWidth_;
    QString textColor_=QStringLiteral("#1e468c");
    bool textBold_=false, textItalic_=false;
    int checkMark_=0;
    bool ocrBook_=OcrBookConfig::enabledByDefault;
    bool inputSwitching_=true;
    QVariantMap inputChoices_;
    QStringList inputNoticesOff_;
    QString aiTarget_=QStringLiteral("claude");
    QString aiPromptLanguage_=QStringLiteral("app");
    QString lookupTense_;
    QThread writerThread_;
    QObject* writer_=nullptr;
    QTimer timer_;
    QVariantMap accepted_;
    bool loadBlocked_=false;
    bool backupPending_=false; // v1 file migrated: copy it to library-v1.json.bak before the first write
    int newPerDay_, reviewsPerDay_;
    qint64 reviewDay_=0; int todayNew_=0, todayReviews_=0;
    std::function<QDateTime()> clock_;
    QTimer reviewTimer_;
};

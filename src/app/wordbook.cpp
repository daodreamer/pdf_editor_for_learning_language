#include "wordbook.h"
#include <QDateTime>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <algorithm>

namespace WordBook {
namespace {
// Private-use marker that carries the anchor through line joining (sentenceAround).
constexpr char16_t marker=0xE000;
bool space(QChar c) { return c.isSpace() || c==QChar(0x00A0) || c==QChar(0x202F); }
bool closing(QChar c) { return QStringView(u"»”’\"')]").contains(c); }
bool terminator(QChar c) { return QStringView(u".!?…").contains(c); }
bool starter(QChar c) { return c.isUpper() || c.isDigit() || QStringView(u"«“\"—–-¿¡(").contains(c); }
bool abbreviation(const QString& word) {
    static const QSet<QString> list{
        QStringLiteral("M"),QStringLiteral("MM"),QStringLiteral("Mme"),QStringLiteral("Mmes"),QStringLiteral("Mlle"),QStringLiteral("Mlles"),
        QStringLiteral("Dr"),QStringLiteral("Pr"),QStringLiteral("St"),QStringLiteral("Ste"),QStringLiteral("Mr"),QStringLiteral("Mrs"),QStringLiteral("Ms"),
        QStringLiteral("etc"),QStringLiteral("cf"),QStringLiteral("ex"),QStringLiteral("p"),QStringLiteral("pp"),QStringLiteral("vol"),
        QStringLiteral("chap"),QStringLiteral("av"),QStringLiteral("bd"),QStringLiteral("vs"),QStringLiteral("env"),QStringLiteral("n")};
    return list.contains(word) || (word.size()==1 && word[0].isUpper());
}
struct End { int sentenceEnd=-1,nextStart=-1; };
// A sentence end at terminator `i` inside [.., limit): where the sentence stops (after closing
// quotes) and where the next one starts. {-1,-1} when `i` does not end a sentence.
End sentenceEnd(const QString& s,int i,int limit) {
    if(!terminator(s[i])) return {};
    if(s[i]==u'.') {
        int b=i; while(b>0 && s[b-1].isLetter()) --b;
        if(b<i && abbreviation(s.mid(b,i-b))) return {};
        // "1." opening a paragraph is a list number, not a sentence.
        int d=i; while(d>0 && s[d-1].isDigit()) --d;
        if(d<i && (d==0 || s[d-1]==u'\n')) return {};
    }
    int j=i+1; while(j<limit && terminator(s[j])) ++j;
    int end=j,t=j; bool gap=false;
    while(t<limit && (space(s[t]) || closing(s[t]))) { if(closing(s[t])) end=t+1; else gap=true; ++t; }
    if(t>=limit) return {end,limit};
    // Exercise labels ("… fausses. b Observez …") also start a sentence.
    const bool label=s[t]>=u'a' && s[t]<=u'h' && t+2<limit && s[t+1]==u' ' && s[t+2].isUpper();
    if(!gap || !(starter(s[t]) || label)) return {};
    return {end,t};
}
QString fold(const QString& text) {
    QString out; out.reserve(text.size());
    for(const QChar c:text) {
        QChar base=c;
        if(c.decompositionTag()==QChar::Canonical) { const auto d=c.decomposition(); if(!d.isEmpty()) base=d[0]; }
        if(base==QChar(0x2019)) base=u'\'';
        const auto folded=QString(base).toCaseFolded();
        out+=folded.size()==1?folded[0]:base;
    }
    return out;
}
bool wordChar(QChar c) { return c.isLetterOrNumber(); }
// prefix: the match may continue with up to `extra` more letters (an inflected ending).
int findWord(const QString& haystack,const QString& needle,bool prefix,int* length,int extra=0) {
    if(needle.isEmpty()) return -1;
    for(int from=0;;) {
        const int at=haystack.indexOf(needle,from);
        if(at<0) return -1;
        const int after=at+needle.size();
        if((at==0 || !wordChar(haystack[at-1])) && (prefix || after>=haystack.size() || !wordChar(haystack[after]))) {
            int end=after; if(prefix) while(end<haystack.size() && wordChar(haystack[end])) ++end;
            if(end-after<=extra || !prefix) { *length=end-at; return at; }
        }
        from=at+1;
    }
}
QString escape(const QString& text) { return text.toHtmlEscaped().replace(u'\n',QStringLiteral("<br>")); }
QString csvField(const QString& text) { QString t=text; t.replace(u'"',QStringLiteral("\"\"")); return u'"'+t+u'"'; }
QString ankiField(const QString& html) { QString t=html; t.replace(u'\t',u' '); t.remove(u'\r'); t.replace(u'\n',QStringLiteral("<br>")); return t; }
QString date(qint64 secs) { return secs>0?QDateTime::fromSecsSinceEpoch(secs).toString(Qt::ISODate):QString(); }
QString bookName(const QString& source) {
    QString name=source; if(name.endsWith(QStringLiteral(".pdf"),Qt::CaseInsensitive)) name.chop(4);
    return name;
}
}

QString joinPdfLines(const QString& input) {
    QString text=input;
    text.replace(QStringLiteral("\r\n"),QStringLiteral("\n"));text.replace(u'\r',u'\n');
    // A soft hyphen (or PDFium's U+0002 for a generated one) at a line end splits one word.
    static const QRegularExpression softBreak(QStringLiteral("[\\x{00AD}\\x{0002}][ \\t]*\\n[ \\t]*"));
    text.remove(softBreak);text.remove(QChar(0x00AD));text.remove(QChar(0x0002));
    // A visible hyphen at a line end: keep it ("peut-être", "est-ce") and drop the break. The
    // optional U+E000 is sentenceAround's anchor marker.
    static const QRegularExpression hardBreak(QStringLiteral("(\\p{L})-[ \\t]*\\n[ \\t]*(?=\\x{E000}?\\p{L})"));
    text.replace(hardBreak,QStringLiteral("\\1-"));
    static const QRegularExpression item(QStringLiteral("^\\x{E000}?(?:[—–•·▪*-]|\\d{1,2}[.)](?:\\s|$)|[a-zA-Z][)](?:\\s|$))"));
    QString out;bool paragraph=false;
    for(const auto& raw:text.split(u'\n')) {
        const auto line=raw.simplified();
        if(line.isEmpty()){paragraph=!out.isEmpty();continue;}
        if(!out.isEmpty())out+=(paragraph||item.match(line).hasMatch())?u'\n':u' ';
        out+=line;paragraph=false;
    }
    return out;
}

// A title line ("Une grande chance") above a paragraph has no final punctuation, starts with a
// capital or digit, has few words and is much shorter than the line below it; lines inside a
// paragraph run the full column width. Such a line becomes its own paragraph.
bool heading(const QString& line,const QString& next) {
    const auto t=QString(line).remove(QChar(marker)).simplified(),n=QString(next).remove(QChar(marker)).simplified();
    if(t.isEmpty() || n.isEmpty()) return false;
    if(!(t[0].isUpper() || t[0].isDigit()) || !(n[0].isUpper() || n[0]==u'«' || n[0]==u'—')) return false;
    if(QStringView(u".!?…:;,-–—»)\"'\xAD\x02").contains(t.back())) return false;
    return t.count(u' ')<8 && t.size()*10<n.size()*6;
}
QString sentenceAround(const QString& text,int anchor,int limit) {
    QString marked=text; marked.insert(std::clamp(anchor,0,int(text.size())),QChar(marker));
    marked.replace(QStringLiteral("\r\n"),QStringLiteral("\n"));marked.replace(u'\r',u'\n');
    auto lines=marked.split(u'\n');
    for(int i=0;i+1<lines.size();++i) if(heading(lines[i],lines[i+1])) lines[i]+=u'\n';
    QString joined=joinPdfLines(lines.join(u'\n'));
    const int pos=int(joined.indexOf(QChar(marker)));
    if(pos<0) return joinPdfLines(text).left(limit);
    joined.remove(pos,1);
    const int paragraphStart=pos>0?int(joined.lastIndexOf(u'\n',pos-1))+1:0;
    int paragraphEnd=int(joined.indexOf(u'\n',pos)); if(paragraphEnd<0) paragraphEnd=int(joined.size());
    int start=paragraphStart,end=paragraphEnd;
    for(int i=paragraphStart;i<paragraphEnd;++i) {
        const auto e=sentenceEnd(joined,i,paragraphEnd);
        if(e.nextStart<0) continue;
        if(e.nextStart<=pos) { start=e.nextStart; i=std::max(i,e.sentenceEnd-1); continue; }
        end=e.sentenceEnd; break;
    }
    QString sentence=joined.mid(start,end-start);
    int at=pos-start;
    while(!sentence.isEmpty() && space(sentence.front())) { sentence.remove(0,1); --at; }
    while(!sentence.isEmpty() && space(sentence.back())) sentence.chop(1);
    if(sentence.size()<=limit) return sentence;
    at=std::clamp(at,0,int(sentence.size()));
    int from=std::max(0,at-limit/2),to=std::min(int(sentence.size()),from+limit);
    from=std::max(0,to-limit);
    if(from>0) { const int s=int(sentence.indexOf(u' ',from)); if(s>=0 && s<at) from=s+1; }
    if(to<sentence.size()) { const int s=int(sentence.lastIndexOf(u' ',to)); if(s>at) to=s; }
    return (from>0?QStringLiteral("…"):QString())+sentence.mid(from,to-from)+(to<sentence.size()?QStringLiteral("…"):QString());
}

QPair<int,int> highlightRange(const QString& context,const QString& form,const QString& lemma) {
    const auto haystack=fold(context);
    int length=0;
    for(const auto& candidate:{form.trimmed(),lemma.trimmed()}) {
        const int at=findWord(haystack,fold(candidate),false,&length);
        if(at>=0) return {at,length};
    }
    // Inflected forms: a verb stem takes up to 5 more letters ("parl" → "parlerons"), any other
    // word up to 2 ("grand" → "grandes"), so "chat" does not match "château".
    QString stem=fold(lemma.trimmed());int extra=2;
    for(const auto& ending:{QStringLiteral("er"),QStringLiteral("ir"),QStringLiteral("re")})
        if(stem.endsWith(ending) && stem.size()-ending.size()>=3) { stem.chop(ending.size()); extra=5; break; }
    if(stem.size()>=3) { const int at=findWord(haystack,stem,true,&length,extra); if(at>=0) return {at,length}; }
    return {-1,0};
}
QString highlighted(const QString& context,const QString& form,const QString& lemma,const QString& open,const QString& close) {
    const auto [at,length]=highlightRange(context,form,lemma);
    if(at<0) return escape(context);
    return escape(context.left(at))+open+escape(context.mid(at,length))+close+escape(context.mid(at+length));
}
QString takeLegacyForm(QString& meaning) {
    static const QRegularExpression suffix(QStringLiteral("\\n?（原文：([^）\\n]{1,200})）\\s*$"));
    const auto match=suffix.match(meaning);
    if(!match.hasMatch()) return {};
    meaning.truncate(match.capturedStart());
    return match.captured(1).trimmed();
}
QByteArray exportCsv(const QVariantList& words) {
    QStringList lines{QStringLiteral("word,form,meaning,example,language,source,page,added,due")};
    for(const auto& value:words) {
        const auto w=value.toMap();
        lines.append(QStringList{csvField(w.value("word").toString()),csvField(w.value("form").toString()),csvField(w.value("meaning").toString()),
            csvField(w.value("context").toString()),csvField(w.value("lang").toString()),csvField(w.value("source").toString()),
            QString::number(w.value("page").toInt()),csvField(date(w.value("added").toLongLong())),csvField(date(w.value("due").toLongLong()))}.join(u','));
    }
    return QByteArray("\xEF\xBB\xBF")+lines.join(QStringLiteral("\r\n")).toUtf8()+"\r\n";
}
QByteArray exportAnki(const QVariantList& words) {
    QStringList lines{QStringLiteral("#separator:tab"),QStringLiteral("#html:true"),
        QStringLiteral("#columns:Word\tMeaning\tExample\tSource\tTags"),QStringLiteral("#tags column:5")};
    for(const auto& value:words) {
        const auto w=value.toMap();
        const auto source=w.value("source").toString();
        QString where=escape(bookName(source)); if(w.value("page").toInt()>0) where+=QStringLiteral(" · p.")+QString::number(w.value("page").toInt());
        QString tag=bookName(source).simplified(); tag.replace(u' ',u'_');
        lines.append(QStringList{ankiField(escape(w.value("word").toString())),ankiField(escape(w.value("meaning").toString())),
            ankiField(highlighted(w.value("context").toString(),w.value("form").toString(),w.value("word").toString(),QStringLiteral("<b>"),QStringLiteral("</b>"))),
            ankiField(where),QStringLiteral("LinguaPDF")+(tag.isEmpty()?QString():u' '+tag)}.join(u'\t'));
    }
    return lines.join(u'\n').toUtf8()+"\n";
}

}

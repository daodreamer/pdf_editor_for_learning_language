#include "reviewscheduler.h"
#include "readingconfig.h"
#include <QTimeZone>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace Review {
namespace {
// FSRS-6 default weights w0…w20 (py-fsrs scheduler.py, open-spaced-repetition).
constexpr std::array<double,21> w{0.212,1.2931,2.3065,8.2956,6.4133,0.8334,3.0194,0.001,1.8722,0.1666,0.796,
    1.4835,0.0614,0.2629,1.6483,0.6014,1.8729,0.5425,0.0912,0.0658,0.1542};
constexpr double minStability=0.001;
double decay() { return -w[20]; }
double factor() { return std::pow(0.9,1.0/decay())-1.0; }
double clampDifficulty(double d) { return std::clamp(d,1.0,10.0); }
double rawInitialDifficulty(int rating) { return w[4]-std::exp(w[5]*(rating-1))+1.0; }
double nextDifficulty(double d,int rating) {
    const double delta=-w[6]*(rating-3);
    const double damped=d+(10.0-d)*delta/9.0;
    return clampDifficulty(w[7]*rawInitialDifficulty(4)+(1.0-w[7])*damped);
}
double recallStability(double d,double s,double r,int rating) {
    const double hard=rating==Hard?w[15]:1.0;
    return std::max(minStability,s*(1.0+std::exp(w[8])*(11.0-d)*std::pow(s,-w[9])*(std::exp((1.0-r)*w[10])-1.0)*hard));
}
double forgetStability(double d,double s,double r) {
    const double longTerm=w[11]*std::pow(d,-w[12])*(std::pow(s+1.0,w[13])-1.0)*std::exp((1.0-r)*w[14]);
    return std::max(minStability,std::min(longTerm,s/std::exp(w[17]*w[18])));
}
double shortTermStability(double s,int rating) {
    double increase=std::exp(w[17]*(rating-3+w[18]))*std::pow(s,-w[19]);
    if(rating>=Hard) increase=std::max(increase,1.0);
    return std::max(minStability,s*increase);
}
template<size_t N> int stepCount(const int (&)[N]) { return int(N); }
int stepDelay(bool relearning,int step,int rating) {
    const int* steps=relearning?ReviewConfig::relearningSteps:ReviewConfig::learningSteps;
    const int count=relearning?stepCount(ReviewConfig::relearningSteps):stepCount(ReviewConfig::learningSteps);
    step=std::clamp(step,0,count-1);
    if(rating==Again) return steps[0];
    // Hard repeats the step; on the first step it waits between the first two (or 1.5×).
    if(step==0) return count>=2?(steps[0]+steps[1])/2:steps[0]*3/2;
    return steps[step];
}
double uniform(quint64 seed) {
    // splitmix64 → [0, 1)
    quint64 z=seed+0x9E3779B97F4A7C15ULL;
    z=(z^(z>>30))*0xBF58476D1CE4E5B9ULL; z=(z^(z>>27))*0x94D049BB133111EBULL; z^=z>>31;
    return double(z>>11)*(1.0/9007199254740992.0);
}
qint64 number(const QVariant& v,qint64 fallback=0) { bool ok=false; const auto n=v.toLongLong(&ok); return ok?n:fallback; }
double real(const QVariant& v) { bool ok=false; const double d=v.toDouble(&ok); return ok && std::isfinite(d)?d:0.0; }
}

double initialStability(int rating) { return std::max(w[size_t(std::clamp(rating,1,4)-1)],minStability); }
double initialDifficulty(int rating) { return clampDifficulty(rawInitialDifficulty(rating)); }
double retrievability(double elapsedDays,double stability) {
    return std::pow(1.0+factor()*std::max(0.0,elapsedDays)/std::max(stability,minStability),decay());
}
int nextInterval(double stability) {
    const double days=std::max(stability,minStability)/factor()*(std::pow(ReviewConfig::desiredRetention,1.0/decay())-1.0);
    return std::clamp(int(std::lround(days)),1,ReviewConfig::maxIntervalDays);
}
qint64 dayNumber(const QDateTime& time) { return time.addSecs(-qint64(ReviewConfig::dayStartHour)*3600).date().toJulianDay(); }
qint64 dayStart(qint64 day,const QDateTime& reference) {
    return QDateTime(QDate::fromJulianDay(day),QTime(ReviewConfig::dayStartHour,0),reference.timeZone()).toSecsSinceEpoch();
}
int fuzzInterval(int days,double draw) {
    if(days<3) return days; // py-fsrs: no fuzz below 2.5 days
    struct Range { double start,end,factor; };
    constexpr Range ranges[]{{2.5,7.0,0.15},{7.0,20.0,0.1},{20.0,std::numeric_limits<double>::infinity(),0.05}};
    double delta=1.0;
    for(const auto& r:ranges) delta+=r.factor*std::max(std::min(double(days),r.end)-r.start,0.0);
    int low=int(std::lround(days-delta)),high=int(std::lround(days+delta));
    low=std::max(2,low); high=std::min(high,ReviewConfig::maxIntervalDays); low=std::min(low,high);
    return std::min(int(std::lround(draw*(high-low+1)+low-0.5)),high);
}
Card grade(Card card,int rating,const QDateTime& now,quint64 seed) {
    if(rating<Again || rating>Good) return card;
    const qint64 nowSecs=now.toSecsSinceEpoch();
    const qint64 today=dayNumber(now);
    const bool wasReview=card.state==State::Review;
    if(card.state==State::New) {
        card.stability=initialStability(rating); card.difficulty=initialDifficulty(rating);
        card.state=State::Learning; card.step=0;
    } else {
        const qint64 elapsed=card.lastReview>0?today-dayNumber(QDateTime::fromSecsSinceEpoch(card.lastReview,now.timeZone())):0;
        if(card.stability<=0) card.stability=initialStability(rating);
        if(card.difficulty<=0) card.difficulty=initialDifficulty(rating);
        if(elapsed<1) {
            card.stability=shortTermStability(card.stability,rating);
            if(!wasReview) card.difficulty=nextDifficulty(card.difficulty,rating);
        } else {
            const double r=retrievability(double(elapsed),card.stability);
            card.stability=rating==Again?forgetStability(card.difficulty,card.stability,r):recallStability(card.difficulty,card.stability,r,rating);
            card.difficulty=nextDifficulty(card.difficulty,rating);
        }
    }
    const auto graduate=[&] {
        card.state=State::Review; card.step=0;
        card.interval=fuzzInterval(nextInterval(card.stability),uniform(seed));
        card.due=dayStart(today+card.interval,now);
    };
    if(wasReview) {
        if(rating==Again) { ++card.lapses; card.state=State::Relearning; card.step=0; card.interval=0; card.due=nowSecs+stepDelay(true,0,rating); }
        else graduate();
    } else {
        const bool relearning=card.state==State::Relearning;
        const int count=relearning?stepCount(ReviewConfig::relearningSteps):stepCount(ReviewConfig::learningSteps);
        if(rating==Good && card.step+1>=count) graduate();
        else {
            if(rating==Again) card.step=0; else if(rating==Good) ++card.step;
            card.interval=0;
            card.due=nowSecs+(rating==Good?(relearning?ReviewConfig::relearningSteps:ReviewConfig::learningSteps)[card.step]:stepDelay(relearning,card.step,rating));
        }
    }
    ++card.reps; card.lastReview=nowSecs; card.lastGrade=rating;
    return card;
}
Card fromMap(const QVariantMap& word) {
    Card card;
    const int state=int(number(word.value("state")));
    if(state<0 || state>3) return card;
    card.state=State(state);
    card.step=std::clamp(int(number(word.value("step"))),0,8);
    card.stability=std::clamp(real(word.value("stability")),0.0,36500.0);
    card.difficulty=real(word.value("difficulty"))>0?clampDifficulty(real(word.value("difficulty"))):0.0;
    card.due=std::max<qint64>(0,number(word.value("due")));
    card.lastReview=std::max<qint64>(0,number(word.value("lastReview")));
    card.interval=std::clamp(int(number(word.value("interval"))),0,ReviewConfig::maxIntervalDays);
    card.reps=std::max(0,int(number(word.value("reps"))));
    card.lapses=std::max(0,int(number(word.value("lapses"))));
    card.lastGrade=std::clamp(int(number(word.value("grade"))),0,3);
    if(card.state!=State::New && (card.stability<=0 || card.difficulty<=0)) {
        // Damaged scheduling fields: keep the due date, rebuild memory state from the last grade.
        card.stability=std::max(card.interval>0?double(card.interval):initialStability(std::max(1,card.lastGrade)),minStability);
        card.difficulty=initialDifficulty(std::max(1,card.lastGrade));
    }
    return card;
}
void toMap(const Card& card,QVariantMap& word) {
    word["state"]=int(card.state); word["step"]=card.step;
    word["stability"]=std::round(card.stability*10000)/10000; word["difficulty"]=std::round(card.difficulty*10000)/10000;
    word["due"]=card.due; word["lastReview"]=card.lastReview; word["interval"]=card.interval;
    word["reps"]=card.reps; word["lapses"]=card.lapses; word["grade"]=card.lastGrade;
}
Card fromLegacy(const QVariantMap& word) {
    Card card;
    card.lastGrade=std::clamp(int(number(word.value("grade"))),0,3);
    card.due=std::max<qint64>(0,number(word.value("due")));
    card.interval=std::clamp(int(number(word.value("interval"))),0,ReviewConfig::maxIntervalDays);
    if(card.lastGrade==0 && card.due==0) return card; // never reviewed
    const int rating=std::max(1,card.lastGrade);
    card.difficulty=initialDifficulty(rating);
    card.reps=1;
    if(card.interval>=1) {
        // v1 scheduled `interval` days after the last review; at 90 % retention FSRS's stability
        // equals the interval, so the next review lands where v1 would have put it.
        card.state=State::Review;
        card.stability=double(card.interval);
        card.lastReview=std::max<qint64>(0,card.due-qint64(card.interval)*86400);
    } else {
        // v1 "forgot" (10 minutes): relearning from the first step.
        card.state=State::Relearning; card.step=0;
        card.stability=initialStability(Again);
        card.lastReview=std::max<qint64>(0,card.due-600);
    }
    return card;
}
quint64 seed(const QString& id,int reps) {
    quint64 h=1469598103934665603ULL;
    for(const QChar c:id) { h^=c.unicode(); h*=1099511628211ULL; }
    return h^(quint64(reps)*0x9E3779B97F4A7C15ULL);
}
namespace {
struct Pick { int index=-1; qint64 key=0; };
void consider(Pick& pick,int index,qint64 key) { if(pick.index<0 || key<pick.key) { pick.index=index; pick.key=key; } }
}
Queue queue(const QVariantList& words,const QDateTime& now,int reviewsLeft,int newLeft) {
    Queue q;
    const qint64 nowSecs=now.toSecsSinceEpoch(),tomorrow=dayStart(dayNumber(now)+1,now);
    for(const auto& value:words) {
        const auto word=value.toMap();
        const int state=word.value("state").toInt();
        const qint64 due=word.value("due").toLongLong();
        if(state==int(State::New)) ++q.newCards;
        else if(state==int(State::Review)) { if(due<tomorrow) ++q.reviewsDue; }
        else if(due<=nowSecs) ++q.learningDue;
        else if(due<tomorrow) { ++q.learningLater; if(!q.nextLearning || due<q.nextLearning) q.nextLearning=due; }
        else if(!q.nextLearning || due<q.nextLearning) q.nextLearning=due;
    }
    q.reviewsShown=std::min(q.reviewsDue,std::max(0,reviewsLeft));
    q.newShown=std::min(q.newCards,std::max(0,newLeft));
    return q;
}
int nextCard(const QVariantList& words,const QDateTime& now,int reviewsLeft,int newLeft) {
    const qint64 nowSecs=now.toSecsSinceEpoch(),tomorrow=dayStart(dayNumber(now)+1,now);
    Pick learning,review,fresh,ahead;
    for(int i=0;i<words.size();++i) {
        const auto word=words[i].toMap();
        const int state=word.value("state").toInt();
        const qint64 due=word.value("due").toLongLong();
        if(state==int(State::New)) consider(fresh,i,word.value("added").toLongLong());
        else if(state==int(State::Review)) { if(due<tomorrow) consider(review,i,due); }
        else if(due<=nowSecs) consider(learning,i,due);
        else if(due<=nowSecs+ReviewConfig::learnAheadSeconds) consider(ahead,i,due);
    }
    if(learning.index>=0) return learning.index;
    if(review.index>=0 && reviewsLeft>0) return review.index;
    if(fresh.index>=0 && newLeft>0) return fresh.index;
    return ahead.index;
}

}

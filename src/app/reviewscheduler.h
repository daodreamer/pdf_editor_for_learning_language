#pragma once
// Word-book scheduling: a reduced FSRS-6 (default weights, no optimizer) with day-based due
// dates, Anki-style learning steps and deterministic interval fuzz. Pure functions over an
// explicit "now" so tests can inject time and time zone. Format and rules: docs/WORD_REVIEW.md.
#include <QDateTime>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace Review {

enum class State { New = 0, Learning = 1, Review = 2, Relearning = 3 };
// The three buttons: 1 forgot, 2 unsure, 3 remembered (FSRS Again / Hard / Good).
enum Rating { Again = 1, Hard = 2, Good = 3 };

struct Card {
    State state = State::New;
    int step = 0;              // index into the learning or relearning steps
    double stability = 0;      // days until recall probability falls to 90 %
    double difficulty = 0;     // 1 (easy) … 10 (hard)
    qint64 due = 0;            // epoch seconds; 0 = new, not scheduled
    qint64 lastReview = 0;     // epoch seconds; 0 = never reviewed
    int interval = 0;          // last scheduled review interval in days (0 while learning)
    int reps = 0, lapses = 0;
    int lastGrade = 0;         // 0 never graded, else 1–3
};

// FSRS-6 pieces, exposed for tests.
double initialStability(int rating);
double initialDifficulty(int rating);
double retrievability(double elapsedDays, double stability);
int nextInterval(double stability); // days at the desired retention, before fuzz, 1…max

// Review-day number: the local calendar day of (time − dayStartHour), as a Julian day.
qint64 dayNumber(const QDateTime& time);
// Epoch seconds when review day `day` begins in the time zone of `reference`.
qint64 dayStart(qint64 day, const QDateTime& reference);

// Applies a rating at `now`. `seed` makes the interval fuzz deterministic per word and review.
Card grade(Card card, int rating, const QDateTime& now, quint64 seed);
// Interval fuzz as in py-fsrs, with a deterministic draw in [0, 1).
int fuzzInterval(int days, double draw);

// Map ↔ card for the stored word fields (state, step, stability, difficulty, due, lastReview,
// interval, reps, lapses, grade). Missing or invalid fields fall back to a new card.
Card fromMap(const QVariantMap& word);
void toMap(const Card& card, QVariantMap& word);
// A library-v1 word ({grade, due, interval} only) as a v2 card keeping its due date.
Card fromLegacy(const QVariantMap& word);

// Stable per-word seed (FNV-1a of the id mixed with the review count).
quint64 seed(const QString& id, int reps);

struct Queue {
    int learningDue = 0;      // learning/relearning cards due now
    int learningLater = 0;    // learning/relearning cards due later today
    int reviewsDue = 0;       // review cards due today, before the daily limit
    int newCards = 0;         // new cards, before the daily limit
    int reviewsShown = 0, newShown = 0; // after the limits
    qint64 nextLearning = 0;  // earliest future learning due (epoch s), 0 = none
    int remaining() const { return learningDue + learningLater + reviewsShown + newShown; }
};
// Counts for today; `reviewsLeft`/`newLeft` are what the daily limits still allow.
Queue queue(const QVariantList& words, const QDateTime& now, int reviewsLeft, int newLeft);
// Index of the next card to show, or −1. Order: learning due now (earliest first), reviews due
// (most overdue first), new words (oldest first, within the limit), then learning cards due within
// learnAheadSeconds when nothing else is left.
int nextCard(const QVariantList& words, const QDateTime& now, int reviewsLeft, int newLeft);

}

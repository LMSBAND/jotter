// The thesaurus and the definitions (WordNet) and the rhyming dictionary (CMU's
// pronouncing dictionary), built into the program from data/words/: see packaging/words.py.
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>

namespace Words {

struct Sense {
    QString pos;            // "noun", "verb", "adj", "adv"
    QStringList same;       // the word's synonyms in this sense
    QStringList related;    // similar, related and broader words
};

struct Meaning {
    QString pos;
    QString definition;     // "enjoying or showing or marked by joy or pleasure"
    QStringList examples;   // "a happy smile"
};

struct Rhymes {
    QVector<QPair<int, QStringList>> perfect;   // by syllables: (1, {"dove", "glove"}), (2, {"above"})...
    QStringList slant;                           // the same vowels and much the same ending: "stuff", "does"
};

QVector<Sense> senses(const QString &word);
QVector<Meaning> meanings(const QString &word);     // commonest first
// keep: whether a word is offered (Jotter's dictionary knows it); none keeps all
Rhymes rhymes(const QString &word, const std::function<bool(const QString &)> &keep = {});
int syllables(const QString &word);     // 0: not in the dictionary
QString matchCase(const QString &word, const QString &like);     // "Glad" for "glad" like "Happy"
void warm();        // read both in on another thread now, so the first look is quick

}  // namespace Words

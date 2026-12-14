#!/usr/bin/env python3
"""Make Jotter's thesaurus, definitions and rhyming dictionary (data/words/) from their sources.

  packaging/words.py THESAURUS.dat CMUDICT.dict WORDNET-DICT-FOLDER

THESAURUS.dat is LibreOffice's th_en_US_v2.dat (WordNet), from
https://github.com/LibreOffice/dictionaries/tree/master/en; CMUDICT.dict is
cmudict.dict from https://github.com/cmusphinx/cmudict; WORDNET-DICT-FOLDER is
the dict folder of https://wordnetcode.princeton.edu/wn3.1.dict.tar.gz.

thesaurus.txt: one sense a line, "pos|word|synonym|...|~related|~related",
each word's senses together, commonest first, under the word they are for (the
first). The related ones are WordNet's similar, related and broader terms.
Antonyms are left out.

rhymes.txt: "word PHONES", lower case, a word's other sayings as more lines.

glosses.txt: WordNet's meanings, one a line, "pos|definition; \"example\"";
defined.txt: "word|n n n", the lines of glosses.txt (from 0) that are the
word's meanings, commonest first.
"""
import re, sys, os

out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data", "words")
os.makedirs(out, exist_ok=True)

senses, seen = [], set()
with open(sys.argv[1], encoding="utf-8") as f:
    f.readline()                                    # the encoding
    while True:
        head = f.readline()
        if not head:
            break
        word, n = head.rstrip("\n").rsplit("|", 1)
        for _ in range(int(n)):
            parts = f.readline().rstrip("\n").split("|")
            pos = parts[0].strip("()")
            same, related = [word], []
            for p in parts[1:]:
                m = re.match(r"(.*) \((\w+) term\)$", p)
                if p.endswith("(antonym)"):
                    continue
                if m:
                    if m.group(1) not in related:
                        related.append(m.group(1))
                elif p not in same:
                    same.append(p)
            key = (word, pos, frozenset(same), tuple(related))     # each word keeps its own senses
            if key in seen:
                continue
            seen.add(key)
            senses.append("|".join([pos] + same + ["~" + r for r in related]))
with open(os.path.join(out, "thesaurus.txt"), "w", encoding="utf-8") as f:
    f.write("\n".join(senses) + "\n")

with open(sys.argv[2], encoding="utf-8") as f, open(os.path.join(out, "rhymes.txt"), "w", encoding="utf-8") as o:
    for line in f:
        line = line.split("#")[0].strip()
        if not line:
            continue
        word, phones = line.split(" ", 1)
        o.write(re.sub(r"\(\d+\)$", "", word).lower() + " " + phones + "\n")

glosses, number, defined = [], {}, []
for pos in ("noun", "verb", "adj", "adv"):
    data = open(os.path.join(sys.argv[3], "data." + pos), "rb").read()
    for line in open(os.path.join(sys.argv[3], "index." + pos), encoding="utf-8"):
        if line.startswith(" "):                    # the licence
            continue
        f = line.split()
        lemma, pointers = f[0].replace("_", " "), int(f[3])
        ids = []
        for offset in f[6 + pointers:]:
            if (pos, offset) not in number:
                start = int(offset)
                record = data[start:data.index(b"\n", start)].decode("utf-8")
                number[(pos, offset)] = len(glosses)
                glosses.append(pos + "|" + record.split("| ", 1)[1].strip())
            ids.append(str(number[(pos, offset)]))
        defined.append((lemma, ids))
merged = {}
for lemma, ids in defined:
    merged.setdefault(lemma, []).extend(ids)
with open(os.path.join(out, "glosses.txt"), "w", encoding="utf-8") as f:
    f.write("\n".join(glosses) + "\n")
with open(os.path.join(out, "defined.txt"), "w", encoding="utf-8") as f:
    f.write("\n".join(w + "|" + " ".join(ids) for w, ids in sorted(merged.items())) + "\n")

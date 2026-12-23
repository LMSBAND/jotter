# Welcome to Jotter

This page opens by itself the first time a new version of Jotter starts. It is a tour and a test sheet at once: five parts (**coding and data**, **text editing**, **script writing**, **pictures**, and **how saves work**), each with things to try and a box to tick when they work. It comes back any time from **Help > Welcome Tour**.

It is an ordinary Markdown file and a copy of your own, so type in it, run it, break it. Nothing here touches your other documents.

- [ ] Tick this box to see that the boxes are real

## What is new

- [ ] **Photos**: **Insert > Photo** puts in one photo or several, each the right way up and at a size a document has use for
- [ ] **Draw and write on a picture**: double-click any picture for a pen, an eraser and boxes of text. The photo itself stays as it was, and what is on it can be changed or taken off later
- [ ] **A second Claude, on the side**: the Claude window (View > Claude) has a second tab, **On the Side**. Ask it other things while the first one works: it reads the files and the document, changes nothing, and neither waits for the other
- [ ] **Thesaurus, definitions and rhymes**: right-click a word (or select one and right-click) for Definitions, Synonyms and Rhymes; **View > Thesaurus & Rhymes** (Shift+F7) keeps them down the right side, following the word at the cursor
- [ ] **A PDF from the command line**: `jotter --pdf notes.md notes.pdf` makes the same PDF that File > Export as PDF does, with no window
- [ ] **View > Colours**: the LMS colours around the page, or Black and White, Autumn, Halloween, Winter Solstice, Summer Solstice
- [ ] **The shakebot**: Jotter wears the LMS shakebot now, as the other LMS programs do

The rest of the page tries everything else.

---

# Part 1: Coding and data

## A cell, and running it

Type ```` ```python ```` and press Enter to start a cell (or **Ctrl+Alt+C**). Put the cursor in one and press **Ctrl+Enter**, or click its triangle.

```python
import math

radius = 5
print(f"A circle of radius {radius} has an area of {math.pi * radius**2:.2f}")
```

- [ ] Run it

Python cells share one session per document, top to bottom, like a notebook, so `radius` is still there below. The value of a cell's last line is shown without a `print`.

```python
round(2 * math.pi * radius, 3)
```

- [ ] Run it
- [ ] **Shift+Enter** runs a cell and moves on to the next one
- [ ] **Ctrl+Shift+Enter** runs every cell on the page, top to bottom
- [ ] **Restart Python** (Cell menu) forgets every name; run the cell above again and it says `radius` is not defined, until the first cell runs again

## When a cell fails

An error is shown under the cell in red, as the language said it.

```python
numbers = [1, 2, 3]
numbers[10]
```

- [ ] Run it: an `IndexError`, in red
- [ ] Fix it to `numbers[2]` and run it again: the error goes, the answer takes its place

A file and line in an error (`plot.py:12:`) is a link: **Ctrl+click** opens the file in Jotter at that line.

## Plots

A plot is a cell too. **Ctrl+Alt+P** drops in one to start from.

```python
import matplotlib.pyplot as plt

xs = [x / 10 for x in range(-60, 61)]
plt.plot(xs, [math.sin(x) / (x or 1) for x in xs])
plt.title("sin(x) / x")
```

- [ ] Run it, then drag the picture's corner to resize it
- [ ] Right-click the picture: Picture Size, Copy Picture, Save Picture As

```python
import numpy as np

t = np.linspace(0, 2 * np.pi, 400)
fig, ax = plt.subplots(figsize=(4, 4))
ax.plot(np.sin(3 * t), np.sin(4 * t), lw=2)
ax.set_aspect("equal")
ax.set_title("Lissajous, 3:4")
```

- [ ] Run it: numpy and matplotlib are there even on a computer that has no Python of its own

## Moving cells about

- [ ] Put the cursor in a cell and press **Alt+Up**, then **Alt+Down** to put it back
- [ ] Drag a cell by its language tag (the word `python` at its top right) somewhere else, then Ctrl+Z
- [ ] **Ctrl+Shift+D** duplicates a cell, output and all
- [ ] Click a cell's **x** to delete it and what it printed; Ctrl+Z brings both back
- [ ] **Alt+Enter** inside a cell starts a paragraph of text below it

## Output stays put

What a cell printed changes when it runs again, not by typing. Run this cell, then put the cursor at the end of the line *below its output* and hold **Backspace**.

```python
print("this is output")
print("hold Backspace below me")
```

Delete this line with Backspace held down

- [ ] Backspace stopped at the output instead of eating it
- [ ] Typing inside the output does nothing either
- [ ] Right-click the cell: **Clear Output**; and Cell > **Clear All Outputs** clears every one

## Reverse Log

A long log says how it went at the bottom. Right-click this cell's output and choose **Reverse Log**: the last line comes first. Ask again to put it back.

```bash
for step in fetch unpack configure compile link test package; do echo "$step... ok"; done
echo "BUILD FAILED: package step could not find dist/"
```

- [ ] The failure is on top after Reverse Log

## Stop means stop

This one counts for a minute. Run it, and after a few numbers press **Ctrl+.** (Ctrl and the full stop).

```python
import time

for n in range(60):
    print(n, flush=True)
    time.sleep(1)
```

- [ ] The counting stopped, and the cell says so

A cell that starts other programs in the background is stopped with all of them. This needs bash, which on Windows comes with [Git for Windows](https://gitforwindows.org).

```bash
sleep 300 & sleep 301 & sleep 302
```

Run it, stop it with Ctrl+., then run this one. It should say **none left**.

```bash
if ps -W >/dev/null 2>&1; then n=$(ps -W | grep -c "[s]leep"); else n=$(pgrep -fc "sleep 30[012]"); fi
[ "$n" = 0 ] && echo "none left" || echo "$n still running"
```

- [ ] None left

## Other languages

Click the language tag on a cell to change it. Jotter runs whatever the computer already has: bash, JavaScript, C, C++, Rust, Go, Ruby, Lua, R, PowerShell, cmd, Graphviz and more. Where one is missing, that kind of cell says so and everything else carries on.

```bash
for n in 3 2 1; do echo "$n..."; done
echo "Liftoff, from $(uname -s)"
```

- [ ] bash

```javascript
const words = ["jotter", "runs", "javascript", "too"];
console.log(words.map(w => w[0].toUpperCase() + w.slice(1)).join(" "));
```

- [ ] JavaScript (needs node)

```c
#include <stdio.h>

int main(void)
{
    for (int i = 1; i <= 5; i++)
        printf("%d squared is %d\n", i, i * i);
    return 0;
}
```

- [ ] C (needs gcc or clang): compiled and run in one go

```dot
digraph G {
    rankdir=LR;
    idea -> draft -> run -> report;
    run -> draft [label="fix"];
}
```

- [ ] Graphviz (needs dot): the graph comes out as a picture

On Windows, bash wants forward slashes: `cd C:/Users` rather than `cd C:\Users`. A cell that gets that wrong is told so under its error. In a bash cell, `python` is a real Python (Jotter's own, if the computer has none).

```bash
python -c "import sys; print('Python', sys.version.split()[0])"
```

- [ ] It printed a Python version, not an offer from the Microsoft Store

## R

R cells share one R session per document the way Python cells share a Python one. The downloads carry an R, used where the computer has none.

```r
heights <- c(152, 168, 175, 181, 190, 163)
summary(heights)
```

```r
hist(heights, col = "tomato", main = "Heights", xlab = "cm")
```

- [ ] Both ran; the histogram is under the second cell
- [ ] `install.packages("...")` puts a package in Jotter's own folder

## SQL

A `sql` cell runs in the Python session, on SQLite. The rows come back under the cell, and as `_` in the next Python cell.

```sql
CREATE TABLE IF NOT EXISTS shows (city TEXT, crowd INTEGER);
DELETE FROM shows;
INSERT INTO shows VALUES ('Tulsa', 120), ('Austin', 340), ('Denver', 210), ('Omaha', 85);
SELECT city, crowd FROM shows ORDER BY crowd DESC;
```

```python
print(sum(_["crowd"]), "people over", len(_), "shows")
```

- [ ] The query printed a table, and Python added it up

A `:name` in a query is the Python variable of that name:

```python
smallest = 100
```

```sql
SELECT city FROM shows WHERE crowd > :smallest;
```

- [ ] Omaha is not in it

Tables live in a scratch database for as long as the session, unless a line `.open shows.db` in a cell names a file to keep them in. **Insert > Database** makes one without writing SQL: a file, a table, its columns.

- [ ] Try Insert > Database

## Libraries and pip

The list down the right side (**View > Libraries**) shows what the Python behind the cells can `import`, with versions. Type in its box to find one. Libraries with something newer are marked; right-click to update one, or all.

`pip install` works in a cell, on Linux and the Mac: the library goes into a folder of Jotter's own and can be imported straight away.

```python
%pip install --quiet cowsay
import cowsay
cowsay.cow("moo from a cell")
```

- [ ] It installed and ran (Linux and Mac)

## Live values in the text

A result can sit in a sentence and keep up with the analysis. Run this cell:

```python
birds = [12, 7, 31, 4, 19]
total = sum(birds)
```

On the empty line below, type exactly `` We counted `=total` birds. `` (the closing backtick turns `=total` into the number):

- [ ] The number appeared

Now change `4` to `400` in the cell and run it again. The sentence changes with it.

- [ ] The sentence kept up

A graph can be shown again further on, the same way. Give the figure a name in a cell:

```python
bars = plt.figure(figsize=(5, 2.5))
plt.bar(range(len(birds)), birds)
plt.title("birds a day")
```

Then, on a line of its own, type `` `=bars` ``:

- [ ] The graph appeared there too, and when `birds` changes and the cells run again, both copies redraw

`` `=f"{total / len(birds):.1f}"` `` formats a value, and **Insert > Live Value** makes one from a box. Double-click one to change it, hover for what it is of. One that cannot be worked out yet keeps what it said, on red. **Cell > Update Live Values** works them all out again. A live value below an R cell is worked out in R.

## Typing into a running cell

A running cell's output works like a terminal. Run this one; the cursor goes to its output. Type your name and press **Enter**.

```python
name = input("What's your name? ")
pin = __import__("getpass").getpass("And a PIN (it shows as dots): ")
print(f"Hi {name}, your PIN has {len(pin)} digits")
```

- [ ] The answer went in, and the PIN showed as dots

Backspace takes back what is not sent yet, **Ctrl+D** says there is no more, Ctrl+. stops the cell.

```bash
echo "Type lines for me to count, then Ctrl+D"
wc -l
```

- [ ] It counted the lines after Ctrl+D

## Questions and passwords

When a cell asks for a password or yes or no, Jotter can put the question in a window.

```bash
read -p "Deploy now? [y/N] " answer
echo "You said: $answer"
```

- [ ] The question came up, and the answer reached the cell

```bash
read -s -p "Password: " secret
echo
echo "Got ${#secret} characters, and kept them to myself"
```

- [ ] The password box hid what was typed

The same window answers ssh, git and sudo. To try it on a server of your own:

```bash
# ssh you@yourserver 'sudo -S whoami'
```

ssh and git always ask through Jotter. For the rest, the tick box *Bring up a password prompt* in Cell > Environment Variables turns it on or off; on Windows it starts on.

## Environment variables

Keys and passwords belong in **Cell > Environment Variables**, not in the document: they are kept on this computer, can be sealed with a password of their own, and every cell finds them.

1. Open Cell > Environment Variables and add the line `GREETING=hello from the settings`
2. Run the cell below. Then, on a new line in it, type `print(GRE` and take the offer with **Tab**: it writes `os.environ["GREETING"]` for you

```python
import os
print(os.getenv("GREETING", "not set yet"))
```

- [ ] It printed the greeting
- [ ] Typing the start of the name offered to finish it

| In a | Write |
| --- | --- |
| bash cell | `$GREETING` |
| Python cell | `os.environ["GREETING"]` or `os.getenv("GREETING")` |
| cmd cell | `%GREETING%` |
| PowerShell cell | `$env:GREETING` |

```bash
echo "bash says: $GREETING"
```

- [ ] bash found it too
- [ ] **Set a Password** there, close Jotter, open it, run a cell: it asks for the password once

Something already written into a cell (a key, a password, a machine's name) goes there in one step: select it, right-click, **Make It an Environment Variable…**, and give it a name. It leaves the document, and the cell reads it the way its language does.

```python
token = "select-me-and-make-me-a-variable"
print(len(token))
```

- [ ] Select the text between the quotes and make it `MY_TOKEN`: the line now reads `os.environ["MY_TOKEN"]`, and the cell still prints 32

## Finishing lines

While you type in a cell, a small list offers to finish the line with what the document already holds: lines of its other cells, `code` in its text, what its tables say, and names its code uses. Tab takes the first offer, the arrows and Enter pick another, Esc puts it away. Nothing comes from outside the document.

```python
# on the line below, type  bars = plt.f  and see what is offered

```

- [ ] An offer came, from the cells above

## A table of commands

A table whose second column is headed **Command** is a table of commands (Insert > Table, Kind: Commands). Type the name in the first column in a code cell, press Tab, and the command beside it goes in.

| Name | Command | What it does |
| --- | --- | --- |
| whats here | ls -la | lists this folder |
| disk | df -h . | how full the disk is |
| biggest | du -sh * \| sort -h \| tail -5 | the five biggest things here |

```bash

```

- [ ] In the cell above type `wh` and press Tab; then `bi`

## Files named in cells

A right click on a file's name in a cell, or in what a cell printed, offers to **load it in a cell** of its own, to **edit it in Jotter** (a window of its own) or to **open its folder**.

```bash
ls
```

- [ ] Run it, right-click a file's name in the output, and load it below

**Freeze as a File…** (right-click a bash or a Python cell, or Cell > Freeze as a File) goes the other way: the cell's code becomes a script in the document's folder, and the cell becomes the one line that runs it (`./name.sh`, or `%run name.py`, which runs in the same Python as the cells and shows the last line's value as a cell does). Right-click the name in the cell to edit the file.

- [ ] Freeze the `ls` cell as `list.sh`, run it again: the same output

**Insert > Data File…** takes a csv or a spreadsheet and makes the cell that reads it into a data frame, named after the file (in R, from an R cell). Dropping the file on the page does the same, and so does a right click on its name in a cell.

A file that is not a document (a script, a config: anything but `.md` and `.txt`) opens in Jotter as one cell. Saving writes that cell's text as the file and nothing else. `jotter plot.py --line 12` opens it at that line.

## Asking Claude

A cell whose language is `claude` is something asked of [Claude Code](https://claude.com/claude-code), which has to be installed and signed in. It works in the folder this document is in. What you type leaves the cell when it is sent, and the conversation builds up in a *response* cell under it. What Claude did on the way (the files it read, the commands it ran) is folded away between the two as a *thinking* cell: double-click it to look. **Ctrl+Alt+A** makes one.

```claude
What is in this folder? Two sentences.
```

- [ ] Run it (Ctrl+Enter)
- [ ] Type "And the biggest file?" in the same cell and run it again: the same conversation goes on
- [ ] Clear Output ends the conversation; another claude cell is another one

What Claude may do without asking is set in **Cell > Claude Cells**: look only, change files, or decide for itself what is safe. That is your choice on this computer; a document cannot make it for you. Run All leaves claude cells alone.

## Claude on the side

**View > Claude** (Ctrl+Shift+A) is Claude in a window of its own beside the document: what is asked and said stays there, and the document gets what Claude puts in it. The window has two tabs, and the one that shows is the one you are talking to. **Claude** works on the document. **On the Side** is a second Claude with a conversation of its own, for asking other things while the first one is busy: where something is, what a file does, what the first one just did.

- [ ] Ask Claude for something that takes a while. While it works, open **On the Side** and ask something else: it answers, and Claude has not stopped or waited
- [ ] Ask it "what is the other one doing?": it is told the last of the main conversation with each question
- [ ] Ask a follow-up: its conversation goes on. **Start Afresh** begins another
- [ ] **Stop** in its tab stops it and not Claude; Stop in Claude's tab stops Claude and not it
- [ ] A tab that is working says so with a … after its name, and one that answered while you were in the other with a •
- [ ] Select some of an answer and copy it, as in Claude's tab
- [ ] **Sonnet** or **Haiku** answers there; Haiku is the small quick one

It answers only when it is asked. It looks and does not touch: it is run in the document's folder with the tools that read and search files (Read, Grep, Glob) and no other, with none of your settings or connected services, and is told nothing of the page. So it cannot change a file, put a cell in the document or say anything in the main conversation; if Claude Code gives it any other tool, Jotter stops it. The document it reads is the file: saved as you ask, or, while Claude is at work on the page, as it was last saved.

## Seen Before

Jotter can learn your folders of code and tell you when a cell holds something it has seen there, even renamed.

- [ ] **Cell > Seen Before > Learn a Folder…** and pick a folder of your own code
- [ ] Paste a function from it into a cell: the foot of the window says *Seen before: name in file, line N*; click that to open the file there
- [ ] With the cursor on a name in a cell, the foot of the window says whose it is and how much it is used
- [ ] **What Is There Twice** lists the code the folder has more than once
- [ ] **Use the Original** makes the cell a *linked cell*: it follows the file, and **Update Linked Cells** brings in what changed there
- [ ] **View > Learned Folders** shows the folders and their files down the left side; double-click one to open it
- [ ] In a terminal, `jotter --seen file.py` (or `jotter --seen name`) says the same thing; a claude cell can ask it too
- [ ] In a claude cell, ask for a function you know is in a learned folder ("put my clamp function here"): it goes in under the cell as a linked cell. Ask for something new and what Claude writes goes in as a cell too. Nothing runs them; Ctrl+Z takes them out with the answer

## Reports

**Hide All Code** (the toolbar, or Cell menu) hides every cell's code and leaves its results, which turns a notebook into a report. **Ctrl+Shift+H** hides or shows just one.

- [ ] Hide all the code on this page, then bring it back
- [ ] **Ctrl+P** makes a PDF; **File > Export as HTML** makes a web page with the pictures inside it

---

# Part 2: Text editing

## Typing Markdown

Type the way you would in Markdown and the page formats itself as you go.

| Type this | And you get |
| --- | --- |
| `# ` at the start of a line | a heading (`## ` and `### ` for smaller ones) |
| `- ` or `1. ` | a bulleted or numbered list |
| `[] ` | a checkbox |
| `> ` | a quote |
| `---` then Enter | a rule across the page |
| `**bold**`, `*italic*`, `~~struck~~` | **bold**, *italic*, ~~struck~~ |
| `` `code` `` | `code` |
| `$x^2$` | $x^2$ |
| ```` ```python ```` then Enter | a code cell |

- [ ] Make a heading on the empty line below

- [ ] **Ctrl+Alt+1**, **2**, **3** make a line a heading; **Ctrl+Alt+0** makes it body text again; the style box on the toolbar does the same
- [ ] **Ctrl+B**, **Ctrl+I**, **Ctrl+U** for bold, italic, underline; **Ctrl+Shift+X** strikes through; **Ctrl+E** makes inline code

## Lists and checkboxes

- Lists nest. **Tab** pushes an item in, **Shift+Tab** pulls it back out.
    - Like this one.
        - And this one.
- Enter on an empty item ends the list.

1. Numbered lists count themselves
2. Move an item and the numbers follow

- [ ] Make a list on the line below, push an item in with Tab and out with Shift+Tab

- [x] A ticked box stays ticked in the file
- [ ] **Ctrl+Shift+7**, **8** and **9** make numbered, bulleted and checklist lines

> A quote looks like this. Enter on an empty line gets you out of it.

## Links

Links look [like this](https://commonmark.org). **Ctrl+click** opens one; **Ctrl+K** makes or edits one; right-click one for Open Link and Edit Link.

- [ ] Select a word and press Ctrl+K

## Formulas

Type LaTeX between dollar signs and it is typeset when you close them: $e^{i\pi} + 1 = 0$ sits in the line like a word. **Ctrl+M** opens a box for longer ones, with the result shown as you type. Double-click a formula to change it.

Big ones get a line to themselves:

$$
\int_{-\infty}^{\infty} e^{-x^2}\,dx = \sqrt{\pi}
$$

$$
\begin{pmatrix} a & b \\ c & d \end{pmatrix}^{-1} = \frac{1}{ad - bc} \begin{pmatrix} d & -b \\ -c & a \end{pmatrix}
$$

- [ ] Double-click a formula above and change it
- [ ] Matrices need a LaTeX on the computer; without one, ordinary formulas are still drawn

## Colour, highlight and alignment

Colour, highlighting and alignment are on the Format menu and the toolbar, no HTML to remember:

- [ ] Select a few words and give them a <span style="color:#1f5fbf">colour</span>, then a <span style="background-color:#fff3a3">highlight</span>
- [ ] Centre a line with **Ctrl+Shift+E** (Ctrl+Shift+L puts it back, R is right, J is justified)
- [ ] **Clear Formatting** (Format menu) takes it all off a selection

<div align="center">This line is centred.</div>

They are saved as the HTML other Markdown readers know: `<span style="color:...">` and `<div align="center">` (GitHub keeps the centring, though not the colours).

## Fonts

The font box on the toolbar (or Format > Font) sets the whole document in one of the faces built into Jotter: Roboto, Atkinson Hyperlegible, EB Garamond, Source Serif, Computer Modern (the LaTeX look: text and formulas match), Courier Prime and Comic Relief. The choice is saved in the document and goes into its PDF and HTML on any machine.

- [ ] Set this page in EB Garamond, then Computer Modern, then back

## Tables

**Insert > Table** makes one. **Tab** walks its cells and adds a row at the end; right-click for Insert Row Above / Below, Insert Column Left / Right, Delete Row, Delete Column, Delete Table.

| Song | Key | BPM |
| --- | --- | --- |
| Opener | E | 140 |
| Slow one | D | 72 |

- [ ] Tab past the last cell to add a row
- [ ] Right-click and add a column
- [ ] **Alt+Enter** in a table starts a paragraph below it

## Spelling

**View > Check Spelling** underlines what the dictionary does not know. Right-click a misspelt word for suggestions, or **Add to Dictionary**: it learns the word along with its plural and possessive.

- [ ] Right-click thsi word and fix it
- [ ] Add a word of your own (a band name, a plugin) to the dictionary

## Thesaurus, definitions and rhymes

Right-click any word spelt right, or select one and right-click, for **Definitions**, **Synonyms** and **Rhymes**. A synonym or a rhyme picked from the menu takes the word's place, in its capitals.

I was so happy in the bright light of the morning.

- [ ] Right-click *happy*: Synonyms > glad
- [ ] Right-click *light*: Rhymes, by syllables, then near rhymes (*time* and *line*, *love* and *stuff*)
- [ ] Select *morning* and right-click: Definitions
- [ ] **Shift+F7** (View > Thesaurus & Rhymes): the panel down the right side follows the word at the cursor; type a word in its box to look that up instead; double-click a word in it to put it in the page

## Find, replace, paste

- [ ] **Ctrl+F** finds; **Ctrl+H** finds and replaces
- [ ] **Ctrl+Shift+V** pastes as plain text, without the formatting it came with
- [ ] **Ctrl+Alt+V** pastes Markdown: copy some Markdown text from anywhere and it comes in formatted

## The look

- [ ] **View > Colours**: try Halloween, then Winter Solstice, then back to LMS
- [ ] **View > Dark Paper** turns the page dark
- [ ] **Ctrl+=**, **Ctrl+-** and **Ctrl+0** zoom in, out and back (or Ctrl and the mouse wheel)
- [ ] **View > Keyboard Shortcuts** shows every key the menus have, down the left side

---

# Part 3: Script writing

## Script mode

**Script > Script Mode** makes a whole document a screenplay: Courier, sixty letters to the line, and paragraphs that are scene headings, action, who speaks, how they say it (a parenthetical), what they say, and transitions. Try it in a new window, not here, since it changes the whole document:

1. **File > New Window**
2. **Script > Script Mode**
3. Type `int. kitchen - night` and press Enter: it becomes a scene heading, in capitals
4. Type the action: `Rain on the window. MARA sits alone with cold coffee.` and press Enter
5. Press **Tab** on the empty line: it becomes a name. Type `mara` and press Enter: MARA, in capitals, and the line after it is for what she says
6. Type `You're late.` and press Enter: back to action
7. Press Tab twice on an empty line for a transition: `cut to:`

- [ ] Scene heading, action, a name, a speech and a transition, each laid out as it is on paper
- [ ] At the end of a line, Tab starts the other thing: who speaks after action, a parenthetical after a name
- [ ] A name or place used once is offered again: start typing `ma` on a name line and Tab takes MARA
- [ ] **Ctrl+1** to **Ctrl+6**, or the style box, make a line any of the six
- [ ] **Ctrl+P** exports it laid out as a screenplay

The saved file is [Fountain](https://fountain.io), the plain-text screenplay format, with `<!--script-->` at the end, so other screenplay programs open it.

## Storyboard

**View > Storyboard** opens a strip of frames down the right side, to sketch in beside the writing. It works in any document, script or not.

- [ ] Put the cursor on this line and press **Ctrl+Alt+F**: a frame for it
- [ ] Doodle in the frame with the mouse; pick another of the five inks and three widths
- [ ] The eraser takes out the strokes it touches; each stroke is one Ctrl+Z
- [ ] The page shows the frame small in its right margin, beside its line; click it to bring the frame up
- [ ] Cut the line and paste it somewhere else: the frame goes with it
- [ ] Delete the line: the frame goes too (Ctrl+Z brings both back)

In a script, a whole speech has one frame. The drawings are saved in the document; they are not in what is exported.

## Words for lyrics and dialogue

The thesaurus and rhymes are made for this part. In a script or a lyric sheet:

- [ ] Keep the Thesaurus & Rhymes panel open (Shift+F7) while you write: it follows the word you are on
- [ ] Near rhymes are there for when a perfect one is too neat

---

# Part 4: Pictures

## Putting pictures in

Paste a picture from the clipboard, drop a file on the page, or **Insert > Picture**.

- [ ] Paste or drop a picture on the line below

- [ ] Drag its corner to resize it
- [ ] Right-click it: **Picture Size** makes it Small, Medium, Large or Full Width, or its Original Size
- [ ] **Save Picture As** saves it as a JPG (or a PNG, chosen in the save window)
- [ ] **Copy Picture**, then paste it into another program

A picture you put in is copied into the folder beside the document (`notes.assets/` for `notes.md`), so the document keeps it even when the original moves.

## Photos

**Insert > Photo** takes one photo or several, each onto a line of its own. A camera's file is made fit for a document on the way in: turned the right way up, where the camera only noted which way up it was held, and no bigger than 2560 pixels on its longer side, which is more than a page shows or prints. The camera's own file is not touched. A photo dropped on the page, or copied in the file manager and pasted, goes in the same way.

- [ ] **Insert > Photo**, and pick a few from a camera or a phone
- [ ] One taken with the phone held upright is upright here
- [ ] In the folder beside the document the copies are a megabyte or so each, where the camera's were five or ten

## Drawing and writing on a picture

Double-click any picture (or right-click it: **Draw and Write on Picture**) and it opens to be drawn on.

- [ ] **Pen**: pick a colour and a width and draw, with the mouse, a pen or a finger
- [ ] **Eraser**: drag it across a line and that line goes, whole
- [ ] **Add Text**: type what it says, drag it where it goes, pull its corner to make it bigger or smaller. With a text picked, a colour is its colour
- [ ] **Undo** (Ctrl+Z) takes back one thing at a time; **Take Everything Off** takes all of it
- [ ] **Done**: the picture in the document has it all on it, and Ctrl+Z in the document takes that back
- [ ] Double-click it again: the lines are still lines and the words still words, to change or take away
- [ ] Right-click it: **Take Off Drawing and Text** leaves the photo as it went in

Nothing is done to the photo itself. What is on it is kept beside it in the document's folder as a layer (`beach.drawn-1c9f02ab.json` for `beach.jpg`), and the two are flattened into one picture (`beach.drawn-1c9f02ab.jpg`), which is what the Markdown refers to. So the file is still plain Markdown with an ordinary picture in it, and any other program shows what Jotter shows.

## Pictures a cell makes

Plots, Graphviz graphs, anything a notebook would show as a picture: they go in under the cell and into the same folder.

```python
import numpy as np
import matplotlib.pyplot as plt

y, x = np.mgrid[-1.5:1.5:500j, -1.5:1.5:500j]
z = x + 1j * y
n = np.zeros(z.shape)
for i in range(60):                     # a Julia set: how long each point takes to fly off
    z = np.where(np.abs(z) < 2, z * z + (-0.8 + 0.156j), z)
    n += np.abs(z) < 2
plt.figure(figsize=(4, 4))
plt.imshow(n, cmap="magma")
plt.axis("off")
```

- [ ] Run it: a picture, then right-click it and save it as a PNG
- [ ] A named figure shown again with `` `=bars` `` (Part 1) is a picture too

## Memes

Press **Ctrl+Alt+M** on the empty line below (or Insert > Meme).

- [ ] Click *Get the Popular Templates* and pick one, or open a picture of your own, or use the one on the clipboard
- [ ] Type the words; drag them on the picture to where they go
- [ ] **Add Text** for another box, and a **Size** for each
- [ ] A caption on white above the picture instead of words on it
- [ ] **Crop**, then drag over the part to keep
- [ ] Insert it: it goes in at half the page, as an ordinary picture (right-click to change the size)

## Pictures in what you export

- [ ] **File > Export as HTML**: one web page, with the pictures inside it, to send anywhere
- [ ] **Ctrl+P**: a PDF with the pictures at the size they are on the page

---

# Part 5: How saves work

## The file

**Ctrl+S** saves. What lands on disk is plain Markdown that any editor or GitHub can read:

- a cell is a fenced code block, and what it printed is an `output` block after it (`error` for a traceback)
- a picture is a picture, in `notes.assets/` beside `notes.md`
- a hidden cell is an HTML comment, so other readers show only its results
- a live value is `<span data-expr="total">473</span>`, so other readers show the number
- the font is a comment on the last line; a screenplay ends in `<!--script-->`

Opening a document never runs anything: the outputs are stored in the file.

- [ ] Save this page, then open it in a plain text editor and look

## Every save is kept

Each save is kept in a hidden folder beside the document (`.notes.history/` for `notes.md`), with the pictures it had. With nothing left to undo, **Ctrl+Z goes back to the save before**, and on to the one before that; **Redo** comes forward again. So a document opened today can be taken back to how it was saved last week.

- [ ] Save this page, change something, save again, then hold Ctrl+Z past the start of your changes: the page goes back through the saves
- [ ] Redo comes forward again to where you were

The file itself changes only when you save. Save an old version and it becomes the newest save, after the ones gone back over; **Save As** makes it a document of its own. The history folder is a git repository with a commit for each save (`git --git-dir=.notes.history log`), though Jotter needs no git to write or read it.

## Reload from disk

When another program writes the file (Claude, a script, a sync), **F5** (File > Reload from Disk, or the last button of the toolbar) shows the file as it is now. Anything on the page that was not saved is kept as one of the saves first, so Ctrl+Z gets it back.

- [ ] Change something here without saving, press F5, then Ctrl+Z: your change is back

## Crashes

If Jotter goes down with something unsaved, it offers it back the next time it starts, every window's worth.

## One window for each file

A file is open in one window at a time: opening it again brings that window forward instead of making a second copy that could save over the first.

- [ ] Open this page again from File > Open: the same window comes forward

## Opening, importing, exporting

- [ ] **File > Open** opens a `.md` as a document, anything else as one cell
- [ ] **File > Import**, or a Markdown file dropped on the page, pulls it into this document; dropped on an empty window, it opens instead
- [ ] **Ctrl+P** exports a PDF; **File > Export as HTML** a web page
- [ ] From a terminal, `jotter --pdf notes.md notes.pdf` (add `letter` for US paper) makes the PDF with no window at all

## Updates

**Help > Check for Updates** asks GitHub whether a newer version is out. The Windows installer and the AppImage fetch it, check it against the release's checksums, and put it in place. Nothing goes to the network before you ask.

---

# Keys

| Key | What it does |
| --- | --- |
| Ctrl+Enter | run the cell |
| Shift+Enter | run it and move on |
| Ctrl+Shift+Enter | run every cell |
| Ctrl+. | stop |
| Ctrl+Alt+C | new code cell |
| Ctrl+Alt+P | new plot |
| Ctrl+Alt+A | new claude cell |
| Ctrl+Alt+M | meme |
| Ctrl+Alt+F | storyboard frame for this line |
| Alt+Enter | new paragraph below the cell or table you are in |
| Alt+Up, Alt+Down | move the cell |
| Ctrl+Shift+D | duplicate the cell |
| Ctrl+Shift+H | hide or show a cell's code |
| Tab | take what a code cell offers to finish |
| Ctrl+Alt+1, 2, 3, 0 | headings, body text |
| Ctrl+B, I, U | bold, italic, underline |
| Ctrl+Shift+X | strikethrough |
| Ctrl+E | inline code |
| Ctrl+Shift+7, 8, 9 | numbered, bulleted, checklist |
| Ctrl+Shift+L, E, R, J | align left, centre, right, justify |
| Ctrl+M | formula |
| Ctrl+K | link |
| Shift+F7 | thesaurus, definitions and rhymes |
| Ctrl+F, Ctrl+H | find, replace |
| Ctrl+Shift+V | paste as plain text |
| Ctrl+Alt+V | paste Markdown |
| Ctrl+1 to Ctrl+6 | script: the six kinds of line |
| Ctrl+P | export PDF |
| F5 | reload from disk |
| Ctrl+=, Ctrl+-, Ctrl+0 | zoom in, out, actual size |

Now close this and write something.

# Welcome to Jotter

This page opens by itself the first time a new version of Jotter starts. It is a tour and a checklist at once: every section has something to try, and a box to tick when it works. It comes back any time from **Help > Welcome Tour**.

It is an ordinary Markdown file and a copy of your own, so type in it, run it, break it. Nothing here touches your other documents.

- [ ] Tick this box to see that the boxes are real

## What is new

- [ ] **Ask Claude in a cell**: Insert > Claude Cell (Ctrl+Alt+A). Type, Ctrl+Enter: what you typed goes to Claude Code and the conversation builds up under the cell, in this document's folder
- [ ] **Seen Before knows lines**: a piece of a function, or what stands between functions, is found in a learned folder as readily as a whole function
- [ ] **Names**: with the cursor on a name in a cell, the foot of the window says whose it is and how much it is used; a click opens the file there
- [ ] **What Is There Twice**: Cell > Seen Before lists the code a learned folder has more than once
- [ ] **A table of commands**: Insert > Table, Kind: Commands. Type what you call a command in a code cell, Tab, and the command is there
- [ ] **View > Learned Folders**: the folders Seen Before has learned and their files, down the left side; double-click one to open it
- [ ] **View > Colours**: the LMS colours around the page, or Black and White, Autumn, Halloween, Winter Solstice, Summer Solstice
- [ ] **A file an error names** (`plot.py:12:`) opens at that line: Ctrl+click it
- [ ] **Memes**: Insert > Meme (Ctrl+Alt+M). Popular templates or your own picture, text boxes you drag about, a size for each, cropping
- [ ] **Pictures**: right-click one for Picture Size, Copy Picture and Save Picture As (JPG or PNG)
- [ ] **Output stays put**: Backspace stops at a cell's output instead of eating it
- [ ] **Stop means stop**: Ctrl+. ends everything a cell started, not just the cell
- [ ] **Type into a running cell**: its output works like a terminal, for `input()`, `ssh -t`, prompts of every kind
- [ ] **Questions and passwords** a cell asks (ssh, git, sudo, `read -p`) come up in a window
- [ ] **Live values**: `` `=total` `` in a sentence shows what `total` is, and changes when the analysis does
- [ ] **A graph, again, anywhere**: `` `=fig` `` shows a figure the analysis made, and redraws it when the cell runs again
- [ ] **Colour, highlight and centring**: Format > Text Colour, Highlight, and Align (Ctrl+Shift+L, E, R, J)
- [ ] **Cells move**: Alt+Up and Alt+Down, or drag one by its language tag; Ctrl+Shift+D duplicates one
- [ ] **Environment variables** are offered as you type, written the way the cell's language reads them
- [ ] **Updates** are checked against the release's checksums before they install

The sections below try each one.

## Writing

Type the way you would in Markdown and the page formats itself as you go.

| Type this | And you get |
| --- | --- |
| `# ` at the start of a line | a heading (`## ` and `### ` for smaller ones) |
| `- ` or `1. ` | a bulleted or numbered list |
| `[] ` | a checkbox |
| `> ` | a quote |
| `**bold**`, `*italic*`, `~~struck~~` | **bold**, *italic*, ~~struck~~ |
| `` `code` `` | `code` |
| `$x^2$` | $x^2$ |
| ```` ```python ```` then Enter | a code cell |

- [ ] Make a heading on the empty line below

- [ ] Make a list, push an item in with Tab and out with Shift+Tab

Formulas are typeset when you close the dollar signs: $e^{i\pi} + 1 = 0$. Ctrl+M opens a box for longer ones, and double-clicking one changes it.

- [ ] Double-click the formula above

Colour, highlighting and alignment are on the Format menu and the toolbar, no HTML to remember:

- [ ] Select a few words and give them a <span style="color:#1f5fbf">colour</span>, then a <span style="background-color:#fff3a3">highlight</span>
- [ ] Centre a line with **Ctrl+Shift+E** (Ctrl+Shift+L puts it back, R is right, J is justified)

They are saved as the HTML other Markdown readers know: `<span style="color:...">` and `<div align="center">` (GitHub keeps the centring, though not the colours).

## Running code

Put the cursor in the cell and press **Ctrl+Enter**, or click its triangle.

```python
import math

radius = 5
print(f"A circle of radius {radius} has an area of {math.pi * radius**2:.2f}")
```

- [ ] Run it

Python cells share one session, top to bottom, so `radius` is still there below. The value of a cell's last line is shown without a `print`.

```python
round(2 * math.pi * radius, 3)
```

- [ ] Run it, then **Ctrl+Shift+Enter** to run every cell on the page at once

A plot is a cell too. Ctrl+Alt+P drops in one to start from.

```python
import matplotlib.pyplot as plt

xs = [x / 10 for x in range(-60, 61)]
plt.plot(xs, [math.sin(x) / (x or 1) for x in xs])
plt.title("sin(x) / x")
```

- [ ] Run it, then drag the picture's corner to resize it

Cells move without cutting and pasting:

- [ ] Put the cursor in the cell above and press **Alt+Up**, then **Alt+Down** to put it back
- [ ] Drag a cell by its language tag (the word `python` at its top right) to somewhere else, and Ctrl+Z
- [ ] **Ctrl+Shift+D** duplicates a cell, output and all

## Live values in the text

A result can sit in a sentence and keep up with the analysis. Run this cell:

```python
birds = [12, 7, 31, 4, 19]
total = sum(birds)
```

On the empty line below, type exactly `` We counted `=total` birds. `` (the closing backtick turns `=total` into the number):

- [ ] The number appeared once the cell had run

Now change `4` to `400` in the cell and run it again. The sentence changes with it.

- [ ] The sentence kept up

A graph can be shown again further on, the same way. Give the figure a name in a cell:

```python
import matplotlib.pyplot as plt

bars = plt.figure(figsize=(5, 2.5))
plt.bar(range(len(birds)), birds)
plt.title("birds a day")
```

Then, on a line of its own, type `` `=bars` ``:

- [ ] The graph appeared there too, and when `birds` changes and the cells run again, both copies redraw

`` `=f"{total / len(birds):.1f}"` `` formats a value, and Insert > Live Value makes one from a box. Double-click one to change it, hover for what it is of. One that cannot be worked out yet keeps what it said, on red. In the saved file it is `<span data-expr="total">473</span>`, so other Markdown readers show the number.

## Output stays put

Run this cell, then put the cursor at the end of the line *below its output* and hold **Backspace**. It deletes your line and stops at the output instead of eating it.

```python
print("this is output")
print("hold Backspace below me")
```

Delete this line with Backspace held down

- [ ] Backspace stopped at the output
- [ ] Typing inside the output does nothing either (rerun the cell to change it)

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

Click the language tag on a cell to change it. Jotter runs whatever the computer already has: bash, JavaScript, C, C++, Rust, Go, Ruby, Lua, R, PowerShell, cmd and more. Where one is missing, that kind of cell says so and everything else carries on.

```bash
for n in 3 2 1; do echo "$n..."; done
echo "Liftoff, from $(uname -s)"
```

- [ ] Run it

On Windows, bash wants forward slashes: `cd C:/Users` rather than `cd C:\Users`. A cell that gets that wrong is told so under its error. In a bash cell, `python` is a real Python (Jotter's own, if the computer has none).

```bash
python -c "import sys; print('Python', sys.version.split()[0])"
```

- [ ] It printed a Python version, not an offer from the Microsoft Store

## Asking Claude

A cell whose language is `claude` is not code: it is something asked of [Claude Code](https://claude.com/claude-code), which has to be installed and signed in on this computer. It works in the folder this document is in. The cell is where you type, as at a terminal: what you typed leaves it when it is sent, and is shown under the cell with what Claude says and does as it comes, on top of what was said before.

```claude
What is in this folder? Two sentences.
```

- [ ] Run it (Ctrl+Enter)
- [ ] Type "And the biggest file?" in the same cell and run it again: it goes on with the same conversation
- [ ] Clear Output (right-click the cell) ends the conversation; another claude cell is another one
- [ ] Ask "Was anything in plot.py written before?": Claude can ask Seen Before (below), with `jotter --seen`, which works in a terminal too

Nobody is there to be asked for permission while a cell runs, so what Claude would have to ask about is refused, and said. **Cell > Claude Cells** is where you say what it may do without asking: look only, change files, or decide for itself what is safe. That is your choice on this computer; a document cannot make it for you. Claude is told to leave this document's own file alone, since Jotter would write over what it changed there: it says what it would change instead. Run All leaves claude cells alone: each is asked when you run it.

## Typing into a running cell

A running cell's output works like a terminal: what it prints shows as it comes, and you can type into it. Run this one; the cursor goes to its output. Type your name and press **Enter**.

```python
name = input("What's your name? ")
pin = __import__("getpass").getpass("And a PIN (it shows as dots): ")
print(f"Hi {name}, your PIN has {len(pin)} digits")
```

- [ ] The answer went in, and the PIN showed as dots

Backspace takes back what is not sent yet, **Ctrl+D** says there is no more, Ctrl+. stops the cell. When it ends, what it printed and what you typed are its output.

```bash
echo "Type lines for me to count, then Ctrl+D"
wc -l
```

- [ ] It counted the lines after Ctrl+D

## Questions and passwords

When a cell asks for a password or yes or no, Jotter can also put the question in a window. Run this and answer it.

```bash
read -p "Deploy now? [y/N] " answer
echo "You said: $answer"
```

- [ ] The question came up in a window, and the answer reached the cell

A password is asked for with the typing hidden. Type anything; this one only counts it.

```bash
read -s -p "Password: " secret
echo
echo "Got ${#secret} characters, and kept them to myself"
```

- [ ] The password box hid what was typed

The same window answers ssh, git and sudo. To try it on a server of your own, put its name in and run it:

```bash
# ssh you@yourserver 'sudo -S whoami'
```

ssh and git always ask through Jotter. For the rest (sudo, `read -p`, a yes or no), the tick box *Bring up a password prompt* in Cell > Environment Variables turns it on or off; on Windows it starts on.

## Environment variables

Keys and passwords belong in **Cell > Environment Variables**, not in the document: they are kept on this computer, can be locked with a password of their own, and every cell finds them.

1. Open Cell > Environment Variables and add the line `GREETING=hello from the settings`
2. Run the cell below. Then, on a new line in it, type `print(GRE` and take the offer with **Tab**: it writes `os.environ["GREETING"]` for you

```python
import os
print(os.getenv("GREETING", "not set yet"))
```

- [ ] It printed the greeting
- [ ] Typing the start of the name offered to finish it

Each language reads them its own way, and the offer is written that way:

| In a | Write |
| --- | --- |
| bash cell | `$GREETING` |
| Python cell | `os.environ["GREETING"]` or `os.getenv("GREETING")` |
| cmd cell | `%GREETING%` |
| PowerShell cell | `$env:GREETING` |

```bash
echo "bash says: $GREETING"
```

- [ ] Run it

## Pictures and memes

Paste a picture from the clipboard, or drop a file on the page.

- [ ] Paste or drop a picture on the line below

- [ ] Right-click it: **Picture Size** makes it Small, Medium, Large or Full Width
- [ ] **Save Picture As** saves it as a JPG (or a PNG, chosen in the save window)
- [ ] **Copy Picture**, then paste it into another program

Now a meme. Press **Ctrl+Alt+M** on the empty line below.

- [ ] Click *Get the Popular Templates* and pick one, or open a picture of your own
- [ ] Type the words; drag them on the picture to where they go
- [ ] **Add Text** for another box, and a **Size** for each
- [ ] **Crop**, then drag over the part to keep
- [ ] Insert it (it goes in at half the page; right-click to change that)

## Tables

Insert > Table makes one. Tab walks its cells and adds a row at the end; right-click adds or removes rows and columns.

| Thing | Done |
| --- | --- |
| Try a table | |

- [ ] Tab past the last cell to add a row

A **table of commands** is a table whose second column is headed Command (Insert > Table, Kind: Commands). The first column is what you call each one. Type that name in a code cell and the command beside it is offered: Tab puts the command, not the name.

| Name | Command | What it does |
| --- | --- | --- |
| whats here | ls -la | lists this folder |

- [ ] In a bash cell type `wh` and press Tab

## Saving, history, and crashes

Ctrl+S saves. What lands on disk is plain Markdown: a cell is a fenced code block, its output an `output` block after it, a picture a picture.

Every save is kept. With nothing left to undo, **Ctrl+Z goes back to the save before**, and on to the one before that; Redo comes forward again. The saves are in a hidden folder beside the document.

- [ ] Save this page, change something, save again, then hold Ctrl+Z past the start of your changes

If Jotter ever goes down with something unsaved, it offers it back the next time it starts, every window's worth.

## Reports

**Hide All Code** in the Cell menu hides every cell's code and leaves its results, which turns a notebook into a report. Ctrl+Shift+H hides or shows just one.

- [ ] Hide all the code on this page, then bring it back
- [ ] **Ctrl+P** makes a PDF; File > Export as HTML makes a web page with the pictures inside it

## Keys

| Key | What it does |
| --- | --- |
| Ctrl+Enter | run the cell |
| Shift+Enter | run it and move on |
| Ctrl+Shift+Enter | run every cell |
| Ctrl+. | stop |
| Ctrl+Alt+C | new code cell |
| Ctrl+Alt+P | new plot |
| Ctrl+Alt+M | meme |
| Alt+Enter | new paragraph below the cell or table you are in |
| Alt+Up, Alt+Down | move the cell |
| Ctrl+Shift+D | duplicate the cell |
| Ctrl+Shift+L, E, R, J | align left, centre, right, justify |
| Ctrl+Shift+H | hide or show a cell's code |
| Tab | take what a code cell offers to finish |
| Ctrl+M | formula |
| Ctrl+K | link |
| Ctrl+F, Ctrl+H | find, replace |
| Ctrl+Shift+V | paste as plain text |
| Ctrl+P | export PDF |
| F5 | reload from disk |
| Ctrl+=, Ctrl+-, Ctrl+0 | zoom in, out, actual size |

Also in the View menu: Dark Paper, and Check Spelling, whose suggestions are on right-click. Help > Check for Updates looks for a new version.

Now close this and write something.

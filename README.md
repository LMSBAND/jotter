# Jotter

A word processor with runnable code cells: write like in Word, run code like in
a notebook. C++/Qt, one small binary. Documents are plain Markdown files.

## Build

```
sudo apt install qtbase5-dev qtwebengine5-dev libkf5syntaxhighlighting-dev libmd4c-dev libhunspell-dev
./install.sh          # builds into build/, installs to ~/.local
```

`jotter [file.md]`, or "Jotter" in the application menu. `build/jotter-tests`
runs the tests.

Without those packages but with Docker: `packaging/local.sh` builds in the
container the AppImage is made in and installs to `~/.local/bin`, and
`packaging/local.sh test` runs the tests there.

Built this way it uses the machine's `python3` for Python cells (with whatever
numpy/matplotlib that Python has), `pdflatex` + `pdftocairo` for math (or
matplotlib if there is no LaTeX), and the tools you already have for other
languages (bash, node, lean, dot, gcc...). Anything missing just means that one
kind of cell does not run.

## One file for other machines

```
packaging/appimage.sh       # needs Docker; writes dist/Jotter-x86_64.AppImage and .tar.gz
```

The AppImage carries Qt, the PDF engine, a Python with numpy and matplotlib, an
English dictionary and its icons, so it runs on a machine with none of that:
`chmod +x Jotter-x86_64.AppImage`, then run it. It is built in an Ubuntu 22.04
container and runs there and on anything newer. LaTeX is not inside (too big):
where `pdflatex` exists formulas are set with it, elsewhere by a built-in
renderer that handles ordinary formulas but not matrices or `aligned`. If the
machine's own `python3` already has numpy and matplotlib, cells use that one
(and so see the other packages installed there) instead of the shipped one.

`pip install` works in a cell (`!pip install pandas` or `%pip install pandas` in
a Python cell, `pip install pandas` in a bash one) on Linux and macOS, whichever
Python the cells use: the library goes into a folder of Jotter's own
(`~/.local/share/jotter/libraries` on Linux), where every cell's Python looks
first, and can be imported straight away. Nothing is added to the shipped
Python, which cannot be written to, or to the machine's own.

R cells share one R session per document the way Python cells share a Python
one: what one cell makes the next one has, and plots appear under the cell.
The downloads carry an R too (with the packages R itself comes with), which is
used where the machine has none of its own; `install.packages()` puts packages
in Jotter's own folder. A live value in the text is worked out in the session
of the Python or R cell last above it, so the same name can mean one thing in
each.

When Jotter starts it asks pip which of those libraries have something newer
(View > Look for Newer Libraries at Start turns that off). They are marked in
the Libraries list: right-click one to update it, or them all.

`Jotter-x86_64.tar.gz` is the same build as a folder, for a machine where an
AppImage will not start: unpack it anywhere and run `Jotter/AppRun`.

## Windows

```
packaging/windows.sh        # needs Docker; writes dist/Jotter-Setup-x86_64.exe
```

An installer for 64-bit Windows 10 and 11, cross-compiled with MinGW in an
Ubuntu container, so no Windows machine is involved in making it. It installs
into the user's own programs folder without asking for administrator rights,
adds a Start menu entry and an uninstaller, and carries Qt, a Python with
numpy, matplotlib and pip, and an English dictionary. Differences from Linux:
PDF export is printed by Edge (or Chrome) without showing a window, the shell
cells are `powershell` and `batch`, and matrices in formulas need a LaTeX with
`pdflatex` and `pdftocairo` on the PATH. The installer is not signed, so
Windows asks before running it ("More info", then "Run anyway").

## Using it

Type. Markdown habits work as you go: `# ` heading, `- ` list, `1. ` numbered,
`[] ` checkbox, `> ` quote, `---` rule, `**bold**`, `*italic*`, `` `code` ``,
`$x^2$` math, and ```` ```python ```` + Enter for a code cell.

| | |
| --- | --- |
| Ctrl+Enter | run the cell |
| Shift+Enter | run it and move on |
| Ctrl+Shift+Enter | run every cell |
| Ctrl+. | stop |
| Alt+Enter | new paragraph below the cell or table you are in |
| Ctrl+Alt+C / Ctrl+Alt+P | new code cell / new plot |
| Ctrl+Alt+F | a storyboard frame for the line you are on |
| Ctrl+Alt+M | a meme |
| Ctrl+Shift+H | hide or show a cell's code (its output stays) |
| Hide All Code (toolbar) | hide every cell's code at once; click again to bring it back |
| Ctrl+M | formula (LaTeX) |
| Ctrl+K | link |
| Ctrl+Alt+1..3, Ctrl+Alt+0 | headings, body text |
| Ctrl+P | export PDF |

Python cells share one session per document, top to bottom, like a notebook:
variables carry over, plots appear under the cell. Click a cell's language tag
to change it; click the triangle to run; click the x to delete the cell and
what it printed (Ctrl+Z brings both back). What a cell printed changes when it
runs again (or with Clear Output), not by typing: Backspace held down in the
text below a cell stops there, and what is pasted into it goes on a line of
its own below the cell. Paste or drop pictures straight in and drag a corner
to resize. Tab walks table cells.

Insert > Meme (Ctrl+Alt+M) puts words on a picture the way memes do: white
capitals with a black edge at the top and the bottom (Impact, or Anton where
the computer has no Impact), or a caption on white above the picture. The
picture is one of your own, one on the clipboard, or one of the hundred most
used templates, which Jotter fetches from imgflip.com when that button is
pressed and keeps for a week. The meme goes in as an ordinary picture.

Insert > Photo puts in one photo or several. A camera's file goes in the right
way up (where the camera only noted which way up it was held) and no bigger
than 2560 pixels on its longer side; the camera's own file is not touched.
Double-click any picture to draw on it (a pen in a colour and a width, an
eraser that takes out the lines it is drawn across) and to write on it (boxes
of text, dragged where they go). The photo itself is kept as it was: what is on
it is a layer beside it in the document's folder (`beach.drawn-1c9f02ab.json`),
and the Markdown refers to the two flattened into one ordinary picture
(`beach.drawn-1c9f02ab.jpg`), so it can be opened again and changed, or taken
off, and other programs show what Jotter shows.

While you type in a cell, a small list offers to finish the line with what the
document already holds: lines of its other cells, `code` in its text, what its
tables say, and names its code uses. Tab takes the first offer, the arrows and
Enter pick another, Esc puts the list away. Nothing comes from outside the
document.

File > Reload from Disk (F5, and the last button of the toolbar) shows the
document as its file is now, for when another program has written it: an
assistant editing the same file, a script, a sync. Changes on the page that
were not saved are kept as one of the document's saves first, so Undo goes back
to them, and the file is not written.

A right click on a file's name in a cell, or in what a cell printed, offers to
load that file in a cell of its own (below, in the file's language), to edit it
in Jotter (a window of its own), and to open the folder it is in. Names mean
what they mean to the cell: they start from the folder the document is in, or
after a `cd` in a shell cell from the folder that went to. With text selected,
the offer is for the name the selection ends in.

A right click on what a cell printed also offers Reverse Log: the lines turned
over, the last one first, which is where a long log says how it went. Asking
again puts them back.

A file that is not a document (a script, a configuration: anything but `.md`
and `.txt`) opens as one cell. Saving writes that cell's text as the file, and
nothing else that is on the page; the cell runs like any other.

Every save is kept. With nothing typed left to undo, Ctrl+Z goes back to the
save before, and on to the one before that; Redo comes forward again.
So a document opened today can be taken back to how it was saved last week. The
file itself changes only when you save: save an old version and it becomes the
newest save, after the ones gone back over, and Save As makes it a document of
its own. The saves are in a hidden folder beside the document
(`.notes.history`), with the pictures each of them had.

A live value puts a result in the text: type `` `=total` `` (a backtick,
an equals sign, any Python expression, a backtick), or Insert > Live Value, and
the sentence shows what `total` is in the document's Python session. Every
time cells run, the values are worked out again, so the text says what the
analysis says now. `` `=f"{mean:.1f}"` `` formats one; `` `=len(df)` ``,
`` `=_.iloc[0, 0]` `` after a `sql` cell, anything Python can say on one line.
Double-click one to change it; hover for what it is of. One that cannot be
worked out (a name the session does not have yet) keeps what it said before,
on red. In the file each is `<span data-expr="total">1,234</span>`, so the
value is what other Markdown readers show.

A live value can be a picture, too. Name a figure in a cell
(`bars = plt.figure()`, then plot as usual) and `` `=bars` `` anywhere in the
text shows that graph again, redrawn whenever the cells run. Anything a
notebook would show as a picture works the same way.

Cells can be moved with Alt+Up and Alt+Down, or dragged by their language tag,
and duplicated with Ctrl+Shift+D; what they printed goes with them.

Text can be coloured and highlighted, and paragraphs centred, set right or
justified, from the Format menu or the toolbar. They are kept as
`<span style="color:...">` and `<div align="center">`, which other Markdown
readers understand (GitHub keeps the alignment but not the colours).

A `sql` cell runs in that same session, on SQLite. The rows a query gives back
are printed under the cell and are `_` in the next Python cell (`_["score"]` is
one column, `_.columns` the names), and `:name` in a query is the Python
variable `name`. Tables live in a scratch database that lasts as long as the
session, unless a line `.open shop.db` in a cell (as in the `sqlite3` shell) or
the `DATABASE` variable names a file to keep them in.

Insert > Database starts one without writing any SQL: it asks for the file, the
table's name, its columns and what kind of data each holds, and puts the answer
in the document as a `sql` cell, which it runs.

The first time each version starts (a new install or an update), it opens a
welcome tour: a page of things to try, one section for each part of Jotter,
with a box to tick for each. It is a copy of your own, kept in Jotter's data
folder, and Help > Welcome Tour brings it back. Its text is `data/welcome.md`.

Cell > Environment Variables holds `NAME=value` lines that every cell finds in
its environment, in any language. They are kept in Jotter's settings on this
computer, not in the document, so a password or a key stays out of the file.
The settings file is readable by you alone. Set a Password there seals the
variables in it as well: Jotter then asks for that password once in each
window, when a cell is first run or the variables are opened, and a copy of the
file is of no use to anyone without it. Nothing gets them back if the password
is forgotten.
A cell reads them as its language does: `$NAME` in bash, `os.environ["NAME"]`
in Python, `%NAME%` in cmd, `$env:NAME` in PowerShell. Typing the start of a
name in a cell offers to finish it that way.
`BASH` there names the bash that `bash` cells run with
(`BASH=C:\Tools\Git\bin\bash.exe`). Without it Jotter uses the one on the
PATH; on Windows, the one Git for Windows installs.
A cell has nobody at its keyboard, so a tool that stops for a password would
fail. `ssh`, `git` and `sudo -A` ask Jotter instead: it is their askpass
program in every cell (unless `SSH_ASKPASS`, `GIT_ASKPASS` or `SUDO_ASKPASS`
name another), and brings up a small window for the password, or for yes or
no when ssh meets a machine for the first time. For the rest (`sudo`,
`steamcmd`, a `[Y/n]` a command stops at) there is the tick box under the
variables: with it on, Jotter asks in a window and hands the answer to the tool
(not from a Python cell). It is on by default on Windows, where a `sudo` on
another machine wants `ssh host sudo -S command`, or `ssh -tt host sudo
command`. Cancel there stops the cell. Stop takes down the cell's command and
everything it started.

A running cell's output is a terminal of a kind: what it prints shows as it
comes, and what is typed there goes to the cell. Click the output (Jotter puts
the cursor there itself when the cell stops to wait for something, if it was
in the cell), type, and press Enter to send the line; Backspace takes back what
has not been sent, Ctrl+D says nothing more is coming, Ctrl+. stops the cell. A
password being asked for shows as dots. In a Python cell this is `input()`
and `getpass()`; anything else reads it as its input (a terminal, on Linux and
the Mac, so `ssh -t` and `sudo` work as they do in one). When the cell ends,
what it printed, with what was typed, is its output as usual, and all of it is
one step for Undo. Programs that draw on the whole screen (`vim`, `top`) are not
for a cell.

On Windows, `python` in a bash or PowerShell cell is the Python Jotter ships
with when the only other one is the Microsoft Store's "install Python" stub.
bash takes `\` for an escape, so write Windows paths there as `C:/Users/...`
(or `/c/Users/...`).

Help > Check for Updates asks GitHub whether a newer release is out. The
Windows installer and the AppImage then fetch it, check it against the
release's `SHA256SUMS`, and put it in their own place;
a build from source or an unpacked tarball is shown the download page. Nothing
is asked of the network before that is chosen.

The list down the left side shows every shortcut the menus have. Its close
button or View > Keyboard Shortcuts hides it, and Jotter remembers that. The
list down the right side shows the libraries the Python behind the cells can
`import`, with their versions: the ones installed, then the ones every Python
comes with. Type in its box to find one; View > Libraries hides it.

The font box in the toolbar (or Format > Font) sets the whole document in one of
a few faces that are part of Jotter: Roboto, Atkinson Hyperlegible, EB Garamond,
Source Serif, Computer Modern (the LaTeX look: text and formulas then match),
Courier Prime and Comic Relief. The choice is saved in the document and goes
into the PDF or HTML exported from it, on any machine. A new document starts in
the face picked last.

Script > Script Mode makes the document a screenplay: Courier, sixty letters to
the line, and paragraphs that are scene headings, action, who speaks, how (a
parenthetical), what they say, and transitions. Enter goes on to what usually
comes next (what is said after who says it, action after that), and Tab changes
what an empty line is: action, who speaks, a transition, a scene heading. At the
end of a line Tab starts the other thing: who speaks after action, a
parenthetical after a name or a speech. `int.` or `ext.` starts a scene heading,
names and headings are put in capitals, and a name or place that has been used
is offered again (Tab takes it). Ctrl+1 to Ctrl+6, or the style box, make the
line any of the six. Exported, it is laid out as a screenplay is on paper.

An existing `.md` opens as a document (File > Open, or `jotter file.md`). To pull
one into the document you are in: File > Import, or drop the file on the page
(dropped on an empty window, it opens instead).

View > Storyboard opens a strip of frames down the right side, to sketch in
beside the writing. A frame belongs to a line: put the cursor on the line and
press Add Frame (or Ctrl+Alt+F), then doodle in it with the mouse. There are
five inks, three widths, and an eraser that takes out the strokes it touches;
each stroke is one step for Ctrl+Z. A frame stays with its line while the text
around it changes, travels with the line when that is cut and pasted, and goes
when the line is deleted or the frame's x is clicked. The page shows every
frame small in its right margin, beside its line; a click there brings the
frame up, and a click on the text above a frame goes to its line. A whole cell
has one frame, so does a speech in a script, and a table has none. The drawings are saved in the document;
they are not in what is exported.

## The file

`notes.md` is ordinary Markdown; pictures live beside it in `notes.assets/`.
Its saves are in `.notes.history/`, which is a git repository with a commit for
each (`git --git-dir=.notes.history log`); Jotter needs no git to write or read it.
Any other file's saves are under its whole name (`.notes.txt.history/` for
`notes.txt`), so two files with one name before the dot never share them.

````
```python                 a cell
print(6 * 7)
```

```output                 what it printed (```error for a traceback)
42
```

![output](notes.assets/out-3fa1c2d4e5f6.png)     a figure a cell produced

<!--cell python           a cell whose code is hidden
plt.plot(x, y)
-->

$e^{i\pi} = -1$           math, inline or $$display$$

<!--storyboard k6:120,80,131,92 r3:300,200-->
                          the storyboard frame of the line above it. One word a
                          stroke: ink (k the paper's own, r, b, g, y) and width,
                          then the x,y it went through on a 640 by 360 sheet

<!--font: EB Garamond-->  the font the document is set in (last line; none for the default)
````

A screenplay ends in `<!--script-->`, and is otherwise written as
[Fountain](https://fountain.io) writes one:

````
INT. KITCHEN - NIGHT      a scene heading (.ANYTHING ELSE, with a full stop before it)

Rain on the window.       action

MARA                      who speaks, with what they say right under it
(not looking up)          how
You're late.

CUT TO:                   a transition (> ANYTHING NOT ENDING IN TO:)
````

Opening a document never runs anything; outputs are stored in the file.

## Source

| | |
| --- | --- |
| `src/model.*` | what a block is (code, output, heading...) and the spacing that follows from it |
| `src/markdown.*` | Markdown reader (md4c) and self-checking writer |
| `src/editor.cpp` | typing, mouse, clipboard, painting |
| `src/editor_commands.cpp` | what menus and shortcuts do; running cells |
| `src/render.*` | theme, syntax colours (KSyntaxHighlighting), spelling (hunspell) |
| `src/objects.*` | figures, formulas and hidden cells inside the text |
| `src/history.*` | the saves of a document, kept beside it as a git repository |
| `src/storyboard.*` | the storyboard panel: frames to draw in, the pens |
| `src/kernel.*`, `data/kernel_worker.py` | running cells; the Python session |
| `src/askpass.*` | Jotter as the askpass program of a cell's ssh, git and sudo -A |
| `src/meme.*`, `data/meme_worker.py` | Insert > Meme: the words drawn on, the templates fetched |
| `src/photo.*` | Insert > Photo; drawing and writing on a picture, kept as a layer beside it |
| `src/claudepanel.*`, `src/sideclaude.*` | Claude in a window of its own; a second one to ask on the side, which reads and changes nothing |
| `src/mathtex.*`, `data/mathtext_worker.py` | formulas to images: LaTeX, or matplotlib where there is none |
| `src/exporter.*`, `src/pdfhelper.cpp` | HTML and PDF export |
| `src/mainwindow.*` | window, menus, files, crash recovery |
| `packaging/` | the AppImage build, and the Windows installer (`packaging/windows/`) |
| `data/icons/` | Breeze icons (LGPL), used where the desktop's theme lacks one |
| `data/fonts/` | the text faces, built into the program; each folder has its licence (SIL Open Font License) |

## Licence

Jotter is under the Anarchist Open-Source Commitment (AOSC) v0.3: free for
people, cooperatives, small businesses, nonprofits, schools, researchers and
public agencies; companies that are publicly traded, valued at a billion
dollars or more, or managing ten billion or more may use it only by releasing
what they build on it under the same terms and saying publicly that they use
it. The whole of it is in [`LICENSE`](LICENSE).

That is Jotter's own source. What it is shipped with (Qt, Python, the fonts and
the rest) stays under its own licences, listed in
[`THIRD-PARTY.md`](THIRD-PARTY.md), and the small PDF helper
(`src/pdfhelper.cpp`) is under the MIT licence. Contributions are taken under
the [Developer Certificate of Origin](https://developercertificate.org)
(`git commit -s`), as the licence asks.

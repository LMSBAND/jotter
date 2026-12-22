#!/usr/bin/env python3
"""Jotter's Python kernel: one long-lived process, one shared namespace.

Runs as a plain script under whatever Python the user points Jotter at, so it
uses the standard library only.

  stdin    one JSON request per line:
             {"op": "exec", "id": n, "code": "...", "figdir": "/path"}
             {"op": "exec", "id": n, "lang": "sql", "code": "..."}
             {"op": "chdir", "path": "/path"}
             {"op": "env", "set": {"NAME": "value"}, "unset": ["NAME"]}
             {"op": "interrupt"}        (Windows; elsewhere Jotter sends SIGINT)
             {"op": "input", "text": "..."}  a line typed in, for input() or getpass()
             {"op": "input", "eof": true}    Ctrl+D: nothing more is coming
             {"op": "eval", "id": n, "exprs": ["..."]}   the live values in the text
  stdout   whatever the cell prints (stderr is merged in by the parent),
           interleaved with control records of the form  \\x1e<token>{json}\\n
           (the token is JOTTER_KERNEL_TOKEN, from Jotter):
             {"type": "image", "name": "out-<hash>.png"}   written into figdir
             {"type": "error", "text": "traceback…"}
             {"type": "done", "id": n, "ok": bool}
             {"type": "input", "secret": bool}           the cell waits for a line
             {"type": "values", "values": [{"ok": bool, "text": "..."}]}   (eval) before its done
"""
import ast
import hashlib
import importlib.abc
import importlib.util
import io
import json
import linecache
import os
import sys
import time
import traceback

# A control record starts with \x1e and then this session's token, which
# Jotter makes up: a cell that prints \x1e does not start one by mistake.
MARK = "\x1e" + os.environ.pop("JOTTER_KERNEL_TOKEN", "")
DPI = 192           # 2x the 96 px/inch the page is laid out at, so plots stay crisp
FIGDIR = "."
_out = sys.stdout


def send(**msg):
    sys.stdout.flush()
    sys.stderr.flush()
    _out.write(MARK + json.dumps(msg) + "\n")
    _out.flush()


# ---- figures ---------------------------------------------------------------

def store_png(data):
    """Keep a picture beside the document; gives back its name there."""
    name = "out-" + hashlib.sha1(data).hexdigest()[:12] + ".png"
    path = os.path.join(FIGDIR, name)
    if not os.path.exists(path):
        os.makedirs(FIGDIR, exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
    return name


def emit_image(data):
    send(type="image", name=store_png(data))


def emit_figure(fig):
    if len(fig.get_children()) <= 1:      # just the background: nothing was drawn
        return
    buf = io.BytesIO()
    fig.savefig(buf, format="png", dpi=DPI, bbox_inches="tight")
    emit_image(buf.getvalue())


def flush_figures():
    """Show every open matplotlib figure, then close them (notebook behaviour)."""
    plt = sys.modules.get("matplotlib.pyplot")
    if plt is None:
        return
    for num in plt.get_fignums():
        emit_figure(plt.figure(num))
    plt.close("all")


class _Backend(importlib.abc.MetaPathFinder, importlib.abc.Loader):
    """Provides the `jotter_mpl` matplotlib backend on demand: Agg rendering,
    with plt.show() sending figures to the document instead of opening a window.
    Built lazily so matplotlib is only imported if the user imports it."""

    def find_spec(self, name, path=None, target=None):
        if name == "jotter_mpl":
            return importlib.util.spec_from_loader(name, self)
        return None

    def create_module(self, spec):
        return None

    def exec_module(self, module):
        from matplotlib.backend_bases import FigureManagerBase
        from matplotlib.backends.backend_agg import FigureCanvasAgg
        module.FigureCanvas = FigureCanvasAgg
        module.FigureManager = FigureManagerBase
        module.show = lambda *args, **kwargs: flush_figures()


# ---- showing values --------------------------------------------------------

def _is_mpl(value):
    if isinstance(value, (list, tuple)):
        return bool(value) and all(_is_mpl(v) for v in value)
    return type(value).__module__.split(".")[0] == "matplotlib"


def show(value):
    """What a notebook does with a cell's last expression."""
    if hasattr(value, "savefig") and hasattr(value, "get_axes"):       # a Figure
        emit_figure(value)
        plt = sys.modules.get("matplotlib.pyplot")
        if plt is not None:
            plt.close(value)
        return
    if _is_mpl(value):          # plt.plot(...) returns artists; their repr is noise
        return
    png = getattr(value, "_repr_png_", None)
    if callable(png):
        try:
            data = png()
        except Exception:
            data = None
        if data:
            emit_image(data)
            return
    print(repr(value))


def display(*values):
    for v in values:
        show(v)


# ---- !commands -------------------------------------------------------------

def shell(command):
    """Run a `!command` line; what it prints goes where print() goes."""
    import subprocess
    if os.name != "nt":
        subprocess.run(command, shell=True)
        importlib.invalidate_caches()       # it may have installed something (!pip install): import finds it now
        return
    # Windows: commands print in whichever code page they please, and waiting
    # for one cannot be interrupted. So read what it prints and pass that on as
    # text, and wait in short steps.
    import threading
    proc = subprocess.Popen(command, shell=True, stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def relay():
        for raw in proc.stdout:
            try:
                text = raw.decode("utf-8")
            except UnicodeDecodeError:
                text = raw.decode("oem", "replace")
            sys.stdout.write(text.replace("\r\n", "\n"))

    reader = threading.Thread(target=relay, daemon=True)
    reader.start()
    try:
        while proc.poll() is None:
            time.sleep(0.02)
    except BaseException:       # stopped: take down the command and whatever it started
        if subprocess.call(["taskkill", "/F", "/T", "/PID", str(proc.pid)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL):
            proc.kill()
        raise
    finally:
        reader.join(1)          # (something it left running may keep the pipe open: do not wait for that)


# ---- running cells ---------------------------------------------------------

def _statement_starts(code):
    """Does a new statement start after `code`? Not when it leaves a bracket,
    a string or a backslash continuation open (then `!= b)` is the rest of a
    comparison, and `!` the text of a string)."""
    import tokenize
    try:
        for _ in tokenize.generate_tokens(io.StringIO(code).readline):
            pass
    except (tokenize.TokenError, SyntaxError):
        return False
    except Exception:
        pass
    return True


class _Shown(BaseException):
    """An error that has been sent already (run_file): the cell failed, and says no more."""


def run_file(path, ns):
    """`%run file.py`: the file's code, run as a cell's is: in the session, and
    with its last expression shown. (What a cell that was frozen as a file is.)"""
    path = os.path.expanduser(path.strip().strip("\"'"))
    try:
        with open(path, encoding="utf-8") as f:
            code = preprocess(f.read())
        tree = ast.parse(code, path, "exec")
        last = None
        if tree.body and isinstance(tree.body[-1], ast.Expr) and not code.rstrip().endswith(";"):
            last = ast.Expression(tree.body.pop().value)
        exec(compile(tree, path, "exec"), ns)
        if last is not None:
            value = eval(compile(last, path, "eval"), ns)
            if value is not None:
                ns["_"] = value
                show(value)
    except Exception:
        etype, exc, tb = sys.exc_info()
        while tb is not None and tb.tb_frame.f_code.co_filename != path:
            tb = tb.tb_next       # from the file's own lines on
        send(type="error", text="".join(traceback.format_exception(etype, exc, tb)).rstrip())
        raise _Shown()


def preprocess(code):
    """Accept the notebook-isms people paste most: `!shell command` lines,
    `%matplotlib inline` and `%run file.py`. Only where a statement starts, and
    only when the cell is not Python as it is."""
    try:
        ast.parse(code)
        return code
    except SyntaxError:
        pass
    lines = []
    for line in code.split("\n"):
        body = line.lstrip()
        indent = line[:len(line) - len(body)]
        if body.startswith("!") or body.startswith("%matplotlib") or body.startswith("%pip ") or body.startswith("%run "):
            if _statement_starts("\n".join(lines) + "\n" if lines else ""):
                if body.startswith("!") or body.startswith("%pip "):
                    line = "%s__import__('__main__').shell(%r)" % (indent, body[1:])
                elif body.startswith("%run "):
                    line = "%s__import__('__main__').run_file(%r, globals())" % (indent, body[5:])
                else:
                    line = indent + "pass"
        lines.append(line)
    return "\n".join(lines)


def run_cell(code, n, ns):
    name = "<cell %d>" % n
    code = preprocess(code)
    linecache.cache[name] = (len(code), None, code.splitlines(True), name)
    ok = True
    try:
        tree = ast.parse(code, name, "exec")
        last = None
        if tree.body and isinstance(tree.body[-1], ast.Expr) and not code.rstrip().endswith(";"):
            last = ast.Expression(tree.body.pop().value)
        exec(compile(tree, name, "exec"), ns)
        if last is not None:
            value = eval(compile(last, name, "eval"), ns)
            if value is not None:
                ns["_"] = value
                show(value)
    except SystemExit:
        pass
    except _Shown:
        ok = False
    except BaseException:
        ok = False
        etype, exc, tb = sys.exc_info()
        while tb is not None and not tb.tb_frame.f_code.co_filename.startswith("<cell"):
            tb = tb.tb_next       # hide the kernel's own frames
        send(type="error", text="".join(traceback.format_exception(etype, exc, tb)).rstrip())
    try:
        flush_figures()
    except Exception:
        ok = False
        send(type="error", text=traceback.format_exc().rstrip())
    return ok


# ---- SQL cells -------------------------------------------------------------
# A sql cell runs in this process too, so it and the Python cells can hand
# things to each other: a query's rows are `_` in Python, and :name in a query
# is the Python variable of that name. A line `.open file`, as in the sqlite3
# shell, picks the database for that cell and the ones after it.

SHOWN_ROWS = 50
_databases = {}


class Rows(list):
    """What a query gave back: a list of rows. rows.columns has the column
    names and rows["name"] is one column, as a list."""

    def __init__(self, rows=(), columns=()):
        super().__init__(rows)
        self.columns = list(columns)

    def __getitem__(self, key):
        if isinstance(key, str):
            if key not in self.columns:
                raise KeyError(key)
            i = self.columns.index(key)
            return [row[i] for row in self]
        return super().__getitem__(key)

    def __repr__(self):
        def cell(value):
            if value is None:
                return "NULL"
            if isinstance(value, bytes):
                return "<%d bytes>" % len(value)
            return str(value).replace("\n", " ")

        shown = [[cell(v) for v in row] for row in self[:SHOWN_ROWS]]
        widths = [max([len(str(name))] + [len(row[i]) for row in shown]) for i, name in enumerate(self.columns)]
        right = [bool(self) and all(isinstance(row[i], (int, float)) or row[i] is None for row in self[:SHOWN_ROWS])
                 for i in range(len(self.columns))]

        def line(cells):
            return "  ".join(c.rjust(w) if r else c.ljust(w) for c, w, r in zip(cells, widths, right)).rstrip()

        lines = [line([str(name) for name in self.columns]), line(["-" * w for w in widths])]
        lines += [line(row) for row in shown]
        if len(self) > SHOWN_ROWS:
            lines.append("... %d rows in all" % len(self))
        return "\n".join(lines)


class _Variables(dict):
    """:name in a query, looked up among the Python variables."""

    def __init__(self, ns):
        super().__init__()
        self.ns = ns

    def __getitem__(self, name):
        value = self.ns[name]
        if type(value).__module__ == "numpy" and hasattr(value, "item"):
            value = value.item()        # a numpy number is not one of SQLite's types
        return value


def database():
    """The database sql cells talk to: the SQLite file named by the DATABASE
    environment variable, or without one a scratch database that lasts as long
    as this session."""
    import sqlite3
    name = os.environ.get("DATABASE", "").strip()
    path = os.path.abspath(os.path.expanduser(name)) if name else ":memory:"
    conn = _databases.get(path)
    if conn is None:
        conn = _databases[path] = sqlite3.connect(path)
        conn.set_progress_handler(lambda: 0, 20000)     # gives Stop a way into a long query
    return conn


def dot_commands(code):
    """Act on the `.open file` lines of a cell; gives back the SQL without them."""
    lines = []
    for line in code.split("\n"):
        word = line.strip()
        if word.startswith(".") and word[1:2].isalpha():
            command, _, name = word.partition(" ")
            if command != ".open":
                raise ValueError("A sql cell knows one dot command, .open file (not %s)." % command)
            name = name.strip()
            if len(name) >= 2 and name[0] == name[-1] and name[0] in "\"'":
                name = name[1:-1]
            if name:
                os.environ["DATABASE"] = name
            else:
                os.environ.pop("DATABASE", None)        # back to the scratch database
            line = ""
        lines.append(line)
    return "\n".join(lines)


def statements(code):
    import sqlite3
    parts = code.split(";")
    text = ""
    for i, part in enumerate(parts):
        text += part + (";" if i < len(parts) - 1 else "")
        if sqlite3.complete_statement(text):
            yield text
            text = ""
    if text.strip():
        yield text


def run_sql(code, ns):
    try:
        import sqlite3
    except ImportError:
        send(type="error", text="This Python has no sqlite3 module, which sql cells need.")
        return False
    try:
        code = dot_commands(code)
    except ValueError as e:
        send(type="error", text=str(e))
        return False
    conn = None
    try:
        conn = database()
        for statement in statements(code):
            if not statement.strip(" \t\r\n;"):
                continue
            cursor = conn.execute(statement, _Variables(ns))
            if cursor.description is not None:
                ns["_"] = Rows(cursor.fetchall(), [d[0] for d in cursor.description])
                print(repr(ns["_"]))
        conn.commit()
        return True
    except sqlite3.Error as e:
        if conn is not None:
            conn.rollback()
        send(type="error", text="%s: %s" % (type(e).__name__, e))
        return False


# ---- requests --------------------------------------------------------------

def parse(line):
    try:
        req = json.loads(line)
    except ValueError:
        return {}
    return req if isinstance(req, dict) else {}


class WindowsInbox:
    """Windows cannot signal a busy process. There Jotter asks for an interrupt
    on the control channel, a thread reads that channel while the cell runs,
    and the interrupt is raised from in here."""

    def __init__(self, ctrl):
        import queue
        import threading
        self.lines = queue.Queue()
        self.lock = threading.Lock()
        self.busy = False
        threading.Thread(target=self.read, args=(ctrl,), daemon=True).start()

    def read(self, ctrl):
        import signal
        interrupt = getattr(signal, "raise_signal", None)
        if interrupt is None:               # Python before 3.8
            import _thread
            interrupt = lambda signum: _thread.interrupt_main()
        for line in iter(ctrl.readline, ""):
            if parse(line).get("op") == "interrupt":
                with self.lock:
                    if self.busy:           # between cells there is nothing to stop
                        interrupt(signal.SIGINT)
            else:
                self.lines.put(line)
        self.lines.put("")                  # Jotter has gone

    def readline(self):
        import queue
        while True:     # (in short waits: Stop's KeyboardInterrupt can only land between them)
            try:
                return self.lines.get(timeout=0.1)
            except queue.Empty:
                pass

    def start(self):
        with self.lock:
            self.busy = True

    def finish(self):
        # The cell is over. No interrupt may be raised from here on, and one
        # raised a moment ago has to land now rather than on the next request.
        while True:
            try:
                with self.lock:
                    self.busy = False
                for _ in range(10):
                    pass
                return
            except KeyboardInterrupt:
                pass


_readline = None     # (main's) the next line from Jotter


def apply(req):
    """The requests that are not a cell, whenever they come."""
    op = req.get("op")
    if op == "chdir":
        try:
            os.chdir(req.get("path", "."))
        except OSError:
            pass
    elif op == "env":
        for name in req.get("unset") or []:
            os.environ.pop(name, None)
        os.environ.update(req.get("set") or {})


def ask(prompt="", secret=False):
    """input() and getpass() in a cell: the line is typed into the cell's
    output in Jotter, which sends it here. What is typed shows after the
    prompt, as in a terminal; a password does not."""
    sys.stdout.write(str(prompt))
    sys.stdout.flush()
    sys.stderr.flush()
    send(type="input", secret=bool(secret))
    while True:
        line = _readline()
        if not line:
            raise EOFError
        req = parse(line)
        if req.get("op") == "input":
            break
        apply(req)
    if req.get("eof"):
        sys.stdout.write("\n")
        raise EOFError
    text = str(req.get("text", ""))
    sys.stdout.write(("" if secret else text) + "\n")
    sys.stdout.flush()
    return text


def shown(value):
    """A value as a live value in the text shows it: on one line, a number
    without a tail of digits nobody asked for. For more than that, the
    expression formats it itself (f"{total:,.2f}")."""
    if getattr(value, "shape", None) == () and callable(getattr(value, "item", None)):
        try:
            value = value.item()        # a numpy number
        except Exception:
            pass
    if isinstance(value, float) and not isinstance(value, bool):
        text = str(int(value)) if value.is_integer() and abs(value) < 1e15 else format(value, ".6g")
    else:
        text = str(value)
    text = " ".join(text.split())
    return text if len(text) <= 300 else text[:299] + "…"


def picture(value):
    """A value as a PNG, if it is a picture: a matplotlib figure (one that
    has something drawn on it), or anything a notebook would show as one."""
    if hasattr(value, "savefig") and hasattr(value, "get_axes"):
        if len(value.get_children()) <= 1:
            return None
        buf = io.BytesIO()
        value.savefig(buf, format="png", dpi=DPI, bbox_inches="tight")
        return buf.getvalue()
    png = getattr(value, "_repr_png_", None)
    if callable(png) and not isinstance(value, type):
        try:
            return png() or None
        except Exception:
            return None
    return None


# ---- what the Python session and the R one have of each other's ----------------
# Each can say what it has that the other could use: numbers, text, true and
# false, lists of those, dicts of those by name, and tables. Asked for when
# live values are worked out, so that one can use names from both.
# A table goes as {"__frame__": [[column, [values...]], ...]}.

LEND_MOST = 10000       # members of a list, cells of a table: more than that is not lent


def lendable(value, depth=0):
    """value as JSON can hold it; raises ValueError if it is not something to lend."""
    if value is None or isinstance(value, (bool, str)):
        if isinstance(value, str) and len(value) > LEND_MOST:
            raise ValueError
        return value
    if isinstance(value, int):
        return value if abs(value) < 2 ** 53 else float(value)
    if isinstance(value, float):
        return value if value == value and abs(value) != float("inf") else None
    if getattr(value, "shape", None) == () and callable(getattr(value, "item", None)):
        return lendable(value.item(), depth)                    # a numpy number
    if depth > 3:
        raise ValueError
    columns, shape = getattr(value, "columns", None), getattr(value, "shape", None)
    if columns is not None and shape is not None and callable(getattr(value, "to_dict", None)):     # a table (pandas)
        if len(shape) != 2 or shape[0] * shape[1] > LEND_MOST:
            raise ValueError
        return {"__frame__": [[str(name), lendable(value[name].tolist(), depth + 1)] for name in columns]}
    if callable(getattr(value, "tolist", None)) and getattr(value, "ndim", None) == 1:
        value = value.tolist()                                  # a numpy vector, a pandas column
    if isinstance(value, (list, tuple)):
        if len(value) > LEND_MOST:
            raise ValueError
        return [lendable(v, depth + 1) for v in value]
    if isinstance(value, dict):
        if len(value) > 1000 or not all(isinstance(k, str) for k in value):
            raise ValueError
        return {k: lendable(v, depth + 1) for k, v in value.items()}
    raise ValueError


def lend(ns):
    out = {}
    for name, value in list(ns.items()):
        if name.startswith("_") or name in ("display",) or callable(value) or type(value).__name__ == "module":
            continue
        try:
            out[name] = lendable(value)
        except Exception:
            pass
    return out


def borrowed(value):
    """What the R session lent, as Python has it: a table is a pandas one where there is pandas."""
    if isinstance(value, dict) and list(value) == ["__frame__"]:
        columns = {name: values if isinstance(values, list) else [values] for name, values in value["__frame__"]}
        try:
            import pandas
            return pandas.DataFrame(columns)
        except Exception:
            return columns
    if isinstance(value, dict):
        return {k: borrowed(v) for k, v in value.items()}
    return value


def evaluate(exprs, ns, given=None):
    # What the other session lent stands in where this one has nothing by that name.
    scope = {name: borrowed(value) for name, value in (given or {}).items() if name not in ns}
    out = []
    for expr in exprs:
        try:
            value = eval(expr, ns, scope) if scope else eval(expr, ns)
            data = picture(value)
            if data:
                out.append({"ok": True, "image": store_png(data)})
                continue
            out.append({"ok": True, "text": shown(value)})
        except Exception as e:
            out.append({"ok": False, "text": "%s: %s" % (type(e).__name__, e)})
    return out


def main():
    global FIGDIR, _readline
    # Keep the control channel to ourselves: the cell sees an empty stdin.
    ctrl = os.fdopen(os.dup(0), "r", encoding="utf-8")
    null = os.open(os.devnull, os.O_RDONLY)
    os.dup2(null, 0)
    os.close(null)
    inbox = None
    if os.name == "nt":
        inbox = WindowsInbox(ctrl)
        for stream in (sys.stdout, sys.stderr):
            stream.reconfigure(newline="\n")    # print() ends lines the same way everywhere
    readline = inbox.readline if inbox else ctrl.readline
    _readline = readline
    import builtins
    import getpass
    builtins.input = lambda prompt="": ask(prompt)
    getpass.getpass = lambda prompt="Password: ", stream=None: ask(prompt, secret=True)

    here = os.path.normcase(os.path.dirname(os.path.abspath(__file__)))
    sys.path[:] = [""] + [p for p in sys.path if p and os.path.normcase(os.path.abspath(p)) != here]
    sys.meta_path.insert(0, _Backend())
    os.environ["MPLBACKEND"] = "module://jotter_mpl"

    ns = {"__name__": "__main__", "display": display}
    send(type="ready", pid=os.getpid(), python=sys.version.split()[0])
    n = 0
    while True:
        try:
            line = readline()
        except KeyboardInterrupt:
            continue
        if not line:
            break
        req = parse(line)
        op = req.get("op")
        if op == "exec":
            FIGDIR = req.get("figdir") or "."
            try:
                try:
                    if inbox:
                        inbox.start()
                    if req.get("lang") == "sql":
                        ok = run_sql(req.get("code", ""), ns)
                    else:
                        n += 1
                        ok = run_cell(req.get("code", ""), n, ns)
                finally:
                    if inbox:
                        inbox.finish()
            except KeyboardInterrupt:
                ok = False
                send(type="error", text="KeyboardInterrupt")
            send(type="done", id=req.get("id"), ok=ok)
        elif op == "eval":
            FIGDIR = req.get("figdir") or FIGDIR
            values, ok = [], True
            try:
                try:
                    if inbox:
                        inbox.start()
                    values = evaluate(req.get("exprs") or [], ns, req.get("given"))
                finally:
                    if inbox:
                        inbox.finish()
            except KeyboardInterrupt:
                ok = False
            send(type="values", values=values)
            send(type="done", id=req.get("id"), ok=ok)
        elif op == "lend":
            try:
                names = lend(ns)
            except Exception:
                names = {}
            send(type="lent", names=names)
            send(type="done", id=req.get("id"), ok=True)
        else:
            apply(req)


if __name__ == "__main__":
    main()

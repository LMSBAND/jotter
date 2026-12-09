#!/usr/bin/env python3
"""What this Python can import, for Jotter's Libraries panel. Prints one JSON object:

  {"python": "3.12.3",
   "installed": [[name, version, summary, package], ...],    what was added to this Python, by the name to import
                                                             (package: what pip calls what it came in)
   "builtin": [name, ...]}                                    what every Python comes with

  libraries_worker.py outdated [shipped]
      {"outdated": {package: newest version, ...}}      what pip could update. Where Jotter keeps the libraries it
      installs in a folder of its own (JOTTER_LIBRARIES), only those are asked about, and (shipped) those of the
      Python Jotter came with; elsewhere, everything this Python has. This one asks the network.

Standard library only.
"""
import json
import re
import sys


def outdated(shipped):
    import os
    import subprocess
    command = [sys.executable, "-m", "pip", "list", "--outdated", "--format=json", "--disable-pip-version-check"]
    own = os.environ.get("JOTTER_LIBRARIES")
    if own:
        command += ["--path", own]
        if shipped:
            import sysconfig
            command += ["--path", sysconfig.get_paths()["purelib"]]
    try:
        rows = json.loads(subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=120).stdout)
    except Exception:           # no pip, no network: nothing is known to be out of date
        rows = []
    return {re.sub(r"[-_.]+", "-", row["name"]).lower(): row["latest_version"] for row in rows}


def installed():
    try:
        from importlib import metadata
    except ImportError:         # Python before 3.8
        return []
    about = {}
    for dist in metadata.distributions():
        name = dist.metadata.get("Name")
        if name:
            about[name] = (dist.version or "", (dist.metadata.get("Summary") or "").strip())
    rows = {}
    try:
        tops = metadata.packages_distributions()        # import name -> what it came in (Python 3.10 on)
    except Exception:
        tops = {}
    placed = set()
    for top, dists in tops.items():
        placed.update(dists)
        if top.startswith("_") or not top.isidentifier():
            continue
        version, summary = about.get(dists[0], ("", ""))
        rows[top] = [top, version, summary, dists[0]]
    for name, (version, summary) in about.items():      # a package that does not say what it holds (the system's
        if name not in placed:                          # own often do not), or an older Python: the name it goes by
            rows.setdefault(name, [name, version, summary, name])
    return sorted(rows.values(), key=lambda row: row[0].lower())


if __name__ == "__main__":
    if sys.argv[1:2] == ["outdated"]:
        print(json.dumps({"outdated": outdated("shipped" in sys.argv[2:])}))
        sys.exit(0)
    builtin = sorted((n for n in getattr(sys, "stdlib_module_names", ()) if not n.startswith("_")), key=str.lower)
    print(json.dumps({"python": sys.version.split()[0], "installed": installed(), "builtin": builtin}))

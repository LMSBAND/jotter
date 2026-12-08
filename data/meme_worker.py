#!/usr/bin/env python3
"""Jotter's meme templates: the pictures memes are usually made on.

  meme_worker.py list CACHEDIR      the most used templates, from imgflip.com:
                                    a line per template as it arrives,
                                    name<TAB>width<TAB>height<TAB>path-of-the-picture

The list and the pictures are kept in CACHEDIR, and come from there for a week
before they are asked for again. Standard library only. On failure: the
reason on stderr and a non-zero exit.
"""
import concurrent.futures
import json
import os
import re
import sys
import time
import urllib.request

LIST = "https://api.imgflip.com/get_memes"
WEEK = 7 * 24 * 3600


def get(url):
    request = urllib.request.Request(url, headers={"User-Agent": "Jotter"})
    with urllib.request.urlopen(request, timeout=30) as reply:
        return reply.read()


def fresh(path):
    return os.path.exists(path) and time.time() - os.path.getmtime(path) < WEEK


def write(path, data):
    tmp = path + ".part"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)


def templates(cache):
    path = os.path.join(cache, "templates.json")
    if not fresh(path):
        reply = json.loads(get(LIST).decode("utf-8"))
        if not reply.get("success"):
            raise RuntimeError(reply.get("error_message") or "imgflip.com gave no list")
        write(path, json.dumps(reply["data"]["memes"]).encode("utf-8"))
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def picture(cache, meme):
    url = str(meme.get("url", ""))
    ext = os.path.splitext(url)[1].lower()
    if not url.startswith("https://") or ext not in (".jpg", ".jpeg", ".png", ".gif"):
        return None
    name = re.sub(r"[^A-Za-z0-9]", "", str(meme.get("id", ""))) or "x"
    path = os.path.join(cache, name + ext)
    if not os.path.exists(path):
        write(path, get(url))
    return path


def main():
    if len(sys.argv) != 3 or sys.argv[1] != "list":
        sys.exit(__doc__)
    cache = sys.argv[2]
    os.makedirs(cache, exist_ok=True)
    memes = templates(cache)
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        jobs = [(m, pool.submit(picture, cache, m)) for m in memes]
        for meme, job in jobs:          # in the list's order: the most used first
            try:
                path = job.result()
            except Exception:
                continue                # that one picture could not be had: the rest still can
            if path:
                name = " ".join(str(meme.get("name", "")).split())
                print("%s\t%s\t%s\t%s" % (name, meme.get("width", 0), meme.get("height", 0), path), flush=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as e:      # no network, the site is down...
        sys.exit("%s: %s" % (type(e).__name__, e))

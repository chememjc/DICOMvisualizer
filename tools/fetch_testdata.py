#!/usr/bin/env python3
"""Re-download the public DICOM test data listed in tools/testdata_items.json.

Standard library only.  Data goes to <repo>/testdata/<alias>/ (git-ignored).
The dataset table lives in tools/testdata_items.json and must stay consistent
with testdata/MANIFEST.md (which carries licence/citation details per entry).

Usage:
  fetch_testdata.py --list                 list entries, size and status
  fetch_testdata.py                        download everything missing
  fetch_testdata.py --only ALIAS [...]     download only the given alias(es)
  fetch_testdata.py --dry-run              show what would be downloaded
  fetch_testdata.py --verify               re-hash existing items (no download)
  fetch_testdata.py --record               store hashes that are still empty
                                           in the JSON (maintainer use)

TCIA items are fetched one series at a time from the public NBIA REST API
(getImage?SeriesInstanceUID=...), which returns a zip.  Downloaded content is
treated as untrusted data: it is only written to disk, never executed.  The
per-series "sha256" is the sha256 of the sorted list of per-file sha256 values
(one per line), which does not depend on zip packaging or file names.
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
import time
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ITEMS_JSON = os.path.join(HERE, "testdata_items.json")
DEFAULT_ROOT = os.path.join(os.path.dirname(HERE), "testdata")
NBIA = "https://services.cancerimagingarchive.net/nbia-api/services/v1/getImage?SeriesInstanceUID="
UA = "dicomviewer-testdata-fetch/1.0"
MARKER = ".complete"


def load():
    with open(ITEMS_JSON, "r", encoding="ascii") as f:
        return json.load(f)


def save(data):
    tmp = ITEMS_JSON + ".tmp"
    with open(tmp, "w", encoding="ascii") as f:
        json.dump(data, f, indent=1, ensure_ascii=True)
        f.write("\n")
    os.replace(tmp, ITEMS_JSON)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def content_hash(dirpath):
    hs = sorted(sha256_file(os.path.join(dirpath, n)) for n in os.listdir(dirpath)
                if not n.startswith("."))
    return hashlib.sha256(("\n".join(hs) + "\n").encode("ascii")).hexdigest(), len(hs)


def has_dicm(path):
    with open(path, "rb") as f:
        f.seek(128)
        return f.read(4) == b"DICM"


def series_dir(root, alias, idx, s):
    return os.path.join(root, alias, "s%02d_%s" % (idx + 1, s["uid"][-8:]))


def dir_size(path):
    total = 0
    for base, _d, files in os.walk(path):
        for n in files:
            total += os.path.getsize(os.path.join(base, n))
    return total


def human(n):
    for u in ("B", "KB", "MB", "GB"):
        if n < 1024 or u == "GB":
            return "%.1f %s" % (n, u) if u != "B" else "%d B" % n
        n /= 1024.0




def item_status(root, item):
    """Return (state, detail): state in 'ok', 'missing', 'incomplete'."""
    base = os.path.join(root, item["alias"])
    if not os.path.isfile(os.path.join(base, MARKER)):
        return ("missing" if not os.path.isdir(base) else "incomplete"), ""
    if item["type"] == "tcia":
        for i, s in enumerate(item["series"]):
            d = series_dir(root, item["alias"], i, s)
            if not os.path.isdir(d):
                return "incomplete", "no dir for series %d" % (i + 1)
            n = len([x for x in os.listdir(d) if not x.startswith(".")])
            if n != s["images"]:
                return "incomplete", "series %d has %d/%d files" % (i + 1, n, s["images"])
    else:
        for fe in item["files"]:
            if not os.path.isfile(os.path.join(base, fe["name"])):
                return "incomplete", "missing " + fe["name"]
    return "ok", human(dir_size(base))


def http_get(url, dest, retries=4):
    last = None
    for attempt in range(retries):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": UA})
            with urllib.request.urlopen(req, timeout=300) as r, open(dest, "wb") as out:
                shutil.copyfileobj(r, out, 1 << 20)
            return
        except Exception as e:  # network errors: retry with backoff
            last = e
            time.sleep(2 * (attempt + 1))
    raise RuntimeError("download failed: %s (%s)" % (url, last))


def fetch_series(root, item, idx, s, record, verify_only=False):
    alias = item["alias"]
    dest = series_dir(root, alias, idx, s)
    tmp = dest + ".partial"
    if os.path.isdir(tmp):
        shutil.rmtree(tmp)
    os.makedirs(tmp)
    zpath = os.path.join(tmp, ".download.zip")
    http_get(NBIA + s["uid"], zpath)
    zsha = sha256_file(zpath)
    n = 0
    with zipfile.ZipFile(zpath) as z:
        for info in z.infolist():
            if info.is_dir():
                continue
            name = os.path.basename(info.filename.replace("\\", "/"))
            if not name or name.startswith(".") or ".." in name:
                continue
            if name.upper() == "LICENSE":
                name = "TCIA_LICENSE.txt"  # kept for reference, not counted below
            with z.open(info) as src, open(os.path.join(tmp, name), "wb") as out:
                shutil.copyfileobj(src, out, 1 << 20)
            n += 1
    lic = os.path.join(tmp, "TCIA_LICENSE.txt")
    if os.path.exists(lic):
        os.replace(lic, os.path.join(tmp, ".TCIA_LICENSE.txt"))
    os.remove(zpath)
    for name in os.listdir(tmp):
        if name.startswith("."):
            continue
        if not has_dicm(os.path.join(tmp, name)):
            raise RuntimeError("%s/%s: no DICM preamble" % (alias, name))
    chash, cnt = content_hash(tmp)
    if cnt != s["images"]:
        raise RuntimeError("%s series %d: got %d files, expected %d" % (alias, idx + 1, cnt, s["images"]))
    if s.get("sha256") and s["sha256"] != chash:
        raise RuntimeError("%s series %d: content hash mismatch" % (alias, idx + 1))
    if record and not s.get("sha256"):
        s["sha256"] = chash
        s["zip_sha256_at_download"] = zsha
    if os.path.isdir(dest):
        shutil.rmtree(dest)
    os.rename(tmp, dest)


def fetch_files(root, item, record):
    base = os.path.join(root, item["alias"])
    for fe in item["files"]:
        dest = os.path.join(base, fe["name"])
        if os.path.isfile(dest):
            if not fe.get("sha256") or sha256_file(dest) == fe["sha256"]:
                continue
        tmp = dest + ".partial"
        http_get(fe["url"], tmp)
        if not has_dicm(tmp):
            os.remove(tmp)
            raise RuntimeError("%s: not DICOM (no DICM preamble)" % fe["name"])
        h = sha256_file(tmp)
        if fe.get("sha256") and fe["sha256"] != h:
            os.remove(tmp)
            raise RuntimeError("%s: sha256 mismatch" % fe["name"])
        if record and not fe.get("sha256"):
            fe["sha256"] = h
        os.replace(tmp, dest)


def verify_item(root, item):
    base = os.path.join(root, item["alias"])
    bad = []
    if item["type"] == "tcia":
        for i, s in enumerate(item["series"]):
            d = series_dir(root, item["alias"], i, s)
            if not os.path.isdir(d):
                bad.append("series %d missing" % (i + 1))
                continue
            h, cnt = content_hash(d)
            if cnt != s["images"]:
                bad.append("series %d: %d/%d files" % (i + 1, cnt, s["images"]))
            elif s.get("sha256") and s["sha256"] != h:
                bad.append("series %d: hash mismatch" % (i + 1))
    else:
        for fe in item["files"]:
            p = os.path.join(base, fe["name"])
            if not os.path.isfile(p):
                bad.append(fe["name"] + " missing")
            elif fe.get("sha256") and sha256_file(p) != fe["sha256"]:
                bad.append(fe["name"] + " hash mismatch")
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--only", action="append", default=[], metavar="ALIAS")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--verify", action="store_true", help="re-hash existing items, no download")
    ap.add_argument("--record", action="store_true", help="store missing sha256 values into the JSON")
    ap.add_argument("--force", action="store_true", help="re-download even if complete")
    ap.add_argument("--root", default=DEFAULT_ROOT, help="testdata directory (default: %(default)s)")
    args = ap.parse_args()

    data = load()
    items = data["items"]
    known = {i["alias"] for i in items}
    for a in args.only:
        if a not in known:
            print("unknown alias: %s (see --list)" % a, file=sys.stderr)
            return 2
    sel = [i for i in items if not args.only or i["alias"] in args.only]

    if args.list:
        print("%-26s %-5s %-6s %-9s %-10s %s" % ("alias", "mod", "type", "files", "status", "title"))
        for i in sel:
            nfiles = sum(s["images"] for s in i["series"]) if i["type"] == "tcia" else len(i["files"])
            st, det = item_status(args.root, i)
            print("%-26s %-5s %-6s %-9d %-10s %s %s" % (i["alias"], i["modality"], i["type"], nfiles, st, i["title"], det))
        return 0

    if args.verify:
        rc = 0
        for i in sel:
            if not os.path.isdir(os.path.join(args.root, i["alias"])):
                print("%-26s not present" % i["alias"])
                continue
            bad = verify_item(args.root, i)
            print("%-26s %s" % (i["alias"], "OK" if not bad else "FAIL: " + "; ".join(bad)))
            rc |= 1 if bad else 0
        return rc

    os.makedirs(args.root, exist_ok=True)
    rc = 0
    for i in sel:
        alias = i["alias"]
        st, det = item_status(args.root, i)
        if st == "ok" and not args.force:
            print("%-26s skip (complete, %s)" % (alias, det))
            continue
        nfiles = sum(s["images"] for s in i["series"]) if i["type"] == "tcia" else len(i["files"])
        if args.dry_run:
            print("%-26s would download %d files (%s) [%s]" % (alias, nfiles, i["type"], st))
            continue
        print("%-26s downloading %d files ..." % (alias, nfiles), flush=True)
        try:
            base = os.path.join(args.root, alias)
            os.makedirs(base, exist_ok=True)
            mk = os.path.join(base, MARKER)
            if os.path.exists(mk):
                os.remove(mk)
            if i["type"] == "tcia":
                for k, s in enumerate(i["series"]):
                    d = series_dir(args.root, alias, k, s)
                    if os.path.isdir(d) and not args.force:
                        n = len([x for x in os.listdir(d) if not x.startswith(".")])
                        if n == s["images"]:
                            continue
                    fetch_series(args.root, i, k, s, args.record)
            else:
                fetch_files(args.root, i, args.record)
            with open(mk, "w") as f:
                f.write("complete\n")
            if args.record:
                save(data)
            print("%-26s done" % alias)
        except Exception as e:
            print("%-26s ERROR: %s" % (alias, e), file=sys.stderr)
            rc = 1
    return rc


if __name__ == "__main__":
    sys.exit(main())

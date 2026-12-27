#!/usr/bin/env python3
"""make_references.py - keep the literature references of the tissue presets in sync.

Source of truth: docs/research/threshold_sources.json ("references": key, authors, year,
title, journal, volume, pages, doi, pmid, url, supports).

  tools/make_references.py                 write docs/references.md (numbered reference list,
                                           with the preset defaults each reference supports)
  tools/make_references.py --sync-presets  rewrite the top-level "refs" array of every
                                           config/presets/*.json as full entries
                                           {key, citation, doi, pmid} of every key cited by
                                           its classes, window presets and normalization, and
                                           normalize the JSON layout (scalar arrays on one line)
  tools/make_references.py --check         exit 1 if docs/references.md or a preset "refs"
                                           array is out of date, or a cited key is unknown

The script and its output are 7-bit ASCII.
"""
import json
import os
import sys

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCES = os.path.join(TOP, "docs", "research", "threshold_sources.json")
PRESET_DIR = os.path.join(TOP, "config", "presets")
OUT_MD = os.path.join(TOP, "docs", "references.md")


def load_sources():
    with open(SOURCES) as f:
        d = json.load(f)
    refs = d["references"]
    return refs, {r["key"]: r for r in refs}


def citation(r):
    vp = r.get("volume") or ""
    if r.get("pages"):
        vp = (vp + ":" if vp else "") + r["pages"]
    title = r["title"].rstrip(".")
    s = "%s (%s). %s. %s" % (r["authors"], r["year"], title, r["journal"])
    if vp:
        s += " " + vp
    return s + "."


def none_if_missing(v):
    return v if v and v != "none" else None


def preset_files():
    return sorted(os.path.join(PRESET_DIR, f) for f in os.listdir(PRESET_DIR) if f.endswith(".json"))


def ref_keys(v):
    """Reference keys of a "refs" array (strings, or objects with a "key")."""
    out = []
    for r in v or []:
        if isinstance(r, str):
            out.append(r)
        elif isinstance(r, dict) and r.get("key"):
            out.append(r["key"])
    return out


def support_text(s):
    if isinstance(s, str):
        return s
    if isinstance(s, dict):
        vals = sorted(set(s.values()))
        return "/".join(vals)
    return ""


def usages(preset):
    """(key, description) for every reference cited by a preset (not its own "refs" list)."""
    pid = preset.get("id", "?")
    u = []
    norm = preset.get("normalization") or {}
    for k in ref_keys(norm.get("refs")):
        u.append((k, "%s: normalization (%s)" % (pid, norm.get("method", "?"))))
    for c in preset.get("classes", []):
        sup = support_text(c.get("support"))
        for k in ref_keys(c.get("refs")):
            u.append((k, "%s: class %s%s" % (pid, c["name"], " (%s)" % sup if sup else "")))
    for blk in ("ct_bone", "mr_bone"):
        b = preset.get(blk) or {}
        for k in ref_keys(b.get("refs")):
            u.append((k, "%s: %s (%s)" % (pid, blk, b.get("support", "?"))))
    for w in preset.get("window_presets", []):
        for k in ref_keys(w.get("refs")):
            u.append((k, "%s: window %s %g/%g (%s)" % (pid, w["name"], w["center"], w["width"], w.get("support", "?"))))
    return u


def fmt_json(v, ind=0):
    """JSON with 2-space indent; arrays of scalars and small objects of scalars on one line."""
    sp = "  " * ind
    if isinstance(v, dict):
        if not v:
            return "{}"
        if all(not isinstance(x, (dict, list)) for x in v.values()) and len(v) <= 4 and \
                len(json.dumps(v)) <= 80:
            return json.dumps(v)
        items = ['%s  %s: %s' % (sp, json.dumps(k), fmt_json(x, ind + 1)) for k, x in v.items()]
        return "{\n" + ",\n".join(items) + "\n" + sp + "}"
    if isinstance(v, list):
        if not v:
            return "[]"
        if all(not isinstance(x, (dict, list)) for x in v):
            one = json.dumps(v)
            if len(one) <= 100:
                return one
        items = [sp + "  " + fmt_json(x, ind + 1) for x in v]
        return "[\n" + ",\n".join(items) + "\n" + sp + "]"
    return json.dumps(v)


def synced_preset_text(path, byKey, errors):
    with open(path) as f:
        p = json.load(f)
    used = []
    for k, _ in usages(p):
        if k not in byKey:
            errors.append("%s: unknown reference key %s" % (os.path.basename(path), k))
        elif k not in used:
            used.append(k)
    order = list(byKey.keys())
    used.sort(key=order.index)
    entries = []
    for k in used:
        r = byKey[k]
        entries.append({"key": k, "citation": citation(r), "doi": none_if_missing(r.get("doi")),
                        "pmid": none_if_missing(r.get("pmid"))})
    p["refs"] = entries
    return fmt_json(p) + "\n"


def make_markdown(refs, byKey):
    uses = {}
    for path in preset_files():
        with open(path) as f:
            p = json.load(f)
        for k, d in usages(p):
            uses.setdefault(k, []).append(d)
    L = []
    L.append("# References")
    L.append("")
    L.append("Literature behind the default tissue thresholds, MR signal ratios and CT window presets.")
    L.append("Generated by `tools/make_references.py` from `docs/research/threshold_sources.json`; do not edit")
    L.append("by hand (run the script after changing the sources or a preset; `--check` is part of the")
    L.append("test suite). The citation metadata was verified against PubMed; see")
    L.append("`docs/research/threshold_sources.md` for the verification notes and `docs/tissue_thresholds.md`")
    L.append("for the tables of every default with its support label (direct, derived, convention,")
    L.append("local_calibration).")
    L.append("")
    L.append("Each entry lists the preset defaults that cite it (preset: class / window / normalization,")
    L.append("with the support label of the range), followed by what the source itself establishes.")
    L.append("")
    for i, r in enumerate(refs, 1):
        vp = r.get("volume") or ""
        if r.get("pages"):
            vp = (vp + ":" if vp else "") + r["pages"]
        line = "%d. **%s** -- %s (%s). %s. *%s*" % (i, r["key"], r["authors"], r["year"], r["title"].rstrip("."),
                                                   r["journal"])
        if vp:
            line += " %s" % vp
        line += "."
        doi = none_if_missing(r.get("doi"))
        pmid = none_if_missing(r.get("pmid"))
        line += " DOI: %s." % (doi if doi else "none")
        line += " PMID: %s." % (pmid if pmid else "none")
        if not doi and not pmid and none_if_missing(r.get("url")):
            line += " URL: %s" % r["url"]
        L.append(line)
        u = uses.get(r["key"], [])
        if u:
            L.append("   - Used by: " + "; ".join(u) + ".")
        else:
            L.append("   - Used by: no preset default (background source for the research notes).")
        L.append("   - Supports: " + r.get("supports", "").strip())
        L.append("")
    text = "\n".join(L).rstrip("\n") + "\n"
    text.encode("ascii")   # the generated markdown must stay ASCII
    return text


def main(argv):
    refs, byKey = load_sources()
    errors = []
    mode = argv[1] if len(argv) > 1 else ""
    if mode not in ("", "--sync-presets", "--check"):
        print(__doc__)
        return 2
    stale = []
    for path in preset_files():
        txt = synced_preset_text(path, byKey, errors)
        with open(path) as f:
            cur = f.read()
        if cur != txt:
            if mode == "--sync-presets":
                with open(path, "w") as f:
                    f.write(txt)
                print("updated %s" % os.path.relpath(path, TOP))
            else:
                stale.append(os.path.relpath(path, TOP))
    md = make_markdown(refs, byKey)
    cur = open(OUT_MD).read() if os.path.exists(OUT_MD) else ""
    if cur != md:
        if mode == "--check":
            stale.append(os.path.relpath(OUT_MD, TOP))
        else:
            with open(OUT_MD, "w") as f:
                f.write(md)
            print("wrote %s (%d references)" % (os.path.relpath(OUT_MD, TOP), len(refs)))
    for e in errors:
        print("error: " + e)
    if mode == "--check":
        for s in stale:
            print("out of date: %s (run tools/make_references.py --sync-presets)" % s)
        if stale or errors:
            return 1
        print("make_references: presets and docs/references.md are in sync (%d references)" % len(refs))
        return 0
    if mode == "" and stale:
        for s in stale:
            print("note: preset refs out of date: %s (run with --sync-presets)" % s)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

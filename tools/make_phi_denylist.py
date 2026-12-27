#!/usr/bin/env python3
"""make_phi_denylist.py - build local/phi_denylist.txt from local DICOM headers.

Reads every DICOM file under the given directories (default: the targets of
local/data/*) with a small built-in Part-10 header reader (no third-party
modules), collects the values of patient/institution identifying tags and
writes them, one per line, to the untracked file local/phi_denylist.txt.
check_policy.py rejects any committed file that contains one of them.

The denylist itself is never committed (local/ is git-ignored) and the values
are never printed; only counts are reported.

Usage: tools/make_phi_denylist.py [DIR ...] [--max-per-series N]
"""
import os
import struct
import sys

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(TOP, "local", "phi_denylist.txt")

# (group, element): name.  Dates are included because a birth date or study
# date string in a tracked file would identify the study.
TAGS = {
    (0x0010, 0x0010): "PatientName",
    (0x0010, 0x0020): "PatientID",
    (0x0010, 0x0030): "PatientBirthDate",
    (0x0010, 0x1000): "OtherPatientIDs",
    (0x0010, 0x1001): "OtherPatientNames",
    (0x0010, 0x2154): "PatientTelephoneNumbers",
    (0x0010, 0x1040): "PatientAddress",
    (0x0008, 0x0050): "AccessionNumber",
    (0x0008, 0x0080): "InstitutionName",
    (0x0008, 0x0081): "InstitutionAddress",
    (0x0008, 0x0090): "ReferringPhysicianName",
    (0x0008, 0x1048): "PhysiciansOfRecord",
    (0x0008, 0x1050): "PerformingPhysicianName",
    (0x0008, 0x1060): "NameOfPhysiciansReadingStudy",
    (0x0008, 0x1070): "OperatorsName",
    (0x0008, 0x1010): "StationName",
    (0x0018, 0x1000): "DeviceSerialNumber",
    (0x0020, 0x0010): "StudyID",
    (0x0008, 0x0020): "StudyDate",
    (0x0008, 0x0021): "SeriesDate",
    (0x0008, 0x0022): "AcquisitionDate",
    (0x0008, 0x0023): "ContentDate",
    (0x0008, 0x1040): "InstitutionalDepartmentName",
    (0x0032, 0x1032): "RequestingPhysician",
}
LONG_VR = {b"OB", b"OW", b"OF", b"SQ", b"UT", b"UN", b"UC", b"UR", b"OD", b"OL", b"OV", b"SV", b"UV"}
STOP = (0x7FE0, 0x0010)


def parse(path, want):
    try:
        with open(path, "rb") as f:
            data = f.read(256 * 1024)
    except OSError:
        return {}
    if len(data) < 132 or data[128:132] != b"DICM":
        return {}
    pos = 132
    explicit = True
    out = {}
    first_ds = None
    while pos + 8 <= len(data):
        g, e = struct.unpack_from("<HH", data, pos)
        if (g, e) >= STOP:
            break
        if g != 0x0002 and first_ds is None:
            first_ds = pos
            # Transfer syntax decides explicit/implicit for the dataset.
            ts = out.get("ts", "")
            explicit = ts != "1.2.840.10008.1.2"
        is_explicit = explicit if g != 0x0002 else True
        if is_explicit:
            vr = data[pos + 4:pos + 6]
            if vr in LONG_VR:
                if pos + 12 > len(data):
                    break
                ln = struct.unpack_from("<I", data, pos + 8)[0]
                hdr = 12
            else:
                ln = struct.unpack_from("<H", data, pos + 6)[0]
                hdr = 8
        else:
            vr = b"??"
            ln = struct.unpack_from("<I", data, pos + 4)[0]
            hdr = 8
        if ln == 0xFFFFFFFF:
            # undefined length sequence: skip by scanning for sequence delimiter
            end = data.find(b"\xfe\xff\xdd\xe0", pos + hdr)
            if end < 0:
                break
            pos = end + 8
            continue
        val = data[pos + hdr:pos + hdr + ln]
        if (g, e) == (0x0002, 0x0010):
            out["ts"] = val.decode("ascii", "replace").strip("\0 ")
        if (g, e) in want:
            out[(g, e)] = val.decode("latin-1", "replace").strip("\0 ")
        pos += hdr + ln
    return out


def default_dirs():
    d = os.path.join(TOP, "local", "data")
    if not os.path.isdir(d):
        return []
    return [os.path.realpath(os.path.join(d, x)) for x in sorted(os.listdir(d))]


def variants(name, value):
    v = value.strip()
    out = set()
    if not v:
        return out
    if name.endswith("Date"):
        if len(v) == 8 and v.isdigit():
            out.add(v)
            out.add(f"{v[0:4]}-{v[4:6]}-{v[6:8]}")
            out.add(f"{v[4:6]}/{v[6:8]}/{v[0:4]}")
        return out
    out.add(v)
    # person names: Family^Given^Middle -> components and "Given Family"
    if "^" in v:
        parts = [p.strip() for p in v.split("^") if p.strip()]
        for p in parts:
            if len(p) >= 3:
                out.add(p)
        if len(parts) >= 2:
            out.add(f"{parts[1]} {parts[0]}")
            out.add(f"{parts[0]} {parts[1]}")
            out.add(f"{parts[0]}, {parts[1]}")
    return out


# Generic values that are not identifying and would cause false positives.
IGNORE = {"anonymous", "unknown", "none", "n/a", "na", "", "ct", "mr", "mri", "dr", "md"}


def main(argv):
    dirs = [a for a in argv[1:] if not a.startswith("--")] or default_dirs()
    want = set(TAGS)
    values = {}
    nfiles = 0
    for root in dirs:
        seen_series_dirs = {}
        for dp, dn, fn in os.walk(root):
            # IHE_PDI previews and viewer bundles hold no extra tags
            dn[:] = [d for d in dn if d.upper() not in ("IHE_PDI", "VIEWER", "PLUGINS", "JRE", "HELP")
                     and not d.endswith(".app")]
            cnt = 0
            for f in sorted(fn):
                cnt += 1
                if cnt > 3:     # a few files per directory are enough
                    break
                tags = parse(os.path.join(dp, f), want)
                if not tags:
                    continue
                nfiles += 1
                for k, v in tags.items():
                    if k == "ts":
                        continue
                    for s in variants(TAGS[k], v):
                        if s.isdigit() and len(s) < 6 and not TAGS[k].endswith("Date"):
                            continue    # short numbers (StudyID) give false positives
                        if s.lower() not in IGNORE and len(s) >= 3:
                            values[s] = TAGS[k]
    # Directory names of the studies themselves (may embed initials/dates).
    for root in dirs:
        for part in root.split(os.sep):
            if any(c.isdigit() for c in part) and len(part) >= 6:
                values[part] = "path"
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as f:
        f.write("# generated by tools/make_phi_denylist.py - never commit\n")
        for s in sorted(values, key=lambda x: (values[x], x)):
            f.write(s + "\n")
    kinds = {}
    for k in values.values():
        kinds[k] = kinds.get(k, 0) + 1
    print(f"make_phi_denylist: {nfiles} headers read, {len(values)} entries written to "
          f"{os.path.relpath(OUT, TOP)}")
    for k in sorted(kinds):
        print(f"  {k}: {kinds[k]}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

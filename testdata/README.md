# testdata

Public, de-identified DICOM samples used to test the MRI+CT viewer (CT head,
chest, abdomen, extremity, metal implant, whole body, C-spine; MR brain, knee,
shoulder, prostate, abdomen Dixon, C/T-spine, breast; enhanced multi-frame
CT/MR; compressed transfer syntaxes).

* Everything in this directory except `MANIFEST.md` and `README.md` is
  git-ignored (see `.gitignore`). Never commit the data itself.
* `MANIFEST.md` lists every item with source, licence, required citation,
  scanner, series/slice counts, transfer syntax, size and sha256.
* Data is untrusted input: do not execute anything from it.

Re-download (Python 3, standard library only; needs internet access):

    python3 tools/fetch_testdata.py --list             # entries and status
    python3 tools/fetch_testdata.py --dry-run          # what would be fetched
    python3 tools/fetch_testdata.py                    # fetch all missing items
    python3 tools/fetch_testdata.py --only ct_head_01  # one item
    python3 tools/fetch_testdata.py --verify           # re-hash what is present

The dataset table is `tools/testdata_items.json`; complete items are skipped.
When using the data in publications or redistributing derived results, cite
the collections as given in `MANIFEST.md` (CC BY attribution is required).

# Contributing

## Commits

- Commit each major, tested change on its own; push when the tests pass.
- Test locally before pushing: unit tests, and the command line and GUI suites when the viewer or a
  command changed ([docs/building.md](docs/building.md#tests)).
- Update the documentation and [CHANGELOG.md](CHANGELOG.md) in the same change.
- Messages describe the change, in plain ASCII. No generated text, tool names, identifiers or trailers.
- Release notes follow the same rules. Each one lists the changes since the last version and how to run
  the programs on every platform.

## Text

Code, comments, scripts and commit messages are plain ASCII: write `--` and `...`, not the typographic
characters. Documentation may also use the degree sign, Greek letters such as delta, and math symbols.

## Privacy

Never commit DICOM files or anything that identifies a patient: names, IDs, dates, institutions, or folder
names and screenshots that show them. Private studies belong in `local/data/` (ignored by git). Scanner
details and anonymized images are fine.

## Checks

`tools/install_hooks.sh` installs git hooks that run `tools/check_policy.py` on every commit. It checks the text
rules, the commit message and a private list of identifiers in `local/`, which
`tools/make_phi_denylist.py` creates from your own studies. It cannot read text inside images: look at every
new screenshot.

## Releases

1. Set the version in `CMakeLists.txt`, update `CHANGELOG.md` and write `docs/releases/VERSION.md`.
2. Push, and wait until every job is green. All released files are built by GitHub Actions.
3. Push the tag `vVERSION`, test the files of the draft release on each platform, then publish it.

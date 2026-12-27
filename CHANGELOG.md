# Changelog

## 0.7.1 (beta)

First public release.

- Windows support: `dicomview` and `dicomproc` build with Visual Studio 2022 and run on Windows 11.
- Packages for Linux (AppImage), macOS (Intel and Apple silicon) and Windows, built and tested by GitHub Actions.
- CUDA runtime linked statically: one program for systems with and without an NVIDIA GPU. Code for every
  GPU generation from Maxwell to Blackwell.
- `--version` in both programs; version in the Help menu.
- macOS: software OpenGL when there is no graphics hardware (virtual machines).
- 3D picking works with drivers that cannot read the depth of a multisampled window.
- Linux: Ctrl+drag and Ctrl+wheel work on desktops that take the Ctrl key (GNOME with "locate pointer").
- Windows: Shift with the numeric keypad works while NumLock is on.
- Started by a double click, the viewer works in the home directory.
- MIT licence.

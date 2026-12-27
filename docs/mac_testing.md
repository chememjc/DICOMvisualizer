# macOS build and GUI validation

This page describes how `dicomview` and `dicomproc` are built and tested on macOS, what the macOS test
suites cover, the results of the validation run and the known macOS limitations.

Reference machine of the validation: iMac (Intel Core i9, AMD Radeon Pro 5500 XT 8 GB, built-in Retina 5K
display, framebuffer scale 2), macOS 26, Apple clang, Homebrew in `/usr/local` with `cmake ninja glfw glew
libpng zlib libomp gdcm`. OpenGL: `AMD Radeon Pro 5500 XT OpenGL Engine`, `4.1 ATI` core profile; the viewer
compiles its shaders as GLSL 150 (`--glsl 330` also works on this driver).

## Build

```
brew install cmake ninja glfw glew libpng libomp gdcm
cmake -S . -B build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release -DOpenMP_ROOT=/usr/local/opt/libomp
cmake --build build-mac
ctest --test-dir build-mac -E viewer_cli_gui
```

CUDA is not available (`DV_WITH_CUDA` is off automatically); OpenMP and GDCM are optional and detected.
From a Linux checkout, `tools/mac_sync_build.sh` copies the tracked tree to the Mac over SSH (host and
directory in the untracked `local/mac.env`: `MAC_HOST=...`, `MAC_DIR=...`), builds `build-mac` and runs ctest;
`--data ALIAS` also copies a `local/data/ALIAS` study.

## Test suites on macOS

| Suite | What it runs | Display needs |
|---|---|---|
| `ctest -E viewer_cli_gui` | core, writer, CLI and viewer-core unit tests | none |
| `tests/gui/run_cli_tests.sh` | every viewer command headless (`--headless`: hidden GLFW window, offscreen FBO), state JSON assertions (`chk.py`), exports re-imported, image checks, `dicomproc` render / figure / isolate / export | logged-in desktop session |
| `tests/gui/run_gui_tests_mac.sh` | real visible windows: scripted sessions plus real keyboard and mouse input | logged-in desktop session; Accessibility permission for the input part |
| `tests/gui/run_all.sh` (= ctest `viewer_cli_gui` on macOS) | the two suites above | as above |

The suites are portable shell (macOS `/bin/bash` 3.2, BSD userland): no Xvfb, no `timeout` (falls back to
Homebrew `gtimeout`, else a `perl` alarm), no `stat -c`, no `readlink -f`, no ImageMagick. Image checks
(size, bit depth, alpha, pixel colours, pixel differences, background coverage) use
`tests/gui/imgtool.py`, which needs only the Python standard library (the system `/usr/bin/python3` 3.9 is
enough; it reads PNG, JPEG and TIFF headers and decodes PNG pixels). The same tool is used on Linux, where it
gives the same numbers as ImageMagick for the checked quantities.

Processes started over SSH can open windows when the same user is logged in to the desktop: both suites check
`launchctl print gui/$(id -u)` first and skip (exit 77) without a desktop session. Do not use the Mac while
the GUI suite runs: it brings its window to the front and sends key presses and mouse events to it.

The release app also works in a virtual machine without graphics hardware, such as the GitHub Actions
runners: it then uses the Apple software renderer (`dicomview -v` prints the renderer). This is slower. `MAC_GUI_SOFTWARE=1` adapts the window suite: coarser volume rays, and
the keyboard and mouse part is skipped, because the window answers too slowly. Run that part on a Mac with a GPU.

### Running everything from Linux

```
tools/mac_gui_test.sh [--out DIR] [--no-build] [--cli-only] [--gui-only] [--no-input] [--clean] [--data ALIAS]
```

syncs and builds (`tools/mac_sync_build.sh --no-test`), runs `run_cli_tests.sh` and `run_gui_tests_mac.sh` on
the Mac with `local/data/mri_lumbar` (MR) and `local/data/ct_temporal_a` (CT, stack `HU=3`; falls back to
`testdata/ct_foot_01`), kills every `dicomview` on the Mac afterwards and copies `cli.log`, `gui.log`,
`system.txt` and `gui_test/` (state JSON and screenshots) back to `DIR` (default `out/mac_gui`). The test
projects stay in `$MAC_DIR/out/tmp_test` between runs (built once, about 2 GB); `--clean` removes them.

### Running on the Mac directly

```
export DICOMVIEW=$PWD/build-mac/dicomview DICOMPROC=$PWD/build-mac/dicomproc \
       TEST_VIEWER_CORE=$PWD/build-mac/tests/test_viewer_core DICOMVIEW_TEST_DICOM=$PWD/local/data/mri_lumbar
tests/gui/run_cli_tests.sh       # results in out/gui_test/cli
tests/gui/run_gui_tests_mac.sh   # results in out/gui_test/gui_mac
```

`MAC_GUI_NO_INPUT=1` skips the real-input part, `MAC_GUI_PARTS=1` or `2` runs one part only, `DICOMVIEW_TEST_CT` selects another CT study,
`MAC_GUI_SERIES_DIR` the DICOM study of the series picker test (default `testdata/mr_knee_01`),
`DV_TEST_TIMEOUT` the time limit per viewer run.

## What run_gui_tests_mac.sh verifies

Part 1, scripted window sessions (`dicomview --window --script`, one 1280x800 window each, the script ends
with `quit`):

- **A, MR project**: every dialog and panel through its `ui.*` command, each with a screenshot and a state
  assertion: tissue panel, preferences (settings expanded), interactive key rebinding (`prefs.rebind`,
  cancelled by `ui.close`), export 3D model, export view, figure builder tab with preview, isolation / ROI /
  paint window, display settings, file open dialog, console, help overlay, 2D inset. Display modes: GPU
  volume rendering (GLSL 150) in label, intensity (`mr_generic`) and MIP (window TF) modes, hybrid with a slab
  clip, the CPU ray caster; every rendering must cover the view centre and the modes must differ. Bone outline
  (red pixels checked in the window), edge-enhanced gray, bone field surface. `export.model` in GLB, glTF,
  OBJ, STL (one file per tissue), PLY and 3MF, each re-imported with the core readers
  (`test_viewer_core read_model`). `export.view` of the current view (= framebuffer size), a tiled 6000x4000
  export (`export.max_tile 2048`, at least 6 tiles) with legend, scale bar (orthographic) and orientation cube,
  a plane export with legend, scale bar and orientation labels, the legend position (pixel difference in the
  top-right corner), a 2x2 `export.figure`. `screenshot FILE` and the F12 / S action (`screenshot` without a
  file, saved into `screenshot.dir`) at framebuffer size. HiDPI: `render.size` = `render.window_size` x
  `render.framebuffer_scale`, font atlas density = scale, `window.size 900 600` and `1600 1000` with the
  framebuffer and the screenshots following.
- **B, CT project**: window presets (bone, next, lung, brain; HU units, HU probe), bone vs lung window
  screenshots differ, GPU volume rendering with `ct_bone`, MIP, CPU label hybrid, annotated orthographic
  export, 16-bit TIFF plane export, figure, STL export with the mesh analysis report.
- **C, synthetic project** (known geometry): `isolate.pick` (exact voxel count), class restriction and split,
  isolated GLB export, ROI box, paint strokes (world and plane-image coordinates), undo / redo, island removal
  and hole filling (exact voxel counts), `paint.clear`.
- **D, series picker** on a DICOM study opened with `--pick-series`.
- **E**, `--cpu-volume` in a window, `--glsl 330` and `--glsl 150` (shaders compile, GPU path active).

Part 2, real input (`dicomview --window --repl`, commands and state dumps through a FIFO): key presses are
sent with System Events (`osascript -e 'tell application "System Events" to keystroke ...'` / `key code`),
mouse moves, clicks, drags, double-clicks and wheel events with CoreGraphics events posted from
`osascript -l JavaScript`. The window is brought to the front and moved to a known place, then the
sessions of the Linux xdotool suite are replayed: numpad plane keys with Shift / Ctrl step scaling, arrows,
base / clip / step keys, G L H Esc F1 T P B I M O 1-6 R, the console (typing, Return, Escape), `prefs.bind`
and interactive rebinding (F6), Ctrl+O and the File > Open menu by mouse, F12 and S screenshots, left /
right / middle drags, Ctrl+left drag, wheel and Ctrl+wheel, double-click recentring, Cmd+Q (macOS
application menu), Ctrl+S refusal and Ctrl+Q on a volume, V display cycling, View > Display menu by mouse,
Shift+B / Shift+E, Ctrl+E, Ctrl+Shift+E, File > Export 3D model and Tools > Isolate menus, Shift+I pick mode
and a click on a structure, painting by dragging on the inset, Ctrl+Z / Ctrl+Y, and on CT the W preset key,
the window preset menu and V volume rendering.

### Permission needed for real input

macOS only delivers synthetic key and mouse events from processes that have the Accessibility permission.
If the permission is missing, `osascript` fails (for example "osascript is not allowed assistive access",
error -1719 / -25211) and part 2 is skipped with a message (part 1 still runs). To enable it, on the Mac open
**System Settings > Privacy & Security > Accessibility** and add the program that runs the suite: Terminal
(or iTerm) for local runs; for SSH runs `/usr/libexec/sshd-keygen-wrapper` (shown as "sshd-keygen-wrapper").
The first use of System Events may also ask for **Automation** permission (System Settings > Privacy &
Security > Automation). On the reference iMac both were already granted.

## Results of the validation run

Reference iMac, macOS 26, built from this branch with `tools/mac_gui_test.sh` (0 compiler warnings):

| Suite | Result |
|---|---|
| `ctest -E viewer_cli_gui` (154 tests; data-dependent tests skip without the study) | 100% passed |
| `run_cli_tests.sh` (headless, MR lumbar study + synthetic projects) | 293 pass, 0 fail with fresh test projects (290 when the cached projects are reused: the build checks run once); the external-dataset group is skipped (its data is not on the Mac) |
| `run_gui_tests_mac.sh` part 1 + part 2 (MR lumbar, CT temporal bone `HU=3`, synthetic, DICOM series picker) | 198 pass, 0 fail, 1 skip (Ctrl+Shift+E, see the limitations) |

Screenshots reviewed (all at framebuffer size 2560x1600 unless resized):

- part 1, MR: start view, every dialog (tissues, preferences, key rebinding, export 3D model, export view,
  figure tab with preview, isolate / edit labels, display settings, open, console, help, 2D inset), label /
  intensity / MIP GPU volume rendering, hybrid with slab clip, CPU ray caster, bone outline (red), bone
  field surface, F12 and `screenshot` output, `window.size` 900x600 and 1600x1000 (1800x1200 and
  3200x2000 framebuffers), current-view export, 6000x4000 tiled export (no seam at the 2048 px tile
  borders), plane export with legend / scale bar / orientation labels, 2x2 figure;
- part 1, CT: bone and lung windows, `ct_bone` volume rendering of the temporal bone, MIP, CPU label
  hybrid, annotated orthographic export, figure;
- part 1, synthetic / picker / flags: isolation, ROI box, paint strokes, series picker table, `--cpu-volume`;
- part 2 (real input): File menu and View > Display submenu opened by mouse clicks, console with typed
  commands, preferences and tissue panels opened by keys, export dialogs, isolate window after Shift+I and a
  click on a structure, paint stroke dragged on the 2D inset, CT window preset menu, CT volume rendering
  after V.

The Linux suites on the same commit: `ctest -E viewer_cli_gui` 100% of 154 passed, `run_cli_tests.sh` 293 pass /
0 fail, `run_gui_tests.sh` (Xvfb + xdotool) 112 pass / 0 fail (ctest `viewer_cli_gui` on a private Xvfb display).

## macOS-specific fixes

- **GPU volume rendering was empty on macOS** (all modes: label, intensity, MIP, hybrid). The ray marcher
  (`src/viewer/volren.cpp`) called functions with `inout` arguments (`clipBox`, `halfSpace`) as the right
  operand of `&&` / `||`. The macOS GL driver evaluates both operands, so the ROI / clip-plane interval
  updates were applied even when the ROI and clipping were off, and every ray ended up with an empty
  interval (`t0 >= t1`, discard). The program linked and validated, `glGetError` was clean and the state
  reported the GPU path, only the image stayed empty. The calls are now in nested `if` blocks; the result
  on Linux is unchanged. Found by instrumenting the shader stage by stage on the iMac.
- **Blurry interface text on Retina displays**: ImGui scaled a 1x font atlas by the framebuffer scale. The
  default font is now rasterized at the framebuffer scale (`ImFontConfig::RasterizerDensity`, rebuilt when
  the window moves to a display with another scale; `src/viewer/main.cpp`), so text is crisp at 2x while the
  layout (in screen coordinates) stays the same. `render.font_density` in the state reports it.
- **HiDPI observability and resizing**: the state dump has `render.window_size` (screen coordinates),
  `render.framebuffer_scale` and `render.font_density` next to `render.size` (framebuffer pixels); the new
  command `window.size W H` resizes the window (or the headless target) so scripts can test resizing.
- **Ctrl+drag and Ctrl+wheel did not act on the plane on macOS**. With its macOS behaviours ImGui swaps
  Ctrl and Cmd (`io.KeyCtrl` is Cmd, the Control key becomes `io.KeySuper`) and turns Control+left click
  into a right click, so Ctrl+left drag panned the camera and Ctrl+wheel zoomed. `do_mouse`
  (`src/viewer/main.cpp`) now accepts Control or Cmd as the mouse Ctrl modifier on macOS and treats the
  converted click as a Ctrl+left drag. Linux behaviour is unchanged. Found by the real-input part of the
  GUI suite.
- Unused-variable warning of the Linux-only `--igpu` flag on Apple clang.

Checked and found correct on macOS without changes: mouse coordinates on Retina (the viewer multiplies the
ImGui mouse position by the framebuffer scale before picking; `camera.pick` / `isolate.seed_screen` take
framebuffer pixels), window screenshots (framebuffer size, 2560x1600 for a 1280x800 window), tiled exports
(no seams at the tile borders of the 6000x4000 export), the CPU ray caster and its threads, the file open
dialog, the series picker, `--glsl 330` on the 4.1 core context, Cmd+Q through the application menu that
GLFW creates.

## Known macOS limitations

- Real keyboard / mouse input needs the Accessibility permission (see above) and an unlocked desktop: while
  the screen is locked windows still open and render (part 1 and the CLI suite run normally), but macOS does
  not activate them and drops synthetic events, so part 2 is skipped with a message.
- Shortcuts use Ctrl (Ctrl+O, Ctrl+S, Ctrl+Z, ...) as on Linux, not Cmd; only Cmd+Q (application menu)
  is handled by macOS itself. Keys are rebindable in Preferences. For the mouse, Ctrl and Cmd both work
  (Ctrl+drag / Cmd+drag rotates the plane, Ctrl+wheel / Cmd+wheel moves it).
- **Ctrl+Shift+letter shortcuts do not arrive** on the reference iMac: the key-down of Ctrl+Shift+E
  (export view) and of the hidden Ctrl+Shift+D (state dump) never reaches a GLFW window. A minimal GLFW
  test program shows the same (only the modifier keys are reported), for System Events and for
  CoreGraphics events alike; Ctrl+letter and Shift+letter work. It was not checked with a physical
  keyboard. Use File > Export view... or bind the action to another key (Preferences > Keys or
  `prefs.bind export_view F7`). The GUI suite reports this check as SKIP.
- The numpad keysyms with NumLock off (KP_Home, KP_Prior, KP_Up) do not exist on macOS keyboards; those
  three xdotool checks have no macOS counterpart. Function keys are delivered as F1-F12 to the window when
  sent as key codes; on a laptop keyboard the fn key may be needed.
- `screenshot FILE W H` honours W H only headless; in a window the screenshot has the framebuffer size
  (2x the window size on Retina). Use `export.view FILE w=W h=H` for an exact size.
- No CUDA: processing uses the CPU paths (OpenMP when libomp is installed); NVIDIA PRIME offload and
  `--igpu` are Linux-only and ignored.
- The 3D view renders at full Retina resolution (2560x1600 for a 1280x800 window). On the Radeon Pro 5500 XT
  the MR project (1.7 million display triangles) draws at well over 60 frames per second; on weaker GPUs
  lower `view.max_display_tris` or `volume.quality` if interaction feels slow.
- `prefs.json` lives in `~/.config/dicomview/` on macOS as on Linux (not in `~/Library`).

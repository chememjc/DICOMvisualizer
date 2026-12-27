# Fonts

`Roboto-Medium.ttf` -- Roboto Medium 2.001152 by Christian Robertson, Copyright 2011 Google Inc.,
licensed under the Apache License, Version 2.0 (full text in `LICENSE`).

Source: the Dear ImGui repository, tag v1.91.9, `misc/fonts/Roboto-Medium.ttf`
(https://github.com/ocornut/imgui/tree/v1.91.9/misc/fonts; licence listed in its `docs/FONTS.md`).
SHA-256: `8559132c89ad51d8a2ba5b171887a44a7ba93776e205f553573de228e64b45f8`.

The font is embedded into `dicomcore` at build time (CMake generates `font_embedded.h` with a
byte array, see the top-level `CMakeLists.txt`), so no font file is needed at run time. It is
used by `src/core/annotate.cpp` for legends, scale bars, orientation labels and figure titles.

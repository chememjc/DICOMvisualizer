#!/usr/bin/env bash
# dicomview-nvidia.sh - run dicomview on the NVIDIA GPU of a hybrid-graphics laptop (PRIME render offload).
# The default GPU is the integrated Intel one (Mesa); this wrapper sets the offload variables.
# Usage: tools/dicomview-nvidia.sh [dicomview args...]     (add -v to print GL_RENDERER)
HERE="$(cd "$(dirname "$0")" && pwd)"
BIN="${DICOMVIEW:-$HERE/../build/dicomview}"
[ -x "$BIN" ] || BIN="$HERE/../build/dicomview"
export __NV_PRIME_RENDER_OFFLOAD=1
export __GLX_VENDOR_LIBRARY_NAME=nvidia
export __VK_LAYER_NV_optimus=NVIDIA_only
exec "$BIN" "$@"

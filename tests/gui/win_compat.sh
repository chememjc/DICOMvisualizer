# win_compat.sh - sourced by the test scripts: the differences of Git Bash / MSYS2 on Windows. On Linux
# and macOS the functions are the plain tools (unchanged paths, symbolic links, pkill).
DV_WIN=0
case "$(uname -s)" in MINGW*|MSYS*) DV_WIN=1 ;; esac

# host_paths VAR...: rewrite the named path variables as C:/... paths. The native programs do not
# understand /c/... inside command scripts and JSON (MSYS converts only program arguments).
host_paths() {
    [ "$DV_WIN" = 1 ] || return 0
    local v
    for v in "$@"; do
        if [ -n "${!v:-}" ]; then printf -v "$v" '%s' "$(cygpath -m "${!v}")"; fi
    done
}

if [ "$DV_WIN" = 1 ]; then
    export PATH="/usr/bin:$PATH"   # GNU find / sort / timeout before the Windows programs of the same name
    DV_PYTHON=python3   # python.org installations have python.exe only (python3 may be the Store stub)
    command python3 -c "" > /dev/null 2>&1 || DV_PYTHON=python
    # text output of Windows programs ends in CR LF; the shell comparisons need LF
    python3() { command "$DV_PYTHON" "$@" | tr -d '\r'; return "${PIPESTATUS[0]}"; }
    # link_dir TARGET LINK: a junction (ln -s needs a privilege on Windows, a junction does not)
    link_dir() {
        unlink_dir "$2"
        cmd //c mklink //J "$(cygpath -w "$2")" "$(cygpath -w "$1")" > /dev/null
    }
    # removes the junction only, never the files behind it
    unlink_dir() { if [ -e "$1" ] || [ -L "$1" ]; then cmd //c rmdir "$(cygpath -w "$1")" > /dev/null; fi; }
    # kill_viewers TEXT: stop left-over viewers whose command line contains TEXT
    kill_viewers() {
        DV_STALE="$1" powershell -NoProfile -NonInteractive -Command \
            'Get-CimInstance Win32_Process | Where-Object { $_.Name -eq "dicomview.exe" -and $_.CommandLine -and $_.CommandLine.Replace([string][char]34, "").Contains($env:DV_STALE) } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }' \
            > /dev/null || true
    }
else
    link_dir() { ln -sfn "$1" "$2"; }
    unlink_dir() { rm -f "$1"; }
    # TEXT is literal: escaped for the regular expression of pkill
    kill_viewers() { pkill -f -- "$(printf '%s' "$1" | sed 's/[][\\.*^$(){}?+|]/\\&/g')" 2>/dev/null || true; }
fi

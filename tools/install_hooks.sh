#!/usr/bin/env bash
# Install git hooks that enforce the text, commit-message and privacy policy.
set -e
top="$(git rev-parse --show-toplevel)"
cat > "$top/.git/hooks/pre-commit" <<'H'
#!/usr/bin/env bash
exec python3 "$(git rev-parse --show-toplevel)/tools/check_policy.py" --staged
H
cat > "$top/.git/hooks/commit-msg" <<'H'
#!/usr/bin/env bash
exec python3 "$(git rev-parse --show-toplevel)/tools/check_policy.py" --msg "$1"
H
chmod +x "$top/.git/hooks/pre-commit" "$top/.git/hooks/commit-msg"
[ -f "$top/local/phi_denylist.txt" ] || echo "note: run tools/make_phi_denylist.py to create the privacy denylist"
echo "hooks installed"

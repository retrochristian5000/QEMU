#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# Exercise the actual launcher, seed adapters and host-tool handoff together.
# Only Python discovery and the expensive CPython build are simulated.
cp -R "$ROOT/build.sh" "$ROOT/seeds" "$ROOT/scripts" "$TMP/"
cat > "$TMP/seeds/python.sh" <<'EOF'
#!/bin/sh
exit 1
EOF

cat > "$TMP/scripts/bootstrap-python.sh" <<'EOF'
#!/bin/sh
set -eu
# Python must be available before the launcher can run ensure-bash.py.
test "$WHP_BUILD_BASH_ADMITTED" = 0
: > "$WHP_TEST_BOOTSTRAP_MARKER"
printf '%s\n' "$WHP_TEST_PYTHON"
EOF
chmod +x "$TMP/scripts/bootstrap-python.sh"

marker="$TMP/python-bootstrap.called"
output="$({
    /usr/bin/env -i \
        PATH="/usr/bin:/bin" \
        HOME="$TMP" \
        WHP_BUILD_BASH=/bin/bash \
        WHP_SHELL_PROBE_ONLY=1 \
        BUILD_DIR="$TMP/build" \
        WHP_TEST_BOOTSTRAP_MARKER="$marker" \
        WHP_TEST_PYTHON="$(command -v python3)" \
        /bin/sh "$TMP/build.sh"
} 2>&1)" || {
    printf '%s\n' "$output" >&2
    printf 'error: public build entry did not fall back to bundled Python\n' >&2
    exit 1
}

[[ -f "$marker" ]] || {
    printf 'error: bundled Python bootstrap helper was not called\n' >&2
    exit 1
}
grep -Fq 'WHP build shell:' <<< "$output"
grep -Fxq 'CONFIG_SHELL: /bin/bash' <<< "$output"

printf 'bundled Python fallback test: passed\n'

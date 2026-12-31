#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def require(text: str, needle: str, label: str) -> None:
    if needle not in text:
        raise SystemExit(f"error: missing {label}: {needle}")


def main() -> int:
    build = (ROOT / "build.sh").read_text(encoding="utf-8")
    host_tools = (ROOT / "scripts/whp-build/host-tools.sh").read_text(
        encoding="utf-8"
    )
    automake = (ROOT / "scripts/ensure-automake.py").read_text(
        encoding="utf-8"
    )
    autoconf = (ROOT / "scripts/ensure-autoconf.py").read_text(
        encoding="utf-8"
    )
    sed_helper = (ROOT / "scripts/ensure-sed.py").read_text(encoding="utf-8")
    ledger = (ROOT / "docs/devel/whp-dependency-ledger.rst").read_text(
        encoding="utf-8"
    )

    awk_seed = 'WHP_AWK_SEED=$("$SEEDS_DIR/awk.sh" --print-seed)'
    require(build, awk_seed, "early POSIX AWK seed selection")
    require(build, "WHP_AWK_LOCKED=1", "validated AWK fast path")
    require(build, 'whp_publish_tool_path "$WHP_AWK_BIN_DIR" managed', "literal AWK PATH binding")
    require(build, "export WHP_AWK_BOOTSTRAP_SEED WHP_AWK_SEED WHP_AWK_LOCKED AWK PATH",
            "same AWK for literal and variable calls")
    awk_shim = ROOT / "scripts/whp-build/seed-bin/awk"
    if not awk_shim.is_file():
        raise SystemExit("error: literal AWK bridge is missing")
    if not build.index(awk_seed) < build.index("WHP_SOURCE_UPDATE=$("):
        raise SystemExit("error: AWK must be available before source refresh")
    if not build.index(awk_seed) < build.index('if [ "${1:-}" = menuconfig ]'):
        raise SystemExit("error: AWK must precede shell menuconfig dispatch")

    grep_seed = 'WHP_GREP_SEED=$("$SEEDS_DIR/grep.sh" --print-seed)'
    require(build, grep_seed, "early grep seed selection")
    require(build, "WHP_GREP_LOCKED=1", "validated grep fast path")
    require(build, 'WHP_GREP_BIN_DIR="$SOURCE_DIR/scripts/whp-build/seed-bin"', "shared literal grep PATH binding")
    require(build, "export WHP_GREP_SEED WHP_GREP_LOCKED GREP",
            "same grep implementation for literal and variable calls")
    shim = ROOT / "scripts/whp-build/seed-bin/grep"
    if not shim.is_file():
        raise SystemExit("error: literal grep bridge is missing")

    seed = 'WHP_SED_SEED=$("$SEEDS_DIR/sed.sh" --print-seed)'
    python_bootstrap = '"$SOURCE_DIR/scripts/bootstrap-python.sh"'
    require(build, seed, "early seed sed selection")
    require(build, "export WHP_SED_SEED", "seed sed export")
    require(host_tools, 'if [ -z "${WHP_SED_SEED:-}" ]; then',
            "sed bootstrap retains build.sh seed provenance")
    if "unset WHP_SED_SEED" in host_tools:
        raise SystemExit("error: managed sed bootstrap destroys seed provenance")
    if not build.index(awk_seed) < build.index(grep_seed) < build.index(seed) < build.index(python_bootstrap):
        raise SystemExit("error: AWK, grep, sed, Python bootstrap order has drifted")

    automake_pos = host_tools.index("BOOTSTRAP_AUTOMAKE=$(whp_normalize_auto_switch")
    autoconf_pos = host_tools.index("BOOTSTRAP_AUTOCONF=$(whp_normalize_auto_switch")
    sed_pos = host_tools.index("BOOTSTRAP_SED=$(whp_normalize_auto_switch")
    if not host_tools.index('whp_native_binutils_promote "$PYTHON"') < sed_pos:
        raise SystemExit("native archive producer must precede managed sed")
    if "native Binutils archive bootstrap requires macOS and native LLVM" in build:
        raise SystemExit("native archive producer must not require native LLVM")
    make_pos = host_tools.index("scripts/ensure-make.py")
    git_pos = host_tools.index("scripts/ensure-git.py")
    bash_pos = host_tools.index("BOOTSTRAP_BASH=$(whp_normalize_auto_switch")
    if not bash_pos < automake_pos < autoconf_pos < sed_pos < make_pos < git_pos:
        raise SystemExit(
            "error: expected host-tool order is "
            "Bash -> Automake -> Autoconf -> GNU sed -> GNU Make -> Git"
        )

    require(
        automake,
        'os.environ.get("WHP_SED_SEED", "")',
        "Automake shared seed-sed handoff",
    )
    require(
        sed_helper,
        'env["WHP_SED_SEED"] = seed',
        "GNU sed self-bootstrap seed handoff",
    )
    for helper, name in ((automake, "Automake"), (autoconf, "Autoconf"), (sed_helper, "GNU sed")):
        require(helper, 'env["SED"] = str(SED_ADAPTER)', f"{name} sed adapter handoff")
    require(ledger, "``toolchains/automake``", "Automake registry row")
    require(ledger, "``toolchains/sed``", "GNU sed registry row")
    require(ledger, "sed/Automake bootstrap boundary", "sed ordering ledger")
    require(ledger, "gettext/autopoint", "sed gettext prerequisite")
    require(ledger, "makeinfo", "sed makeinfo prerequisite")

    print("GNU sed bootstrap ordering: verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

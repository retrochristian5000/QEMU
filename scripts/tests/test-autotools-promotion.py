#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise real host-tool promotion stages with deterministic fake installs."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SEEDS = ROOT / "seeds"


def write_script(path, body):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("#!/bin/sh\n" + body + "\n", encoding="utf-8")
    path.chmod(0o755)


def install_pair(prefix, family, names, version):
    for name in names:
        write_script(prefix / "bin" / name,
                     "case \"$1\" in\n"
                     "  --version) printf '%s\\n' " +
                     shlex.quote(f"{name} ({family}) {version}") + ";;\n"
                     "  --print-libdir) printf '%s\\n' " +
                     shlex.quote(str(prefix / "share/automake-1.16")) + ";;\n"
                     "  --print-ac-dir) printf '%s\\n' " +
                     shlex.quote(str(prefix / "share/aclocal")) + ";;\n"
                     "  --whp-*) exit 2;;\n"
                     "  *) exit 0;;\nesac")
    if family == "GNU automake":
        for name in ("automake-1.16/Automake/Config.pm",
                     "automake-1.16/am/header-vars.am",
                     "aclocal-1.16/init.m4", "aclocal-1.16/amversion.m4"):
            path = prefix / "share" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("fixture\n", encoding="utf-8")


def main():
    source = (ROOT / "scripts/whp-build/host-tools.sh").read_text(encoding="utf-8")
    start = source.index("whp_gnu_tool_version()\n")
    end = source.index("# AWK is a pre-Python root.", start)
    am = source[start:end]
    start = source.index("whp_autoconf_pair_usable()\n")
    end = source.index("BOOTSTRAP_MAKE=$(whp_normalize_auto_switch", start)
    ac = source[start:end]
    shell = """
set -eu
whp_command_dir() { printf '%s\\n' "${1%/*}"; }
whp_publish_tool_path() { return 0; }
""" + am + ac + """
printf '%s\\n' "$AUTOMAKE" "$ACLOCAL" "$AUTOCONF" "$AUTOM4TE" "$AUTOHEADER" "$AUTORECONF"
for seed in automake aclocal autoconf autom4te autoreconf; do
    /bin/sh "$SEEDS_DIR/$seed.sh" --print-seed
done
"""
    with tempfile.TemporaryDirectory(prefix="whp-autotools-promotion-") as temp:
        root = Path(temp)
        host = root / "host"
        build = root / "build with spaces"
        ma = build / "deps/automake"
        mc = build / "deps/autoconf"
        am_names = ("automake", "aclocal")
        ac_names = ("autoconf", "autom4te", "autoheader", "autoreconf")
        install_pair(host, "GNU automake", am_names, "1.16.5")
        install_pair(host, "GNU Autoconf", ac_names, "2.72")
        install_pair(ma, "GNU automake", am_names, "1.16.6")
        install_pair(mc, "GNU Autoconf", ac_names, "2.73")
        m4 = shutil.which("m4")
        assert m4, "GNU M4 required by this test"
        for name, prefix in (("automake", ma), ("autoconf", mc)):
            (prefix / f".whp-{name}-bootstrap").write_text(
                f"M4_PATH={m4}\n", encoding="utf-8")
        trace = root / "trace"
        bootstrap = root / "mock-bootstrap"
        write_script(bootstrap, """case "$1" in
    */ensure-automake.py) name=automake ;;
    */ensure-autoconf.py) name=autoconf ;;
    *) exit 2 ;;
esac
printf '%s\\n' "$name" >> "$TRACE"
[ "${FAIL_BOOTSTRAP:-}" != "$name" ] || exit 1
printf '%s\\n' "$BUILD_DIR/deps/$name"
""")
        env = {**os.environ, "SOURCE_DIR": str(ROOT), "SEEDS_DIR": str(SEEDS),
               "WHP_SEED_DIR": str(SEEDS), "BUILD_DIR": str(build),
               "PYTHON": str(bootstrap), "TRACE": str(trace),
               "WHP_SHELL_PROBE_ONLY": "0", "WHP_PORTABLE_PROBE_ONLY": "0",
               "WHP_AUTOMAKE_PREFIX": "", "WHP_AUTOCONF_PREFIX": "",
               "WHP_GNUM4_SEED": m4}
        for name in am_names + ac_names:
            env[name.upper()] = str(host / "bin" / name)
            env[f"WHP_{name.upper()}_SEED"] = str(host / "bin" / name)

        def run(mode, **extra):
            trace.unlink(missing_ok=True)
            return subprocess.run(["/bin/sh", "-c", shell],
                                  env={**env, "BOOTSTRAP_AUTOMAKE": mode,
                                       "BOOTSTRAP_AUTOCONF": mode, **extra},
                                  text=True, capture_output=True, timeout=30)

        expected = [str(ma / "bin" / name) for name in am_names] + [
            str(mc / "bin" / name) for name in ac_names]
        for mode in ("1", "auto"):
            result = run(mode)
            assert result.returncode == 0, result.stderr
            assert result.stdout.splitlines() == expected + expected[:4] + [expected[5]], result.stdout
            assert trace.read_text().splitlines() == ["automake", "autoconf"]

        result = run("1", WHP_AUTOMAKE_SEED="/missing", WHP_AUTOCONF_SEED="/missing")
        assert result.returncode == 0, result.stderr
        assert result.stdout.splitlines() == expected + expected[:4] + [expected[5]]
        result = run("0")
        assert result.returncode == 0, result.stderr
        host_paths = [str(host / "bin" / name) for name in am_names + ac_names]
        assert result.stdout.splitlines() == host_paths + host_paths[:4] + [host_paths[5]]
        assert not trace.exists(), "disabled bootstrap invoked"
        for failed in ("automake", "autoconf"):
            result = run("auto", FAIL_BOOTSTRAP=failed)
            assert result.returncode != 0
            assert "refusing host fallback" in result.stderr
        for prefix, names in ((ma, am_names), (mc, ac_names[:2])):
            family = prefix.name.upper()
            for name in names:
                result = subprocess.run(
                    ["/bin/sh", str(SEEDS / f"{name}.sh"), "--print-seed"],
                    env={**env, f"WHP_{family}_PREFIX": str(prefix)},
                    text=True, capture_output=True, check=True)
                assert result.stdout.strip() == str(prefix / "bin" / name)
            (prefix / f".whp-{prefix.name}-bootstrap").unlink()
            result = subprocess.run(
                ["/bin/sh", str(SEEDS / f"{prefix.name}.sh"), "--print-seed"],
                env={**env, f"WHP_{family}_PREFIX": str(prefix)},
                text=True, capture_output=True)
            assert result.returncode != 0 and "marker missing" in result.stderr
    print("Autotools seed promotion: verified")


if __name__ == "__main__":
    main()

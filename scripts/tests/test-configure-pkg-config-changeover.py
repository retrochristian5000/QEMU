#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the QEMU pkg-config handoff using the pinned Meson."""

import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
CONFIGURE = (ROOT / "configure").read_text(encoding="utf-8")
MESON = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else (
    ROOT / "toolchains/meson/meson.py"
)
assert MESON.is_file(), "initialize the pinned toolchains/meson first"

# Run the actual handoff, including writing and removing provider markers,
# without configuring the rest of QEMU and its unrelated dependencies.
names = ("quote_sh", "error_exit", "meson_option_add", "has_meson_option")
functions = [
    name + "() {" + CONFIGURE.split(name + "() {", 1)[1].split("\n}", 1)[0]
    + "\n}\n" for name in names
]
start = CONFIGURE.index("  # Persist the selected search path as a Meson option")
end = CONFIGURE.index("  # An explicit internal provider", start)
handoff = "".join(functions) + CONFIGURE[start:end]
status_start = CONFIGURE.index("cat <<EOD >config.status")
status_end = CONFIGURE.index('rm -r "$TMPDIR1"', status_start)
save_status = CONFIGURE[status_start:status_end]

with tempfile.TemporaryDirectory(prefix="qemu-pc-changeover-") as tmp:
    root = Path(tmp)
    source = root / "source"
    build = root / "build"
    source.mkdir()
    build.mkdir()
    (source / "meson.build").write_text(
        "project('qemu-pkg-config-changeover')\n"
        "dep = dependency('whp-changeover-fixture', required: false, method: 'pkg-config')\n"
        "message('WHP_LIBISOFS=' + get_option('whp_libisofs_prefix'))\n"
        "message('WHP_SELECTED=' + (dep.found() ? dep.version() : 'none'))\n",
        encoding="utf-8",
    )
    (source / "meson.options").write_text(
        "".join(f"option('whp_{name}_prefix', type: 'string')\n"
                for name in ("glib", "gtk", "pulse", "libisofs")),
        encoding="utf-8",
    )
    managed = root / "managed prefix"
    pc_dir = managed / "lib/pkgconfig"
    sys_a, sys_b = root / "system-a", root / "system-b"
    for path, version in ((pc_dir, "1.0"), (sys_a, "2.0"), (sys_b, "3.0")):
        path.mkdir(parents=True)
        (path / "whp-changeover-fixture.pc").write_text(
            f"Name: whp-changeover-fixture\nDescription: Test provider\nVersion: {version}\n",
            encoding="utf-8",
        )

    entry = source / "configure"
    entry.write_text(
        "#!/bin/sh\n"
        "if test -f build.ninja; then meson_reconfigure=--reconfigure; fi\n"
        + handoff + save_status,
        encoding="utf-8",
    )
    entry.chmod(0o755)

    def run(expected, pkg_path="", *, prefix="", explicit="", libisofs="",
            replay=False, expected_libisofs=""):
        env = {
            **os.environ, "PKG_CONFIG_PATH": str(pkg_path),
            "PKG_CONFIG_LIBDIR": "", "WHP_LIBISOFS_PREFIX": str(libisofs),
            "whp_glib_prefix": str(prefix), "whp_gtk_prefix": "",
            "whp_pulse_prefix": "", "python": sys.executable,
            "meson": f"{sys.executable} {MESON}",
            "ninja": os.environ.get("NINJA", "ninja"), "host_os": "darwin",
            "static": "no", "cross_compile": "no", "source_path": str(source),
            "meson_reconfigure": "--reconfigure" if (build / "build.ninja").is_file() else "",
            "meson_options": shlex.quote(f"-Dpkg_config_path={explicit}") if explicit else "",
        }
        command = build / "config.status" if replay else entry
        result = subprocess.run(
            [str(command)], cwd=build, env=env,
            text=True, capture_output=True, timeout=30,
        )
        assert result.returncode == 0, result.stdout + result.stderr
        assert f"Message: WHP_SELECTED={expected}\n" in result.stdout, result.stdout
        selected = expected_libisofs if replay else libisofs
        assert f"Message: WHP_LIBISOFS={selected}\n" in result.stdout, result.stdout

    run("1.0", sys_a, prefix=managed)
    assert (build / ".whp-glib-provider").is_file()
    run("2.0", sys_a)
    assert not (build / ".whp-glib-provider").exists()
    run("3.0", sys_b)
    run("2.0", sys_b, explicit=sys_a)
    run("none")
    run("1.0", sys_b, prefix=managed)

    run("1.0", sys_a, libisofs=managed)
    assert (build / ".whp-libisofs-provider").read_text().strip() == str(managed)
    # config.status must replay both the pkg-config path and the exact
    # provider, even if the current shell has stale bootstrap outputs.
    run("1.0", sys_b, libisofs=sys_b, replay=True, expected_libisofs=managed)
    assert (build / ".whp-libisofs-provider").read_text().strip() == str(managed)
    run("2.0", sys_a)
    run("2.0", sys_b, libisofs=managed, replay=True)
    assert not (build / ".whp-libisofs-provider").exists()

print("QEMU pkg-config changeovers and config.status replay passed")

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

SCRIPT = Path(__file__).resolve().parents[1] / "clean_functional_cache.py"


def main():
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        cache = root / "relative" / "download"
        cache.mkdir(parents=True)
        old = str(int(time.time()) - 184 * 24 * 60 * 60)
        fresh = str(int(time.time()))

        def asset(char, stamp=None, create=True):
            path = cache / (char * 64)
            if create:
                path.write_text("asset")
            if stamp is not None:
                path.with_suffix(".stamp").write_text(stamp)
            return path

        expired = asset("a", old)
        retained = asset("b", fresh)
        legacy = asset("c")
        orphan = asset("d", old, False).with_suffix(".stamp")
        fresh_orphan = asset("e", fresh, False).with_suffix(".stamp")
        corrupt = asset("f", "invalid timestamp")
        nonhex = asset("z", old)
        active = asset("1", old)
        active.with_suffix(".download").write_text("partial")
        directory = cache / ("2" * 64)
        directory.mkdir()
        directory.with_suffix(".stamp").write_text(old)
        inflight_orphan = asset("3", old, False)
        inflight_orphan.with_suffix(".download").touch()
        # Original cache behavior may unlink a symlink to an asset, but
        # never modify its target or an unrelated hard-link target.
        external = root / "external"
        external.write_text("keep")
        external.chmod(0o444)
        symlink = cache / ("4" * 64)
        hardlink = cache / ("5" * 64)
        stamp_link = asset("6")
        if os.name != "nt":
            symlink.symlink_to(external)
            hardlink.hardlink_to(external)
            symlink.with_suffix(".stamp").write_text(old)
            hardlink.with_suffix(".stamp").write_text(old)
            stamp_link.with_suffix(".stamp").symlink_to(external)
        else:
            stamp_link.with_suffix(".stamp").write_text(fresh)
        env = dict(os.environ, QEMU_TEST_CACHE_DIR="relative")
        result = subprocess.run([sys.executable, str(SCRIPT)], cwd=root,
                                env=env, text=True, capture_output=True)
        assert result.returncode == 0, result.stderr
        for path in (expired, expired.with_suffix(".stamp"), legacy, orphan):
            assert not path.exists(), path
        for path in (retained, retained.with_suffix(".stamp"), fresh_orphan,
                     corrupt, corrupt.with_suffix(".stamp"), nonhex,
                     nonhex.with_suffix(".stamp"), active,
                     active.with_suffix(".download"), active.with_suffix(".stamp"),
                     directory, directory.with_suffix(".stamp"),
                     inflight_orphan.with_suffix(".stamp"),
                     inflight_orphan.with_suffix(".download"), stamp_link,
                     stamp_link.with_suffix(".stamp")):
            assert path.exists(), path
        if os.name != "nt":
            assert not symlink.is_symlink() and not hardlink.exists()
            assert not symlink.with_suffix(".stamp").exists()
            assert not hardlink.with_suffix(".stamp").exists()
            assert external.read_text() == "keep"
            assert external.stat().st_mode & 0o777 == 0o444
        # Running again neither re-removes files nor fails on stale metadata.
        again = subprocess.run([sys.executable, str(SCRIPT)], cwd=root,
                               env=env, text=True, capture_output=True)
        assert again.returncode == 0 and not again.stdout, again
        print("Functional cache cleanup and retention checks passed")


if __name__ == "__main__":
    main()

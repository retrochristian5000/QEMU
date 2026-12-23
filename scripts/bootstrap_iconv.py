# SPDX-License-Identifier: GPL-2.0-or-later
"""Shared native GNU iconv provider policy for the gettext and Git seeds."""

import hashlib
import os
from pathlib import Path
import platform
import shutil
import subprocess


def provider():
    """Return (canonical prefix, content identity), or the platform default."""
    if platform.system() != "Darwin":
        return "", ""
    explicit = [Path(value).expanduser().resolve()
                for name in ("WHP_ICONV_PREFIX", "WHP_GIT_ICONVDIR")
                if (value := os.environ.get(name))]
    if len(set(explicit)) > 1:
        raise RuntimeError("WHP_ICONV_PREFIX and WHP_GIT_ICONVDIR disagree")
    brew_roots = [Path("/opt/homebrew"), Path("/usr/local")]
    if platform.machine() == "x86_64":
        brew_roots.reverse()
    candidates = explicit or [root / "opt/libiconv" for root in brew_roots]
    for candidate in candidates:
        prefix = candidate.resolve()
        if not explicit and not candidate.exists():
            continue
        digest = hashlib.sha256()
        for relative in ("include/iconv.h", "lib/libiconv.dylib"):
            path = prefix / relative
            if not path.is_file() or not path.resolve().is_relative_to(prefix):
                raise RuntimeError(f"invalid GNU libiconv provider: {path}")
            digest.update(relative.encode())
            digest.update(hashlib.sha256(path.read_bytes()).digest())
        return str(prefix), digest.hexdigest()
    return "", ""


def library(prefix):
    return Path(prefix) / "lib/libiconv.dylib"


def links_provider(binary, prefix):
    if not prefix:
        return True
    otool = shutil.which("otool")
    if not otool:
        raise RuntimeError("otool is required to verify GNU libiconv")
    try:
        install_names = subprocess.check_output(
            [otool, "-D", str(library(prefix))], text=True).splitlines()[1:]
        deps = subprocess.check_output(
            [otool, "-L", str(binary)], text=True).splitlines()[1:]
    except subprocess.CalledProcessError as exc:
        raise RuntimeError("cannot inspect GNU libiconv dependency") from exc
    names = {line.strip() for line in install_names if line.strip()
             and not line.rstrip().endswith(":")}
    if not names or any(not Path(name).is_absolute() or
                        not Path(name).resolve().is_relative_to(Path(prefix).resolve())
                        for name in names):
        raise RuntimeError(f"unexpected GNU libiconv install name: {names}")
    linked = {line.strip().split(" (compatibility version", 1)[0]
              for line in deps}
    return names <= linked

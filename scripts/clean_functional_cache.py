#!/usr/bin/env python3
#
# SPDX-License-Identifier: GPL-2.0-or-later
#

"""Delete stale assets and their metadata from the functional-test cache."""

import os
import re
import stat
import sys
import time
from pathlib import Path


MAX_AGE = 183 * 24 * 60 * 60
# Assets downloaded before timestamp tracking use the QEMU 10.1 release date.
LEGACY_TIMESTAMP = time.mktime((2025, 8, 26, 0, 0, 0, 0, 0, 0))
ASSET_NAME = re.compile(r"[0-9a-f]{64}")


def entry_info(path):
    try:
        return path.lstat()
    except FileNotFoundError:
        return None


def read_stamp(path, default=None):
    info = entry_info(path)
    if info is None:
        return default
    if not stat.S_ISREG(info.st_mode):
        return None
    try:
        return int(path.read_text(encoding="ascii"))
    except (FileNotFoundError, PermissionError, UnicodeError, ValueError):
        # A concurrent update may leave the stamp briefly empty.  Do not
        # evict an asset whose age cannot be established.
        return None


def remove_entry(path):
    try:
        path.unlink()
    except FileNotFoundError:
        return
    except PermissionError:
        # Windows may refuse a read-only entry.  Never chmod link targets
        # or change permissions on another hard link.
        if os.name != "nt":
            raise
        info = entry_info(path)
        if info is None:
            return
        if (not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or
                info.st_mode & stat.S_IWRITE):
            raise
        path.chmod(info.st_mode | stat.S_IWRITE)
        path.unlink()


def clean_cache(cache_dir, now):
    # Avoid chdir: a relative QEMU_TEST_CACHE_DIR is relative to the caller,
    # not to the cache itself.
    for asset in cache_dir.iterdir():
        if ASSET_NAME.fullmatch(asset.name) is None:
            continue
        info = entry_info(asset)
        if info is None or not (stat.S_ISREG(info.st_mode) or
                                stat.S_ISLNK(info.st_mode)):
            continue
        if entry_info(asset.with_suffix(".download")) is not None:
            continue
        stamp = asset.with_suffix(".stamp")
        timestamp = read_stamp(stamp, LEGACY_TIMESTAMP)
        if timestamp is None or now - timestamp <= MAX_AGE:
            continue
        # Preserve a stamp which was refreshed while scanning the cache.
        if read_stamp(stamp, LEGACY_TIMESTAMP) != timestamp:
            continue
        if entry_info(asset.with_suffix(".download")) is not None:
            continue
        current = entry_info(asset)
        if current is None or not os.path.samestat(info, current):
            continue
        print(f"Removing {asset}.")
        remove_entry(asset)

    # Eviction used to leave a stamp for every removed download.  Remove
    # old orphaned metadata, but leave fresh stamps or active downloads
    # alone.  Symlinked or malformed metadata is not ours to delete.
    for stamp in cache_dir.glob("*.stamp"):
        if ASSET_NAME.fullmatch(stamp.stem) is None:
            continue
        asset = stamp.with_suffix("")
        timestamp = read_stamp(stamp)
        if timestamp is None or now - timestamp <= MAX_AGE:
            continue
        if (entry_info(asset) is not None or
                entry_info(asset.with_suffix(".download")) is not None):
            continue
        if read_stamp(stamp) == timestamp:
            print(f"Removing {stamp}.")
            remove_entry(stamp)


def main():
    cache_dir = Path(os.environ.get("QEMU_TEST_CACHE_DIR") or
                     Path.home() / ".cache" / "qemu", "download")
    if not cache_dir.is_dir():
        print(f"Cache dir {cache_dir} does not exist!", file=sys.stderr)
        return 1
    clean_cache(cache_dir, time.time())
    return 0


if __name__ == "__main__":
    sys.exit(main())

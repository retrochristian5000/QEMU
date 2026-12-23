# SPDX-License-Identifier: GPL-2.0-or-later
"""Shared native GNU iconv provider policy for the gettext and Git seeds."""

import hashlib
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile


def provider():
    """Return (canonical prefix, content identity), or the platform default."""
    if platform.system() != "Darwin":
        return "", ""
    explicit = [Path(value).expanduser().resolve()
                for name in ("WHP_ICONV_PREFIX", "WHP_GIT_ICONVDIR")
                if (value := os.environ.get(name))]
    policy = os.environ.get("WHP_ICONV_PROVIDER", "auto")
    if policy not in ("auto", "system"):
        raise RuntimeError("WHP_ICONV_PROVIDER must be auto or system")
    if policy == "system":
        if explicit:
            raise RuntimeError("WHP_ICONV_PROVIDER=system conflicts with a GNU libiconv prefix")
        return "", "system"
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
                if explicit:
                    raise RuntimeError(f"invalid GNU libiconv provider: {path}")
                print(f"warning: ignoring incomplete GNU libiconv: {path}", file=sys.stderr)
                break
            digest.update(relative.encode())
            digest.update(hashlib.sha256(path.read_bytes()).digest())
        else:
            return str(prefix), digest.hexdigest()
    return "", "system"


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


def links_system_provider(binary):
    """Verify the Darwin SDK's iconv, not an accidentally found package."""
    otool = shutil.which("otool")
    if not otool:
        raise RuntimeError("otool is required to verify system iconv")
    try:
        deps = subprocess.check_output([otool, "-L", str(binary)],
                                       text=True).splitlines()[1:]
    except subprocess.CalledProcessError as exc:
        raise RuntimeError("cannot inspect system iconv dependency") from exc
    names = [line.strip().split(" (compatibility version", 1)[0]
             for line in deps if "libiconv" in line and ".dylib" in line]
    return bool(names) and all(Path(name).parent == Path("/usr/lib") for name in names)


SYSTEM_PROBE = r"""
#include <errno.h>
#include <iconv.h>
#include <string.h>

static int conversion(const char *from, const char *input, size_t length,
                      const char *expected, size_t expected_length, int restart)
{
    iconv_t cd = iconv_open("UTF-8", from);
    char output[32] = {0}, *out = output, *in = (char *)input;
    size_t n = length, m = sizeof(output);
    if (cd == (iconv_t)-1)
        return 1;
    if (restart) {
        m = 1;
        if (iconv(cd, &in, &n, &out, &m) != (size_t)-1 || errno != E2BIG) {
            iconv_close(cd);
            return 2;
        }
        /* Git's existing ICONV_RESTART_RESET workaround. */
        if (iconv(cd, 0, 0, 0, 0) == (size_t)-1) {
            iconv_close(cd);
            return 3;
        }
        in = (char *)input;
        n = length;
        out = output;
        m = sizeof(output);
    }
    int failed = iconv(cd, &in, &n, &out, &m) == (size_t)-1 ||
                 n != 0 || (size_t)(out - output) != expected_length ||
                 memcmp(output, expected, expected_length) != 0;
    return iconv_close(cd) || failed;
}

int main(void)
{
    /* Darwin filenames: decomposed a-diaeresis to precomposed UTF-8. */
    if (conversion("UTF-8-MAC", "a\314\210", 3, "\303\244", 2, 0))
        return 1;
    /* Stateful Japanese conversion after E2BIG and restart. */
    if (conversion("ISO-2022-JP", "\033$B$\042\033(B", 8,
                   "\343\201\202", 3, 1))
        return 2;
    return 0;
}
"""


def probe_system(cc, flags, env):
    """Admit system iconv only if Git's required conversion paths work."""
    with tempfile.TemporaryDirectory(prefix="whp-system-iconv-") as tmp:
        source, binary = Path(tmp) / "probe.c", Path(tmp) / "probe"
        source.write_text(SYSTEM_PROBE, encoding="utf-8")
        try:
            subprocess.run([*cc, *flags, str(source), "-liconv", "-o", str(binary)],
                           env=env, check=True, stdout=sys.stderr, stderr=sys.stderr)
            if not links_system_provider(binary):
                raise RuntimeError("system iconv probe linked an external provider")
            subprocess.run([str(binary)], env=env, check=True,
                           stdout=sys.stderr, stderr=sys.stderr)
        except subprocess.CalledProcessError as exc:
            raise RuntimeError("macOS SDK iconv failed Unicode/restart probe; "
                               "select a working GNU libiconv with WHP_ICONV_PREFIX") from exc

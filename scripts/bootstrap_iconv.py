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
        for path in (prefix / "include/iconv.h", library(prefix)):
            relative = str(path.relative_to(prefix))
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
    libdir = Path(prefix) / "lib"
    unversioned = libdir / "libiconv.dylib"
    versioned = libdir / "libiconv.2.dylib"
    return versioned if not unversioned.is_file() and versioned.is_file() else unversioned



def system_iconv_inputs(sdk):
    """Bind the SDK header and linker stub as one provider, not PATH aliases."""
    if not sdk or not Path(sdk).is_absolute():
        raise RuntimeError("system iconv requires an absolute macOS SDK path")
    usr = Path(sdk) / "usr"
    header = usr / "include/iconv.h"
    if not header.is_file():
        raise RuntimeError(f"macOS SDK iconv header missing: {header}")
    for name in ("libiconv.tbd", "libiconv.2.tbd",
                 "libiconv.dylib", "libiconv.2.dylib"):
        link = usr / "lib" / name
        if link.is_file():
            return header, link
    raise RuntimeError(f"macOS SDK iconv linker input missing: {usr / 'lib'}")


def system_iconv_identity(sdk):
    digest = hashlib.sha256()
    for path in system_iconv_inputs(sdk):
        digest.update(str(path.relative_to(sdk)).encode())
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return "system:" + digest.hexdigest()


def iconv_header_directory(header, directory):
    """Put only the selected iconv.h ahead of unrelated -I directories."""
    header, directory = Path(header), Path(directory)
    if not header.is_file():
        raise RuntimeError(f"iconv header missing: {header}")
    directory.mkdir(parents=True, exist_ok=True)
    binding = directory / "iconv.h"
    if binding.is_symlink() and binding.resolve() == header.resolve():
        return directory
    if binding.exists() or binding.is_symlink():
        raise RuntimeError(f"conflicting iconv header binding: {binding}")
    binding.symlink_to(header.resolve())
    return directory


def _tool_output(tool, arguments):
    executable = shutil.which(tool)
    if not executable:
        raise RuntimeError(f"{tool} is required to verify iconv")
    try:
        return subprocess.check_output([executable, *map(str, arguments)], text=True)
    except subprocess.CalledProcessError as exc:
        raise RuntimeError(f"{tool} could not inspect {arguments[-1]}") from exc


def _slice(path, arch, *, compatible=False):
    if not arch:
        return ""
    available = _tool_output("lipo", ["-archs", path]).split()
    if arch in available:
        return arch
    # The native linker and runtime, not this metadata probe, decide whether
    # an arm64 dylib is usable by an arm64e executable. Never substitute x86.
    if compatible and arch == "arm64e" and "arm64" in available:
        return "arm64"
    raise RuntimeError(f"iconv architecture {arch} unavailable in {path}: {available}")


def _otool(path, flag, arch=""):
    return _tool_output("otool", [*(["-arch", arch] if arch else []), flag, path])


def _install_names(path, arch=""):
    selected = _slice(path, arch, compatible=True)
    return {line.strip() for line in _otool(path, "-D", selected).splitlines()[1:]
            if line.strip().startswith(("/", "@")) and not line.rstrip().endswith(":")}


def _dependencies(binary, arch=""):
    return {line.strip().split(" (compatibility version", 1)[0]
            for line in _otool(binary, "-L", arch).splitlines()[1:]
            if " (compatibility version" in line}


def _rpaths(binary, arch=""):
    paths = []
    is_rpath = False
    for line in _otool(binary, "-l", arch).splitlines():
        line = line.strip()
        if line.startswith("cmd "):
            is_rpath = line == "cmd LC_RPATH"
        elif is_rpath and line.startswith("path "):
            paths.append(line[5:].rsplit(" (offset ", 1)[0])
            is_rpath = False
    return paths


def _expand_loader(name, binary, executable=None):
    if name.startswith("@loader_path/"):
        return Path(binary).resolve().parent / name[len("@loader_path/"):]
    if name.startswith("@executable_path/"):
        if executable is None and Path(binary).suffix != ".dylib":
            executable = binary
        if executable is not None:
            return Path(executable).resolve().parent / name[len("@executable_path/"):]
    if Path(name).is_absolute():
        return Path(name)
    return None


def _same_file(candidate, selected):
    return candidate is not None and candidate.is_file() and candidate.samefile(selected)


def provider_rpath_flags(prefix, arch=""):
    """Add only the runpath that resolves a selected relocatable library."""
    if not prefix:
        return []
    lib = library(prefix)
    names = _install_names(lib, arch)
    for name in sorted(names):
        if name.startswith("@rpath/"):
            suffix = name[len("@rpath/"):]
            for base in (lib.parent, Path(prefix)):
                if _same_file(base / suffix, lib):
                    return ["-Xlinker", "-rpath", "-Xlinker", str(base)]
            raise RuntimeError(f"GNU libiconv runpath cannot locate {lib}: {name}")
    return []


def links_provider(binary, prefix, arch="", executable=None):
    if not prefix:
        return True
    selected = library(prefix)
    names = _install_names(selected, arch)
    if not names:
        raise RuntimeError(f"no GNU libiconv install name: {selected}")
    # A universal dylib can use different IDs for different architectures.
    # Inspect the requested slice only; then resolve the actual load command.
    linked = _dependencies(binary, arch)
    for name in names & linked:
        if name.startswith("@rpath/"):
            suffix = name[len("@rpath/"):]
            loaders = [binary]
            if executable is not None and Path(executable) != Path(binary):
                loaders.append(executable)
            for loader in loaders:
                for rpath in _rpaths(loader, arch):
                    base = _expand_loader(rpath, loader, executable)
                    if base is not None and (base / suffix).is_file():
                        return _same_file(base / suffix, selected)
        elif _same_file(_expand_loader(name, binary, executable), selected):
            return True
    return False


def links_system_provider(binary, arch=""):
    """Verify the Darwin SDK's iconv, not an accidentally found package."""
    names = [name for name in _dependencies(binary, arch)
             if "libiconv" in Path(name).name and name.endswith(".dylib")]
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


def probe_system(cc, flags, env, arch="", include_dir=None):
    """Admit system iconv only if Git's required conversion paths work."""
    with tempfile.TemporaryDirectory(prefix="whp-system-iconv-") as tmp:
        source, binary = Path(tmp) / "probe.c", Path(tmp) / "probe"
        source.write_text(SYSTEM_PROBE, encoding="utf-8")
        header, link = system_iconv_inputs(env.get("SDKROOT"))
        include_dir = include_dir or iconv_header_directory(header, Path(tmp) / "include")
        try:
            subprocess.run([*cc, "-I" + str(include_dir), *flags, str(source),
                            str(link), "-o", str(binary)],
                           env=env, check=True, stdout=sys.stderr, stderr=sys.stderr)
            _slice(binary, arch)
            if not links_system_provider(binary, arch):
                raise RuntimeError("system iconv probe linked an external provider")
            subprocess.run([str(binary)], env=env, check=True,
                           stdout=sys.stderr, stderr=sys.stderr)
        except subprocess.CalledProcessError as exc:
            raise RuntimeError("macOS SDK iconv failed Unicode/restart probe; "
                               "select a working GNU libiconv with WHP_ICONV_PREFIX") from exc


def probe_external(cc, flags, env, prefix, arch, include_dir=None):
    """Let the native linker and executable validate compatible library slices."""
    with tempfile.TemporaryDirectory(prefix="whp-external-iconv-") as tmp:
        source, binary = Path(tmp) / "probe.c", Path(tmp) / "probe"
        source.write_text(
            '#include <iconv.h>\n'
            'int main(void) { char input[] = "A", output[4] = {0}; '
            'char *in = input, *out = output; size_t n = 1, m = 4; '
            'iconv_t cd = iconv_open("UTF-16LE", "UTF-8"); '
            'if (cd == (iconv_t)-1) return 1; '
            'size_t converted = iconv(cd, &in, &n, &out, &m); '
            'return iconv_close(cd) || converted == (size_t)-1 || '
            'n != 0 || m != 2 || output[0] != 65 || output[1] != 0; }\n',
            encoding="utf-8")
        include_dir = include_dir or iconv_header_directory(
            Path(prefix) / "include/iconv.h", Path(tmp) / "include")
        try:
            subprocess.run([*cc, "-I" + str(include_dir), *flags,
                            str(source), str(library(prefix)), "-o", str(binary)],
                           env=env, check=True, stdout=sys.stderr, stderr=sys.stderr)
            _slice(binary, arch)
            if not links_provider(binary, prefix, arch):
                raise RuntimeError(f"iconv probe linked a different provider: {prefix}")
            subprocess.run([str(binary)], env=env, check=True,
                           stdout=sys.stderr, stderr=sys.stderr)
        except subprocess.CalledProcessError as exc:
            raise RuntimeError(f"GNU libiconv cannot link/run for {arch}: {prefix}") from exc

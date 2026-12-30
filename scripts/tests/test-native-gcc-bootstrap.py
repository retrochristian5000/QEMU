#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the native GCC seed for LLVM without compiling GCC.

A stand-in GCC repository supplies configure and make targets that install
wrappers around the system compiler, so the real bootstrap script runs whole.
"""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CLANG = (ROOT / "scripts/bootstrap-native-clang.bash").read_text(encoding="utf-8")
BUILD = (ROOT / "build.sh").read_text(encoding="utf-8")

FAKE_CONFIGURE = r'''#!/bin/sh
set -eu
for arg in "$@"; do
    case "$arg" in
        --prefix=*) prefix=${arg#--prefix=} ;;
        --with-pkgversion=*) version=${arg#--with-pkgversion=} ;;
    esac
done
printf '%s\n' "$* runtime=$CXXFLAGS_FOR_TARGET" >> "$WHP_TEST_LOG/configure"
cat > Makefile <<EOF_MAKE
bootstrap-lean:
	@echo built >> "$WHP_TEST_LOG/bootstrap"
	@test ! -e "$WHP_TEST_LOG/fail-build"
install-strip:
	mkdir -p "\$(DESTDIR)$prefix/bin"
	cp gcc g++ "\$(DESTDIR)$prefix/bin/"
EOF_MAKE
for name in gcc g++; do
    static='-static-libgcc -static-libstdc++'
    [ "$name" = g++ ] || static=-static-libgcc
    [ ! -e "$WHP_TEST_LOG/shared-runtime" ] || static=
    cat > "$name" <<EOF_CC
#!/bin/sh
case "\$1" in
    --version) echo "$name ($version) 17.0.0"; exit 0 ;;
    -dumpfullversion) echo 17.0.0; exit 0 ;;
esac
exec "$WHP_TEST_REAL/$name" $static "\$@"
EOF_CC
    chmod +x "$name"
done
'''


def git(repo: Path, *args: str) -> str:
    return subprocess.run(
        ["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid",
         "-c", "commit.gpgsign=false", "-C", str(repo), *args],
        check=True, capture_output=True, text=True).stdout.strip()


def between(text: str, name: str) -> str:
    begin, end = f"# {name}_BEGIN\n", f"# {name}_END\n"
    assert text.count(begin) == text.count(end) == 1, name
    return text.split(begin, 1)[1].split(end, 1)[0]


def check_selection(tmp: Path) -> None:
    scripts = tmp / "select"
    scripts.mkdir()
    stub = scripts / "bootstrap-native-gcc.sh"
    stub.write_text("#!/bin/sh\necho /managed/gcc\n")
    stub.chmod(0o755)
    program = (
        f'set -euo pipefail\nSCRIPT_DIR="{scripts}"\n'
        + between(CLANG, "WHP_NATIVE_LLVM_GCC_SEED")
        + 'printf "%s|%s\\n" "${NATIVE_LLVM_BOOTSTRAP_CC:-}" '
          '"${NATIVE_LLVM_BOOTSTRAP_CXX:-}"\n')
    base = {k: v for k, v in os.environ.items()
            if not k.startswith("NATIVE_LLVM_BOOTSTRAP_")}

    def run(**extra: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(["bash", "-c", program], env={**base, **extra},
                              capture_output=True, text=True)

    assert run().stdout == "|\n"
    assert run(NATIVE_LLVM_BOOTSTRAP_CC="/my/cc").stdout == "/my/cc|\n"
    chosen = run(NATIVE_LLVM_BOOTSTRAP_COMPILER="gcc")
    assert chosen.stdout == "/managed/gcc/bin/gcc|/managed/gcc/bin/g++\n", chosen
    clash = run(NATIVE_LLVM_BOOTSTRAP_COMPILER="gcc", NATIVE_LLVM_BOOTSTRAP_CXX="/c")
    assert clash.returncode == 1 and "conflicts" in clash.stderr
    assert run(NATIVE_LLVM_BOOTSTRAP_COMPILER="icc").returncode == 1
    stub.write_text("#!/bin/sh\nexit 1\n")
    assert run(NATIVE_LLVM_BOOTSTRAP_COMPILER="gcc").returncode == 1

    # CMake would otherwise compile LLVM in GCC's experimental modules mode.
    assert CLANG.count("    -DCMAKE_CXX_SCAN_FOR_MODULES=OFF\n") == 1

    # The managed seed must be chosen before normal seed admission.
    assert (CLANG.index("WHP_NATIVE_LLVM_GCC_SEED_END")
            < CLANG.index("WHP_NATIVE_LLVM_SEED_SELECTION_BEGIN"))

    start = BUILD.index('    case "${NATIVE_LLVM_BOOTSTRAP_COMPILER:-auto}:$WHP_HOST_OS" in')
    preflight = BUILD[start:BUILD.index("    esac\n", start) + len("    esac\n")]
    for value, host, status in (("auto", "macos", 0), ("gcc", "linux", 0),
                                ("gcc", "macos", 1), ("tcc", "linux", 1)):
        result = subprocess.run(
            ["sh", "-c", preflight], capture_output=True, text=True,
            env={**base, "NATIVE_LLVM_BOOTSTRAP_COMPILER": value, "WHP_HOST_OS": host})
        assert result.returncode == status, (value, host, result)
    assert start < BUILD.index("scripts/bootstrap-native-clang.sh")


def check_reuse(tmp: Path) -> None:
    """The managed GCC must not accept an LLVM built by another compiler."""
    def marker(version: str, revision: str = "abc") -> str:
        return (f"LLVM_GIT_COMMIT={revision}\nBOOTSTRAP_CC=/x/{version}/gcc\n"
                f"BOOTSTRAP_CC_VERSION=gcc {version}\n"
                f"BOOTSTRAP_CXX_VERSION=g++ {version}")

    installed = tmp / "marker"
    program = ('set -euo pipefail\nmarker="$1"\nexpected_marker="$2"\n'
               + between(CLANG, "WHP_NATIVE_LLVM_INSTALLED_IDENTITY")
               + "native_llvm_installed_marker_matches\n")
    for choice, old, new, reused in (
            ("auto", marker("13"), marker("17"), True),
            ("gcc", marker("17"), marker("17"), True),
            ("gcc", marker("13"), marker("17"), False),
            ("gcc", "LLVM_GIT_COMMIT=abc", marker("17"), False),
            ("gcc", marker("17", "old"), marker("17"), False)):
        installed.write_text(old + "\n")
        result = subprocess.run(
            ["bash", "-c", program, "reuse", str(installed), new],
            env={**os.environ, "NATIVE_LLVM_BOOTSTRAP_COMPILER": choice},
            capture_output=True, text=True)
        assert (result.returncode == 0) is reused, (choice, old, result.stderr)
        assert not result.stderr, result.stderr


def check_bootstrap(tmp: Path) -> None:
    source = tmp / "source"
    source.mkdir()
    for name in ("scripts", "seeds"):
        shutil.copytree(ROOT / name, source / name, symlinks=True,
                        ignore=shutil.ignore_patterns("tests", "__pycache__"))
    git(source, "init", "-q")
    gcc = source / "toolchains/gcc"
    (gcc / "contrib").mkdir(parents=True)
    git(gcc, "init", "-q")
    for name, text in (("configure", FAKE_CONFIGURE),
                       ("contrib/gcc_update", "#!/bin/sh\nexit 0\n")):
        (gcc / name).write_text(text)
        (gcc / name).chmod(0o755)

    def pin() -> str:
        git(gcc, "add", "-A")
        git(gcc, "commit", "-q", "--allow-empty", "-m", "gcc")
        revision = git(gcc, "rev-parse", "HEAD")
        git(source, "update-index", "--add", "--cacheinfo",
            f"160000,{revision},toolchains/gcc")
        git(source, "commit", "-q", "-m", "pin")
        return revision

    log = tmp / "log"
    log.mkdir()
    prefix = tmp / "out/install"
    work = tmp / "out/work"
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("NATIVE_", "GIT_")) and k != "CXX_FOR_BUILD"}
    env.update(
        NATIVE_GCC_DIR=str(prefix), NATIVE_GCC_WORK_DIR=str(work), JOBS="1",
        WHP_TEST_LOG=str(log), CC_FOR_BUILD="gcc",
        WHP_TEST_REAL=str(Path(shutil.which("gcc") or "/usr/bin/gcc").parent),
        # The stand-in never uses the math libraries.
        NATIVE_GCC_MATH_MODE="auto",
        # None of these may reach the compiler build.
        CFLAGS="--whp-poison", CXXFLAGS="--whp-poison", LDFLAGS="--whp-poison",
        CXXFLAGS_FOR_TARGET="--whp-poison")
    script = source / "scripts/bootstrap-native-gcc.sh"

    def run(**extra: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run([str(script)], env={**env, **extra},
                              capture_output=True, text=True, timeout=300)

    def builds() -> int:
        path = log / "bootstrap"
        return len(path.read_text().splitlines()) if path.exists() else 0

    # The downloader is only for hosts without GMP, MPFR and MPC.
    (gcc / "contrib/download_prerequisites").write_text("#!/bin/sh\nexit 0\n")
    (gcc / "contrib/download_prerequisites").chmod(0o755)
    first = pin()
    result = run()
    assert result.returncode == 0, result.stderr
    assert result.stdout == f"{prefix}\n", "stdout must hold only the prefix"
    assert builds() == 1
    configured = (log / "configure").read_text()
    for flag in ("--enable-bootstrap", "--enable-languages=c,c++",
                 "--disable-shared", "runtime=-g -O2 -fPIC", f"WHP {first[:12]}"):
        assert flag in configured, flag
    assert "--target" not in configured, "the seed is native, not a cross compiler"
    assert not (work / ".lock").exists()

    assert run().stdout == f"{prefix}\n" and builds() == 1, "cache hit rebuilt GCC"
    (prefix / "bin/g++").unlink()
    assert run().returncode == 0 and builds() == 2, "damaged prefix was reused"
    assert run(NATIVE_GCC_FORCE_REBUILD="1").returncode == 0 and builds() == 3

    # A failed build or a compiler that fails its checks keeps the old prefix.
    good = (prefix / "bin/gcc").read_text()
    second = pin()
    assert second != first
    for blocker, message in (("fail-build", "bootstrap failed"),
                             ("shared-runtime", "shared GCC runtime")):
        (log / blocker).touch()
        result = run(NATIVE_GCC_FORCE_REBUILD="1")
        assert result.returncode != 0 and message in result.stderr, result.stderr
        assert result.stdout == ""
        assert (prefix / "bin/gcc").read_text() == good, blocker
        assert not (work / ".lock").exists()
        (log / blocker).unlink()
    assert run().returncode == 0
    assert second[:12] in (prefix / "bin/gcc").read_text(), "new pin was not built"

    (work / ".lock").mkdir()
    result = run(NATIVE_GCC_FORCE_REBUILD="1")
    assert result.returncode != 0 and "another native GCC bootstrap" in result.stderr
    assert (work / ".lock").exists(), "removed a lock owned by another build"
    (work / ".lock").rmdir()

    # macOS stops before it touches Git, compilers or the network.
    fake = tmp / "darwin"
    fake.mkdir()
    (fake / "uname").write_text("#!/bin/sh\necho Darwin\n")
    (fake / "uname").chmod(0o755)
    result = subprocess.run(
        ["bash", str(source / "scripts/bootstrap-native-gcc.bash")],
        env={**env, "PATH": f"{fake}:{env['PATH']}"},
        capture_output=True, text=True)
    assert result.returncode == 1 and "Apple Silicon" in result.stderr, result.stderr


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="whp-native-gcc-test-") as name:
        tmp = Path(name).resolve()
        check_selection(tmp)
        check_reuse(tmp)
        if sys.platform.startswith("linux"):
            check_bootstrap(tmp)
        else:
            print("native GCC bootstrap flow: skipped (Linux only)")
    print("native GCC seed for LLVM: passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import os
import pathlib
import re
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[2]
build = (ROOT / "build.sh").read_text(encoding="utf-8")
host_libraries = (ROOT / "scripts/whp-build/host-libraries.sh").read_text(
    encoding="utf-8"
)
host_tools = (ROOT / "scripts/whp-build/host-tools.sh").read_text(
    encoding="utf-8"
)

def require(text: str, needle: str, label: str) -> None:
    if needle not in text:
        raise SystemExit(f"error: missing {label}: {needle}")

require(
    host_libraries,
    "whp_prepare_bootstrap_zlib()",
    "bootstrap zlib phase helper definition",
)
require(
    host_libraries,
    "whp_prepare_qemu_host_libraries()",
    "host-library phase helper definition",
)
require(
    build,
    '. "$SOURCE_DIR/scripts/whp-build/host-libraries.sh"',
    "host-library phase module load",
)
require(
    build,
    'if [ "$BOOTSTRAP_NATIVE_LLVM" = 0 ]; then\n    whp_prepare_qemu_host_libraries',
    "non-LLVM early host-library path",
)
require(
    build,
    'if [ "$BOOTSTRAP_NATIVE_LLVM" = 1 ]; then\n    # These libraries are linked into QEMU itself.',
    "LLVM deferred host-library path",
)

library_module = build.index(
    '. "$SOURCE_DIR/scripts/whp-build/host-libraries.sh"'
)
tool_module = build.index(
    '. "$SOURCE_DIR/scripts/whp-build/host-tools.sh"'
)
if not library_module < tool_module:
    raise SystemExit(
        "error: host-library helper definitions must load before host-tool execution"
    )

# Invalid LLVM feature selections must fail before spending time on managed
# dependencies. Loading the saved configuration is the last prerequisite for
# validating environment overrides; CMake, Ninja and Git do not belong here.
config_load = build.index('eval "$WHP_CONFIG_ENV"')
llvm_preflight = build.index(
    'BOOTSTRAP_NATIVE_LLVM=$(whp_require_binary_switch BOOTSTRAP_NATIVE_LLVM '
)
lld_preflight = build.index('case "$WHP_ARM64E_USE_LLD" in')
pgo_stage = build.index('if [ "${QEMU_HOST_PGO:-off}" = use ]')
git_cache_phase = build.index("whp_prepare_git_dependent_cache()")
if not (
    config_load < llvm_preflight < lld_preflight < pgo_stage
    < git_cache_phase < tool_module
):
    raise SystemExit(
        "error: LLVM and LLD option validation must precede managed host tools"
    )
if build.count('BOOTSTRAP_NATIVE_LLVM=$(whp_require_binary_switch') != 1:
    raise SystemExit("error: native LLVM switch has multiple validation owners")
if build.count('case "$WHP_ARM64E_USE_LLD" in') != 1:
    raise SystemExit("error: ARM64e linker selection has multiple validation owners")

# Run only the actual POSIX preflight fragment, not the heavyweight build.
# This also verifies that disabling LLVM does not impose an LLVM-only linker
# restriction on an otherwise valid QEMU run.
guard = (
    "BOOTSTRAP_NATIVE_LLVM=$(whp_require_binary_switch"
    + build.split("BOOTSTRAP_NATIVE_LLVM=$(whp_require_binary_switch", 1)[1]
      .split("# The retired BOOTSTRAP_SCCACHE menu toggle", 1)[0]
)
preflight_script = (
    'set -e\n. "$1"\n'
    + guard
    + '\nprintf "%s|%s\\n" "$BOOTSTRAP_NATIVE_LLVM" '
      '"${WHP_ARM64E_USE_LLD:-unset}"\n'
)
shell_helpers = ROOT / "scripts/whp-build/shell-functions.sh"


def run_llvm_preflight(llvm: str, lld,
                       **extra: str) -> subprocess.CompletedProcess[str]:
    env = os.environ.copy()
    for name in ("WHP_HOST_OS", "WHP_MACOS_ARCH", "QEMU_HOST_LINKER", "QEMU_ASAN",
                 "WHP_ARM64E_USE_LLD"):
        env.pop(name, None)
    env["BOOTSTRAP_NATIVE_LLVM"] = llvm
    if lld is not None:
        env["WHP_ARM64E_USE_LLD"] = lld
    env.update(extra)
    # Exercise policy validation only. The real launcher has a separate
    # C++ seed selection stage inside this fragment for non-probe builds.
    env["WHP_SHELL_PROBE_ONLY"] = "1"
    return subprocess.run(
        ["/bin/sh", "-c", preflight_script, "llvm-preflight", str(shell_helpers)],
        env=env, text=True, capture_output=True, check=False,
    )


for llvm, lld, accepted in (
    ("0", "broken", True),
    ("1", "0", True),
    ("1", "1", True),
    ("garbled", "0", False),
    ("1", "garbled", False),
):
    outcome = run_llvm_preflight(llvm, lld)
    if (outcome.returncode == 0) != accepted:
        raise SystemExit(
            f"error: unexpected LLVM preflight result for {llvm}/{lld}: "
            f"{outcome.stderr}"
        )

# The documented QEMU_HOST_LINKER=lld choice opts ARM64e in to LLD. Requests
# that cannot be met must stop here, not after a full LLVM build.
for arch, linker, asan, lld, expected in (
    ("arm64e", "lld", "n", None, "1|1"),
    ("arm64e", "lld", "n", "1", "1|1"),
    ("arm64e", "auto", "n", None, "1|0"),
    ("arm64e", "system", "n", None, "1|0"),
    ("arm64", "lld", "n", None, "1|0"),
    ("arm64e", "lld", "n", "0", None),
    ("arm64e", "lld", "y", None, None),
    ("arm64", "lld", "1", None, None),
):
    outcome = run_llvm_preflight(
        "1", lld, WHP_HOST_OS="macos", WHP_MACOS_ARCH=arch,
        QEMU_HOST_LINKER=linker, QEMU_ASAN=asan)
    actual = outcome.stdout.strip() if outcome.returncode == 0 else None
    if actual != expected or (expected is None and
                              "QEMU_HOST_LINKER=lld conflicts with" not in outcome.stderr):
        raise SystemExit(
            f"error: wrong LLD preflight for {arch}/{linker}/asan={asan}/{lld}: "
            f"{actual} {outcome.stderr}")

# Test the real early C++ selection in both LLVM lanes, including a failure.
# A previously selected C++ root must remain independent from artifact CC/CXX.
import tempfile
with tempfile.TemporaryDirectory(prefix="whp-cxx-root-") as tmp:
    fixture = pathlib.Path(tmp)
    seed = fixture / "cxx.sh"
    seed.write_text('#!/bin/sh\n'
                    '[ "${FAIL_CXX:-0}" = 0 ] || exit 1\n'
                    'printf "%s\\n" /validated/clang++\n')
    seed.chmod(0o755)
    early_cxx = build[build.index("# Resolve the C++ seed before"):
                      build.index('if [ "$BOOTSTRAP_NATIVE_LLVM" = 1 ]; then',
                                  build.index("# Resolve the C++ seed before"))]
    for llvm, host, fail, probe, expected in (
        ("0", "linux", "0", "0", "/validated/clang++|/artifact/cc|/artifact/cxx"),
        ("1", "linux", "0", "0", "/validated/clang++|/artifact/cc|/artifact/cxx"),
        ("1", "macos", "0", "0", "/validated/clang++|/artifact/cc|/artifact/cxx"),
        ("1", "linux", "1", "0", None),
        ("1", "windows", "1", "0", "|/artifact/cc|/artifact/cxx"),
        ("1", "linux", "1", "1", "|/artifact/cc|/artifact/cxx"),
    ):
        outcome = subprocess.run(
            ["/bin/sh", "-c", "set -e\n" + early_cxx +
             '\nprintf "%s|%s|%s" "${CXX_FOR_BUILD:-}" "$CC" "$CXX"'],
            env={"PATH": os.environ["PATH"], "SEEDS_DIR": str(fixture),
                 "BOOTSTRAP_NATIVE_LLVM": llvm, "WHP_HOST_OS": host,
                 "WHP_SHELL_PROBE_ONLY": probe, "FAIL_CXX": fail,
                 "CC": "/artifact/cc", "CXX": "/artifact/cxx",
                 "CC_FOR_BUILD": "/validated/clang"},
            capture_output=True, text=True)
        assert (outcome.stdout if outcome.returncode == 0 else None) == expected, outcome

# Schedule independent, small host dependencies before larger Autotools and
# Bash trees, but never move a consumer before the tools needed to build it.
# Seed Git is selected by build.sh ahead of the parent source updater;
# host-tools only consumes the already validated choice.
seed_git_hook = build.index('WHP_GIT_SEED=$("$SEEDS_DIR/git.sh" --print-seed)')
source_update_hook = build.index(
    '/bin/sh "$SOURCE_DIR/scripts/whp-build/update-source.sh"'
)
late_git_hook = build.index(
    '. "$SOURCE_DIR/scripts/whp-build/host-tools.sh"'
)
require(
    build, 'WHP_GIT_SEED=$("$SEEDS_DIR/git.sh" --print-seed) || return 1',
    "Git seed fail-closed selection",
)
require(
    build,
    "printf 'QEMU seed git: %s\\n' \"$WHP_GIT_SEED\" >&2",
    "Git seed diagnostic",
)
require(
    host_tools, 'WHP_GIT_SEED_SELECTED:-0',
    "host tools consume one already validated seed Git",
)
if 'git.sh" --print-seed' in host_tools:
    raise SystemExit("error: Git seed selected twice in host tools")
if not seed_git_hook < source_update_hook < late_git_hook:
    raise SystemExit("error: Git seed must be selected before source updater")
# Perl's first usable interpreter must precede managed Autotools, but
# selected native roots must already exist before the Perl builder runs.
perl_hook = host_tools.index("scripts/ensure-perl.py")
if not host_tools.index("whp_prepare_bootstrap_zlib") < perl_hook:
    raise SystemExit("error: bootstrap zlib must precede managed Perl")
require(
    host_tools, 'WHP_PERL_BOOTSTRAP_SEED=$WHP_PERL_ROOT',
    "independent root Perl interpreter for the managed Perl build",
)
for label, seed in (
    ("Git", 'WHP_GIT_SEED=$("$SEEDS_DIR/git.sh" --print-seed)'),
    ("GNU Make", 'export WHP_MAKE_SEED MAKE_CMD MAKE'),
    ("native C", 'export CC_FOR_BUILD'),
    ("native C++", 'export CXX_FOR_BUILD'),
):
    if build.index(seed) >= build.index(
        '. "$SOURCE_DIR/scripts/whp-build/host-tools.sh"'
    ):
        raise SystemExit(f"error: {label} seed selected after managed Perl")
if host_tools.index("scripts/ensure-automake.py") <= perl_hook:
    raise SystemExit("error: managed Automake must remain after Perl")
zlib_hook = host_tools.index("whp_prepare_bootstrap_zlib")
automake_hook = host_tools.index("scripts/ensure-automake.py")
gawk_hook = host_tools.index("scripts/ensure-gawk.py")
autoconf_hook = host_tools.index("scripts/ensure-autoconf.py")
make_hook = host_tools.index("scripts/ensure-make.py")
sed_hook = host_tools.index("scripts/ensure-sed.py")
git_hook = host_tools.index("scripts/ensure-git.py")
ninja_hook = host_tools.index("scripts/ensure-ninja.py")
bash_hook = host_tools.index("scripts/ensure-bash.py")

if not (
    bash_hook
    < host_tools.index('CONFIG_SHELL="$WHP_BUILD_BASH"')
    < zlib_hook
    < automake_hook
    < gawk_hook
    < autoconf_hook
    < sed_hook
    < make_hook
    < git_hook
    < ninja_hook
):
    raise SystemExit(
        "error: expected Bash handoff -> bootstrap-zlib -> Automake -> Gawk -> "
        "Autoconf -> sed -> Make -> managed Git -> Ninja pre-LLVM order"
    )
# The Git-dependent cache stage executes *inside* host-tools, between the
# final Git selection and the Ninja stage. It is declared in build.sh
# before host-tools is sourced, and reconciles initialized source before Cargo.
cache_hook = host_tools.index("whp_prepare_git_dependent_cache || exit 1")
git_final = host_tools.index('GIT="$WHP_GIT_SEED"')
if not bash_hook < git_final < cache_hook < ninja_hook:
    raise SystemExit(
        "error: Bash must precede final Git, then sccache and Ninja"
    )
cache_definition = build.index("whp_prepare_git_dependent_cache()")
host_source = build.index('. "$SOURCE_DIR/scripts/whp-build/host-tools.sh"')
if not cache_definition < host_source:
    raise SystemExit("error: Git-dependent cache callback was defined too late")
if not (
    build.index('scripts/whp-build/update-submodules.py')
    < build.index('scripts/ensure-sccache.py')
    < build.index('scripts/bootstrap-native-clang.sh')
):
    raise SystemExit("error: Git reconciliation -> sccache -> LLVM boundary shifted")

if host_tools.count("whp_prepare_bootstrap_zlib") != 1:
    raise SystemExit("error: bootstrap zlib must have exactly one host-tool call")
if host_tools.count("scripts/ensure-ninja.py") != 1:
    raise SystemExit("error: Ninja must use one bounded bootstrap call")

# Execute the host-tool decision with the real zlib helper and a failing
# build command. A disabled Git lane must not let that failure block LLVM
# or pass an inherited bootstrap prefix to the later QEMU artifact phase.
early_zlib = host_tools[
    host_tools.index("# Git source acquisition only needs the validated seed."):
    host_tools.index("# Build managed Perl before")
]
early_zlib_script = (
    'set -eu\n. "$1"\n. "$2"\n'
    'seed_python() { printf "%s\\n" "$*" >&2; return 1; }\n'
    'PYTHON=seed_python\n' + early_zlib
    + '\nprintf "prefix=%s deferred=%s\\n" "${WHP_GIT_ZLIB_PREFIX-unset}" "$WHP_GIT_DEFERRED"\n'
)
for git, os_name, shell_probe, portable_probe, llvm, needs_zlib in (
    ("0", "macos", "0", "0", "0", False),
    ("n", "linux", "0", "0", "0", False),
    ("1", "windows", "0", "0", "0", False),
    ("1", "macos", "1", "0", "0", False),
    ("1", "linux", "0", "1", "0", False),
    ("auto", "macos", "0", "0", "0", True),
    ("1", "linux", "0", "0", "0", True),
    ("auto", "macos", "0", "0", "1", False),
    ("1", "linux", "0", "0", "1", False),
):
    env = dict(os.environ, BOOTSTRAP_GIT=git, BOOTSTRAP_ZLIB="1",
               BOOTSTRAP_NATIVE_LLVM=llvm, WHP_HOST_OS=os_name, WHP_SHELL_PROBE_ONLY=shell_probe,
               WHP_PORTABLE_PROBE_ONLY=portable_probe,
               WHP_GIT_ZLIB_PREFIX="/stale", SOURCE_DIR=str(ROOT),
               BUILD_DIR="/build", CC_FOR_BUILD="/seed/cc")
    result = subprocess.run(
        ["/bin/sh", "-c", early_zlib_script, "early-zlib",
         str(ROOT / "scripts/whp-build/shell-functions.sh"),
         str(ROOT / "scripts/whp-build/host-libraries.sh")],
        env=env, text=True, capture_output=True, check=False,
    )
    expected_error = (
        f"{ROOT / 'scripts/ensure-zlib.py'} --build-dir /build "
        "--mode force --role bootstrap --cc /seed/cc\n"
        if needs_zlib else ""
    )
    if (result.returncode, result.stdout, result.stderr) != (
        (1, "", expected_error) if needs_zlib else (0, f"prefix=unset deferred={llvm}\n", "")
    ):
        raise SystemExit(
            f"error: unexpected Git/zlib result for {git}/{os_name}/"
            f"{shell_probe}/{portable_probe}: {result}"
        )

# Git zlib remains isolated from artifact zlib; the Git compiler is
# explicitly selected for its early or post-LLVM role.
require(
    host_libraries,
    '--role bootstrap --cc "${2:-$CC_FOR_BUILD}"',
    "zlib build-machine compiler admission before managed Make",
)
require(
    build,
    'export WHP_MAKE_SEED MAKE_CMD MAKE',
    "seed Make must exist before host-tool execution",
)
require(
    build,
    'export CC_FOR_BUILD',
    "native C seed must exist before host-tool execution",
)

# Log labels describe the generic tool role, not the selected implementation.
for label in ("awk", "grep", "sed", "make", "cc", "ld"):
    require(build, f"QEMU seed {label}:", f"{label} seed diagnostic")
for previous in (
    "QEMU seed AWK:", "QEMU seed GNU Make:",
    "QEMU bootstrap C compiler:", "QEMU bootstrap native linker:",
):
    if previous in build:
        raise SystemExit(f"error: obsolete seed diagnostic: {previous}")
require(
    host_tools, "QEMU make: WHP managed",
    "generic managed Make diagnostic",
)

artifact_zlib_hook = host_libraries.index("whp_prepare_zlib_phase artifact")
sdl_hook = host_libraries.index("BOOTSTRAP_SDL=")
if not artifact_zlib_hook < sdl_hook:
    raise SystemExit("error: artifact zlib must be resolved before SDL/JACK")

llvm_hook = build.index('scripts/bootstrap-native-clang.sh')
deferred_comment = build.index(
    "These libraries are linked into QEMU itself. Stage them only after"
)
libtool_hook = build.index("scripts/ensure-libtool.py")
gettext_hook = build.index("scripts/ensure-gettext.py")

archive_recheck = build.index('whp_archive_tool_signature_now="$AR|$RANLIB|$NM"')
tool_handoff = build.index("AR=$(whp_libtool_marker_tool AR)")
if not llvm_hook < libtool_hook < tool_handoff < archive_recheck < gettext_hook < deferred_comment:
    raise SystemExit(
        "error: expected LLVM -> Libtool -> archive validation -> gettext -> zlib/SDL/JACK"
    )

# Execute the actual post-Libtool boundary with stub consumers. A failed
# replacement archive pair must stop the launcher before its library consumers run.
boundary_start = build.rindex('if [ "$BOOTSTRAP_NATIVE_LLVM" = 1 ]; then',
                             0, archive_recheck)
boundary_end = build.index('BOOTSTRAP_LIBISOFS=', boundary_start)
boundary = build[boundary_start:boundary_end]
for changed, valid, expected, success in (
    (False, True, ["libraries", "runner"], True),
    (True, True, ["validate", "libraries", "runner"], True),
    (True, False, ["validate"], False),
):
    script = (
        'set -eu\nBOOTSTRAP_GETTEXT=0\nBOOTSTRAP_NATIVE_LLVM=1\nCC=clang\nAR=ar\n'
        'RANLIB=ranlib\nNM=nm\nBUILD_DIR=/fixture\n'
        + 'WHP_ARCHIVE_TOOL_SIGNATURE='
        + ('"old-ar|ranlib|nm"' if changed else '"ar|ranlib|nm"')
        + '\nwhp_archive_toolchain_smoke() { printf "validate\\n"; return '
        + ('0' if valid else '1') + '; }\n'
        + 'whp_prepare_qemu_host_libraries() { printf "libraries\\n"; }\n'
        + boundary + '\nprintf "runner\\n"\n'
    )
    result = subprocess.run(["/bin/sh", "-c", script], text=True,
                            capture_output=True, timeout=10)
    if result.stdout.splitlines() != expected or (result.returncode == 0) != success:
        raise SystemExit(f"error: archive validation boundary: {result}")


# Exercise the actual optional gettext stage without fetching or compiling.
import sys
import tempfile

gettext_start = build.index("# libintl belongs to the final native artifact ABI")
gettext_end = build.index('if [ "$BOOTSTRAP_NATIVE_LLVM" = 1 ]; then',
                          gettext_start)
gettext_stage = build[gettext_start:gettext_end]
helper = ROOT / "scripts/ensure-gettext.py"
gettext_source = helper.read_text(encoding="utf-8")
compile(gettext_source, str(helper), "exec")
for needle in (
    'os.environ.get("WHP_BUILD_BASH")',
    '"CONFIG_SHELL": config_shell',
    '"SHELL": config_shell',
    'run([config_shell, stage / "autogen.sh"',
    'run([config_shell, runtime / "configure"',
    '"SHELL=" + config_shell',
    '"config_shell": tool_identity(config_shell)',
):
    require(gettext_source, needle, "gettext active Bash handoff")

with tempfile.TemporaryDirectory(prefix="whp-gettext-order-") as td:
    fixture = pathlib.Path(td)
    (fixture / "scripts").mkdir()
    (fixture / "prefix/include").mkdir(parents=True)
    (fixture / "prefix/lib").mkdir()
    (fixture / "prefix/include/libintl.h").touch()
    (fixture / "prefix/lib/libintl.dylib").touch()
    (fixture / "scripts/ensure-gettext.py").write_text(
        'import os, pathlib, sys\n'
        'p = pathlib.Path(os.environ["SOURCE_DIR"])\n'
        '(p / "called").touch()\n'
        'if os.environ.get("FAIL"): sys.exit(1)\n'
        'print(p / ("missing" if os.environ.get("INCOMPLETE") else "prefix"))\n',
        encoding="utf-8")
    cases = (
        ({}, True, False),
        ({"BOOTSTRAP_GETTEXT": "1"}, True, True),
        ({"BOOTSTRAP_GETTEXT": "1", "WHP_SHELL_PROBE_ONLY": "1"}, True, False),
        ({"BOOTSTRAP_GETTEXT": "1", "WHP_PORTABLE_PROBE_ONLY": "1"}, True, False),
        ({"BOOTSTRAP_GETTEXT": "1", "WHP_BUILD_DIR_PROBE_ONLY": "1"}, True, False),
        ({"BOOTSTRAP_GETTEXT": "1", "WHP_GLIB_GETTEXT_PREFIX": "/other"}, False, False),
        ({"BOOTSTRAP_GETTEXT": "1", "FAIL": "1"}, False, True),
        ({"BOOTSTRAP_GETTEXT": "1", "INCOMPLETE": "1"}, False, True),
        ({"BOOTSTRAP_GETTEXT": "invalid"}, False, False),
    )
    for options, success, called in cases:
        (fixture / "called").unlink(missing_ok=True)
        env = {"PATH": os.environ["PATH"], "SOURCE_DIR": td,
               "BUILD_DIR": td, "PYTHON": sys.executable, **options}
        result = subprocess.run(
            ["/bin/sh", "-c", "set -eu\n" + gettext_stage +
             'printf "%s\\n" "${WHP_GLIB_GETTEXT_PREFIX:-}"'],
            env=env, capture_output=True, text=True, timeout=10,
        )
        if ((result.returncode == 0) != success or
                (fixture / "called").exists() != called or
                (success and called and result.stdout.strip() != str(fixture / "prefix"))):
            raise SystemExit(f"error: gettext ordering fixture {options}: {result}")

# The late Git transaction must follow successful libintl verification, not
# mere success of the earlier managed Git build. Exercise actual shell flow.
late_git_hook = build.index("scripts/ensure-git.py", gettext_hook)
if not host_source < llvm_hook < gettext_hook < late_git_hook < deferred_comment:
    raise SystemExit("error: expected host Git seed -> LLVM -> gettext -> late Git")
require(host_tools, 'WHP_GIT_GETTEXT_PREFIX=', "gettext-free early Git")
require(host_tools, 'WHP_GIT_BOOTSTRAP_PREFIX="$WHP_GIT_PREFIX"',
        "preserved early Git identity")
require(host_tools, "unset WHP_GIT_PREFIX WHP_GIT_BOOTSTRAP_PREFIX WHP_GIT_LOCAL",
        "clear inherited Git outputs")

with tempfile.TemporaryDirectory(prefix="whp-git-gettext-order-") as td:
    fixture = pathlib.Path(td)
    scripts = fixture / "scripts"
    scripts.mkdir()
    early = fixture / "deps/git"
    late = fixture / "deps/git-gettext"
    provider = fixture / "gettext"
    (provider / "include").mkdir(parents=True)
    (provider / "lib").mkdir()
    (provider / "include/libintl.h").touch()
    (provider / "lib/libintl.dylib").touch()
    for prefix in (early, late):
        (prefix / "bin").mkdir(parents=True)
        binary = prefix / "bin/git"
        binary.write_text(
            '#!/bin/sh\n[ "${FAIL_EXEC:-0}" != 1 ] || exit 1\n'
            'printf "%s\n" "${GIT_EXEC_PATH:-$(dirname "$0")}"\n', encoding="utf-8")
        binary.chmod(0o700)
    (scripts / "ensure-gettext.py").write_text(
        'import os, pathlib, sys\n'
        'p = pathlib.Path(os.environ["SOURCE_DIR"])\n'
        'with (p / "events").open("a") as f: f.write("gettext\\n")\n'
        'if os.environ.get("FAIL_GETTEXT"): sys.exit(1)\n'
        'print(p / "gettext")\n', encoding="utf-8")
    (scripts / "ensure-git.py").write_text(
        'import os, pathlib, sys\n'
        'p = pathlib.Path(os.environ["SOURCE_DIR"])\n'
        'assert (p / "events").read_text().splitlines() == ((["gettext"] if os.environ.get("BOOTSTRAP_GETTEXT") == "1" else []) + (["zlib:final-clang"] if os.environ.get("WHP_GIT_DEFERRED") == "1" else []))\n'
        'assert os.environ["WHP_GIT_GETTEXT_PREFIX"] == (str(p / "gettext") if os.environ.get("BOOTSTRAP_GETTEXT") == "1" else "")\n'
        'assert os.environ["WHP_GIT_NATIVE_LINKER"] == ("/final/ld64.lld" if os.environ.get("BOOTSTRAP_NATIVE_LLVM") == "1" else "")\n'
        'with (p / "events").open("a") as f:\n'
        '    f.write("git:" + os.environ["CC_FOR_BUILD"] + ":" + sys.argv[-1] + "\\n")\n'
        'if os.environ.get("FAIL_GIT"): sys.exit(1)\n'
        'print(p / ("deps/git-gettext" if os.environ.get("BOOTSTRAP_GETTEXT") == "1" else "deps/git"))\n', encoding="utf-8")
    for options, early_available, has_https, success, events, promoted in (
        ({}, True, True, True, ["gettext", "git:final-clang:auto"], True),
        ({"WHP_GIT_DEFERRED": "1"}, False, True, True,
         ["gettext", "zlib:final-clang", "git:final-clang:auto"], True),
        ({"WHP_GIT_DEFERRED": "1", "BOOTSTRAP_GETTEXT": "0"}, False, True, True,
         ["zlib:final-clang", "git:final-clang:auto"], True),
        ({"BOOTSTRAP_NATIVE_LLVM": "0"}, True, True, True,
         ["gettext", "git:seed-clang:auto"], True),
        ({"BOOTSTRAP_GIT": "0"}, True, True, True, ["gettext"], False),
        ({"BOOTSTRAP_GETTEXT": "0"}, True, True, True, [], False),
        ({"WHP_BUILD_DIR_PROBE_ONLY": "1"}, True, True, True, [], False),
        ({"FAIL_GETTEXT": "1"}, True, True, False, ["gettext"], False),
        ({"FAIL_GIT": "1"}, True, True, True,
         ["gettext", "git:final-clang:auto"], False),
        ({"FAIL_EXEC": "1"}, True, True, True,
         ["gettext", "git:final-clang:auto"], False),
        ({}, True, False, True, ["gettext", "git:final-clang:auto"], False),
        ({"BOOTSTRAP_GIT": "1"}, True, False, False,
         ["gettext", "git:final-clang:force"], False),
        ({"BOOTSTRAP_GIT": "1"}, True, True, True,
         ["gettext", "git:final-clang:force"], True),
        ({"BOOTSTRAP_GIT": "1", "FAIL_GIT": "1"}, True, True, False,
         ["gettext", "git:final-clang:force"], False),
    ):
        (fixture / "events").write_text("")
        selected = early if options.get("BOOTSTRAP_GETTEXT") == "0" else late
        transport = selected / "bin/git-remote-https"
        transport.unlink(missing_ok=True)
        if has_https:
            transport.touch()
            transport.chmod(0o700)
        original_git = early / "bin/git" if early_available else pathlib.Path("/seed/git")
        stale = fixture / "stale-git-exec"
        stale.mkdir(exist_ok=True)
        (stale / "git-remote-https").touch()
        (stale / "git-remote-https").chmod(0o700)
        env = {"PATH": os.environ["PATH"], "SOURCE_DIR": td, "BUILD_DIR": td,
               "PYTHON": sys.executable, "BOOTSTRAP_GETTEXT": "1",
               "BOOTSTRAP_GIT": "auto", "BOOTSTRAP_NATIVE_LLVM": "1",
               "CC_FOR_BUILD": "seed-clang", "CC": "final-clang",
               "WHP_HOST_OS": "macos", "LD": "/final/ld64.lld",
               "GIT": str(original_git), "GIT_EXEC_PATH": str(stale), **options}
        if early_available:
            env["WHP_GIT_BOOTSTRAP_PREFIX"] = str(early)
            env["WHP_GIT_PREFIX"] = str(early)
        result = subprocess.run(
            ["/bin/sh", "-c",
             'set -eu\nwhp_managed_git_requested() { return 0; }\n'
             'whp_publish_tool_path() { return 0; }\n'
             'whp_prepare_bootstrap_zlib() { test "$1" = final-clang; printf "zlib:%s\\n" "$1" >> "$SOURCE_DIR/events"; }\n' + gettext_stage +
             'printf "%s\n" "$GIT" "${WHP_GIT_BOOTSTRAP_PREFIX:-}" "$CC_FOR_BUILD" "${GIT_EXEC_PATH-unset}"'],
            env=env, capture_output=True, text=True, timeout=10)
        assert (result.returncode == 0) == success, (options, result)
        assert (fixture / "events").read_text().splitlines() == events, (options, result)
        if success:
            expected_git = selected / "bin/git" if promoted else original_git
            expected_bootstrap = str(early) if early_available or (promoted and selected == early) else ""
            assert result.stdout.splitlines() == [
                str(expected_git), expected_bootstrap, "seed-clang",
                "unset" if promoted else str(stale)
            ], (options, result)
print("Git/LLVM/gettext ordering and promotion: 14 cases passed")


sdl = (ROOT / "scripts/ensure-sdl.py").read_text(encoding="utf-8")
require(sdl, 'for env_name in ("CC", "CC_FOR_BUILD")', "SDL compiler priority")

jack = (ROOT / "scripts/ensure-jack.py").read_text(encoding="utf-8")
require(jack, 'command_path("clang", "CC"', "JACK artifact C compiler")
require(jack, 'command_path("clang++", "CXX"', "JACK artifact C++ compiler")
require(jack, 'build_env = "CC_FOR_BUILD"', "JACK seed fallback")

# A managed executable must retain PATH precedence when a later seed or
# package-manager bin directory contains another implementation.
import tempfile
with tempfile.TemporaryDirectory(prefix="whp-tool-promotion-") as directory:
    root = pathlib.Path(directory)
    dirs = [root / name for name in ("seed", "managed", "brew", "later")]
    for item in dirs:
        item.mkdir()
        executable = item / "whp-test-tool"
        executable.write_text("#!/bin/sh\nprintf '%s\\n' " + item.name + "\n",
                              encoding="utf-8")
        executable.chmod(0o700)
    result = subprocess.run(
        ["/bin/sh", "-c", '''
            set -eu
            . "$1"
            WHP_ACTIVE_TOOL_DIRS=
            PATH="$2:$PATH"
            whp_publish_tool_path "$3" managed
            whp-test-tool
            whp_publish_tool_path "$4"
            whp-test-tool
            whp_publish_tool_path "$5" managed
            whp_publish_tool_path "$4"
            whp-test-tool
            printf '%s\\n' "$WHP_ACTIVE_TOOL_DIRS" "$PATH"
         ''', "promotion-test", str(ROOT / "scripts/whp-build/shell-functions.sh"),
         *map(str, dirs)],
        text=True, capture_output=True, check=True,
    )
    lines = result.stdout.splitlines()
    if lines[:3] != ["managed", "managed", "later"]:
        raise SystemExit("error: promoted tool lost PATH precedence")
    if lines[3].split(":") != [str(dirs[3]), str(dirs[1])]:
        raise SystemExit("error: managed path registry lost promotion order")
    if lines[4].split(":").count(str(dirs[2])) != 1:
        raise SystemExit("error: repeated tool discovery duplicated PATH")

for directory in ("HOMEBREW_PREFIX", "MACPORTS_PREFIX"):
    require((ROOT / "scripts/whp-build/prepare-build.bash").read_text(encoding="utf-8"),
            'whp_publish_tool_path "$' + directory + '/bin"',
            "package-manager tool fallback")
require(build, 'whp_publish_tool_path "$NATIVE_LLVM_DIR/bin" managed',
        "native LLVM executable promotion")
require(host_tools, 'whp_publish_tool_path "$WHP_MAKE_BIN_DIR" managed',
        "managed Make executable promotion")

# Executable PATH normalization is independent of metadata search paths.
if not (build.index('PATH=$(whp_normalize_tool_path')
        < build.index('WHP_AWK_SEED=$("$SEEDS_DIR/awk.sh" --print-seed)')):
    raise SystemExit("error: PATH normalization must precede first seed selection")
with tempfile.TemporaryDirectory(prefix="whp-path-normalization-") as directory:
    base = pathlib.Path(directory).resolve()
    for name in ("bin", "child/bin", "with space", "managed", "fallback", "-"):
        (base / name).mkdir(parents=True)
    for name, label in (("bin", "original"), ("child/bin", "wrong"),
                        ("managed", "managed"), ("fallback", "fallback")):
        exe = base / name / "whp-path-probe"
        exe.write_text("#!/bin/sh\nprintf '%s\\n' " + label + "\n", encoding="utf-8")
        exe.chmod(0o700)
    for shell in ("/bin/sh", "/bin/bash"):
        def run_path(script, *args):
            return subprocess.run(
                [shell, "-c", 'set -eu\n. "$1"\nshift\n' + script,
                 "path-test", str(shell_helpers), *args],
                cwd=base, text=True, capture_output=True, check=False,
            )

        for value, expected in (
            (":/usr/bin::/bin:/usr/bin:", "/usr/bin:/bin"),
            ("bin:./bin:/usr/bin", f"{base}/bin:/usr/bin"),
            ("with space:/usr/bin", f"{base}/with space:/usr/bin"),
            ("future:/bin", f"{base}/future:/bin"),
            (".:/bin", f"{base}:/bin"),
            ("-:/bin", f"{base}/-:/bin"),
        ):
            result = run_path('whp_normalize_tool_path "$1"', value)
            if result.returncode or result.stdout.rstrip("\n") != expected:
                raise SystemExit(f"error: PATH normalization: {shell}: {result}")
        for value in ("", ":::", "/bad\npath"):
            if run_path('whp_normalize_tool_path "$1"', value).returncode == 0:
                raise SystemExit(f"error: invalid executable PATH accepted: {value!r}")
        result = run_path('PATH=$(whp_normalize_tool_path "bin:/usr/bin:/bin"); '
                          'export PATH; cd child; whp-path-probe')
        if result.returncode or result.stdout != "original\n":
            raise SystemExit("error: tool lookup changed after chdir")
        result = run_path('WHP_ACTIVE_TOOL_DIRS=; PATH=bin:/usr/bin:/bin; '
                          'whp_publish_tool_path managed managed; '
                          'whp_publish_tool_path fallback; cd child; whp-path-probe; '
                          'printf "%s\\n" "$WHP_ACTIVE_TOOL_DIRS"')
        if result.returncode or result.stdout != f"managed\n{base}/managed\n":
            raise SystemExit("error: relative managed PATH promotion lost precedence")

# Package-manager discovery runs after artifact-library staging.
shell_helpers = ROOT / "scripts/whp-build/shell-functions.sh"
for current, defaults, expected in (
    ("/private/zlib/lib/pkgconfig", "/brew/lib/pkgconfig",
     "/private/zlib/lib/pkgconfig:/brew/lib/pkgconfig"),
    ("", "/brew/lib/pkgconfig", "/brew/lib/pkgconfig"),
    ("/private/lib:/brew/lib", ":/brew/lib:/brew/share:",
     "/private/lib:/brew/lib:/brew/share"),
):
    result = subprocess.run(
        ["/bin/sh", "-c",
         '. "$1"; whp_append_dependency_paths "$2" "$3"',
         "dependency-order", str(shell_helpers), current, defaults],
        text=True, capture_output=True, check=True,
    )
    if result.stdout.strip() != expected:
        raise SystemExit("error: package-manager defaults changed dependency priority")

prepare = (ROOT / "scripts/whp-build/prepare-build.bash").read_text(encoding="utf-8")
for pc in ("homebrew_pc", "macports_pc"):
    require(prepare,
            'whp_append_dependency_paths "${PKG_CONFIG_PATH:-}" "$' + pc + '"',
            "staged pkg-config priority")
configure = (ROOT / "configure").read_text(encoding="utf-8")
if not (configure.index('meson="$python $source_path/toolchains/meson/meson.py"') <
        configure.index('ninja=$(command -v "$c")') <
        configure.index("scripts/ensure-glib.py") <
        configure.index("whp_glib_consumer ensure-gtk.py --check-only") <
        configure.index("whp_glib_consumer ensure-pulseaudio.py --check-only") <
        min(configure.index("$(whp_glib_consumer ensure-gtk.py)"),
            configure.index("$(whp_glib_consumer ensure-pulseaudio.py)")) and
        max(configure.index("$(whp_glib_consumer ensure-gtk.py)"),
            configure.index("$(whp_glib_consumer ensure-pulseaudio.py)")) <
        configure.index('cross="config-meson.cross.new"') <
        configure.index("scripts/ensure-dtc-subproject.py") <
        configure.index("eval run_meson $meson_reconfigure $meson_options")):
    raise SystemExit("error: expected Meson/Ninja -> GLib -> QEMU machine files/DTC -> Meson setup")
builder = (ROOT / "scripts/whp-build/macos-dependency-policy.bash").read_text(encoding="utf-8")
if not (builder.index("MACOS_ENABLE_GTK=1 conflicts with BOOTSTRAP_GLIB=1") <
        builder.index('source "$SOURCE_DIR/scripts/macos-gtk-environment.bash"')):
    raise SystemExit("error: forced private GLib/GTK conflict must fail before GTK probes")
config_stage = (ROOT / "scripts/whp-build/configure.bash").read_text(encoding="utf-8")
require(config_stage, "WHP_GLIB_TESTS=%s", "GLib diagnostic configure identity")
require(config_stage, "WHP_ZLIB_PREFIX=%s", "artifact zlib configure identity")

ledger = (ROOT / "docs/devel/whp-dependency-ledger.rst").read_text(encoding="utf-8")
require(ledger, "Bootstrap phase ordering", "phase-order ledger")
require(ledger, "Artifact-library phase", "artifact phase ledger")

# GitHub policy rejects floating checkout tags before any bootstrap can run.
checkout_use = re.compile(r"^\s*(?:-\s*)?uses:\s*actions/checkout@([^\s#]+)", re.M)
for name in (
    "compiler-seed-adapter.yml",
    "git-bootstrap.yml",
    "windows-python-launcher.yml",
    "bundled-ninja-fallback.yml",
    "sdl-bootstrap.yml",
):
    workflow = (ROOT / ".github/workflows" / name).read_text(
        encoding="utf-8"
    )
    refs = checkout_use.findall(workflow)
    if not refs or any(not re.fullmatch(r"[a-f0-9]{40}", ref) for ref in refs):
        raise SystemExit(
            f"error: {name} must pin all actions/checkout calls to full SHAs"
        )

# Forced tool bootstraps must reject failed pinned tools before considering
# host fallback. Probe-only modes still avoid expensive bootstrap work.
for tool, helper in (
    ("AUTOMAKE", "whp_automake_pair_usable"),
    ("AUTOCONF", "whp_autoconf_pair_usable"),
):
    block_start = host_tools.index(f'if ! {helper} "${{')
    block_end = host_tools.index("    unset WHP_HOST_", block_start)
    block = host_tools[block_start:block_end]
    if block.index(f'if [ "$BOOTSTRAP_{tool}" = 1 ] &&') > block.index(
        f'elif {helper} "$WHP_HOST_'
    ):
        raise SystemExit(f"error: forced {tool} can silently use host fallback")
    for probe in ("WHP_SHELL_PROBE_ONLY", "WHP_PORTABLE_PROBE_ONLY"):
        if probe not in block:
            raise SystemExit(f"error: forced {tool} guard blocks probe-only mode")

# A skipped parent refresh must not defer Git until after bundled Python.
# Exercise the actual launcher branch with a fake source tree and counters.
git_selection = build[build.index("whp_select_seed_git()\n"):
                      build.index("\nWHP_SOURCE_UPDATE_SKIP=0")]
python_start = build.index('if [ -z "${PYTHON:-}" ]; then\n    if [ "$BOOTSTRAP_PYTHON" = 0 ]')
python_end = build.index('\nif [ -z "${PYTHON:-}" ]; then', python_start + 1)
python_branch = build[python_start:python_end]
late_start = build.index('if [ "$WHP_GIT_SEED_SELECTED" != 1 ]; then',
                         build.index("# If neither source refresh"))
late_end = build.index("\nfi", late_start) + len("\nfi")
late_branch = build[late_start:late_end]
import tempfile
with tempfile.TemporaryDirectory() as directory:
    fixture = pathlib.Path(directory)
    (fixture / "seeds").mkdir()
    (fixture / "scripts").mkdir()
    seed = fixture / "seeds/git.sh"
    seed.write_text('#!/bin/sh\nprintf "git\\n" >> "$TRACE"\nprintf "/usr/bin/git\\n"\n',
                    encoding="utf-8")
    seed.chmod(0o700)
    (fixture / "scripts/bootstrap-python.sh").write_text(
        '#!/bin/sh\n[ "$WHP_GIT_SEED" = /usr/bin/git ] || exit 1\n'
        '[ "$GIT" = "$WHP_GIT_SEED" ] && [ -z "${GIT_EXEC_PATH:-}" ] || exit 2\n'
        'printf "python\\n" >> "$TRACE"\nprintf "/fake/python\\n"\n',
        encoding="utf-8")
    for refresh, python, expected in (
        (0, "", ["git", "python"]),
        (1, "", ["git", "python"]),
        (0, "/installed/python", ["git"]),
    ):
        trace = fixture / "trace"
        trace.write_text("", encoding="utf-8")
        command = (
            'set -eu\nWHP_GIT_SEED_SELECTED=0\n'
            'whp_python_usable() { return 0; }\n'
            'whp_command_dir() { printf "%s\\n" "${1%/*}"; }\n'
            'whp_publish_tool_path() { [ "$1:$2" = /fake:managed ]; }\n'
            + git_selection + '\n'
            'if [ "$REFRESH" = 1 ]; then whp_select_seed_git; fi\n'
            + python_branch + '\n' + late_branch + '\n'
        )
        env = dict(os.environ, SOURCE_DIR=str(fixture),
                   SEEDS_DIR=str(fixture / "seeds"), TRACE=str(trace),
                   REFRESH=str(refresh), PYTHON=python, BOOTSTRAP_PYTHON="auto",
                   GIT="/stale/git", WHP_GIT_SEED="/usr/bin/git",
                   GIT_EXEC_PATH="/stale/libexec")
        subprocess.run(["/bin/sh", "-c", command], env=env,
                       text=True, capture_output=True, check=True)
        if trace.read_text(encoding="utf-8").splitlines() != expected:
            raise SystemExit("error: Git seed must precede Python and be selected once")
    # An explicit caller GIT becomes a validated root, unless an explicit
    # WHP_GIT_SEED was supplied. The helper path is never carried forward.
    seed.write_text('#!/bin/sh\n[ "$1" = --print-seed ] || exit 1\n'
                    'printf "%s\\n" "$WHP_GIT_SEED"\n')
    for explicit_seed, expected in (("", "/caller/git"), ("/root/git", "/root/git")):
        outcome = subprocess.run(
            ["/bin/sh", "-c", "set -eu\n" + git_selection +
             '\nwhp_select_seed_git; printf "%s|%s|%s" "$GIT" "$WHP_GIT_SEED" "${GIT_EXEC_PATH-unset}"'],
            env=dict(os.environ, SEEDS_DIR=str(fixture / "seeds"),
                     GIT="/caller/git", WHP_GIT_SEED=explicit_seed,
                     GIT_EXEC_PATH="/foreign/helper"), capture_output=True, text=True)
        assert outcome.returncode == 0 and outcome.stdout == f"{expected}|{expected}|unset", outcome
    if build.index('exec /bin/sh "$WHP_MENUCONFIG_SHELL"') > python_start:
        raise SystemExit("error: standalone menuconfig must precede Git/Python bootstrap")

require(host_tools, 'WHP_HOST_SED=${WHP_SED_SEED:-}',
        "reuse of the previously admitted sed")
if 'PATH="$WHP_GREP_BIN_DIR:$PATH"' in build:
    raise SystemExit("error: duplicate seed-bin PATH publication")

# CPython is a bootstrap prerequisite for Python-driven host tools.
# Validate its native archive pair on cache miss before source preparation.
python_bootstrap = (ROOT / "scripts/bootstrap-python.sh").read_text(
    encoding="utf-8"
)
for needle, label in (
    ('bootstrap_ar=$(WHP_CC_SEED="$bootstrap_cc"', "Python native ar seed"),
    ('bootstrap_ranlib=$(WHP_CC_SEED="$bootstrap_cc" WHP_AR_SEED="$bootstrap_ar"',
     "Python paired ranlib seed"),
    ('AR=$bootstrap_ar', "Python configure archive export"),
    ('RANLIB=$bootstrap_ranlib', "Python configure indexer export"),
    ('export AR RANLIB', "Python native archive pair environment"),
):
    require(python_bootstrap, needle, label)

if not (python_bootstrap.index("whp_apple_pin_sdk ||") <
        python_bootstrap.index("    python_configure_seeds\n") <
        python_bootstrap.index("expected_config=$(cat")):
    raise SystemExit("error: Python SDK and configure seeds must precede cache identity")
require(python_bootstrap, "SDKROOT=${SDKROOT:-}", "Python SDK cache identity")
for seed in ("sed", "grep", "install", "cpp", "cxx", "pkg-config"):
    require(python_bootstrap, f'$SEEDS_DIR/{seed}.sh', f"Python {seed} seed")
for key in ("CPP CXX GREP SED INSTALL PKG_CONFIG", "LIBFFI_CFLAGS LIBFFI_LIBS",
            "ZLIB_CFLAGS ZLIB_LIBS", "PYTHON_PKG_CONFIG_MODE="):
    require(python_bootstrap, key, "Python configure cache identity")

python_cache_hook = python_bootstrap.index(
    'cached_python=$(python_from_prefix "$TOOLCHAIN_DIR"'
)
python_ar_hook = python_bootstrap.index('bootstrap_ar=$(')
python_ranlib_hook = python_bootstrap.index('bootstrap_ranlib=$(')
python_source_hook = python_bootstrap.index(
    'whp_git_submodule_prepare "$SOURCE_DIR" "$PYTHON_SUBMODULE_PATH" "$bootstrap_git" || fail'
)
python_configure_hook = python_bootstrap.index(
    'CC="$bootstrap_cc" whp_run_posix "$PYTHON_SOURCE_DIR/configure"'
)
if not (
    python_cache_hook < python_ar_hook < python_ranlib_hook
    < python_source_hook < python_configure_hook
):
    raise SystemExit(
        "error: Python archive seeds must follow cache reuse but precede "
        "source initialization and configure"
    )

if not (python_bootstrap.index("    python_configure_seeds\n") <
        python_bootstrap.index("whp_python_libffi_prepare\n") <
        python_bootstrap.index("expected_config=$(cat")):
    raise SystemExit("error: native libffi must precede Python configure identity")

if not (python_bootstrap.index('if whp_python_cache_reuse; then') <
        python_ar_hook < python_configure_hook):
    raise SystemExit("error: cached Python must be admitted before build tools")
if not (python_bootstrap.index('"$bootstrap_make" "$@"') <
        python_bootstrap.index("whp_python_record_compiled_tree ||") <
        python_bootstrap.index('"$bootstrap_make" DESTDIR=')):
    raise SystemExit("error: compiled Python identity must precede installation")
if not (python_bootstrap.index("whp_apple_pin_sdk ||") <
        python_bootstrap.index("    whp_python_homebrew_prepare\n") <
        python_bootstrap.index("    python_configure_seeds\n") <
        python_bootstrap.index("expected_config=$(cat")):
    raise SystemExit("error: native Homebrew discovery must precede Python configure identity")

print("WHP bootstrap phase ordering: verified")

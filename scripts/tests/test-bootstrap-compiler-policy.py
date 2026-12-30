#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import pathlib
import os
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]


def require(text: str, needle: str, label: str) -> None:
    if needle not in text:
        raise SystemExit(f"error: missing {label}: {needle}")


def main() -> int:
    adapter = (ROOT / "seeds" / "cc.sh").read_text(encoding="utf-8")
    cxx_adapter = (ROOT / "seeds" / "cxx.sh").read_text(encoding="utf-8")
    shared = (ROOT / "scripts/whp-build/compiler-seed-common.sh").read_text(encoding="utf-8")
    require(shared, "compiler_runs_native", "native execution probe")
    require(shared, "whp_native_c_candidates", "OS-native compiler priority")
    require(shared, "#include <string>", "native C++ standard-library probe")
    require(cxx_adapter, "paired_cxx", "automatic frontend pairing")
    require(shared, 'whp_apple_select_sdk', "native Apple SDK seed lookup")
    require(shared, 'whp_native_sdkroot()', "shared Apple SDK identity")
    # whp_native_sdkroot delegates to whp_apple_select_sdk, which validates
    # both an explicit SDKROOT and an automatically discovered SDK.
    require(shared, 'whp_apple_select_sdk', "explicit SDK root guard")
    require(shared, 'set -- -isysroot "$seed_sdk"', "native Apple SDK link probe")
    require(shared, 'mktemp -d', "unique native probe directory")
    require(shared, '#include <unistd.h>', "native POSIX SDK header probe")
    require(shared, 'access(".", F_OK)', "real libc link/run probe")
    require(shared, 'unset CPATH C_INCLUDE_PATH', "probe-only include isolation")
    require(shared, 'whp_native_probe_environment', "shared compiler probe sanitation")
    require(shared, 'unset LIBRARY_PATH LD_LIBRARY_PATH', "probe-only library isolation")
    require(shared, 'candidate=$dir/', "absolute bootstrap compiler identity")
    if '/*) ;;' in shared:
        raise SystemExit("error: absolute compiler seed path bypasses physical canonicalization")
    require(shared, 'cat "$log" >&2', "compiler stderr on failure")
    require(shared, 'executable probe failed', "native execution failure stage")
    require(shared, 'compiler --version failed', "compiler version failure stage")
    require(adapter, 'try_compiler c "$value" report', "explicit/Apple C diagnostics")
    require(cxx_adapter, 'try_compiler c++ "$value" report', "explicit/Apple C++ diagnostics")
    require(shared, "-std=c++17", "C++17 seed requirement")
    require(shared, "whp-qemu-cxx-seed-adapter", "cross-adapter recursion guard")
    require(adapter, "CC_FOR_BUILD", "C build-machine role")
    require(cxx_adapter, "CXX_FOR_BUILD", "C++ build-machine role")
    require(adapter, "use cxx.sh for C++", "C-only guard")
    require(adapter, 'seed_sdk=$(whp_native_sdkroot)', "real C compiler SDK validation")
    require(adapter, 'exec "$compiler" -isysroot "$seed_sdk" "$@"',
            "real C compiler uses validated SDK")
    require(cxx_adapter, 'exec "$compiler" -isysroot "$seed_sdk" "$@"',
            "real C++ compiler uses validated SDK")
    require(cxx_adapter, "use cc.sh for C", "C++-only guard")
    require(adapter, "whp_apple_find_tool clang", "active Apple C selection")
    require(cxx_adapter, "whp_apple_find_tool clang++", "active Apple C++ selection")
    apple = (ROOT / "scripts/whp-build/macos-developer-tools.sh").read_text(
        encoding="utf-8"
    )
    require(apple, "DEVELOPER_DIR", "developer directory override")
    require(apple, "xcode-select -p", "active developer fallback")
    require(apple, 'whp_apple_check_sdkroot "$sdk"', "SDK/developer root guard")
    macos = (ROOT / "scripts/macos-builder.bash").read_text(encoding="utf-8")
    require(macos, "whp_apple_pin_sdk || exit 1", "macOS SDK coherence")
    policy = (ROOT / "scripts/macos-compiler-policy.bash").read_text(
        encoding="utf-8"
    )
    require(policy, "whp_apple_find_tool clang++", "Apple compiler root guard")
    require(apple, '"/usr/bin/$name"', "Apple system shim support")
    require(macos, "whp_apple_find_tool ranlib system", "Apple archive tool selection")
    prepare = (ROOT / "scripts/whp-build/prepare-build.bash").read_text(
        encoding="utf-8"
    )
    require(prepare, "whp_apple_find_tool strip system", "Apple host strip selection")
    if "select_cxx()" in adapter or "select_cc()" in cxx_adapter:
        raise SystemExit("error: compiler selectors cross language roles")

    build = (ROOT / "build.sh").read_text(encoding="utf-8")
    require(build, '"$SEEDS_DIR/cc.sh" --print-cc', "early C seed")
    require(build, "CC_FOR_BUILD=", "build-machine C handoff")

    linker = (ROOT / "seeds" / "ld.sh").read_text(encoding="utf-8")
    require(linker, "linker_links_native_object", "native linker object probe")
    require(linker, "WHP_LD_SEED LD_FOR_BUILD", "linker seed overrides")
    require(linker, 'exec "$seed" "$@"', "linker argument passthrough")
    require(linker, "whp_apple_find_tool ld system", "active Apple linker seed")
    require(linker, "whp_ld_root", "linker symlink root guard")
    require(linker, "Never auto-select ld64.lld", "ARM64e and ASan guard")
    require(build, '"$SEEDS_DIR/ld.sh" --print-ld', "early linker seed")
    require(build, "LD_FOR_BUILD=", "build-machine linker handoff")
    # The Apple linker chosen after LLVM promotion must come from the same
    # validated developer/SDK root as the native compiler seeds, not a fresh
    # ambient xcrun lookup or the independent build-machine LD_FOR_BUILD.
    native_linker = 'LD=$(whp_apple_find_tool ld system) || exit 1'
    require(build, native_linker, "SDK-pinned Apple artifact linker")
    if "LD=$(xcrun --find ld)" in build:
        raise SystemExit("error: QEMU artifact linker bypasses the Apple SDK resolver")
    assert build.index(
        '. "$SOURCE_DIR/scripts/whp-build/macos-developer-tools.sh"'
    ) < build.index(native_linker)

    # Execute the exact POSIX selection with a fake tool resolver. The failure
    # must stop the build rather than retain a previous LD or fall back to PATH.
    for selection, expected_status in (("success", 0), ("failure", 1)):
        test_script = (
            'whp_apple_find_tool() {\n'
            '    [ "$1" = ld ] && [ "$2" = system ] || return 2\n'
            f'    [ "{selection}" = success ] || return 1\n'
            '    printf "%s\\n" /selected/developer/bin/ld\n'
            '}\n'
            + native_linker + '\n'
            + 'printf "%s\\n" "$LD"\n'
        )
        result = subprocess.run(
            ["sh", "-c", test_script], text=True, capture_output=True,
            env=dict(os.environ, LD="/stale/ambient/ld"),
        )
        assert result.returncode == expected_status, (selection, result.stderr)
        if selection == "success":
            assert result.stdout.strip() == "/selected/developer/bin/ld"
        else:
            assert "/stale/ambient/ld" not in result.stdout
    if 'LD="$SEEDS_DIR/ld.sh"' in build:
        raise SystemExit("error: bootstrap linker must not replace QEMU artifact LD")

    python = (ROOT / "scripts/bootstrap-python.sh").read_text(encoding="utf-8")
    require(python, "CC_FOR_BUILD", "Python build compiler handoff")
    require(python, '"$SEEDS_DIR/cc.sh" --print-cc', "Python adapter fallback")

    # Standalone Darwin bootstraps must use the same validated Xcode/CLT
    # SDK identity; a fully selected environment is not silently rewritten.
    require(apple, 'DEVELOPER_DIR=$(whp_apple_developer_root)',
            "macOS developer selection handoff")
    require(apple, 'SDKROOT=$(whp_apple_select_sdk)',
            "canonical SDK selection")
    require(apple, 'whp_apple_verify_sdk_identity "$SDKROOT"',
            "SDK identity check at pinning")
    require(macos, 'whp_apple_require_current_sdk "$SDKROOT"',
            "macOS SDK freshness before artifact build")
    require(python, 'whp_apple_pin_sdk ||',
            "Python bootstrap native SDK selector")
    require(python, 'whp_apple_require_current_sdk "$SDKROOT"',
            "Python bootstrap SDK freshness")
    if 'SDKROOT=$(xcrun --sdk macosx --show-sdk-path)' in python:
        raise SystemExit("error: Python bootstrap bypasses native SDK validation")
    for path in ("bootstrap-powerpc-toolchain.bash",
                 "bootstrap-powerpc-clang-base.bash"):
        powerpc = (ROOT / "scripts" / path).read_text(encoding="utf-8")
        require(powerpc, 'selected_sdkroot="$(whp_apple_select_sdk)"',
                f"{path} native SDK selector")
        require(powerpc, 'if [[ "${SDKROOT:-}" != "$selected_sdkroot" ]]',
                f"{path} canonical SDK handoff")
        if 'SDKROOT="${SDKROOT:-$(xcrun --sdk macosx --show-sdk-path)}"' in powerpc:
            raise SystemExit(f"error: {path} independently rewrites SDKROOT")

    sed = (ROOT / "scripts/ensure-sed.py").read_text(encoding="utf-8")
    require(sed, 'SED_BOOTSTRAP_SCHEMA = "7"', "sed compiler/SDK/gettext cache schema")
    require(sed, "validate_configure_compiler(cc, env, work, arch)", "sed configured CC probe")
    require(sed, 'env["SDKROOT"] = sdkroot', "sed pinned native SDK")
    require(sed, 'gettext_aclocal_dir(autopoint)', "optional external gettext macros")
    require(sed, "require_staged_gettext_macro(source)",
            "staged gettext macro prerequisite")
    require(sed, 'env["AUTOPOINT"] = autopoint',
            "selected autopoint propagated to source bootstrap")
    require(sed, 'report_configure_failure(objects / "config.log")',
            "sed configure failure diagnostics")
    require(sed, "env = clean_host_environment(source)", "sed shared inherited site/cache isolation")

    for relpath in (
        "scripts/ensure-git.py",
        "scripts/ensure-sed.py",
        "scripts/ensure-bash.py",
    ):
        text = (ROOT / relpath).read_text(encoding="utf-8")
        require(text, "CC_FOR_BUILD", f"{relpath} build compiler role")
        require(text, "cc.sh", f"{relpath} adapter fallback")

    ninja = (ROOT / "scripts/ensure-ninja.py").read_text(encoding="utf-8")
    require(ninja, "CXX_FOR_BUILD", "Ninja build C++ role")
    require(ninja, "seed_directory(ROOT) / 'cxx.sh'", "Ninja C++ adapter")
    if "os.environ.get('CXX')" in ninja:
        raise SystemExit("error: Ninja bootstrap must not inherit target CXX")

    sdl = (ROOT / "scripts/ensure-sdl.py").read_text(encoding="utf-8")
    require(sdl, '("CC", "CC_FOR_BUILD")', "SDL artifact/build compiler priority")

    jack = (ROOT / "scripts/ensure-jack.py").read_text(encoding="utf-8")
    require(jack, 'command_path("clang", "CC"', "JACK artifact C role")
    require(jack, 'command_path("clang++", "CXX"', "JACK artifact C++ role")
    require(jack, '"CC_FOR_BUILD"', "JACK C fallback")
    require(jack, '"CXX_FOR_BUILD"', "JACK C++ fallback")
    require(jack, '"cc.sh" if env_name == "CC" else "cxx.sh"', "JACK split")

    llvm = (ROOT / "scripts/bootstrap-native-clang.bash").read_text(encoding="utf-8")
    require(llvm, '"$SEEDS_DIR/cc.sh" --print-cc', "LLVM C seed")
    require(llvm, '"$SEEDS_DIR/cxx.sh" --print-cxx', "LLVM C++ seed")

    ledger = (ROOT / "docs/devel/whp-dependency-ledger.rst").read_text(encoding="utf-8")
    require(ledger, "Bootstrap compiler boundary", "compiler ledger section")
    require(ledger, "cross compiler cannot leak backward", "target bleed guard")

    # A native C seed selected explicitly must never be paired silently with
    # an unrelated Apple C++ driver if its sibling fails C++17 admission.
    with tempfile.TemporaryDirectory(prefix="whp-cxx-pair-") as tmp:
        fixture = pathlib.Path(tmp)
        (fixture / "seeds").mkdir()
        shared_dir = fixture / "scripts" / "whp-build"
        shared_dir.mkdir(parents=True)
        (fixture / "seeds" / "cxx.sh").write_text(cxx_adapter)
        (fixture / "seeds" / "cc.sh").write_text(
            '#!/bin/sh\nprintf "%s\\n" /mock/custom/clang\n'
        )
        (fixture / "seeds" / "cc.sh").chmod(0o755)
        (shared_dir / "compiler-seed-common.sh").write_text(
            'whp_native_compiler_identity() { printf "%s\\n" clang; }\n'
            'try_compiler() {\n'
            '  case "$2" in\n'
            '    /mock/custom/clang++) return 1 ;;\n'
            '    /mock/apple/clang++) printf "%s\\n" "$2" ;;\n'
            '    *) return 1 ;;\n'
            '  esac\n'
            '}\n'
        )
        (shared_dir / "macos-developer-tools.sh").write_text(
            'whp_apple_find_tool() { printf "%s\\n" /mock/apple/clang++; }\n'
        )
        commands = fixture / "commands"
        commands.mkdir()
        (commands / "uname").write_text('#!/bin/sh\nprintf "Darwin\\n"\n')
        (commands / "uname").chmod(0o755)
        env = dict(os.environ, PATH=f'{commands}:{os.environ["PATH"]}')
        for key in ("WHP_CXX_SEED", "CXX_FOR_BUILD", "WHP_CC_SEED",
                    "CC_FOR_BUILD"):
            env.pop(key, None)
        script = str(fixture / "seeds" / "cxx.sh")
        automatic = subprocess.run(["sh", script, "--print-cxx"],
                                   env=env, capture_output=True, text=True)
        assert automatic.returncode == 0, automatic.stderr
        assert automatic.stdout.strip() == "/mock/apple/clang++"
        for key in ("WHP_CC_SEED", "CC_FOR_BUILD"):
            explicit = subprocess.run(
                ["sh", script, "--print-cxx"],
                env={**env, key: "/mock/custom/clang"},
                capture_output=True, text=True)
            assert explicit.returncode != 0, (key, explicit.stdout)
            assert "no usable paired C++17 compiler" in explicit.stderr

    # Evaluate the actual candidate-order helper without needing each OS.
    for kernel, first, second in (
        ("Linux", "/usr/bin/cc", "/usr/bin/gcc"),
        ("FreeBSD", "/usr/bin/cc", "/usr/bin/clang"),
        ("OpenBSD", "/usr/bin/cc", "/usr/bin/clang"),
        ("NetBSD", "/usr/bin/cc", "cc"),
        ("DragonFly", "/usr/bin/cc", "cc"),
        ("SunOS", "/usr/bin/cc", "cc"),
        ("MINGW64_NT", "cc", "clang"),
    ):
        result = subprocess.check_output(
            ["sh", "-c", '. "$1"; whp_native_c_candidates "$2"', "sh",
             str(ROOT / "scripts/whp-build/compiler-seed-common.sh"), kernel],
            text=True,
        ).splitlines()
        assert result[:2] == [first, second], (kernel, result)
    start = cxx_adapter.index("paired_cxx()\n(")
    end = cxx_adapter.index("\n)\n", start) + 3
    pair = cxx_adapter[start:end]
    for c, cxx, status in (
        ("clang", "clang", 0), ("gnu-compatible", "clang", 1),
        ("clang", "gnu-compatible", 1), ("unknown", "clang", 0),
    ):
        result = subprocess.run(
            ["sh", "-c", 'try_compiler() { printf "%s\\n" "$2"; }\n'
             'whp_native_compiler_identity() { printf "%s\\n" "$CXX_ID"; }\n'
             + pair + '\ncc_identity=$C_ID; paired_cxx /mock/c++'],
            env=dict(os.environ, C_ID=c, CXX_ID=cxx),
            text=True, capture_output=True,
        )
        assert result.returncode == status, (c, cxx, result.stderr)

    print("WHP bootstrap compiler policy: verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

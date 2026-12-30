#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import configparser
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[2]
GITMODULES = ROOT / ".gitmodules"
LEDGER = ROOT / "docs" / "devel" / "whp-dependency-ledger.rst"


def main() -> int:
    parser = configparser.ConfigParser()
    parser.read(GITMODULES, encoding="utf-8")
    paths = [
        parser[section]["path"].strip()
        for section in parser.sections()
        if section.startswith("submodule ") and "path" in parser[section]
    ]

    ledger = LEDGER.read_text(encoding="utf-8")
    missing = [path for path in paths if f"``{path}``" not in ledger]
    if missing:
        raise SystemExit(
            "error: WHP dependency ledger is missing submodules: "
            + ", ".join(sorted(missing))
        )

    # The pinned Meson fork is the default; an explicitly saved venv
    # selection must remain authoritative without silent migration.
    meson_section = 'submodule "toolchains/meson"'
    if meson_section not in parser:
        raise SystemExit("error: WHP Meson source submodule is missing")
    meson = parser[meson_section]
    if (meson.get("path") != "toolchains/meson"
            or meson.get("url") != "https://github.com/retrochristian5000/Meson.git"
            or meson.get("branch") != "master"):
        raise SystemExit("error: WHP Meson submodule points to an unexpected source")

    gettext_section = 'submodule "toolchains/gettext"'
    if gettext_section not in parser:
        raise SystemExit("error: pinned GNU gettext source is not registered")
    gettext = parser[gettext_section]
    if (gettext.get("path") != "toolchains/gettext"
            or gettext.get("url")
            != "https://github.com/retrochristian5000/GNU-gettext.git"
            or gettext.get("branch") != "master"):
        raise SystemExit("error: unexpected GNU gettext source provider")

    pcre2_section = 'submodule "toolchains/pcre2"'
    if pcre2_section not in parser:
        raise SystemExit("error: optional PCRE2 source is not registered")
    pcre2 = parser[pcre2_section]
    if (pcre2.get("path") != "toolchains/pcre2"
            or pcre2.get("url")
            != "https://github.com/retrochristian5000/pcre2.git"):
        raise SystemExit("error: unexpected optional PCRE2 source provider")

    required_contracts = {
        "optional PCRE2 source boundary": (
            "Optional forked PCRE2 provider for GLib",
            "toolchains/pcre2", "libpcre2-8", "PCRE2_SUPPORT_JIT=OFF",
            "the existing checksummed GLib fallback",
        ),
        "optional GNU gettext source boundary": (
            "GNU gettext source boundary", "toolchains/gettext",
            "autopull.sh", "autogen.sh", "AUTOPOINT",
            "does not make gettext a universal build prerequisite",
        ),
        "pinned Meson source boundary": (
            "Pinned Meson source boundary",
            "toolchains/meson",
            "toolchains/meson/meson.py",
            "WHP_MESON_PROVIDER=venv",
            "never silently migrated",
        ),
        "Aften/JACK conditional edge": (
            "Full macOS server builds have a conditional Aften edge",
            "``--client-only`` profile deliberately skips Aften",
        ),
        "AArch64/arm64e distinction": (
            "``aarch64``",
            "``arm64e``",
            "NEON",
            "optimization opportunity",
        ),
        "circularity policy": (
            "Circularity guards",
            "must not make\n   itself its own root dependency",
        ),
        "gitlink authority": (
            "The gitlink recorded by the QEMU commit is authoritative",
        ),
        "external active-consumer classification": (
            "External host-tool edges by active consumer",
            "PowerPC GCC/binutils **source rebuild**",
            "Reusing a validated installed PowerPC toolchain",
            "OpenBIOS / SeaBIOS preparation",
            "IA32 EFI GRUB source/LLVM expansion",
            "macOS toolchain and LTO manifests",
            "Optional mold linker",
        ),
        "optional toolchain boundaries": (
            "Optional toolchain bootstrap requirements",
            "BOOTSTRAP_AUTOMAKE=auto",
            "Libtool/libtoolize",
            "sccache/sccacher",
            "CMake is checked after the cache miss",
            "Rust/Cargo identities",
        ),
        "required dependency guard policy": (
            "Required dependency guard policy",
            "not a second source of immutable commit gates",
            "Downstream",
            "Failure of an unrelated optional dependency must not stop",
            "Incomplete ancestry is",
        ),
    }
    for label, needles in required_contracts.items():
        for needle in needles:
            if needle not in ledger:
                raise SystemExit(
                    f"error: WHP dependency ledger lost {label}: {needle}"
                )

    # Keep the LLVM source path, rebuild-only host tools, ABI inheritance,
    # and final QEMU consumer in one inspectable dependency tree.
    for node in (
        "optional native LLVM (pinned toolchains/llvm-project)",
        "installed compiler prefix / marker / ABI smoke",
        "cache miss / changed compiler or CMake identity",
        "native ar/ranlib pair (before llvm-ar exists)",
        "Clang + LLD + libLTO",
        "Darwin compiler-rt ExternalProjects",
        "builtins (indexed archives)",
        "runtimes (sanitizers, profile)",
        "staged install -> ABI/runtime/link smoke",
        "Native LLVM build stages and ARM64e ABI boundaries",
    ):
        if node not in ledger:
            raise SystemExit("error: LLVM dependency graph missing: " + node)
    native_macos_ci = (ROOT / ".github/workflows/native-llvm-macos.yml").read_text(
        encoding="utf-8"
    )
    if "NATIVE_LLVM_MACOS_ARCH: 'arm64e'" not in native_macos_ci:
        raise SystemExit("error: dedicated native LLVM CI does not select arm64e")
    if "WHP native LLVM macOS arch: arm64e" not in native_macos_ci:
        raise SystemExit("error: dedicated LLVM CI lost ARM64e verification")

    # LLVM archivers are rebuild-only native capabilities. GNU Binutils
    # is a possible provider, not a mandatory source build or LTO plugin.
    llvm_bootstrap = (
        ROOT / "scripts" / "bootstrap-native-clang.bash"
    ).read_text(encoding="utf-8")
    cache_hit = llvm_bootstrap.index(
        'if [[ "$TOOLCHAIN_FORCE_REBUILD" == 0 ]] &&\n'
        '   native_llvm_installed_marker_matches'
    )
    cmake_seed = llvm_bootstrap.index(
        'cmake_cmd=$(/bin/sh "$SEEDS_DIR/cmake.sh" --print-cmake)'
    )
    ninja_check = llvm_bootstrap.index('if [[ "$ninja_cmd" == */* ]]; then')
    if not cache_hit < cmake_seed < ninja_check:
        raise SystemExit(
            "error: cached LLVM toolchain requires rebuild-only CMake/Ninja"
        )
    for option in (
        '"-DBUILTINS_CMAKE_ARGS=$darwin_external_cmake_args;-DCOMPILER_RT_DARWIN_ARM64E_COMPAT_BUILTINS=$darwin_arm64e_compat_builtins"',
        '"-DRUNTIMES_CMAKE_ARGS=$darwin_runtimes_cmake_args"',
        'llvm_enable_runtimes=compiler-rt',
        '-DLLVM_ENABLE_LTO=OFF',
        '-DLLVM_ENABLE_ZLIB=OFF',
        '-DLLVM_ENABLE_ZSTD=OFF',
    ):
        if option not in llvm_bootstrap:
            raise SystemExit("error: LLVM ABI/dependency policy drift: " + option)
    # The native compiler stays the selector's first argument; arm64e adds
    # the SDK and deployment target after it.
    archive_args = llvm_bootstrap.index('bootstrap_archive_args=("$bootstrap_cc")')
    pair = llvm_bootstrap.index(
        'scripts/whp-build/native-archive-pair.sh" "${bootstrap_archive_args[@]}"',
        archive_args,
    )
    ar = llvm_bootstrap.index("bootstrap_native_ar=", pair)
    ranlib = llvm_bootstrap.index("bootstrap_native_ranlib=", ar)
    cmake = llvm_bootstrap.index("cmake_args=(", ranlib)
    if not cache_hit < pair < ar < ranlib < cmake:
        raise SystemExit("error: LLVM archive pair admission must follow cache reuse")
    selector = (ROOT / "scripts/whp-build/native-archive-pair.sh").read_text(
        encoding="utf-8"
    )
    for token in (
        'WHP_NATIVE_LLVM_ARCHIVE_PROVIDER',
        'WHP_GNU_AR_SEED', 'WHP_LLVM_AR_SEED',
        'seeds/GNUar.sh', 'seeds/llvm-ar.sh', 'seeds/llvm-ranlib.sh',
        'seeds/ar.sh', 'seeds/ranlib.sh',
        'select_native_pair', 'select_llvm_pair', 'select_gnu_pair',
    ):
        if token not in selector:
            raise SystemExit("error: family-aware LLVM archive selector lost: " + token)
    for token in (
        '"-DCMAKE_AR=$bootstrap_native_ar"',
        '"-DCMAKE_RANLIB=$bootstrap_native_ranlib"',
        "-DLLVM_ENABLE_LTO=OFF",
    ):
        if token not in llvm_bootstrap:
            raise SystemExit("error: LLVM archive tool contract lost: " + token)
    if ("printf 'ARG=%q" not in llvm_bootstrap
            or '"${cmake_args[@]}"' not in llvm_bootstrap):
        raise SystemExit("error: LLVM archive changes bypass CMake cache identity")
    for token in (
        "GNU Binutils and native LLVM bootstrap boundary",
        "Native archiver and archive indexer",
        "AR_FOR_TARGET",
        "CMAKE_RANLIB",
        "LD_FOR_BUILD",
    ):
        if token not in ledger:
            raise SystemExit("error: GNU Binutils ledger contract lost: " + token)

    # The PowerPC cross-toolchain can be reused without network/download,
    # archive, checksum or GNU Make prerequisites. These checks belong after
    # the installed-toolchain marker and capability check, not at entry.
    powerpc = (ROOT / "scripts" / "bootstrap-powerpc-toolchain.bash").read_text(
        encoding="utf-8"
    )
    cache_hit = powerpc.index('toolchain_is_usable "$TOOLCHAIN_DIR"')
    for needle in (
        'make_banner=$("$MAKE_CMD" --version',
        'for required in tar bzip2 perl ln mv rm; do',
        'if command -v curl >/dev/null 2>&1; then',
        'if command -v shasum >/dev/null 2>&1; then',
    ):
        if needle not in powerpc or powerpc.index(needle) < cache_hit:
            raise SystemExit(
                "error: PowerPC rebuild-only prerequisite precedes cache reuse: "
                + needle
            )
    early_checks = powerpc[:cache_hit]
    if 'for required in tar bzip2' in early_checks:
        raise SystemExit("error: PowerPC source tools became universal roots")
    gcc_prerequisites = powerpc.index('bootstrap_stage="preparing GCC prerequisites"')
    if "command -v gzip" in powerpc[:gcc_prerequisites]:
        raise SystemExit("error: gzip became an unconditional PowerPC prerequisite")
    if "command -v gzip" not in powerpc[gcc_prerequisites:]:
        raise SystemExit("error: GCC gzip extraction diagnostics lost")
    if any("gzip" in line.split(";")[0].split()
           for line in powerpc.splitlines()
           if line.lstrip().startswith("for required in ")):
        raise SystemExit("error: gzip became a required host tool")

    # Capability-first auto must not rebuild Automake/Autoconf merely
    # because the host is Darwin. Force modes still select their fork.
    host_tools = (ROOT / "scripts/whp-build/host-tools.sh").read_text(
        encoding="utf-8"
    )
    for name, probe in (
        ("AUTOMAKE", "whp_automake_pair_usable"),
        ("AUTOCONF", "whp_autoconf_pair_usable"),
    ):
        start = host_tools.index("WHP_NEED_" + name + "=0")
        end = host_tools.index('if [ "$WHP_NEED_' + name + '" = 1 ]', start)
        segment = host_tools[start:end]
        if '"$WHP_HOST_OS" = macos' in segment:
            raise SystemExit(
                f"error: macOS auto forces managed {name} without a capability miss"
            )
        # Force mode may share its branch with reuse of a cached managed copy.
        if f'if [ "$BOOTSTRAP_{name}" = 1 ]' not in segment:
            raise SystemExit(f"error: explicit {name} force mode was lost")
        if probe not in host_tools:
            raise SystemExit(f"error: missing host capability test for {name}")

    mold = (ROOT / "scripts/whp-build/prepare-mold.bash").read_text(
        encoding="utf-8"
    )
    cache_hit = mold.index('if [[ -x "$linker" && -f "$signature_file"')
    cmake_guard = mold.index('if ! command -v "$cmake_cmd"')
    if cmake_guard <= cache_hit:
        raise SystemExit("error: mold CMake check precedes installed cache reuse")

    # Managed sccache must not reuse its binary or native Cargo objects
    # after a compiler, Rust toolchain, or SDK producer change.
    sccache = (ROOT / "scripts/ensure-sccache.py").read_text(
        encoding="utf-8"
    )
    for field in ("'gitlink': revision", "'rustc_path': rustc",
                  "'cargo_path': cargo", "'cargo': cargo_version",
                  "'native_producer': native_producer_identity(os.environ)",
                  "native_work_key(identity)",
                  "identity.get('native_producer') !="):
        if field not in sccache:
            raise SystemExit("error: sccache lost cache identity: " + field)

    # Keep GLib build inputs, early GTK probes and Meson-native consumers
    # distinct; the GLib source fork is not an unconditional bootstrap stage.
    glib_section = 'submodule "toolchains/glib"'
    if glib_section not in parser:
        raise SystemExit("error: pinned GLib source is not registered")
    if (parser[glib_section].get("path") != "toolchains/glib"
            or parser[glib_section].get("url")
            != "https://github.com/retrochristian5000/Glib.git"):
        raise SystemExit("error: unexpected GLib source provider")

    # meson.build includes the meson/ subdirectories.
    meson_files = [ROOT / "meson.build", *sorted(ROOT.glob("meson/**/meson.build"))]
    meson_source = "\n".join(p.read_text(encoding="utf-8") for p in meson_files)
    hexagon_source = (ROOT / "target/hexagon/meson.build").read_text(
        encoding="utf-8"
    )
    gtk_env_source = (ROOT / "scripts/macos-gtk-environment.bash").read_text(
        encoding="utf-8"
    )
    gtk_verify_source = (ROOT / "scripts/verify-macos-gtk.bash").read_text(
        encoding="utf-8"
    )
    for label, contents, needles in (
        ("QEMU Meson", meson_source,
         ("glib_req_ver = '>=2.66.0'",
          "glib_pc = dependency('glib-2.0'",
          "gmodule-export-2.0", "gmodule-no-export-2.0")),
        ("Hexagon build machine", hexagon_source,
         ("hexagon_idef_parser",
          "find_program('flex')",
          "find_program('bison', version: '>=3.0')",
          "dependency('glib-2.0', native: true, static: false)")),
        ("early macOS GTK environment", gtk_env_source,
         ('"$pkg_config_executable" --exists gtk+-3.0',
          "PKG_CONFIG_PATH_FOR_BUILD")),
        ("early macOS GTK validation", gtk_verify_source,
         ("gtk+-3.0", "gtk-header-probe.c", "gtk_link_flags")),
    ):
        for needle in needles:
            if needle not in contents:
                raise SystemExit(
                    f"error: {label} GLib dependency edge changed: {needle}"
                )

    builder_source = (ROOT / "builder.bash").read_text(encoding="utf-8")
    gtk_policy = (ROOT / 'scripts/whp-build/macos-dependency-policy.bash').read_text(encoding='utf-8')
    if 'if [[ "$HOST_OS" == Darwin && "$MACOS_ENABLE_GTK" == 1 ]]; then' not in gtk_policy:
        raise SystemExit('error: missing macOS GTK preflight')
    gtk_position = builder_source.index('source "$BUILD_SYSTEM_DIR/macos-dependency-policy.bash"')
    qemu_position = builder_source.index("whp_configure_build", gtk_position)
    if gtk_position >= qemu_position:
        raise SystemExit("error: macOS GTK preflight moved after QEMU configure")

    for needle in (
        "Pinned GLib bootstrap prerequisites and early consumers",
        "GLib 2.89.3", "Meson >= 1.4.0", "libffi >= 3.4.8",
        "PCRE2 >= 10.42", "GVDB", "MACOS_ENABLE_GTK=1",
        "native: true, static: false", "pyvenv",
    ):
        if needle not in ledger:
            raise SystemExit("error: GLib bootstrap ledger lost: " + needle)

    # Audit the QEMU-native graph at its owning source files, not via
    # additional global seed or bootstrap prerequisites.
    native_files = {
        "QEMU Meson": (
            meson_files,
            (
                "glib_req_ver = '>=2.66.0'",
                "dependency('glib-2.0'",
                "dependency('zlib', required: true)",
                "dependency('pixman-1'",
                "add_languages('objc', required: true",
                "find_program('gdbus-codegen'",
                "find_program('rustdoc'",
                "find_program('bindgen'",
                "bindgen.version().version_compare('<0.60.0')",
            ),
        ),
        "QEMU Python groups": (
            ROOT / "pythondeps.toml",
            ("[meson]", "[meson-rust]", "[tooling]", "[docs]", "[functests]"),
        ),
        "QEMU Rust minimum": (
            ROOT / "rust" / "Cargo.toml",
            ('rust-version = "1.83.0"',),
        ),
        "QEMU minimal CI package inventory": (
            ROOT / "tests" / "lcitool" / "projects" / "qemu-minimal.yml",
            (" - glib2", " - libffi", " - pixman", " - libfdt"),
        ),
    }
    for label, (source_file, probes) in native_files.items():
        sources = source_file if isinstance(source_file, list) else [source_file]
        source_text = "\n".join(p.read_text(encoding="utf-8") for p in sources)
        for probe in probes:
            if probe not in source_text:
                raise SystemExit(
                    f"error: {label} dependency contract changed: {probe}"
                )

    for probe in (
        "QEMU-native configure/Meson dependency cross-check",
        "GLib >= 2.66.0",
        "pixman >= 0.21.8",
        "Rust >= 1.83.0",
        "``bindgen`` >= 0.60.0",
        "``rustdoc``",
        "gdbus-codegen",
        "OBJC_FOR_BUILD",
        "WHP_MACOS_DEPENDENCY_PROVIDER",
    ):
        if probe not in ledger:
            raise SystemExit("error: QEMU-native graph ledger lost: " + probe)

    # Preserve the actual phase boundary in the single production owner.
    stage_script = (ROOT / "builder.bash").read_text(encoding="utf-8")
    stage_calls = (
        'whp_prepare_build "$@"',
        "whp_prepare_seabios_grub_sources",
        'source "$BUILD_SYSTEM_DIR/artifact-policy.bash"',
        "whp_configure_build",
        'whp_build_targets "$@"',
    )
    last_stage = -1
    for stage in stage_calls:
        position = stage_script.find(stage, last_stage + 1)
        if position < 0:
            raise SystemExit("error: QEMU build phase missing/reordered: " + stage)
        last_stage = position

    if len(paths) != len(set(paths)):
        raise SystemExit("error: duplicate submodule paths in .gitmodules")

    print(f"WHP dependency ledger: {len(paths)} top-level submodules covered")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

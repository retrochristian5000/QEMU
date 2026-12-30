#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
SOURCE_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
source "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"
TOOLCHAIN_TARGET="${I386_TOOLCHAIN_TARGET:-i386-none-elf}"
TOOLCHAIN_DIR="${I386_TOOLCHAIN_DIR:-$SOURCE_DIR/build/firmware-tools/$TOOLCHAIN_TARGET}"
TOOLCHAIN_WORK_DIR="${I386_TOOLCHAIN_WORK_DIR:-$SOURCE_DIR/build/toolchain-work/$TOOLCHAIN_TARGET-clang}"
LLVM_SUBMODULE_PATH="${I386_LLVM_SUBMODULE_PATH:-toolchains/llvm-project}"
LLVM_SOURCE_DIR="$SOURCE_DIR/$LLVM_SUBMODULE_PATH"
LLVM_BUILD_DIR="${I386_LLVM_BUILD_DIR:-$TOOLCHAIN_WORK_DIR/llvm-build}"
CC_COMPAT_HELPER="$SOURCE_DIR/scripts/whp-build/seabios-clang-gcc.bash"
OBJDUMP_COMPAT_HELPER="$SOURCE_DIR/scripts/whp-build/seabios-llvm-objdump.py"
TOOLCHAIN_FORCE_REBUILD="${I386_TOOLCHAIN_FORCE_REBUILD:-0}"
JOBS="${JOBS:-}"
LLVM_LINK_JOBS="${I386_LLVM_LINK_JOBS:-2}"
SHARED_LLVM_DIR="${WHP_SHARED_LLVM_DIR:-${NATIVE_LLVM_DIR:-}}"
stage_root=""

# This is a host compiler bootstrap for a freestanding target, not a QEMU host
# object build. Keep ambient optimization, sanitizer, coverage, linker, and
# frame-pointer flags outside LLVM's CMake configuration.
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS OBJCFLAGS
# Keep foreign library paths and runtime injection out of this host LLVM ABI.
unset LIBRARY_PATH COMPILER_PATH GCC_EXEC_PREFIX LD_PRELOAD
unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH DYLD_INSERT_LIBRARIES
# A target/guest CMake toolchain file must not be evaluated while compiling
# host LLVM executables. CMake/Ninja inputs are supplied explicitly below.
unset CMAKE_TOOLCHAIN_FILE CMAKE_GENERATOR CMAKE_GENERATOR_PLATFORM
unset CMAKE_GENERATOR_TOOLSET CMAKE_GENERATOR_INSTANCE
unset CMAKE_PROJECT_TOP_LEVEL_INCLUDES CMAKE_PROJECT_INCLUDE
unset CMAKE_PROJECT_INCLUDE_BEFORE PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_LIBDIR

cleanup()
{
    local status=$?
    [[ -z "$stage_root" ]] || rm -rf "$stage_root"
    exit "$status"
}
trap cleanup EXIT

case "$TOOLCHAIN_TARGET" in
    i[3456]86-none-elf) ;;
    *) printf 'error: LLVM firmware target must be i386, i486, i586 or i686 with -none-elf\n' >&2; exit 1 ;;
esac
firmware_targets=(i386-none-elf i486-none-elf i586-none-elf i686-none-elf)
case "$TOOLCHAIN_FORCE_REBUILD" in
    0|1) ;;
    *)
        printf 'error: I386_TOOLCHAIN_FORCE_REBUILD must be 0 or 1\n' >&2
        exit 1
        ;;
esac
case "$LLVM_LINK_JOBS" in
    0|*[!0-9]*)
        printf 'error: I386_LLVM_LINK_JOBS must be a positive integer: %s\n' \
            "$LLVM_LINK_JOBS" >&2
        exit 1
        ;;
    *) ;;
esac

cmake_parallel_args=(--parallel)
if [[ -n "$JOBS" ]]; then
    case "$JOBS" in
        0|*[!0-9]*)
            printf 'error: JOBS must be a positive integer when set: %s\n' "$JOBS" >&2
            exit 1
            ;;
    esac
    cmake_parallel_args=(--parallel "$JOBS")
fi

for tool in git grep mkdir mv rm ln cp cmp python3 awk mktemp; do
    command -v "$tool" >/dev/null 2>&1 || {
        printf 'error: i386 LLVM bootstrap dependency not found: %s\n' "$tool" >&2
        exit 1
    }
done
for helper in "$CC_COMPAT_HELPER" "$OBJDUMP_COMPAT_HELPER"; do
    [[ -f "$helper" ]] || {
        printf 'error: SeaBIOS LLVM compatibility helper is missing: %s\n' \
            "$helper" >&2
        exit 1
    }
done

# The standalone i386 bootstrap must honor the QEMU gitlink just like the
# integrated source-preparation path.  An already-populated submodule is not
# proof that its checkout matches the revision selected by this QEMU tree.
whp_git_submodule_prepare "$SOURCE_DIR" "$LLVM_SUBMODULE_PATH"
[[ -f "$LLVM_SOURCE_DIR/llvm/CMakeLists.txt" &&
   -f "$LLVM_SOURCE_DIR/clang/CMakeLists.txt" &&
   -f "$LLVM_SOURCE_DIR/lld/CMakeLists.txt" ]] || {
    printf 'error: LLVM submodule is missing clang/lld: %s\n' "$LLVM_SOURCE_DIR" >&2
    exit 1
}

llvm_revision="$(git -C "$LLVM_SOURCE_DIR" rev-parse HEAD)"

shared_llvm_is_usable()
{
    local shared_marker="$SHARED_LLVM_DIR/.whp-native-llvm"
    local supported_targets
    local tool

    [[ -d "$SHARED_LLVM_DIR" && -f "$shared_marker" ]] || return 1
    grep -Fxq "LLVM_GIT_COMMIT=$llvm_revision" "$shared_marker" || return 1
    grep -Fxq 'LLVM_TARGETS_TO_BUILD=AArch64;X86;PowerPC' "$shared_marker" || return 1
    grep -Fxq 'LLD_ENABLE_BACKENDS=ELF;COFF;MinGW;MachO' "$shared_marker" || return 1
    for tool in clang ld.lld llvm-objcopy llvm-objdump llvm-strip; do
        [[ -x "$SHARED_LLVM_DIR/bin/$tool" ]] || return 1
    done
    supported_targets="$("$SHARED_LLVM_DIR/bin/clang" --print-targets 2>/dev/null)" ||
        return 1
    grep -Eq '(^|[[:space:]])x86([[:space:]]|$)' <<< "$supported_targets"
}

llvm_executable_source=local
if [[ -n "$SHARED_LLVM_DIR" ]]; then
    SHARED_LLVM_DIR="$(cd -- "$SHARED_LLVM_DIR" && pwd -P)"
    if ! shared_llvm_is_usable; then
        printf '%s\n' \
            'error: shared LLVM executable set is not usable for the i386 firmware lane.' \
            "shared LLVM: $SHARED_LLVM_DIR" \
            "LLVM revision: $llvm_revision" >&2
        exit 1
    fi
    llvm_executable_source="shared:$SHARED_LLVM_DIR"
fi

marker="$TOOLCHAIN_DIR/.whp-i386-toolchain"
expected_marker="$(cat <<EOF
BOOTSTRAP_SCHEMA=17
FIRMWARE_TARGETS=i386-none-elf;i486-none-elf;i586-none-elf;i686-none-elf
TARGET=$TOOLCHAIN_TARGET
LLVM_GIT_COMMIT=$llvm_revision
LLVM_TARGETS_TO_BUILD=X86
LLVM_EXECUTABLE_SOURCE=$llvm_executable_source
LLVM_DISTRIBUTION=seabios-minimal
COMPILER=clang
COMPILER_ABI=seabios-gcc-i386-v1
ASSEMBLER=clang-integrated
LINKER=ld.lld
LINKER_DEFAULT_EMULATION=elf_i386
OBJDUMP_ABI=gnu-seabios-thr
OBJECT_TOOLS=llvm-objcopy;llvm-objdump;llvm-strip
EOF
)"

usable()
{
    local prefix="$1"
    local clang="$prefix/llvm/bin/clang"
    local i386_as="$prefix/bin/$TOOLCHAIN_TARGET-as"
    local i386_ld="$prefix/bin/$TOOLCHAIN_TARGET-ld"
    local i386_objcopy="$prefix/bin/$TOOLCHAIN_TARGET-objcopy"
    local i386_objdump="$prefix/bin/$TOOLCHAIN_TARGET-objdump"
    local i386_strip="$prefix/bin/$TOOLCHAIN_TARGET-strip"
    local cache_smoke_dir="$TOOLCHAIN_WORK_DIR/i386-cache-smoke"
    local object_format
    local tool

    # The installed wrappers are copied from QEMU, not from LLVM.  A matching
    # LLVM revision does not establish that their argument handling is current.
    cmp -s "$CC_COMPAT_HELPER" "$prefix/bin/$TOOLCHAIN_TARGET-gcc" || return 1
    cmp -s "$OBJDUMP_COMPAT_HELPER" "$prefix/libexec/seabios-llvm-objdump.py" || return 1

    for tool in gcc cpp as ld objcopy objdump strip; do
        [[ -x "$prefix/bin/$TOOLCHAIN_TARGET-$tool" ]] || return 1
    done
    [[ -f "$prefix/libexec/seabios-llvm-objdump.py" ]] || return 1
    local target
    for target in "${firmware_targets[@]}"; do
        for tool in gcc cpp as ld objcopy objdump strip; do
            [[ -x "$prefix/bin/$target-$tool" ]] || return 1
        done
    done
    for tool in clang ld.lld llvm-objcopy llvm-objdump llvm-strip; do
        [[ -x "$prefix/llvm/bin/$tool" ]] || return 1
    done

    rm -rf "$cache_smoke_dir"
    mkdir -p "$cache_smoke_dir"
    cat >"$cache_smoke_dir/cache.c" <<'SOURCE'
#include <stddef.h>
#include <stdarg.h>
#ifndef __i386__
#error compiler is not targeting i386
#endif
_Static_assert(__SIZEOF_POINTER__ == 4, "i386 pointer width mismatch");
size_t whp_i386_cache_size(void) { return sizeof(size_t) + sizeof(va_list); }
int whp_i386_cache(void) { return 0; }
SOURCE
    if ! "$clang" --target="$TOOLCHAIN_TARGET" -m32 -march=i386 \
            -fno-omit-frame-pointer -momit-leaf-frame-pointer \
            -ffreestanding -O0 -c "$cache_smoke_dir/cache.c" \
            -o "$cache_smoke_dir/cache.o" >/dev/null 2>&1; then
        rm -rf "$cache_smoke_dir"
        return 1
    fi

    # Every prefix has its own default CPU, but the same ELF32 object ABI.
    local cpu macros expected
    for target in "${firmware_targets[@]}"; do
        cpu="${target%%-*}"
        macros="$("$prefix/bin/$target-cpp" -m32 -dM -x c /dev/null)" || return 1
        expected="^#define __${cpu}__ 1$"
        grep -Eq "$expected" <<< "$macros" || return 1
        if [[ "$cpu" == i386 ]]; then
            ! grep -Eq '^#define __i[456]86__ 1$' <<< "$macros" || return 1
        fi
        if ! printf '%s\n' "#ifndef __${cpu}__" '#error wrong CPU baseline' \
                '#endif' '#ifdef __SSE__' '#error unexpected SSE' '#endif' \
                '_Static_assert(__SIZEOF_POINTER__ == 4, "pointer ABI");' |
                "$prefix/bin/$target-gcc" -m32 -ffreestanding -x c -c - \
                    -o "$cache_smoke_dir/$cpu.o" >/dev/null 2>&1 ||
           ! "$prefix/bin/$target-ld" -r "$cache_smoke_dir/$cpu.o" \
                    -o "$cache_smoke_dir/$cpu-linked.o" >/dev/null 2>&1; then
            rm -rf "$cache_smoke_dir"
            return 1
        fi
        object_format="$("$prefix/bin/$target-objdump" -f \
            "$cache_smoke_dir/$cpu-linked.o" 2>/dev/null)" || return 1
        if ! grep -Eq 'file format elf32-i386|architecture:[[:space:]]*i386' \
                <<<"$object_format"; then
            rm -rf "$cache_smoke_dir"
            return 1
        fi
    done

    cat >"$cache_smoke_dir/cache.s" <<'ASSEMBLY'
.text
.globl whp_i386_cache_asm
whp_i386_cache_asm:
    ret
ASSEMBLY
    if ! "$i386_as" --32 -o "$cache_smoke_dir/cache-asm.o" \
            "$cache_smoke_dir/cache.s" >/dev/null 2>&1 ||
       ! "$i386_ld" -r "$cache_smoke_dir/cache.o" "$cache_smoke_dir/cache-asm.o" \
            -o "$cache_smoke_dir/cache-linked.o" >/dev/null 2>&1; then
        rm -rf "$cache_smoke_dir"
        return 1
    fi

    object_format="$("$i386_objdump" -f "$cache_smoke_dir/cache-linked.o" 2>/dev/null)" || {
        rm -rf "$cache_smoke_dir"
        return 1
    }
    if ! grep -Eq 'file format elf32-i386|architecture:[[:space:]]*i386' \
            <<<"$object_format"; then
        rm -rf "$cache_smoke_dir"
        return 1
    fi

    if ! "$i386_objcopy" "$cache_smoke_dir/cache-linked.o" \
            "$cache_smoke_dir/cache-copy.o" >/dev/null 2>&1 ||
       ! "$i386_strip" -o "$cache_smoke_dir/cache-stripped.o" \
            "$cache_smoke_dir/cache-copy.o" >/dev/null 2>&1 ||
       ! "$i386_objdump" -f "$cache_smoke_dir/cache-stripped.o" \
            >/dev/null 2>&1; then
        rm -rf "$cache_smoke_dir"
        return 1
    fi

    rm -rf "$cache_smoke_dir"
    return 0
}

if [[ "$TOOLCHAIN_FORCE_REBUILD" == 0 && -f "$marker" &&
      "$(cat "$marker")" == "$expected_marker" ]] && usable "$TOOLCHAIN_DIR"; then
    printf 'i386 LLVM toolchain is current: %s/bin/%s-\n' \
        "$TOOLCHAIN_DIR" "$TOOLCHAIN_TARGET"
    exit 0
fi

# Keep target-specific wrappers separate from the host LLVM executables. When
# build.sh has already produced the multi-target WHP LLVM set, reuse it directly
# and skip this lane's redundant Clang/LLVM/LLD compilation.
mkdir -p "$(dirname "$TOOLCHAIN_DIR")" "$TOOLCHAIN_WORK_DIR"
stage_root="$TOOLCHAIN_WORK_DIR/install-root.$$"
staged_toolchain="$stage_root$TOOLCHAIN_DIR"
rm -rf "$stage_root"
mkdir -p "$staged_toolchain"

if [[ -n "$SHARED_LLVM_DIR" ]]; then
    ln -s "$SHARED_LLVM_DIR" "$staged_toolchain/llvm"
else
    source "$SOURCE_DIR/scripts/whp-build/llvm-cmake-tools.bash"
    whp_llvm_select_cmake_ninja || exit 1
    whp_llvm_verify_ninja_cache "$LLVM_BUILD_DIR" || exit 1

    # Keep the CMake/Ninja graph alive across interrupted builds and LLVM source
    # revisions. Re-running CMake updates changed rules in place, while Ninja keeps
    # object dependency state and rebuilds only affected outputs. The installed
    # toolchain is staged separately, so an invalid prefix does not make this graph
    # disposable.
    mkdir -p "$(dirname "$TOOLCHAIN_DIR")" "$TOOLCHAIN_WORK_DIR"
    
    # SeaBIOS needs a C compiler/preprocessor, an assembler interface, an ELF
    # linker, and three object-image inspection/transformation tools. Build only
    # the LLVM components that implement that command surface. Clang itself drives
    # the integrated assembler, so a separate assembler binary is not part of this
    # lane.
    llvm_distribution_components='clang;clang-resource-headers;lld;llvm-objcopy;llvm-objdump;llvm-strip'
    
    cmake_args=(
        -S "$LLVM_SOURCE_DIR/llvm"
        -B "$LLVM_BUILD_DIR"
        -G Ninja
        -UCMAKE_MAKE_PROGRAM
        "-DCMAKE_MAKE_PROGRAM=$whp_llvm_ninja_cmd"
        -DCMAKE_BUILD_TYPE=Release
        # i386 is an LLVM output target, not a host linker ABI.
        -UCMAKE_TOOLCHAIN_FILE
        -UCMAKE_SYSROOT
        -UCMAKE_FIND_ROOT_PATH
        -UCMAKE_C_COMPILER_TARGET
        -UCMAKE_CXX_COMPILER_TARGET
        -UCMAKE_ASM_COMPILER_TARGET
        -UCMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN
        -UCMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN
        -DCMAKE_EXE_LINKER_FLAGS=
        -DCMAKE_SHARED_LINKER_FLAGS=
        -DCMAKE_MODULE_LINKER_FLAGS=
        -DCMAKE_STATIC_LINKER_FLAGS=
        -DCMAKE_EXE_LINKER_FLAGS_RELEASE=
        -DCMAKE_SHARED_LINKER_FLAGS_RELEASE=
        -DCMAKE_MODULE_LINKER_FLAGS_RELEASE=
        -DCMAKE_STATIC_LINKER_FLAGS_RELEASE=
        -DCMAKE_INSTALL_PREFIX="$TOOLCHAIN_DIR/llvm"
        -DCMAKE_EXPORT_COMPILE_COMMANDS=OFF
        -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF
        -DCMAKE_SKIP_INSTALL_ALL_DEPENDENCY=ON
        -DCMAKE_INSTALL_MESSAGE=NEVER
        '-DLLVM_ENABLE_PROJECTS=clang;lld'
        -DLLVM_TARGETS_TO_BUILD=X86
        -DLLD_ENABLE_BACKENDS=ELF
        "-DLLVM_DISTRIBUTION_COMPONENTS=$llvm_distribution_components"
        -DLLVM_APPEND_VC_REV=OFF
        "-DLLVM_PARALLEL_LINK_JOBS=$LLVM_LINK_JOBS"
        -DLLVM_ENABLE_LTO=OFF
        -DLLVM_ENABLE_FATLTO=OFF
        -DLLVM_BUILD_INSTRUMENTED=OFF
        -DLLVM_ENABLE_MODULES=OFF
        -DLLVM_ENABLE_PLUGINS=OFF
        -DLLVM_ENABLE_BACKTRACES=OFF
        -DLLVM_ENABLE_CRASH_OVERRIDES=OFF
        -DLLVM_ENABLE_UNWIND_TABLES=OFF
        -DLLVM_ENABLE_LIBEDIT=OFF
        -DLLVM_ENABLE_LIBPFM=OFF
        -DLLVM_ENABLE_Z3_SOLVER=OFF
        -DLLVM_ENABLE_WARNINGS=OFF
        -DLLVM_ENABLE_PEDANTIC=OFF
        -DLLVM_INCLUDE_TESTS=OFF
        -DLLVM_INCLUDE_EXAMPLES=OFF
        -DLLVM_INCLUDE_BENCHMARKS=OFF
        -DLLVM_INCLUDE_DOCS=OFF
        -DLLVM_INCLUDE_UTILS=OFF
        -DLLVM_INCLUDE_RUNTIMES=OFF
        -DLLVM_ENABLE_BINDINGS=OFF
        -DCLANG_INCLUDE_TESTS=OFF
        -DCLANG_ENABLE_STATIC_ANALYZER=OFF
        -DLLD_INCLUDE_TESTS=OFF
        -DLLVM_ENABLE_ZLIB=OFF
        -DLLVM_ENABLE_ZSTD=OFF
        -DLLVM_ENABLE_LIBXML2=OFF
    )
    # SeaBIOS targets i386-none-elf, but LLVM itself is a host executable.
    # Supply the current host SDK explicitly, even when reusing an old CMake
    # cache. A stale CMAKE_OSX_SYSROOT cache must not outrank SDKROOT selected
    # by macos-builder or xcrun on a directly invoked bootstrap.
    if [[ "$(uname -s)" == Darwin ]]; then
        i386_host_sdk="${SDKROOT:-$(xcrun --sdk macosx --show-sdk-path)}"
        if [[ -z "$i386_host_sdk" ]]; then
            printf 'error: cannot select macOS SDK for i386 LLVM host bootstrap\n' >&2
            exit 1
        fi
        # Preserve an explicitly validated macOS host ABI (including arm64e)
        # instead of overriding it with uname's generic processor family.
        case "${WHP_MACOS_ARCH:-auto}" in
            auto) i386_host_arch="$(uname -m)" ;;
            arm64|arm64e|x86_64) i386_host_arch="$WHP_MACOS_ARCH" ;;
            *)
                printf 'error: unsupported i386 LLVM host architecture: %s\n' "$WHP_MACOS_ARCH" >&2
                exit 1
                ;;
        esac
        cmake_args+=(
            -DLLVM_MACOS_HOST_SDK_RESOLVE=ON
            "-DCMAKE_OSX_SYSROOT=$i386_host_sdk"
            "-DCMAKE_OSX_ARCHITECTURES=$i386_host_arch"
        )
        unset i386_host_sdk i386_host_arch
    fi
    "$whp_llvm_cmake_cmd" "${cmake_args[@]}"
    whp_llvm_verify_ninja_cache "$LLVM_BUILD_DIR" after || exit 1
    
    if [[ "$TOOLCHAIN_FORCE_REBUILD" == 1 ]]; then
        "$whp_llvm_cmake_cmd" --build "$LLVM_BUILD_DIR" --target clean "${cmake_parallel_args[@]}"
    fi
    
    # Keep traversing independent Ninja edges after a compile failure so the
    # persistent build tree contains every object that can be built. Ninja still
    # returns failure after exhausting the reachable graph, so errors remain fatal
    # and installation is never attempted from an incomplete distribution.
    "$whp_llvm_cmake_cmd" --build "$LLVM_BUILD_DIR" --target distribution "${cmake_parallel_args[@]}" -- -k 0

    DESTDIR="$stage_root" \
        "$whp_llvm_cmake_cmd" --build "$LLVM_BUILD_DIR" --target install-distribution \
            "${cmake_parallel_args[@]}"
fi

llvm="$staged_toolchain/llvm/bin"
bin="$staged_toolchain/bin"
libexec="$staged_toolchain/libexec"
mkdir -p "$bin" "$libexec"
for required in clang ld.lld llvm-objcopy llvm-objdump llvm-strip; do
    [[ -x "$llvm/$required" ]] || {
        printf 'error: LLVM SeaBIOS distribution did not produce %s\n' "$required" >&2
        exit 1
    }
done

cp "$CC_COMPAT_HELPER" "$bin/$TOOLCHAIN_TARGET-gcc"
chmod +x "$bin/$TOOLCHAIN_TARGET-gcc"
cp "$OBJDUMP_COMPAT_HELPER" "$libexec/seabios-llvm-objdump.py"
chmod +x "$libexec/seabios-llvm-objdump.py"

cat >"$bin/$TOOLCHAIN_TARGET-cpp" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
prefix="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
case "${0##*/}" in
    i386-none-elf-cpp) target=i386-none-elf; cpu=i386 ;;
    i486-none-elf-cpp) target=i486-none-elf; cpu=i486 ;;
    i586-none-elf-cpp) target=i586-none-elf; cpu=i586 ;;
    i686-none-elf-cpp) target=i686-none-elf; cpu=i686 ;;
    *) printf 'error: unknown firmware preprocessor entry point\n' >&2; exit 2 ;;
esac
exec "$prefix/llvm/bin/clang" --target="$target" -march="$cpu" -E "$@"
EOF
chmod +x "$bin/$TOOLCHAIN_TARGET-cpp"

cat >"$bin/$TOOLCHAIN_TARGET-ld" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
prefix="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"

if [[ "${1:-}" == --version ]]; then
    exec "$prefix/llvm/bin/ld.lld" --version
fi

# A GNU i386-none-elf cross linker defaults to elf_i386 even when callers do
# not pass -m. SeaBIOS relies on that ABI for its final linker-script links.
linker_args=(-m elf_i386)
while (($#)); do
    case "$1" in
        -melf_i386|-m=elf_i386)
            shift
            ;;
        -m)
            if (($# < 2)); then
                printf 'error: -m requires an i386 linker emulation\n' >&2
                exit 1
            fi
            if [[ "$2" != elf_i386 ]]; then
                printf 'error: unsupported i386 linker emulation: %s\n' "$2" >&2
                exit 1
            fi
            shift 2
            ;;
        -m*)
            emulation="${1#-m}"
            if [[ "$emulation" != elf_i386 ]]; then
                printf 'error: unsupported i386 linker emulation: %s\n' "$emulation" >&2
                exit 1
            fi
            shift
            ;;
        *)
            linker_args+=("$1")
            shift
            ;;
    esac
done
exec "$prefix/llvm/bin/ld.lld" "${linker_args[@]}"
EOF
chmod +x "$bin/$TOOLCHAIN_TARGET-ld"

cat >"$bin/$TOOLCHAIN_TARGET-as" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
prefix="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ "${1:-}" == --version ]]; then
    exec "$prefix/llvm/bin/clang" --version
fi
out=""
inputs=()
while (($#)); do
    case "$1" in
        --32) shift ;;
        -o) out="$2"; shift 2 ;;
        -o*) out="${1#-o}"; shift ;;
        -*) shift ;;
        *) inputs+=("$1"); shift ;;
    esac
done
[[ -n "$out" && ${#inputs[@]} -gt 0 ]] || {
    printf 'error: unsupported SeaBIOS assembler invocation\n' >&2
    exit 1
}
case "${0##*/}" in
    i386-none-elf-as) target=i386-none-elf; cpu=i386 ;;
    i486-none-elf-as) target=i486-none-elf; cpu=i486 ;;
    i586-none-elf-as) target=i586-none-elf; cpu=i586 ;;
    i686-none-elf-as) target=i686-none-elf; cpu=i686 ;;
    *) printf 'error: unknown firmware assembler entry point\n' >&2; exit 2 ;;
esac
tmp="$(mktemp "${TMPDIR:-/tmp}/whp-x86-as.XXXXXX")"
trap 'rm -f "$tmp"' EXIT
cat "${inputs[@]}" > "$tmp"
"$prefix/llvm/bin/clang" --target="$target" -march="$cpu" -m32 -c -x assembler \
    "$tmp" -o "$out"
EOF
chmod +x "$bin/$TOOLCHAIN_TARGET-as"

cat >"$bin/$TOOLCHAIN_TARGET-objdump" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
prefix="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
exec python3 "$prefix/libexec/seabios-llvm-objdump.py" \
    "$prefix/llvm/bin/llvm-objdump" "$@"
EOF
chmod +x "$bin/$TOOLCHAIN_TARGET-objdump"

for pair in objcopy:llvm-objcopy strip:llvm-strip; do
    name="${pair%%:*}"
    target="${pair#*:}"
    ln -sfn "../llvm/bin/$target" "$bin/$TOOLCHAIN_TARGET-$name"
done

# All four legacy architecture prefixes share the host LLVM binaries and
# ELF32/i386 linker ABI. Compiler, preprocessor and assembler select the CPU
# from their invocation names; the object tools share implementations.
for target in "${firmware_targets[@]}"; do
    [[ "$target" != "$TOOLCHAIN_TARGET" ]] || continue
    for tool in gcc cpp as ld objcopy objdump strip; do
        ln -s "$TOOLCHAIN_TARGET-$tool" "$bin/$target-$tool"
    done
done

# SeaBIOS probes -fwhole-program before enabling its whole-file optimization.
# Reject that probe so the firmware build does not mistake Clang's ignored
# compatibility spelling for a functional optimization.
if "$bin/$TOOLCHAIN_TARGET-gcc" -fwhole-program -S -o /dev/null \
       -xc /dev/null >/dev/null 2>&1; then
    printf 'error: SeaBIOS Clang shim unexpectedly accepted -fwhole-program\n' >&2
    exit 1
fi

# Validate the exact firmware ABI without pulling another inspection utility
# into the distribution. Compilation verifies the i386 target and 32-bit
# pointer model; the objdump compatibility shim verifies linker output,
# relocations, symbols, and GNU-style section alignment text.
smoke_dir="$TOOLCHAIN_WORK_DIR/seabios-smoke"
rm -rf "$smoke_dir"
mkdir -p "$smoke_dir"
cat >"$smoke_dir/smoke.c" <<'EOF'
#ifndef __i386__
#error compiler is not targeting i386
#endif
_Static_assert(__SIZEOF_POINTER__ == 4, "i386 pointer width mismatch");
extern int whp_seabios_external(int value);
extern int whp_seabios_global;
int whp_seabios_smoke(int value)
{
    return whp_seabios_external(value) + whp_seabios_global;
}
EOF
cat >"$smoke_dir/peer.c" <<'EOF'
int whp_seabios_global;
int whp_seabios_external(int value) { return value + 1; }
EOF
for source in smoke peer; do
    "$bin/$TOOLCHAIN_TARGET-gcc" -m32 -march=i386 -mpreferred-stack-boundary=2 \
        -fno-stack-protector -fno-stack-protector-all -fstack-check=no \
        -fno-defer-pop -fno-merge-constants -ffreestanding -fno-pic -fno-pie \
        -ffunction-sections -fdata-sections -O0 \
        -c "$smoke_dir/$source.c" -o "$smoke_dir/$source.o"
done

# Relocatable links must preserve the relocation classes layoutrom.py consumes.
# They also inherit elf_i386 from the cross-linker ABI when -m is omitted.
"$bin/$TOOLCHAIN_TARGET-ld" -r "$smoke_dir/smoke.o" "$smoke_dir/peer.o" \
    -o "$smoke_dir/smoke-linked.o"
smoke_relocs="$("$bin/$TOOLCHAIN_TARGET-objdump" -r "$smoke_dir/smoke-linked.o")"
grep -q 'R_386_PC32' <<<"$smoke_relocs" || {
    printf 'error: i386 relocatable link lost R_386_PC32\n%s\n' "$smoke_relocs" >&2
    exit 1
}
grep -q 'R_386_32' <<<"$smoke_relocs" || {
    printf 'error: i386 relocatable link lost R_386_32\n%s\n' "$smoke_relocs" >&2
    exit 1
}
smoke_layout="$("$bin/$TOOLCHAIN_TARGET-objdump" -thr "$smoke_dir/smoke-linked.o")"
grep -Fq 'Idx Name          Size      VMA       LMA       File off  Algn' \
    <<<"$smoke_layout" || {
    printf 'error: i386 objdump did not provide GNU SeaBIOS section headers\n%s\n' \
        "$smoke_layout" >&2
    exit 1
}
grep -Eq '2\*\*[0-9]+' <<<"$smoke_layout" || {
    printf 'error: i386 objdump did not provide GNU section alignment text\n%s\n' \
        "$smoke_layout" >&2
    exit 1
}
grep -Fq 'SYMBOL TABLE:' <<<"$smoke_layout" || {
    printf 'error: i386 objdump lost the SeaBIOS symbol table ABI\n' >&2
    exit 1
}
grep -Fq 'RELOCATION RECORDS FOR [' <<<"$smoke_layout" || {
    printf 'error: i386 objdump lost the SeaBIOS relocation table ABI\n' >&2
    exit 1
}

# Exercise the GNU linker-script constructs used by SeaBIOS's final ROM link:
# OUTPUT_FORMAT/ARCH, ABSOLUTE, LONG, PHDRS, AT(), -N, and --gc-sections.
cat >"$smoke_dir/smoke.lds" <<'EOF'
OUTPUT_FORMAT("elf32-i386")
OUTPUT_ARCH("i386")
SECTIONS
{
    code32flat_start = 0x1000;
    .text code32flat_start : {
        LONG(0)
        *(.text*)
        code32flat_end = ABSOLUTE(.);
    } :text
    .data : { *(.data*) *(.bss*) } :text
    /DISCARD/ : { *(.eh_frame) *(.note*) *(.comment*) *(.llvm_addrsig*) }
}
ENTRY(whp_seabios_smoke)
PHDRS
{
    text PT_LOAD AT ( code32flat_start );
}
EOF
"$bin/$TOOLCHAIN_TARGET-ld" -N -T "$smoke_dir/smoke.lds" \
    "$smoke_dir/smoke-linked.o" -o "$smoke_dir/smoke-final.o"
"$bin/$TOOLCHAIN_TARGET-ld" --gc-sections -T "$smoke_dir/smoke.lds" \
    "$smoke_dir/smoke-linked.o" -o "$smoke_dir/smoke-gc.o"
for linked in smoke-final.o smoke-gc.o; do
    smoke_format="$("$bin/$TOOLCHAIN_TARGET-objdump" -f "$smoke_dir/$linked")"
    if ! grep -Eq 'file format elf32-i386|architecture:[[:space:]]*i386' <<<"$smoke_format"; then
        printf 'error: i386 linker default emulation produced an unexpected format\n%s\n' \
            "$smoke_format" >&2
        exit 1
    fi
done
if "$bin/$TOOLCHAIN_TARGET-ld" -m elf_x86_64 -r "$smoke_dir/smoke.o" \
       -o "$smoke_dir/bad-emulation.o" >/dev/null 2>&1; then
    printf 'error: i386 linker accepted an incompatible emulation\n' >&2
    exit 1
fi

printf '%s\n' "$expected_marker" > "$staged_toolchain/.whp-i386-toolchain"
usable "$staged_toolchain" || {
    printf 'error: staged i386 LLVM toolchain is incomplete\n' >&2
    exit 1
}

old_toolchain="${TOOLCHAIN_DIR}.old.$$"
rm -rf "$old_toolchain"
if [[ -e "$TOOLCHAIN_DIR" ]]; then
    mv "$TOOLCHAIN_DIR" "$old_toolchain"
fi
if ! mv "$staged_toolchain" "$TOOLCHAIN_DIR"; then
    [[ ! -e "$old_toolchain" ]] || mv "$old_toolchain" "$TOOLCHAIN_DIR"
    exit 1
fi
rm -rf "$old_toolchain" "$stage_root"
stage_root=""

printf '%s\n' \
    "Bootstrapped SeaBIOS compiler: Clang ($llvm_revision)" \
    "Target: $TOOLCHAIN_TARGET" \
    'Compiler ABI: SeaBIOS GCC-compatible i386 semantics' \
    'Assembler: Clang integrated assembler' \
    'Linker: ELF LLD, elf_i386 default emulation' \
    'Objdump: LLVM with GNU SeaBIOS -thr compatibility' \
    'Object tools: llvm-objcopy, llvm-objdump, llvm-strip' \
    "Compatibility prefix: $TOOLCHAIN_DIR/bin/$TOOLCHAIN_TARGET-" \
    "Available prefixes: ${firmware_targets[*]}"

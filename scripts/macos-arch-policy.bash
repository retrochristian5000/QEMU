#!/usr/bin/env bash

# Select the Apple Mach-O architecture used for QEMU host objects.  arm64e is
# an ABI variant of the AArch64 backend, not a separate LLVM target backend, so
# keep this policy independent from WHP_HOST_ARCH/LLVM_TARGETS_TO_BUILD.
#
# Auto uses the native process ABI (arm64 or x86_64) by default.
# WHP_MACOS_AUTO_ARM64E=1 enables the previous PAC-probed promotion path,
# with arm64 fallback if the optional ABI cannot execute. Explicit arm64e
# remains a link-only, probe-gated development lane.

whp_macos_arch_probe_arm64e()
{
    local compiler="$1"
    local sdkroot="$2"
    local deployment_target="$3"
    local language="${4:-c}"
    local run_probe="${5:-no}"
    local probe_dir output
    local compiler_command=()
    local linker_flag="${NATIVE_LLVM_LDFLAG:-}"

    read -r -a compiler_command <<< "$compiler"
    if [[ "${#compiler_command[@]}" -eq 0 ]]; then
        return 1
    fi

    probe_dir="$(mktemp -d "${TMPDIR:-/tmp}/whp-arm64e-probe.XXXXXX")" || return 1
    output="$probe_dir/arm64e"
    # Auto mode compiles and executes this authenticated indirect-call probe.
    # An explicit arm64e request retains the compile/link-only development lane.
    if printf '%s\n' \
           '#if !defined(__arm64e__) || !defined(__PTRAUTH__)' \
           '#error "Clang did not select the arm64e pointer-authentication ABI"' \
           '#endif' \
           '#if !__has_feature(ptrauth_calls)' \
           '#error "Clang arm64e indirect-call authentication is unavailable"' \
           '#endif' \
           'static int whp_arm64e_callback(void) { return 0; }' \
           'int main(void) {' \
           '    int (*volatile callback)(void) = whp_arm64e_callback;' \
           '    return callback();' \
           '}' |
       "${compiler_command[@]}" -arch arm64e \
           -isysroot "$sdkroot" \
           "-mmacosx-version-min=$deployment_target" \
           ${linker_flag:+"$linker_flag"} \
           -x "$language" - -o "$output" >/dev/null 2>&1; then
        if [[ "$run_probe" != yes ]] || "$output" >/dev/null 2>&1; then
            rm -rf "$probe_dir"
            return 0
        fi
    fi

    rm -rf "$probe_dir"
    return 1
}


# Mach-O LLD is only eligible for auto arm64e after proving it can preserve
# authenticated relocations. An explicit opt-in still controls LLD adoption.
whp_macos_arm64e_auto_linker_ready()
{
    if [[ "${NATIVE_LLVM_LDFLAG:-}" != -fuse-ld=lld ]]; then
        return 0
    fi
    [[ "${WHP_ARM64E_USE_LLD:-0}" == 1 &&
       -n "${NATIVE_LLVM_DIR:-}" &&
       "${LD:-}" == "$NATIVE_LLVM_DIR/bin/ld64.lld" &&
       -x "$NATIVE_LLVM_DIR/bin/ld64.lld" &&
       -x "$NATIVE_LLVM_DIR/bin/llvm-objdump" ]] || return 1

    local probe_script
    probe_script="$(CDPATH= cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)" || return 1
    probe_script="$probe_script/whp-build/arm64e-lld-probe.bash"
    "${BASH:-bash}" "$probe_script" "$1" "$2" "$3" "$LD" \
        "$NATIVE_LLVM_DIR/bin/llvm-objdump" >/dev/null 2>&1
}

# The arm64e Mach-O subtype does not guarantee that its C++ code follows
# the authenticated-call ABI. Clang++ accepts -fno-ptrauth-calls and still
# writes cputype ARM64, subtype 0x80000002, but replaces virtual BRAA/BLRAA
# calls with unsigned BR/BLR. Check every active compiler/flag source before
# the wrapper appends -arch; leave ordinary arm64 builds unrestricted.
whp_macos_audit_arm64e_codegen_flags()
{
    [[ "${WHP_MACOS_ARCH:-auto}" == arm64e ]] || return 0
    local variable token value
    local -a tokens=()
    for variable in CC CXX OBJC CFLAGS CXXFLAGS OBJCFLAGS CPPFLAGS LDFLAGS; do
        value="${!variable:-}"
        tokens=()
        read -r -a tokens <<< "$value"
        for token in ${tokens[@]+"${tokens[@]}"}; do
            case "$token" in
                -fno-ptrauth-calls)
                    printf 'error: %s disables authenticated ARM64e calls: %s\n' \
                        "$variable" "$token" >&2
                    return 1
                    ;;
                -fptrauth-function-pointer-type-discrimination)
                    # Clang documents this as a distinct, incompatible ABI.
                    printf 'error: %s selects a nonstandard ARM64e function-pointer ABI: %s\n' \
                        "$variable" "$token" >&2
                    return 1
                    ;;
                -fno-ptrauth-vtable-pointer-address-discrimination|\
                -fno-ptrauth-vtable-pointer-type-discrimination|\
                -fno-ptrauth-type-info-vtable-pointer-discrimination)
                    # Signed pointers with different discriminators are not
                    # interchangeable across C++ translation units.
                    printf 'error: %s weakens ARM64e C++ pointer authentication: %s\n' \
                        "$variable" "$token" >&2
                    return 1
                    ;;
                -fno-ptrauth-intrinsics)
                    # <ptrauth.h> then signs nothing; TCG's signed JIT entry
                    # would reach an authenticated call unsigned.
                    printf 'error: %s disables ARM64e pointer-authentication intrinsics: %s\n' \
                        "$variable" "$token" >&2
                    return 1
                    ;;
                -fno-ptrauth-objc-isa|\
                -fno-ptrauth-objc-class-ro|\
                -fno-ptrauth-objc-interface-sel)
                    # The arm64e Objective-C runtime authenticates these.
                    printf 'error: %s weakens ARM64e Objective-C pointer authentication: %s\n' \
                        "$variable" "$token" >&2
                    return 1
                    ;;
            esac
        done
    done
}

# Token checks miss response files, -Xclang spellings and later overrides.
# Once QEMU's arch flags are in place, ask each compiler which cross-file
# ARM64e ABI features its effective flags select. Hardening that stays
# within a function (returns, traps, indirect gotos) is left to the user.
whp_macos_verify_arm64e_language_abi()
{
    [[ "${WHP_MACOS_ARCH:-auto}" == arm64e ]] || return 0
    local driver_var flag_var language features feature output
    local codegen_dir codegen_kind codegen_seen codegen_expected flag_origin
    local -a driver_command=() compile_flags=() cpp_flags=() probe=()
    local -a codegen_flags=()
    read -r -a cpp_flags <<< "${CPPFLAGS:-}"
    for driver_var in CC CXX OBJC; do
        features="ptrauth_calls ptrauth_intrinsics"
        case "$driver_var" in
            CC) language=c; flag_var=CFLAGS ;;
            CXX) language=c++; flag_var=CXXFLAGS
                 features+=" ptrauth_vtable_pointer_address_discrimination"
                 features+=" ptrauth_vtable_pointer_type_discrimination" ;;
            OBJC) language=objective-c; flag_var=OBJCFLAGS
                  features+=" ptrauth_objc_isa ptrauth_objc_interface_sel" ;;
        esac
        driver_command=()
        compile_flags=()
        read -r -a driver_command <<< "${!driver_var:-}"
        read -r -a compile_flags <<< "${!flag_var:-}"
        [[ -n "${driver_command[0]:-}" ]] || continue
        # CPPFLAGS reach every language; name it when it is in play.
        flag_origin="$flag_var"
        [[ -z "${CPPFLAGS:-}" ]] || flag_origin="CPPFLAGS and $flag_var"
        probe=('#ifndef __arm64e__'
               "#error \"$driver_var does not target arm64e\""
               '#endif'
               '#if __has_feature(ptrauth_function_pointer_type_discrimination)'
               '#error "nonstandard ARM64e function-pointer discrimination"'
               '#endif')
        for feature in $features; do
            probe+=("#if !__has_feature($feature)"
                    "#error \"$feature is disabled\""
                    '#endif')
        done
        if ! output="$(printf '%s\n' "${probe[@]}" |
                "${driver_command[@]}" -E -x "$language" \
                ${cpp_flags[@]+"${cpp_flags[@]}"} \
                ${compile_flags[@]+"${compile_flags[@]}"} \
                - -o /dev/null 2>&1)"; then
            printf 'error: %s with %s does not keep the ARM64e ABI:\n%s\n' \
                "$driver_var" "$flag_origin" "$output" >&2
            return 1
        fi
        # The macros above survive a CPU or feature override that the CPU
        # tuning strip cannot see, such as "-Xarch_arm64e -mcpu=generic" or
        # "-Xclang -target-feature -Xclang -pauth" in CPPFLAGS. Those stop
        # signing returns and crash Clang at an authenticated indirect call.
        # Compile real code and keep the signed pointers and authenticated
        # calls that the plain arm64e target emits. Return signing stays
        # local to a function and is the user's choice, as above.
        codegen_dir="$(mktemp -d "${TMPDIR:-/tmp}/whp-arm64e-codegen.XXXXXX")" ||
            return 1
        printf '%s\n' \
            'int whp_codegen_callee(int);' \
            'int (*volatile whp_codegen_pointer)(int);' \
            'int whp_codegen_probe(int value)' \
            '{' \
            '    whp_codegen_pointer = whp_codegen_callee;' \
            '    return whp_codegen_pointer(value) + whp_codegen_callee(value);' \
            '}' > "$codegen_dir/probe.c"
        for codegen_kind in baseline effective; do
            if [[ "$codegen_kind" == baseline ]]; then
                codegen_flags=(-arch arm64e -isysroot "${SDKROOT:-}"
                               "-mmacosx-version-min=${MACOSX_DEPLOYMENT_TARGET:-}")
            else
                codegen_flags=(${cpp_flags[@]+"${cpp_flags[@]}"}
                               ${compile_flags[@]+"${compile_flags[@]}"})
            fi
            if ! output="$("${driver_command[@]}" -O2 \
                    ${codegen_flags[@]+"${codegen_flags[@]}"} -x "$language" \
                    -S "$codegen_dir/probe.c" \
                    -o "$codegen_dir/$codegen_kind.s" 2>&1)"; then
                rm -rf "${codegen_dir:?}"
                if [[ "$codegen_kind" == baseline ]]; then
                    printf 'error: %s cannot compile authenticated ARM64e code:\n%s\n' \
                        "$driver_var" "$output" >&2
                else
                    printf 'error: %s with %s cannot compile authenticated ARM64e code:\n%s\n' \
                        "$driver_var" "$flag_origin" "$output" >&2
                fi
                return 1
            fi
            codegen_seen="$(awk '
                # Pointer signing, not the return-address forms (pacibsp).
                $1 ~ /^pac(i[ab]|d[ab]|iz[ab]|dz[ab]|ga)$/ { signed = 1 }
                $1 ~ /^bl?ra[ab]z?$/ { calls = 1 }
                END {
                    if (signed) print "signed-pointers"
                    if (calls) print "authenticated-calls"
                }' "$codegen_dir/$codegen_kind.s")"
            if [[ "$codegen_kind" == baseline ]]; then
                codegen_expected="$codegen_seen"
            fi
        done
        rm -rf "${codegen_dir:?}"
        for codegen_kind in $codegen_expected; do
            case $'\n'"$codegen_seen"$'\n' in
                *$'\n'"$codegen_kind"$'\n'*) ;;
                *)
                    printf 'error: %s with %s drops ARM64e %s\n' \
                        "$driver_var" "$flag_origin" "$codegen_kind" >&2
                    return 1 ;;
            esac
        done
    done
}

# Audit the actual compiler-driver command and flag sources, not the WHP INI
# documentation lists.  Clang's --ld-path= overrides -fuse-ld=, and C/C++
# commands can each carry different selectors.  Match the established linker
# choice before the wrapper adds QEMU's managed flags.
whp_macos_audit_linker_driver_flags()
{
    local linker_kind variable value token selected_ld
    local -a tokens=()

    selected_ld="${LD:-}"
    case "${NATIVE_LLVM_LDFLAG:-}" in
        '') linker_kind=apple ;;
        -fuse-ld=lld) linker_kind=lld ;;
        *)
            printf 'error: unknown macOS linker selection: %s\n' \
                "$NATIVE_LLVM_LDFLAG" >&2
            return 1
            ;;
    esac
    if [[ "$linker_kind" == lld ]]; then
        if [[ -z "${NATIVE_LLVM_DIR:-}" ||
              "$selected_ld" != "$NATIVE_LLVM_DIR/bin/ld64.lld" ]]; then
            printf 'error: native Mach-O LLD selection disagrees with LD: %s\n' \
                "${selected_ld:-<unset>}" >&2
            return 1
        fi
    fi

    # In the Apple-linker lane, inherited LD does not select QEMU's host
    # linker through Clang. Keep the driver-option audit below; the managed
    # native LLD lane still requires the exact LD-to-installation match above.

    case "${WHP_MACOS_ARCH:-auto}:${QEMU_ASAN:-n}" in
        *:1|*:y)
            if [[ "$linker_kind" == lld ]]; then
                printf 'error: ASan needs Apple ld until its LLD runtime contract passes\n' >&2
                return 1
            fi
            ;;
        arm64e:*)
            if [[ "$linker_kind" == lld &&
                  "${WHP_ARM64E_USE_LLD:-0}" != 1 ]]; then
                printf 'error: ARM64e LLD requires WHP_ARM64E_USE_LLD=1\n' >&2
                return 1
            fi
            ;;
    esac

    for variable in CC CXX OBJC CFLAGS CXXFLAGS OBJCFLAGS CPPFLAGS LDFLAGS; do
        value="${!variable:-}"
        tokens=()
        read -r -a tokens <<< "$value"
        # Bash 3.2 treats an empty array as unset under nounset.
        for token in ${tokens[@]+"${tokens[@]}"}; do
            case "$token" in
                -fuse-ld=lld)
                    if [[ "$linker_kind" != lld ]]; then
                        printf 'error: %s overrides Apple ld with %s\n' \
                            "$variable" "$token" >&2
                        return 1
                    fi
                    ;;
                -fuse-ld=*|-fuse-ld)
                    printf 'error: %s conflicts with selected %s linker: %s\n' \
                        "$variable" "$linker_kind" "$token" >&2
                    return 1
                    ;;
                --ld-path=*)
                    # Even with -fuse-ld=lld, this option takes precedence.
                    if [[ "$linker_kind" != lld ||
                          "${token#--ld-path=}" != "$selected_ld" ]]; then
                        printf 'error: %s overrides selected %s linker: %s\n' \
                            "$variable" "$linker_kind" "$token" >&2
                        return 1
                    fi
                    ;;
                --ld-path)
                    printf 'error: %s uses incomplete linker selector: %s\n' \
                        "$variable" "$token" >&2
                    return 1
                    ;;
                -Wl,-O2)
                    if [[ "$linker_kind" == lld ]]; then
                        printf 'error: %s uses Apple ld -O2 with Mach-O LLD\n' \
                            "$variable" >&2
                        return 1
                    fi
                    ;;
                -Wl,--read-workers=*|-Wl,--threads=*)
                    if [[ "$linker_kind" != lld ]]; then
                        printf 'error: %s uses Mach-O LLD worker option with Apple ld: %s\n' \
                            "$variable" "$token" >&2
                        return 1
                    fi
                    ;;
            esac
        done
    done

    # The installed LLD must consume authenticated relocations and emit
    # versioned arm64e chained fixups, not merely link main().
    if [[ "$linker_kind" == lld && "${WHP_MACOS_ARCH:-auto}" == arm64e ]]; then
        local probe_script
        probe_script="$(CDPATH= cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)" || return 1
        probe_script="$probe_script/whp-build/arm64e-lld-probe.bash"
        if ! "$BASH" "$probe_script" "$CC" "$SDKROOT" \
                "$MACOSX_DEPLOYMENT_TARGET" "$LD" \
                "$NATIVE_LLVM_DIR/bin/llvm-objdump"; then
            printf 'error: selected ARM64e LLD failed authenticated fixup validation\n' >&2
            return 1
        fi
    fi
}

# Validate the final driver command, with the same flag inputs as configure.
# The compiler's -### output names the linker executable on its own line.
whp_macos_verify_managed_lld_handoff()
{
    [[ "${NATIVE_LLVM_LDFLAG:-}" == -fuse-ld=lld ]] || return 0
    local driver_var flag_var language pipeline line found
    local -a driver_command=() compile_flags=() cpp_flags=() link_flags=()
    if [[ ! -x "${LD:-}" || "$LD" != "${NATIVE_LLVM_DIR:-}/bin/ld64.lld" ]]; then
        printf 'error: managed Mach-O LLD handoff is missing or inconsistent: %s\n' "${LD:-<unset>}" >&2
        return 1
    fi
    read -r -a cpp_flags <<< "${CPPFLAGS:-}"
    read -r -a link_flags <<< "${LDFLAGS:-}"
    case " ${link_flags[*]} " in
        *" --ld-path=$LD "*) ;;
        *)
            printf 'error: managed LLD absolute driver selector missing from LDFLAGS: %s\n' "$LD" >&2
            return 1 ;;
    esac
    for driver_var in CC CXX OBJC; do
        case "$driver_var" in
            CC) language=c; flag_var=CFLAGS ;;
            CXX) language=c++; flag_var=CXXFLAGS ;;
            OBJC) language=objective-c; flag_var=OBJCFLAGS ;;
        esac
        driver_command=()
        compile_flags=()
        read -r -a driver_command <<< "${!driver_var:-}"
        read -r -a compile_flags <<< "${!flag_var:-}"
        [[ -n "${driver_command[0]:-}" ]] || return 1
        pipeline="$("${driver_command[@]}" -### -x "$language" \
            ${cpp_flags[@]+"${cpp_flags[@]}"} ${compile_flags[@]+"${compile_flags[@]}"} \
            /dev/null ${link_flags[@]+"${link_flags[@]}"} -o /dev/null 2>&1)" || {
            printf 'error: %s linker driver query failed:\n%s\n' "$driver_var" "$pipeline" >&2
            return 1
        }
        found=0
        while IFS= read -r line; do
            # Match the executable, not a mention of LD inside other flags.
            case "$line" in
                " \"$LD\" "*|"\"$LD\" "*) found=1 ;;
            esac
        done <<< "$pipeline"
        if [[ "$found" != 1 ]]; then
            printf 'error: %s did not resolve managed LLD %s:\n%s\n' \
                "$driver_var" "$LD" "$pipeline" >&2
            return 1
        fi
    done
    printf 'WHP managed LLD handoff: %s (C, C++, Objective-C)\n' "$LD" >&2
}

# An explicit arm64e UBSan build must not silently load a plain arm64
# compiler-rt dylib. The selected Clang owns its resource directory; do not
# borrow Apple's runtime when running the WHP LLVM driver. This is only an ABI
# admission test; Meson still checks the instrumented link against the SDK.
whp_macos_verify_ubsan_abi()
{
    local compiler="$1"
    local lipo="$2"
    local arch="$3"
    local resource runtime slices

    resource="$("$compiler" -print-resource-dir 2>/dev/null)" || {
        printf 'error: UBSan Clang resource directory is unavailable: %s\n' "$compiler" >&2
        return 1
    }
    runtime="$resource/lib/darwin/libclang_rt.ubsan_osx_dynamic.dylib"
    if [[ ! -f "$runtime" ]]; then
        printf 'error: matching compiler-rt UBSan dylib is missing: %s\n' "$runtime" >&2
        return 1
    fi
    slices="$("$lipo" -archs "$runtime" 2>/dev/null)" || {
        printf 'error: cannot inspect UBSan runtime architecture: %s\n' "$runtime" >&2
        return 1
    }
    if ! printf '%s\n' "$slices" | tr '[:space:]' '\n' | grep -Fxq "$arch"; then
        printf 'error: UBSan runtime lacks %s ABI (available: %s): %s\n' \
            "$arch" "$slices" "$runtime" >&2
        return 1
    fi
}

# Managed libraries are bootstrapped by build.sh before this builder selects
# the QEMU ABI. An arm64 dylib links into arm64e QEMU, yet dyld will not load
# it into an arm64e (keys-on) process. Compare each bootstrap's recorded ABI
# with the selection: an auto-promoted arm64e falls back to arm64, an explicit
# request fails. Prints the architecture to use.
whp_macos_reconcile_managed_library_arch()
{
    local selected="$1" requested="$2"
    local entry library prefix marker field recorded

    [[ "$selected" == arm64e ]] || { printf '%s\n' "$selected"; return 0; }
    for entry in \
        "SDL3:${WHP_SDL_PREFIX:-}:.whp-sdl-bootstrap:SDL_MACOS_ARCH" \
        "JACK:${WHP_JACK_PREFIX:-}:.whp-jack-bootstrap:WHP_MACOS_ARCH" \
        "zlib:${WHP_ZLIB_PREFIX:-}:.whp-zlib-bootstrap:WHP_MACOS_ARCH" \
        "libisofs:${WHP_LIBISOFS_PREFIX:-}:.whp-libisofs-bootstrap:WHP_MACOS_ARCH"; do
        IFS=: read -r library prefix marker field <<< "$entry"
        [[ -n "$prefix" && -f "$prefix/$marker" ]] || continue
        recorded="$(sed -n "s/^$field=//p" "$prefix/$marker" | sed -n '1p')"
        [[ "$recorded" == arm64e ]] && continue
        if [[ "$requested" == auto ]]; then
            printf 'macOS ABI: keeping arm64; managed %s was built for %s, not arm64e\n' \
                "$library" "${recorded:-unknown}" >&2
            printf '%s\n' arm64
            return 0
        fi
        printf '%s\n' \
            "error: managed $library was built for ${recorded:-an unrecorded ABI}, not arm64e." \
            "dyld does not load arm64 dylibs into an arm64e process." \
            "prefix: $prefix" >&2
        return 1
    done
    printf '%s\n' arm64e
}

whp_select_macos_arch()
{
    local compiler="$1"
    local sdkroot="$2"
    local deployment_target="$3"
    local process_arch="$4"
    local requested="${WHP_MACOS_ARCH:-auto}"
    local cxx_compiler="${5:-${CXX:-$compiler}}"
    local native_arch

    case "$requested" in
        auto|arm64|arm64e|x86_64) ;;
        *)
            printf 'error: WHP_MACOS_ARCH must be auto, arm64, arm64e, or x86_64: %s\n' \
                "$requested" >&2
            return 1
            ;;
    esac

    case "$process_arch" in
        arm64|aarch64) native_arch=arm64 ;;
        x86_64|amd64) native_arch=x86_64 ;;
        *)
            printf 'error: unsupported macOS process architecture: %s\n' \
                "$process_arch" >&2
            return 1
            ;;
    esac

    if [[ "$requested" == auto ]]; then
        # Match the normal native LLVM bootstrap: host arm64 is the default
        # ABI even when arm64e happens to be usable. Opt in to automatic
        # arm64e promotion; do not silently retarget a whole QEMU build
        # merely because a FAT input or the CPU supports another slice.
        case "${WHP_MACOS_AUTO_ARM64E:-0}" in
            0) printf '%s\n' "$native_arch"; return 0 ;;
            1) ;;
            *)
                printf 'error: WHP_MACOS_AUTO_ARM64E must be 0 or 1\n' >&2
                return 1
                ;;
        esac
        # Keep the default on arm64 unless the current macOS runtime can
        # actually execute PAC-authenticated calls compiled by both drivers.
        # ASan, UBSan and unapproved Mach-O LLD configurations do not
        # auto-promote: native LLVM defaults to an arm64-only compiler-rt
        # resource tree unless arm64e is explicitly selected for bootstrap.
        if [[ "$native_arch" == arm64 &&
              "${QEMU_ASAN:-n}" != 1 && "${QEMU_ASAN:-n}" != y &&
              "${QEMU_UBSAN:-n}" != 1 && "${QEMU_UBSAN:-n}" != y ]] &&
           whp_macos_arm64e_auto_linker_ready \
               "$compiler" "$sdkroot" "$deployment_target" &&
           whp_macos_arch_probe_arm64e \
               "$compiler" "$sdkroot" "$deployment_target" c yes &&
           whp_macos_arch_probe_arm64e \
               "$cxx_compiler" "$sdkroot" "$deployment_target" c++ yes; then
            printf '%s\n' arm64e
        else
            printf '%s\n' "$native_arch"
        fi
        return 0
    fi

    case "$native_arch:$requested" in
        arm64:arm64|arm64:arm64e|x86_64:x86_64) ;;
        *)
            printf '%s\n' \
                'error: requested macOS architecture is not native to this process.' \
                "process:   $native_arch" \
                "requested: $requested" >&2
            return 1
            ;;
    esac

    if [[ "$requested" == arm64e ]]; then
        if ! whp_macos_arch_probe_arm64e \
                "$compiler" "$sdkroot" "$deployment_target" c no; then
            printf '%s\n' \
                'error: requested arm64e, but the selected C compiler cannot link it.' \
                "compiler: $compiler" \
                "SDK:      $sdkroot" \
                "target:   $deployment_target" >&2
            return 1
        fi
        if ! whp_macos_arch_probe_arm64e \
                "$cxx_compiler" "$sdkroot" "$deployment_target" c++ no; then
            printf '%s\n' \
                'error: requested arm64e, but the selected C++ compiler cannot link it.' \
                "compiler: $cxx_compiler" \
                "SDK:      $sdkroot" \
                "target:   $deployment_target" >&2
            return 1
        fi
    fi

    printf '%s\n' "$requested"
}

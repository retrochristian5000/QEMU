# QEMU host CPU code-generation tuning adapter.
# SPDX-License-Identifier: GPL-2.0-or-later

# Keep separate operands together when removing unrelated driver options.
whp_host_flag_has_operand()
{
    case "$1" in
        -D|-U|-I|-F|-B|-L|-l|-include|-imacros|-isystem|-iquote|-idirafter|\
        -iframework|-iprefix|-iwithprefix|-iwithprefixbefore|-isysroot|--sysroot|\
        -arch|-target|--target|-mllvm|-Xclang|-Xpreprocessor|-Xassembler|\
        -Xlinker|-Xarch_*) return 0 ;;
    esac
    return 1
}

whp_strip_host_cpu_tuning_from()
{
    local variable="$1"
    local value="${!variable:-}"
    local token
    local skip_value=0
    local tokens=()
    local kept=()
    local keep_value=0

    [[ -n "$value" ]] || return 0

    read -r -a tokens <<< "${value//$'\n'/ }"
    for token in ${tokens[@]+"${tokens[@]}"}; do
        if (( keep_value )); then
            kept+=("$token")
            keep_value=0
            continue
        fi
        if (( skip_value )); then
            skip_value=0
            continue
        fi
        case "$token" in
            -march|-mcpu|-mtune)
                skip_value=1
                ;;
            -march=*|-mcpu=*|-mtune=*)
                ;;
            *)
                kept+=("$token")
                if whp_host_flag_has_operand "$token"; then
                    keep_value=1
                fi
                ;;
        esac
    done

    printf -v "$variable" '%s' "${kept[*]-}"
    export "$variable"
}

whp_strip_inherited_host_cpu_tuning()
{
    local variable

    for variable in CFLAGS CXXFLAGS OBJCFLAGS CPPFLAGS; do
        whp_strip_host_cpu_tuning_from "$variable"
    done
}

whp_strip_host_performance_overrides_from()
{
    local variable="$1"
    local value="${!variable:-}"
    local token
    local tokens=()
    local kept=()
    local keep_value=0

    [[ -n "$value" ]] || return 0

    read -r -a tokens <<< "${value//$'\n'/ }"
    for token in ${tokens[@]+"${tokens[@]}"}; do
        if (( keep_value )); then
            kept+=("$token")
            keep_value=0
            continue
        fi
        case "$token" in
            -O|-O0|-O1|-O2|-O3|-Og|-Os|-Oz|-Ofast|\
            -fno-inline|-fno-inline-functions|-fno-inline-small-functions|\
            -fno-omit-frame-pointer|-fomit-frame-pointer|\
            -fno-optimize-sibling-calls|-foptimize-sibling-calls|\
            -fno-vectorize|-fno-slp-vectorize|\
            -pg|--coverage|-fprofile-arcs|-ftest-coverage|\
            -finstrument-functions|-fcoverage-mapping|\
            -fsanitize=*|-fno-sanitize=*|\
            -fsanitize-coverage=*|-fno-sanitize-coverage=*|\
            -fsanitize-recover=*|-fno-sanitize-recover=*|\
            -fsanitize-address-use-after-scope|-fno-sanitize-address-use-after-scope|\
            -fprofile-generate|\
            -fprofile-generate=*|-fprofile-instr-generate|\
            -fprofile-instr-generate=*|\
            -fprofile-use|-fprofile-use=*|-fprofile-instr-use|-fprofile-instr-use=*|\
            -fno-profile-generate|-fno-profile-use|\
            -fno-profile-instr-generate|-fno-profile-instr-use)
                ;;
            *)
                kept+=("$token")
                if whp_host_flag_has_operand "$token"; then
                    keep_value=1
                fi
                ;;
        esac
    done

    printf -v "$variable" '%s' "${kept[*]-}"
    export "$variable"
}

whp_strip_inherited_host_performance_overrides()
{
    local variable

    for variable in CFLAGS CXXFLAGS OBJCFLAGS CPPFLAGS; do
        whp_strip_host_performance_overrides_from "$variable"
    done
}

whp_prepare_host_cpu_tuning()
{
    local tool="$SOURCE_DIR/scripts/whp-build/host-cpu-tuning.py"
    local requested="${QEMU_HOST_CPU_TUNING:-native}"
    local args=()
    local token
    local tokens=()
    local tune_cpu=""

    : "${PYTHON:=python3}"
    QEMU_HOST_CPU_TUNING="$requested"
    args=(
        --value "$requested"
        --host-arch "${HOST_ARCH:-unknown}"
        --cc "${CC:-cc}"
        --cxx "${CXX:-c++}"
    )
    if [[ -n "${OBJC:-}" ]]; then
        args+=(--objc "$OBJC")
    fi
    # The selected Mach-O ABI and SDK are already resolved by macos-builder.
    # Probe CPU tuning with the SAME target flags for Clang, Clang++ and ObjC;
    # default-architecture acceptance cannot authorize an arm64e build.
    if [[ "${HOST_OS:-}" == Darwin ]]; then
        [[ -n "${WHP_MACOS_ARCH:-}" && -n "${SDKROOT:-}" &&
           -n "${MACOSX_DEPLOYMENT_TARGET:-}" ]] || {
            printf 'error: Darwin CPU tuning needs selected arch, SDK, and deployment target\n' >&2
            return 1
        }
        args+=(
            --target-flag=-arch
            "--target-flag=$WHP_MACOS_ARCH"
            --target-flag=-isysroot
            "--target-flag=$SDKROOT"
            "--target-flag=-mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET"
        )
    fi

    QEMU_HOST_CPU_FLAGS_RESOLVED="$("$PYTHON" "$tool" "${args[@]}")" || return 1
    QEMU_HOST_NATIVE_CPU=""
    if [[ "$requested" == native && -n "$QEMU_HOST_CPU_FLAGS_RESOLVED" ]]; then
        read -r -a tokens <<< "$QEMU_HOST_CPU_FLAGS_RESOLVED"
        for token in ${tokens[@]+"${tokens[@]}"}; do
            case "$token" in
                -mtune=*)
                    tune_cpu="${token#-mtune=}"
                    if [[ "$tune_cpu" != native ]]; then
                        QEMU_HOST_NATIVE_CPU="$tune_cpu"
                    fi
                    ;;
            esac
        done
    fi
    WHP_HOST_CPU_TUNING_APPLIED=0
    export QEMU_HOST_CPU_TUNING QEMU_HOST_CPU_FLAGS_RESOLVED \
        QEMU_HOST_NATIVE_CPU WHP_HOST_CPU_TUNING_APPLIED

    case "$requested" in
        portable)
            printf 'QEMU host CPU tuning: portable\n'
            ;;
        native)
            if [[ -n "$QEMU_HOST_CPU_FLAGS_RESOLVED" ]]; then
                if [[ -n "$QEMU_HOST_NATIVE_CPU" ]]; then
                    printf 'QEMU host CPU tuning: native (%s) -> %s\n' \
                        "$QEMU_HOST_NATIVE_CPU" "$QEMU_HOST_CPU_FLAGS_RESOLVED"
                else
                    printf 'QEMU host CPU tuning: native -> %s\n' \
                        "$QEMU_HOST_CPU_FLAGS_RESOLVED"
                fi
            else
                printf '%s\n' \
                    'warning: native QEMU host CPU tuning is unsupported by the active compiler;' \
                    'continuing with the compiler default CPU baseline.' >&2
            fi
            ;;
        *)
            printf 'QEMU host CPU tuning: custom -> %s\n' \
                "$QEMU_HOST_CPU_FLAGS_RESOLVED"
            ;;
    esac
}

whp_apply_host_cpu_tuning()
{
    if [[ "${WHP_HOST_CPU_TUNING_APPLIED:-0}" == 1 ]]; then
        return 0
    fi
    if [[ -n "${QEMU_HOST_CPU_FLAGS_RESOLVED:-}" ]]; then
        whp_append_flag CFLAGS "$QEMU_HOST_CPU_FLAGS_RESOLVED"
        whp_append_flag CXXFLAGS "$QEMU_HOST_CPU_FLAGS_RESOLVED"
        if [[ -n "${OBJC:-}" ]]; then
            whp_append_flag OBJCFLAGS "$QEMU_HOST_CPU_FLAGS_RESOLVED"
        fi
    fi
    WHP_HOST_CPU_TUNING_APPLIED=1
    export WHP_HOST_CPU_TUNING_APPLIED
}

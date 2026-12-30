# WHP compilation and optional installation stage.
# SPDX-License-Identifier: GPL-2.0-or-later

whp_build_targets()
{
local build_target_list=()
local build_runner=()
local verify_arm64e=0
local install_requested="${INSTALL_AFTER_BUILD:-0}"
# Scope routine progress throttling to this build stage; explicit 0 restores every edge.
local -x NINJA_STATUS_INTERVAL_MS="${NINJA_STATUS_INTERVAL_MS:-500}"
local target
local index
# A firmware custom target occupies one outer executor slot. Only a sole
# OpenBIOS target owns the full live budget; never inherit an old override.
local -x WHP_OPENBIOS_EDGE_JOBS=1
local run_qemu_tests=0
local test_plan=
local test_source_dir="${SOURCE_DIR:-$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)}"
local test_selector="$test_source_dir/scripts/whp-build/select-tests.py"
local test_target
local test_targets=()
if (( $# > 0 )); then
    build_target_list=("$@")
else
    read -r -a build_target_list <<< "$BUILD_TARGETS"
fi

# Keep installation out of the initial Ninja invocation. An arm64e install
# builds all candidates first so the ABI check sees what will be copied.
if [[ "${HOST_OS:-}:${WHP_MACOS_ARCH:-}" == Darwin:arm64e ]]; then
    verify_arm64e=1
    local compile_targets=()
    for target in "${build_target_list[@]}"; do
        if [[ "$target" == install ]]; then
            install_requested=1
        else
            compile_targets+=("$target")
        fi
    done
    if [[ "$install_requested" == 1 && " ${compile_targets[*]-} " != *" all "* ]]; then
        compile_targets+=(all)
    fi
    build_target_list=("${compile_targets[@]}")
fi

# Only the x86_64 emulator is linked in shared-family mode. A requested
# legacy command name is a post-build symlink, not a separate Ninja target.
if [[ "${QEMU_X86_FAMILY_LINK:-0}" == 1 ]]; then
    for index in "${!build_target_list[@]}"; do
        if [[ "${build_target_list[$index]}" == qemu-system-i386 ]]; then
            build_target_list[$index]=qemu-system-x86_64
        fi
    done
fi

# Meson keeps QEMU DSOs as separate build targets. A named emulator build does
# not automatically traverse build-by-default module targets, so carry the
# module alias when WHP dynamic modules are active. An all build already covers
# them. Check the generated graph first because very narrow configurations can
# legitimately produce no modules and therefore no alias target.
build_dynamic_modules=0
case "${QEMU_HOST_MODULES:-auto}" in
    1) build_dynamic_modules=1 ;;
    auto)
        [[ "${HOST_OS:-}" == Darwin ]] && build_dynamic_modules=1
        ;;
esac
if [[ "$build_dynamic_modules" == 1 &&
      -f "$BUILD_DIR/build.ninja" &&
      " ${build_target_list[*]} " != *" all "* ]] &&
   grep -Eq '^build modules(:|[[:space:]])' "$BUILD_DIR/build.ninja"; then
    build_target_list+=(modules)
fi
unset build_dynamic_modules

# Firmware targets are build_by_default for their matching system targets, so
# an `all` build already requests them. Named qemu-system-* builds bypass that
# default graph and must carry their firmware companion explicitly.
if [[ "${BUILD_OPENBIOS:-0}" == 1 ]]; then
    for target in "${build_target_list[@]}"; do
        if [[ "$target" == qemu-system-ppc ]]; then
            build_target_list+=(whp-openbios-ppc)
            break
        fi
    done
fi
if [[ "${BUILD_SEABIOS:-0}" == 1 ]]; then
    for target in "${build_target_list[@]}"; do
        if [[ "$target" == qemu-system-i386 || "$target" == qemu-system-x86_64 ]]; then
            # Keep system and video firmware from the same source revision.
            build_target_list+=(whp-seabios-x86 whp-seabios-vga)
            break
        fi
    done
fi
if [[ "${BUILD_SEABIOS_GRUB:-0}" == 1 ]]; then
    build_target_list+=(whp-seabios-grub)
fi
if [[ "${BUILD_SEABIOS_HYBRID_ISO:-0}" == 1 ]]; then
    build_target_list+=(whp-seabios-hybrid-iso)
fi

if [[ -n "${NINJA_CMD:-}" ]]; then
    build_runner=("$NINJA_CMD" -C "$BUILD_DIR" -j "$JOBS")
elif [[ -n "${MAKE_CMD:-}" ]]; then
    build_runner=("$MAKE_CMD" -C "$BUILD_DIR" -j"$JOBS")
else
    printf '%s\n' \
        'error: neither Ninja nor GNU Make is available to run the configured QEMU build.' \
        'Install Ninja or GNU Make, or set NINJA_CMD/MAKE_CMD explicitly.' >&2
    return 1
fi

if (( ${#build_target_list[@]} == 1 )) &&
   [[ "${build_target_list[0]}" == whp-openbios-ppc ]]; then
    WHP_OPENBIOS_EDGE_JOBS="$JOBS"
fi

"${build_runner[@]}" "${build_target_list[@]}" || return 1
if [[ "$verify_arm64e" == 1 ]]; then
    "${PYTHON:-python3}" "$test_source_dir/scripts/whp-build/verify-arm64e-artifacts.py" \
        --build-dir "$BUILD_DIR" -- "${build_target_list[@]}" || return 1
fi
# A subsequent install may traverse the whole graph.
WHP_OPENBIOS_EDGE_JOBS=1

# Publish the explicitly requested i386 alias only after its backend built
# successfully. The alias utility validates and atomically replaces a stale
# standalone i386 artifact, instead of rejecting a legitimate rebuild.
local x86_alias_requested=0
if [[ "${QEMU_X86_FAMILY_LINK:-0}" == 1 ]]; then
    case ",${QEMU_TARGET_LIST:-}," in
        *,x86_64-softmmu,*)
            for target in "${build_target_list[@]}"; do
                if [[ "$target" == all || "$target" == qemu-system-x86_64 ]]; then
                    x86_alias_requested=1
                    break
                fi
            done
            if [[ "$x86_alias_requested" == 1 ]]; then
                "${PYTHON:-python3}" "$test_source_dir/scripts/whp-build/x86-family-alias.py" \
                    --directory "$BUILD_DIR" || return 1
            fi ;;
    esac
fi

# RUN_TESTS controls QEMU regression testing after core QEMU builds.  The
# default changed-only scope asks the selector which documented Make suites are
# affected since the last successful state.  QEMU_TEST_SCOPE=full preserves a
# deliberate escape hatch to the complete `make check` umbrella.
if [[ "${BUILD_QEMU_TESTS:-1}" == 1 && "${RUN_TESTS:-1}" == 1 ]]; then
    for target in "${build_target_list[@]}"; do
        case "$target" in
            all|qemu-img|qemu-system-*)
                run_qemu_tests=1
                break
                ;;
        esac
    done
fi
if [[ "$run_qemu_tests" == 1 ]]; then
    case "${QEMU_TEST_SCOPE:-changed}" in
        full)
            test_targets=(check)
            ;;
        changed)
            test_plan="$(
                "${PYTHON:-python3}" "$test_selector" plan \
                    --source "$test_source_dir" \
                    --build "$BUILD_DIR" \
                    --targets "${QEMU_TARGET_LIST:-}"
            )" || return 1
            while IFS= read -r test_target; do
                [[ -n "$test_target" ]] && test_targets+=("$test_target")
            done <<< "$test_plan"
            ;;
        *)
            printf 'error: QEMU_TEST_SCOPE must be changed or full: %s\n' \
                "${QEMU_TEST_SCOPE:-}" >&2
            return 1
            ;;
    esac

    if (( ${#test_targets[@]} > 0 )); then
        if [[ -z "${MAKE_CMD:-}" ]]; then
            printf '%s\n' \
                'error: RUN_TESTS=1 requires GNU Make for the QEMU test suites.' \
                'Install GNU Make, set MAKE_CMD, or disable tests in menuconfig.' >&2
            return 1
        fi
        local test_jobs="${TEST_JOBS:-$JOBS}"
        if [[ -z "${TEST_JOBS:-}" && "${HOST_OS:-}" == Darwin && "$JOBS" -gt 2 ]]; then
            test_jobs=2
        fi
        if [[ ! "$test_jobs" =~ ^[1-9][0-9]*$ ]]; then
            printf 'error: TEST_JOBS must be a positive integer: %s\n' "$test_jobs" >&2
            return 1
        fi
        printf 'WHP QEMU tests (%s workers): %s\n' "$test_jobs" "${test_targets[*]}"
        "$MAKE_CMD" -C "$BUILD_DIR" -j"$JOBS" "TEST_JOBS=$test_jobs" "${test_targets[@]}" || return 1
    else
        printf '%s\n' 'WHP QEMU tests: no affected suites; skipping unchanged tests.'
    fi

    # State is advisory optimization metadata.  A source archive without Git
    # can still build and run the conservative full suite; it simply cannot
    # remember a changed-only baseline for the next invocation.
    if ! "${PYTHON:-python3}" "$test_selector" record \
        --source "$test_source_dir" \
        --build "$BUILD_DIR" \
        --targets "${QEMU_TARGET_LIST:-}"; then
        printf '%s\n' \
            'warning: QEMU tests passed but selective test state could not be recorded.' >&2
    fi
fi

# Installation is deliberately separate from compilation and is opt-in. This
# avoids making an otherwise successful unprivileged build fail on a prefix.
if [[ "$install_requested" == 1 ]]; then
    if [[ "${INSTALL_RUNTIME_BASH:-0}" == 1 ]]; then
        "${PYTHON:-python3}" "$test_source_dir/scripts/whp-build/install-runtime-bash.py" \
            --build-dir "$BUILD_DIR" --prefix "$PREFIX" --check || return 1
    fi
    # Preserve the configured job budget for any install prerequisites.
    "${build_runner[@]}" install || return 1
    if [[ "${QEMU_X86_FAMILY_LINK:-0}" == 1 ]]; then
        case ",${QEMU_TARGET_LIST:-}," in
            *,x86_64-softmmu,*)
                "${PYTHON:-python3}" "$test_source_dir/scripts/whp-build/x86-family-alias.py" \
                    --directory "$PREFIX/bin" || return 1 ;;
        esac
    fi
    if [[ "${INSTALL_RUNTIME_BASH:-0}" == 1 ]]; then
        "${PYTHON:-python3}" "$test_source_dir/scripts/whp-build/install-runtime-bash.py" \
            --build-dir "$BUILD_DIR" --prefix "$PREFIX" --install || return 1
    fi
fi
}

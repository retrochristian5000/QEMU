# SPDX-License-Identifier: GPL-2.0-or-later
# Select compiler-rt sanitizer runtimes independently of mandatory builtins.
# The managed runtime distribution is currently macOS-only.
whp_native_llvm_sanitizer_policy()
{
    local setting="${NATIVE_LLVM_BUILD_SANITIZERS:-1}"
    case "$setting" in
        1|y) llvm_build_sanitizers=ON ;;
        0|n) llvm_build_sanitizers=OFF ;;
        *)
            printf '%s\n' 'error: NATIVE_LLVM_BUILD_SANITIZERS must be 0 or 1' >&2
            return 1 ;;
    esac
    [[ "$host_os" == macos ]] || return 0
    if [[ "$llvm_build_sanitizers" == OFF ]]; then
        case "${QEMU_ASAN:-0}:${QEMU_UBSAN:-0}:${QEMU_TSAN:-0}" in
            1:*|y:*|*:1:*|*:y:*|*:1|*:y)
                printf '%s\n' 'error: NATIVE_LLVM_BUILD_SANITIZERS=0 conflicts with requested QEMU sanitizer instrumentation' >&2
                return 1 ;;
        esac
        if [[ "$NATIVE_LLVM_VALIDATE_ASAN" == 1 ||
              "$llvm_tsan_objc" == ON || "$llvm_tsan_objcxx" == ON ||
              "$llvm_tsan_libffi" == ON ]]; then
            printf '%s\n' 'error: NATIVE_LLVM_BUILD_SANITIZERS=0 conflicts with requested native LLVM sanitizer validation or TSan extension' >&2
            return 1
        fi
    fi
}

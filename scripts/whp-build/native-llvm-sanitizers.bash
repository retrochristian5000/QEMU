# SPDX-License-Identifier: GPL-2.0-or-later
# Select compiler-rt sanitizer runtimes independently of mandatory builtins.
# The managed runtime distribution is currently macOS-only.
whp_native_llvm_sanitizer_policy()
{
    local setting="${NATIVE_LLVM_BUILD_SANITIZERS:-auto}"
    local requested=0
    case "${QEMU_ASAN:-0}:${QEMU_UBSAN:-0}:${QEMU_TSAN:-0}" in
        1:*|y:*|*:1:*|*:y:*|*:1|*:y) requested=1 ;;
    esac
    if [[ "$NATIVE_LLVM_VALIDATE_ASAN" == 1 ||
          "$llvm_tsan_objc" == ON || "$llvm_tsan_objcxx" == ON ||
          "$llvm_tsan_libffi" == ON ||
          "${llvm_user_sanitizer_flags:-0}" == 1 ]]; then
        requested=1
    fi
    case "$setting" in
        auto)
            llvm_build_sanitizers=OFF
            if [[ "$requested" == 1 ]]; then
                llvm_build_sanitizers=ON
            fi ;;
        1|y) llvm_build_sanitizers=ON ;;
        0|n) llvm_build_sanitizers=OFF ;;
        *)
            printf '%s\n' 'error: NATIVE_LLVM_BUILD_SANITIZERS must be auto, 0 or 1' >&2
            return 1 ;;
    esac
    [[ "$host_os" == macos ]] || return 0
    if [[ "$llvm_build_sanitizers" == OFF && "$requested" == 1 ]]; then
        printf '%s\n' 'error: NATIVE_LLVM_BUILD_SANITIZERS=0 conflicts with requested sanitizer instrumentation, validation or TSan extension' >&2
        return 1
    fi
}

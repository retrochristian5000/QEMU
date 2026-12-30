# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced by bootstrap-python.sh. Decide from the compiler's predefined
# macros whether it targets the requested Darwin ARM ABI. __arm64e__ alone
# is not the pointer-authentication ABI: Clang 18 defines it for an arm64e
# target without signing any pointer, and such binaries fail at run time.
whp_python_check_darwin_abi()
{
    whp_abi_arch=$1
    whp_abi_macros=$2
    case "$whp_abi_macros" in
        *'#define __arm64e__ 1'*)
            [ "$whp_abi_arch" = arm64e ] || {
                printf '%s\n' 'compiler selected arm64e instead of arm64'
                return 1
            }
            case "$whp_abi_macros" in
                *'#define __PTRAUTH__ 1'*) ;;
                *) printf '%s\n' 'compiler targets arm64e without pointer authentication'
                   return 1 ;;
            esac ;;
        *'#define __aarch64__ 1'*)
            [ "$whp_abi_arch" = arm64 ] || {
                printf '%s\n' 'compiler did not select arm64e'
                return 1
            } ;;
        *) printf 'compiler did not select %s\n' "$whp_abi_arch"
           return 1 ;;
    esac
}

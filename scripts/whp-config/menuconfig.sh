#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SCHEMA="$SCRIPT_DIR/menu-options.def"
CONFIG=${1:-.whpconfig}
if [ "$#" -gt 0 ]; then
    shift
fi

[ -f "$SCHEMA" ] || {
    printf 'error: WHP shell menu schema is missing: %s\n' "$SCHEMA" >&2
    exit 2
}

# Restrictive umask alone cannot protect predictable paths in a shared TMPDIR.
# Use a private scratch directory and unique destination-local save files.
umask 077
WORK_DIR=$(mktemp -d "${TMPDIR:-/tmp}/whp-menuconfig.XXXXXXXX") || {
    printf '%s\n' 'error: cannot create a private menuconfig scratch directory' >&2
    exit 2
}
WORK="$WORK_DIR/config"
WORK_NEW="$WORK_DIR/config.new"
SAVE_TMP=
menu_filter=
trap 'if [ -n "$SAVE_TMP" ]; then rm -f -- "$SAVE_TMP"; fi; rm -rf -- "$WORK_DIR"' 0
trap 'exit 1' 1 2 3 15

if [ -f "$CONFIG" ]; then
    cp "$CONFIG" "$WORK"
else
    {
        printf '%s\n' '# WHP QEMU portable user configuration'
        printf '%s\n' '# Minimal shell fallback file; omitted settings use repository defaults.'
        printf '%s\n' 'WHP_CONFIG_VERSION=3'
    } > "$WORK"
fi

get_value()
{
    key=$1
    awk -v wanted="$key" '
        index($0, wanted "=") == 1 {
            value = substr($0, length(wanted) + 2)
            found = 1
        }
        END {
            if (found) print value
        }
    ' "$WORK"
}

get_schema_line()
{
    wanted=$1
    awk -F '|' -v wanted="$wanted" '
        $0 !~ /^#/ && NF >= 5 {
            count++
            if (count == wanted) {
                print
                exit
            }
        }
    ' "$SCHEMA"
}

set_value()
{
    key=$1
    value=$2
    awk -v wanted="$key" '
        index($0, wanted "=") == 1 { next }
        { print }
    ' "$WORK" > "$WORK_NEW"
    printf '%s=%s\n' "$key" "$value" >> "$WORK_NEW"
    mv "$WORK_NEW" "$WORK"
}

# The POSIX fallback shares the Python model's one-time retirement mapping.
# Migrate only the scratch copy. An unsaved quit leaves .whpconfig untouched.
migrate_retired_cache()
{
    awk '/^BOOTSTRAP_SCCACHE=/{found=1} END {exit !found}' "$WORK" ||
        return 0
    old=$(get_value BOOTSTRAP_SCCACHE)
    current=$(get_value COMPILER_CACHE)
    case "$old" in
        y)
            case "$current" in
                ''|auto|sccache|managed-sccache)
                    set_value COMPILER_CACHE managed-sccache ;;
                *)
                    printf 'error: BOOTSTRAP_SCCACHE=y conflicts with COMPILER_CACHE=%s\n' \
                        "$current" >&2
                    return 1 ;;
            esac ;;
        n) ;;
        *)
            printf 'error: legacy BOOTSTRAP_SCCACHE must be y or n: %s\n' \
                "$old" >&2
            return 1 ;;
    esac
    awk '/^BOOTSTRAP_SCCACHE=/{next} {print}' "$WORK" > "$WORK_NEW"
    mv "$WORK_NEW" "$WORK"
}

migrate_retired_cache || exit 2

# Match the Python menu's in-memory migration of legacy PGO stages.
case "$(get_value QEMU_HOST_PGO)" in
    generate|use) set_value QEMU_HOST_PGO on ;;
esac

render_menu()
{
    # Keep option numbers stable across filtered and unfiltered views.
    # The schema is data; only AWK interprets its fields.
    # -v expands backslash escapes, so read user-entered filter data intact.
    WHP_MENU_FILTER="$menu_filter" awk '
        BEGIN {
            filter = ENVIRON["WHP_MENU_FILTER"]
            search = tolower(filter)
        }
        FNR == NR {
            if ($0 ~ /^[A-Z][A-Z0-9_]*=/) {
                pos = index($0, "=")
                key = substr($0, 1, pos - 1)
                values[key] = substr($0, pos + 1)
            }
            next
        }
        $0 !~ /^#/ && NF {
            count = split($0, field, "|")
            if (count < 5) next
            key = field[1]
            section = field[2]
            label = field[3]
            default_value = field[5]
            group = field[7]
            item++
            # A checked all-target selector replaces the individual rows;
            # their saved values are never changed.
            if (values["BUILD_QEMU_SYSTEM_ALL"] == "y" &&
                key ~ /^BUILD_QEMU_SYSTEM_(I386|PPC|SPARC|MIPS|MIPSEL|MIPS64|MIPS64EL)$/) {
                next
            }
            if (values["BOOTSTRAP_NATIVE_LLVM"] != "y" &&
                key ~ /^NATIVE_LLVM_/) {
                next
            }
            # Subordinate settings are retained in WORK, but only offered
            # when their parent policy can use them.
            if (key == "QEMU_PGO_TRAIN_SCRIPT" &&
                values["QEMU_HOST_PGO"] != "on") next
            if ((key == "RUN_TESTS" || key == "QEMU_TEST_SCOPE") &&
                values["BUILD_QEMU_TESTS"] == "n") next
            if (key == "QEMU_TEST_SCOPE" && values["RUN_TESTS"] == "n") next
            if (key == "INSTALL_RUNTIME_BASH" &&
                values["INSTALL_AFTER_BUILD"] != "y") next
            if (key == "WHP_DTC_FETCH_MISSING" &&
                (values["QEMU_DOWNLOAD_DEPENDENCIES"] == "n" ||
                 values["QEMU_FDT_MODE"] == "system" ||
                 values["QEMU_FDT_MODE"] == "disabled")) next
            if (search != "" &&
                index(tolower(key " " section " " label " " group), search) == 0) {
                next
            }
            if (section != previous_section) {
                printf "\n[%s]\n", section
                previous_section = section
                previous_group = ""
            }
            if (group != "" && group != previous_group) {
                if (group == "System emulators") {
                    mode = values["BUILD_QEMU_SYSTEM_ALL"] == "y" ? "collapsed" : "expanded"
                    printf "  %s (%s)\n", group, mode
                } else if (group == "Native LLVM bootstrap") {
                    mode = values["BOOTSTRAP_NATIVE_LLVM"] == "y" ? "expanded" : "collapsed"
                    printf "  %s (%s)\n", group, mode
                } else {
                    printf "  %s\n", group
                }
                previous_group = group
            } else if (group == "") {
                previous_group = ""
            }
            value = (key in values) ? values[key] : default_value
            printf "  %2d) %-28s %-28s %s\n", item, label, key, value
            shown++
        }
        END {
            if (search != "" && shown == 0) {
                printf "No options match: %s\n", filter
            }
        }
    ' "$WORK" "$SCHEMA"
}

dump_menu()
{
    render_menu
}

reset_known_values()
{
    awk '
        FNR == NR {
            if ($0 !~ /^#/ && NF) {
                split($0, field, "|")
                known[field[1]] = 1
            }
            next
        }
        {
            pos = index($0, "=")
            key = pos ? substr($0, 1, pos - 1) : ""
            if (!(key in known)) print
        }
    ' "$SCHEMA" "$WORK" > "$WORK_NEW"
    mv "$WORK_NEW" "$WORK"
}

# A non-Python menu must catch the same established build conflicts.
# Let users edit an invalid old file, but never save it unchanged.
menu_value_or_default()
{
    value=$(get_value "$1")
    if [ -n "$value" ]; then
        printf '%s\n' "$value"
    else
        printf '%s\n' "$2"
    fi
}

validate_saved_configuration()
{
    if [ "$(menu_value_or_default BOOTSTRAP_I386_GNU_TOOLCHAIN n)" = y ]; then
        if [ "$(menu_value_or_default BOOTSTRAP_I386_TOOLCHAIN auto)" = y ]; then
            printf '%s\n' 'Cannot save: choose only one SeaBIOS toolchain (GNU or LLVM)' >&2
            return 1
        fi
        if [ "$(menu_value_or_default BUILD_SEABIOS auto)" = n ]; then
            printf '%s\n' 'Cannot save: GNU SeaBIOS bootstrap requires BUILD_SEABIOS=auto or y' >&2
            return 1
        fi
        if [ "$(menu_value_or_default SEABIOS_PROVIDER auto)" = github ]; then
            printf '%s\n' 'Cannot save: GNU SeaBIOS bootstrap requires a source ROM build' >&2
            return 1
        fi
    fi
    case "$(menu_value_or_default POWERPC_TOOLCHAIN_COMPILER gcc):$(menu_value_or_default POWERPC_TOOLCHAIN_TARGET auto)" in
        clang:powerpc-none-elf)
            printf '%s\n' 'Cannot save: LLVM firmware lane requires target auto or powerpc-elf' >&2
            return 1 ;;
    esac
    tsan=$(menu_value_or_default QEMU_TSAN n)
    asan=$(menu_value_or_default QEMU_ASAN n)
    ubsan=$(menu_value_or_default QEMU_UBSAN n)
    lto=$(menu_value_or_default QEMU_HOST_LTO auto)
    lto_mode=$(menu_value_or_default QEMU_HOST_LTO_MODE auto)
    case "$(menu_value_or_default QEMU_HOST_PGO off)" in
        off|on) ;;
        *)
            printf '%s\n' 'Cannot save: QEMU_HOST_PGO must be off or on' >&2
            return 1 ;;
    esac
    if [ "$tsan" = y ] && { [ "$asan" = y ] || [ "$ubsan" = y ]; }; then
        printf '%s\n' \
            'Cannot save: QEMU_TSAN=y conflicts with QEMU_ASAN=y or QEMU_UBSAN=y' >&2
        return 1
    fi
    if [ "$(menu_value_or_default BOOTSTRAP_GTK n)" = y ] ||
       [ "$(menu_value_or_default BOOTSTRAP_PULSEAUDIO n)" = y ]; then
        if [ "$(menu_value_or_default BOOTSTRAP_GLIB n)" != y ]; then
            printf '%s\n' 'Cannot save: Managed GTK/PulseAudio requires BOOTSTRAP_GLIB=y' >&2
            return 1
        fi
    fi
    linker=$(menu_value_or_default QEMU_HOST_LINKER auto)
    mold_policy=$(menu_value_or_default BOOTSTRAP_MOLD auto)
    case "$linker:$mold_policy" in
        system:y|lld:y)
            printf 'Cannot save: QEMU_HOST_LINKER=%s conflicts with BOOTSTRAP_MOLD=y\n' \
                "$linker" >&2
            printf '%s\n' \
                'Select auto or n for managed mold, or select mold or auto as linker.' >&2
            return 1
            ;;
    esac
    if [ "$lto" = n ] && [ "$lto_mode" != auto ]; then
        printf 'Cannot save: QEMU_HOST_LTO_MODE=%s conflicts with QEMU_HOST_LTO=n\n' \
            "$lto_mode" >&2
        return 1
    fi
    if [ "$(menu_value_or_default BOOTSTRAP_NATIVE_LLVM n)" = y ] &&
       [ "$(menu_value_or_default NATIVE_LLVM_BUILD_SANITIZERS auto)" = n ]; then
        for sanitizer_key in QEMU_ASAN QEMU_UBSAN QEMU_TSAN \
            NATIVE_LLVM_VALIDATE_ASAN NATIVE_LLVM_ASAN_AUTO_DEBUG \
            NATIVE_LLVM_TSAN_OBJC NATIVE_LLVM_TSAN_OBJCXX NATIVE_LLVM_TSAN_LIBFFI; do
            if [ "$(menu_value_or_default "$sanitizer_key" n)" = y ]; then
                printf 'Cannot save: NATIVE_LLVM_BUILD_SANITIZERS=n conflicts with %s=y\n' "$sanitizer_key" >&2
                return 1
            fi
        done
    fi
    if [ "$(menu_value_or_default BOOTSTRAP_NATIVE_LLVM n)" = y ] &&
       [ "$(menu_value_or_default NATIVE_LLVM_ASAN_AUTO_DEBUG n)" = y ]; then
        lldb=$(menu_value_or_default NATIVE_LLVM_ENABLE_LLDB auto)
        llvm_asan=$(menu_value_or_default NATIVE_LLVM_VALIDATE_ASAN auto)
        if [ "$lldb" = n ]; then
            printf '%s\n' \
                'Cannot save: native LLVM ASan auto-debug requires LLDB=auto or y' >&2
            return 1
        fi
        if [ "$llvm_asan" = n ]; then
            printf '%s\n' \
                'Cannot save: native LLVM ASan auto-debug requires ASan validation=auto or y' >&2
            return 1
        fi
    fi
    for job_key in WHP_PYTHON_JOBS WHP_PYTHON_COMPILEALL_JOBS; do
        job_value=$(menu_value_or_default "$job_key" auto)
        case "$job_value" in
            auto) ;;
            0*|*[!0-9]*|'')
                printf 'Cannot save: %s must be auto or a positive integer\n' "$job_key" >&2
                return 1 ;;
        esac
    done
    for job_key in NATIVE_LLVM_LINK_JOBS NATIVE_LLVM_COMPILE_JOBS NATIVE_LLVM_TABLEGEN_JOBS; do
        job_value=$(menu_value_or_default "$job_key" auto)
        case "$job_value" in
            auto) ;;
            0)
                if [ "$job_key" = NATIVE_LLVM_LINK_JOBS ]; then
                    printf '%s\n' 'Cannot save: NATIVE_LLVM_LINK_JOBS must be positive or auto' >&2
                    return 1
                fi ;;
            *[!0-9]*|'')
                printf 'Cannot save: %s must be auto or a nonnegative integer\n' "$job_key" >&2
                return 1 ;;
            0*)
                printf 'Cannot save: %s must not contain leading zeroes\n' "$job_key" >&2
                return 1 ;;
        esac
    done
}

save_config()
{
    validate_saved_configuration || return 1
    config_dir=$(dirname -- "$CONFIG")
    mkdir -p "$config_dir" || return 1
    # The save must live alongside CONFIG for an atomic rename.
    SAVE_TMP=$(mktemp "$config_dir/.whp-menuconfig-save.XXXXXXXX") || return 1
    cp "$WORK" "$SAVE_TMP" || return 1
    mv -- "$SAVE_TMP" "$CONFIG" || return 1
    SAVE_TMP=
}

# The Python menu refuses unexpected extra arguments; keep the POSIX
# fallback equally strict instead of silently ignoring malformed calls.
if [ "$#" -gt 1 ]; then
    printf 'error: shell menuconfig accepts only --dump: %s\\n' "$*" >&2
    exit 2
fi

case "${1:-}" in
    --dump)
        dump_menu
        exit 0
        ;;
    "")
        ;;
    *)
        printf 'error: unsupported shell menuconfig argument: %s\n' "$1" >&2
        exit 2
        ;;
esac

dirty=0
while :; do
    printf '\nWHP QEMU Configuration — POSIX shell fallback\n'
    printf 'File: %s\n' "$CONFIG"
    if [ -n "$menu_filter" ]; then
        printf 'Filter: %s (a=show all)\n' "$menu_filter"
    fi
    render_menu
    printf '\nEnter option number, f=filter, a=all, s=save, r=defaults, q=quit: '
    if ! IFS= read -r action; then
        exit 0
    fi

    case "$action" in
        f|F)
            printf 'Filter by option name, label, group or section (empty=all): '
            IFS= read -r menu_filter || exit 0
            continue
            ;;
        a|A)
            menu_filter=
            continue
            ;;
        s|S)
            if save_config; then
                dirty=0
                printf 'Saved %s\n' "$CONFIG"
            fi
            continue
            ;;
        r|R)
            reset_known_values
            dirty=1
            printf 'Repository defaults loaded in memory; press s to save.\n'
            continue
            ;;
        q|Q)
            if [ "$dirty" = 1 ]; then
                printf 'Discard unsaved changes? [y/N]: '
                IFS= read -r answer || answer=
                case "$answer" in
                    y|Y|yes|YES) exit 0 ;;
                    *) continue ;;
                esac
            fi
            exit 0
            ;;
        ''|*[!0-9]*)
            printf 'Invalid selection: %s\n' "$action" >&2
            continue
            ;;
    esac

    line=$(get_schema_line "$action")
    if [ -z "$line" ]; then
        printf 'No option numbered %s\n' "$action" >&2
        continue
    fi

    # A schema row is data, not a shell command line. Unquoted
    # "set -- $line" also expands pathname globs from labels and groups.
    # read performs IFS field splitting without executing glob expansion.
    IFS='|' read -r key section label kind default_value choices group <<EOF
$line
EOF

    case "$key" in
        NATIVE_LLVM_*)
            if [ "$(menu_value_or_default BOOTSTRAP_NATIVE_LLVM n)" != y ]; then
                printf '%s\n' \
                    'Native LLVM options are collapsed; enable BOOTSTRAP_NATIVE_LLVM first.' >&2
                continue
            fi
            ;;
        BUILD_QEMU_SYSTEM_I386|BUILD_QEMU_SYSTEM_PPC|BUILD_QEMU_SYSTEM_SPARC|\
        BUILD_QEMU_SYSTEM_MIPS|BUILD_QEMU_SYSTEM_MIPSEL|BUILD_QEMU_SYSTEM_MIPS64|BUILD_QEMU_SYSTEM_MIPS64EL)
            if [ "$(menu_value_or_default BUILD_QEMU_SYSTEM_ALL n)" = y ]; then
                printf '%s\n' \
                    'Individual emulator targets are collapsed; disable BUILD_QEMU_SYSTEM_ALL first.' >&2
                continue
            fi
            ;;
    esac

    # Hidden numbered entries cannot bypass the same parent policy.
    case "$key" in
        QEMU_PGO_TRAIN_SCRIPT)
            [ "$(menu_value_or_default QEMU_HOST_PGO off)" = on ] || {
                printf '%s\n' 'Enable PGO before editing its training script.' >&2
                continue
            } ;;
        RUN_TESTS|QEMU_TEST_SCOPE)
            [ "$(menu_value_or_default BUILD_QEMU_TESTS y)" = y ] || {
                printf '%s\n' 'Enable test compilation before editing test execution.' >&2
                continue
            }
            [ "$key" = RUN_TESTS ] || [ "$(menu_value_or_default RUN_TESTS y)" = y ] || {
                printf '%s\n' 'Enable tests before editing test scope.' >&2
                continue
            } ;;
        INSTALL_RUNTIME_BASH)
            [ "$(menu_value_or_default INSTALL_AFTER_BUILD n)" = y ] || {
                printf '%s\n' 'Enable installation before editing runtime Bash installation.' >&2
                continue
            } ;;
        WHP_DTC_FETCH_MISSING)
            case "$(menu_value_or_default QEMU_DOWNLOAD_DEPENDENCIES y):$(menu_value_or_default QEMU_FDT_MODE auto)" in
                n:*|*:system|*:disabled)
                    printf '%s\n' 'DTC prefetch is inactive with this provider or download policy.' >&2
                    continue ;;
            esac ;;
    esac

    current=$(get_value "$key")
    if [ -z "$current" ]; then
        current=$default_value
    fi

    case "$kind" in
        bool)
            case "$current" in
                y) new_value=n ;;
                n) new_value=y ;;
                *) new_value=$default_value ;;
            esac
            ;;
        choice)
            # Enum values and user configuration are data, not AWK literals.
            new_value=$(WHP_MENU_CHOICES="$choices" WHP_MENU_CURRENT="$current" \
                WHP_MENU_DEFAULT="$default_value" awk '
                BEGIN {
                    choices = ENVIRON["WHP_MENU_CHOICES"]
                    current = ENVIRON["WHP_MENU_CURRENT"]
                    default_value = ENVIRON["WHP_MENU_DEFAULT"]
                    count = split(choices, item, ",")
                    for (i = 1; i <= count; i++) {
                        if (item[i] == current) {
                            print item[(i % count) + 1]
                            exit
                        }
                    }
                    print default_value
                }
            ')
            ;;
        string)
            printf '%s [%s]: ' "$label" "$current"
            IFS= read -r new_value || new_value=
            if [ -z "$new_value" ]; then
                new_value=$current
            fi
            ;;
        *)
            printf 'error: unsupported option kind for %s: %s\n' "$key" "$kind" >&2
            exit 2
            ;;
    esac

    set_value "$key" "$new_value"
    dirty=1
    printf 'Changed %s: %s -> %s\n' "$label" "$current" "$new_value"
done

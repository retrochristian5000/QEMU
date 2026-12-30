#!/bin/sh
# Shared POSIX-shell policy helpers for the WHP build bootstrap.
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Keep this module dependency-free: build.sh and host-tools.sh may source it
# before GNU Bash or other managed host tools are available.

# Decode shell wait statuses with the local shell's signal table. In
# particular, Darwin SIGBUS is 10, while Linux SIGBUS is 7. A positive
# status alone cannot prove a signal, so report it as a possible one.
whp_wrapped_failure_signal()
(
    case "${1:-}" in ''|*[!0-9]*) return 1 ;; esac
    [ "$1" -ge 129 ] && [ "$1" -le 255 ] || return 1
    whp_signal=$(kill -l "$1" 2>/dev/null) || return 1
    whp_signal=${whp_signal#SIG}
    case "$whp_signal" in
        HUP|INT|QUIT|ILL|TRAP|ABRT|IOT|EMT|FPE|KILL|BUS|SEGV|SYS|PIPE|TERM|XCPU|XFSZ)
            printf 'SIG%s\n' "$whp_signal" ;;
        *) return 1 ;;
    esac
)

# POSIX signal names work on Darwin and Linux. Preserve the conventional
# exit status for these four common signals and let the EXIT trap clean up.
# Never use kill "$$" from a probe subshell: that may signal its parent.
whp_install_interrupt_traps()
{
    trap 'exit 129' HUP
    trap 'exit 130' INT
    trap 'exit 131' QUIT
    trap 'exit 143' TERM
}

# Keep staged/explicit dependency search paths ahead of package-manager defaults.
# Both arguments are colon-delimited lists. Drop empty and duplicate elements
# without changing the priority of any existing provider.
whp_append_dependency_paths()
(
    whp_paths=$1
    if [ -n "$2" ]; then
        whp_paths=${whp_paths:+$whp_paths:}$2
    fi
    whp_result=
    while [ -n "$whp_paths" ]; do
        whp_item=${whp_paths%%:*}
        case "$whp_paths" in
            *:*) whp_paths=${whp_paths#*:} ;;
            *) whp_paths= ;;
        esac
        [ -n "$whp_item" ] || continue
        case ":$whp_result:" in
            *":$whp_item:"*) ;;
            *) whp_result=${whp_result:+$whp_result:}$whp_item ;;
        esac
    done
    printf '%s\n' "$whp_result"
)

# Freeze executable search paths before nested configure/make changes cwd.
# Empty components are implicit cwd lookups; discard them. Preserve explicit
# relative entries by anchoring them to the current physical directory.
# Keep absolute paths (including opt symlinks) and precedence unchanged.
whp_normalize_tool_path()
(
    whp_paths=$1
    whp_result=
    whp_base=$(pwd -P) || exit 1
    while [ -n "$whp_paths" ]; do
        whp_item=${whp_paths%%:*}
        case "$whp_paths" in
            *:*) whp_paths=${whp_paths#*:} ;;
            *) whp_paths= ;;
        esac
        [ -n "$whp_item" ] || continue
        case "$whp_item" in
            /*) ;;
            *)
                # Resolve existing relative directories, but retain an
                # absolute spelling for paths a later stage will create.
                if [ -d "$whp_item" ]; then
                    whp_item=$(CDPATH= cd -P -- "./$whp_item" && pwd -P) || exit 1
                else
                    whp_item=${whp_base%/}/$whp_item
                fi ;;
        esac
        case "$whp_item" in
            *:*|*'
'*) printf 'error: tool PATH entry cannot be represented: %s\n' "$whp_item" >&2; exit 1 ;;
        esac
        case ":$whp_result:" in
            *":$whp_item:"*) ;;
            *) whp_result=${whp_result:+$whp_result:}$whp_item ;;
        esac
    done
    [ -n "$whp_result" ] || {
        printf '%s\n' 'error: executable PATH has no explicit directories' >&2
        exit 1
    }
    printf '%s\n' "$whp_result"
)

# Publish validated managed tool directories independently of host discovery.
# Later seed or package-manager directories must not shadow a promoted tool.
# The launcher resets the session list; the builder inherits it on exec.
whp_publish_tool_path()
{
    case "$1" in
        ""|*:*) printf 'error: invalid tool directory: %s\n' "$1" >&2; return 1 ;;
    esac
    whp_published_dir=$(whp_normalize_tool_path "$1") || return 1
    set -- "$whp_published_dir" "${2:-fallback}"
    unset whp_published_dir
    case "${2:-fallback}" in
        managed)
            WHP_ACTIVE_TOOL_DIRS=$(whp_append_dependency_paths "$1" "${WHP_ACTIVE_TOOL_DIRS:-}") || return 1
            export WHP_ACTIVE_TOOL_DIRS ;;
        fallback) ;;
        *) printf 'error: invalid tool path role: %s\n' "$2" >&2; return 1 ;;
    esac
    PATH=$(whp_append_dependency_paths "${WHP_ACTIVE_TOOL_DIRS:-}" "$1${PATH:+:$PATH}") || return 1
    PATH=$(whp_normalize_tool_path "$PATH") || return 1
    export PATH
    hash -r
}

# Resolve a command's parent directory without an external dirname process.
# Callers pass executable file paths, not paths ending in a slash.
whp_command_dir()
(
    case "$1" in
        */*) whp_dir=${1%/*}; [ -n "$whp_dir" ] || whp_dir=/ ;;
        *) whp_dir=. ;;
    esac
    printf '%s\n' "$whp_dir"
)

# The POSIX.1-2017 shell baseline does not require [ -ef ]. When a
# macOS shell lacks it, BSD stat can still prove a worktree's device/inode.
# Native stat follows symlinks only with -L; comparing lstat identities
# would incorrectly reject a /var alias or symlinked directory.
whp_darwin_directory_identity()
(
    whp_dir=$1
    [ -d "$whp_dir" ] || exit 1
    [ "$(uname -s 2>/dev/null || :)" = Darwin ] || exit 1
    [ -x /usr/bin/stat ] || exit 1
    whp_identity=$(/usr/bin/stat -L -f '%d:%i' "$whp_dir" 2>/dev/null) || exit 1
    # Reject diagnostic text or a partial identity; both fields are decimal.
    case "$whp_identity" in
        *[!0123456789:]*|:*|*:|*:*:*|'') exit 1 ;;
        *:*) ;;
        *) exit 1 ;;
    esac
    printf '%s\n' "$whp_identity"
)

# Compare directory identities without confusing unsupported -ef with
# different objects. Status: 0 same, 1 different, 2 unsupported/error.
# POSIX.1-2024 standardizes -ef, but older installed shells may lack it.
whp_same_directory()
(
    whp_left=$1
    whp_right=$2
    [ "$whp_left" = "$whp_right" ] && exit 0
    [ -d "$whp_left" ] && [ -d "$whp_right" ] || exit 2
    # Prove the executing shell's own [ builtin understands -ef. Probing
    # the external /usr/bin/[ would not qualify this shell.
    if [ "$whp_left" -ef "$whp_left" ] 2>/dev/null; then
        if [ "$whp_left" -ef "$whp_right" ] 2>/dev/null; then
            exit 0
        else
            whp_status=$?
            [ "$whp_status" -eq 1 ] && exit 1
            exit 2
        fi
    fi
    # No generic textual-path fallback: only Darwin's native inode
    # evidence is admitted. All other unsupported shells fail closed.
    whp_left_id=$(whp_darwin_directory_identity "$whp_left") || exit 2
    whp_right_id=$(whp_darwin_directory_identity "$whp_right") || exit 2
    [ "$whp_left_id" = "$whp_right_id" ] && exit 0
    exit 1
)

# Git's --is-ancestor distinguishes a negative relationship (exit 1) from
# a failed query (exit >1). A shell 'if ! git ...' would collapse both into
# the same branch and could initiate a needless fetch or hide corruption.
# Print yes/no so callers never mistake a fatal probe for an ordinary "no".
whp_git_ancestry_relation()
(
    whp_git=$1
    whp_target=$2
    whp_older=$3
    whp_newer=$4
    if "$whp_git" -C "$whp_target" merge-base --is-ancestor \
        "$whp_older" "$whp_newer"; then
        printf '%s\n' yes
    else
        whp_result=$?
        case "$whp_result" in
            1) printf '%s\n' no ;;
            *)
                printf 'error: Git ancestry probe failed for %s (exit %s)\n' \
                    "$whp_target" "$whp_result" >&2
                return 1
                ;;
        esac
    fi
)

# cat-file -e can return 128 for an ordinary missing object. Batch-check
# instead returns a successful, explicit "<oid> missing" record. Reject
# command failures, unexpected output and non-commit objects separately.
whp_git_pin_presence()
(
    whp_git=$1
    whp_target=$2
    whp_pin=$3
    if whp_record=$(printf '%s\n' "$whp_pin" |
        "$whp_git" -C "$whp_target" cat-file --batch-check='%(objectname) %(objecttype)'); then
        case "$whp_record" in
            "$whp_pin commit") printf '%s\n' present ;;
            "$whp_pin missing") printf '%s\n' missing ;;
            *)
                printf 'error: unexpected pinned object record in %s: %s\n' \
                    "$whp_target" "$whp_record" >&2
                return 1 ;;
        esac
    else
        whp_status=$?
        printf 'error: cannot inspect pinned submodule commit %s (Git exit %s)\n' \
            "$whp_target" "$whp_status" >&2
        return 1
    fi
)

# Shared rollback guard for pre-Python bootstrap and standalone shell lanes.
# A gitlink is a reproducibility baseline, not permission to rewind an
# initialized checkout containing newer descendant commits.
whp_git_submodule_prepare()
(
    whp_parent=$1
    whp_path=$2
    whp_git=${3:-git}
    whp_access=${4:-online}
    # Git -C does not override inherited repository-routing variables.
    # In particular GIT_WORK_TREE can make --show-toplevel name the parent
    # instead of this submodule. This function runs in a subshell, so only
    # its own Git calls are isolated; the caller's environment is untouched.
    unset GIT_DIR GIT_WORK_TREE GIT_COMMON_DIR GIT_INDEX_FILE
    unset GIT_OBJECT_DIRECTORY GIT_ALTERNATE_OBJECT_DIRECTORIES
    unset GIT_PREFIX GIT_NAMESPACE
    case "$whp_path" in
        ""|/*|../*|*/../*|*/..) printf 'error: invalid submodule path: %s\n' "$whp_path" >&2; return 1 ;;
    esac
    whp_target="$whp_parent/$whp_path"
    if [ -L "$whp_target" ]; then
        printf 'error: refusing symlinked submodule %s\n' "$whp_path" >&2
        return 1
    fi
    whp_entry=$("$whp_git" -C "$whp_parent" ls-tree HEAD -- "$whp_path") || return 1
    # ls-tree emits: MODE SP TYPE SP OID TAB PATH. Parse only the fixed
    # header, never word-split the pathname or allow glob expansion.
    whp_header=${whp_entry%%	*}
    if [ "$whp_header" = "$whp_entry" ]; then
        printf 'error: malformed gitlink entry: %s\n' "$whp_path" >&2
        return 1
    fi
    whp_mode=${whp_header%% *}
    whp_header=${whp_header#* }
    whp_type=${whp_header%% *}
    whp_pin=${whp_header#* }
    if [ "$whp_mode" != 160000 ] || [ "$whp_type" != commit ]; then
        printf 'error: missing gitlink: %s\n' "$whp_path" >&2
        return 1
    fi
    case "$whp_pin" in
        *[!0123456789abcdefABCDEF]*|'')
            printf 'error: invalid gitlink commit ID: %s\n' "$whp_path" >&2
            return 1 ;;
    esac
    if [ ! -e "$whp_target/.git" ]; then
        if [ "$whp_access" = offline ]; then
            printf 'error: submodule %s is missing in offline mode\n' "$whp_path" >&2
            return 1
        fi
        "$whp_git" -C "$whp_parent" submodule update --init --depth 1 -- "$whp_path" || return 1
    else
        whp_top=$("$whp_git" -C "$whp_target" rev-parse --show-toplevel) || return 1
        whp_actual_top=$(CDPATH= cd -- "$whp_target" && pwd -P) || return 1
        # Git and the shell may spell the same root differently (logical
        # symlink, /var vs /private/var, or a relocated submodule gitfile).
        # Compare physical worktree locations, not raw path strings. A genuine
        # different root must still fail before any checkout/ancestry action.
        whp_top_physical=$(CDPATH= cd -- "$whp_top" && pwd -P) || {
            printf 'error: %s has an inaccessible Git worktree: %s\n' \
                "$whp_path" "$whp_top" >&2
            return 1
        }
        # Preserve APFS/HFS+ case aliases without treating an unsupported
        # shell -ef expression as an ordinary negative comparison.
        if whp_same_directory "$whp_top_physical" "$whp_actual_top"; then
            :
        else
            whp_status=$?
            if [ "$whp_status" -eq 2 ]; then
                printf 'error: shell [ -ef ] is unavailable; cannot verify worktree identity: %s\n' \
                    "$whp_path" >&2
            else
                printf 'error: %s has an unexpected Git worktree (Git: %s; expected: %s)\n' \
                    "$whp_path" "$whp_top_physical" "$whp_actual_top" >&2
            fi
            return 1
        fi
        whp_current=$("$whp_git" -C "$whp_target" rev-parse HEAD) || return 1
        if [ "$whp_current" != "$whp_pin" ]; then
            whp_presence=$(whp_git_pin_presence "$whp_git" "$whp_target" "$whp_pin") || return 1
            if [ "$whp_presence" = missing ]; then
                if [ "$whp_access" = offline ]; then
                    printf 'error: pin history missing for offline submodule %s\n' "$whp_path" >&2
                    return 1
                fi
                "$whp_git" -C "$whp_target" fetch --no-tags --no-recurse-submodules origin "$whp_pin" || return 1
                whp_presence=$(whp_git_pin_presence "$whp_git" "$whp_target" "$whp_pin") || return 1
                if [ "$whp_presence" != present ]; then
                    printf 'error: pinned commit %s still missing after fetch for %s\n' \
                        "$whp_pin" "$whp_path" >&2
                    return 1
                fi
            fi
            whp_pin_is_ancestor=$(whp_git_ancestry_relation \
                "$whp_git" "$whp_target" "$whp_pin" "$whp_current") || return 1
            if [ "$whp_pin_is_ancestor" = yes ]; then
                printf 'WHP submodule: preserving newer %s at %s (pin %s)\n' \
                    "$whp_path" "$whp_current" "$whp_pin" >&2
                return 0
            fi
            whp_current_is_ancestor=$(whp_git_ancestry_relation \
                "$whp_git" "$whp_target" "$whp_current" "$whp_pin") || return 1
            # Depth-one clones may hide ancestry. Deepen only when the
            # checked reverse relationship is negative, never on Git errors.
            if [ "$whp_access" != offline ] &&
               [ "$whp_current_is_ancestor" = no ]; then
                whp_shallow=$("$whp_git" -C "$whp_target" \
                    rev-parse --is-shallow-repository) || return 1
                if [ "$whp_shallow" = true ]; then
                    for whp_deepen in 64 256 1024; do
                        "$whp_git" -C "$whp_target" fetch "--deepen=$whp_deepen" \
                            --no-tags --no-recurse-submodules origin "$whp_current" || return 1
                        whp_pin_is_ancestor=$(whp_git_ancestry_relation \
                            "$whp_git" "$whp_target" "$whp_pin" "$whp_current") || return 1
                        if [ "$whp_pin_is_ancestor" = yes ]; then
                            printf 'WHP submodule: preserved newer shallow checkout %s at %s (pin %s)\n' \
                                "$whp_path" "$whp_current" "$whp_pin" >&2
                            return 0
                        fi
                        whp_current_is_ancestor=$(whp_git_ancestry_relation \
                            "$whp_git" "$whp_target" "$whp_current" "$whp_pin") || return 1
                        if [ "$whp_current_is_ancestor" = yes ]; then
                            break
                        fi
                    done
                fi
            fi
            if [ "$whp_current_is_ancestor" != yes ]; then
                printf 'error: %s is divergent or history is incomplete; refusing checkout (deepen Git history if shallow)\n' "$whp_path" >&2
                return 1
            fi
            whp_status=$("$whp_git" -C "$whp_target" status --porcelain --untracked-files=all) || return 1
            if [ -n "$whp_status" ]; then
                printf 'error: %s has local edits; refusing checkout\n' "$whp_path" >&2
                return 1
            fi
            if "$whp_git" -C "$whp_target" symbolic-ref -q HEAD >/dev/null; then
                printf 'error: %s has an attached branch; refusing checkout\n' "$whp_path" >&2
                return 1
            elif [ "$?" -ne 1 ]; then
                # Only status 1 identifies a detached HEAD.
                return 1
            fi
            "$whp_git" -C "$whp_parent" submodule update --init --no-fetch -- "$whp_path" || return 1
        fi
    fi
    whp_current=$("$whp_git" -C "$whp_target" rev-parse HEAD) || return 1
    if [ "$whp_current" != "$whp_pin" ]; then
        printf 'error: %s did not reach pinned commit %s\n' "$whp_path" "$whp_pin" >&2
        return 1
    fi
)


# Read one Libtool bootstrap marker entry without constructing a sed program.
# A missing, duplicate, or invalid producer tool must never silently turn into
# an empty build variable. Marker tool identities use PATH|version.
whp_marker_required_tool()
(
    whp_marker_file=$1
    whp_marker_key=$2
    whp_marker_seen=0
    whp_marker_identity=

    if [ ! -r "$whp_marker_file" ]; then
        printf 'error: Libtool marker is unreadable: %s\n' "$whp_marker_file" >&2
        return 1
    fi
    while IFS= read -r whp_marker_line || [ -n "$whp_marker_line" ]; do
        case "$whp_marker_line" in
            "$whp_marker_key"=*)
                whp_marker_seen=$((whp_marker_seen + 1))
                whp_marker_identity=${whp_marker_line#*=}
                ;;
        esac
    done < "$whp_marker_file"
    if [ "$whp_marker_seen" -ne 1 ]; then
        printf 'error: Libtool marker needs exactly one %s tool name (found %s): %s\n' \
            "$whp_marker_key" "$whp_marker_seen" "$whp_marker_file" >&2
        return 1
    fi
    case "$whp_marker_identity" in
        *'|'*) whp_marker_path=${whp_marker_identity%%|*} ;;
        *)
            printf 'error: Libtool marker has malformed %s tool identity: %s\n' \
                "$whp_marker_key" "$whp_marker_identity" >&2
            return 1
            ;;
    esac
    if [ -z "$whp_marker_path" ]; then
        printf 'error: Libtool marker has an empty %s tool name\n' \
            "$whp_marker_key" >&2
        return 1
    fi
    case "$whp_marker_path" in
        /*) ;;
        *)
            printf 'error: Libtool marker %s tool path is not absolute: %s\n' \
                "$whp_marker_key" "$whp_marker_path" >&2
            return 1
            ;;
    esac
    if [ ! -f "$whp_marker_path" ] || [ ! -x "$whp_marker_path" ]; then
        printf 'error: Libtool marker %s tool is not executable: %s\n' \
            "$whp_marker_key" "$whp_marker_path" >&2
        return 1
    fi
    printf '%s\n' "$whp_marker_path"
)

whp_marker_required_value()
(
    whp_marker_file=$1
    whp_marker_key=$2
    whp_marker_seen=0
    whp_marker_value=

    if [ ! -r "$whp_marker_file" ]; then
        printf 'error: Libtool marker is unreadable: %s\n' "$whp_marker_file" >&2
        return 1
    fi
    while IFS= read -r whp_marker_line || [ -n "$whp_marker_line" ]; do
        case "$whp_marker_line" in
            "$whp_marker_key"=*)
                whp_marker_seen=$((whp_marker_seen + 1))
                whp_marker_value=${whp_marker_line#*=}
                ;;
        esac
    done < "$whp_marker_file"
    if [ "$whp_marker_seen" -ne 1 ] || [ -z "$whp_marker_value" ]; then
        printf 'error: Libtool marker needs one nonempty %s value: %s\n' \
            "$whp_marker_key" "$whp_marker_file" >&2
        return 1
    fi
    printf '%s\n' "$whp_marker_value"
)

# Diagnose archive provider differences without pretending a successful
# native-object link proves compatibility with GCC GIMPLE or LLVM bitcode.
whp_archive_tool_family()
(
    whp_selected_tool=$1
    whp_version=$("$whp_selected_tool" --version 2>&1) || {
        printf '%s\n' unknown
        exit 0
    }
    case "$whp_version" in
        *'LLVM version '*|*'LLVM (http'*) printf '%s\n' llvm ;;
        *'GNU ranlib'*|*'GNU ar'*|*'GNU Binutils'*) printf '%s\n' gnu ;;
        *) printf '%s\n' unknown ;;
    esac
)

whp_archive_toolchain_smoke()
(
    whp_cc=${1:-}
    whp_ar=${2:-}
    whp_ranlib=${3:-}
    whp_work_root=${4:-${TMPDIR:-/tmp}}
    whp_nm=${5:-}

    # Fifth argument omitted: legacy archive-only qualification. Fifth
    # argument explicitly supplied: NM is mandatory even if the value is
    # empty, so a broken caller cannot silently skip symbol verification.
    whp_nm_required=0
    if [ "$#" -ge 5 ]; then
        whp_nm_required=1
    fi

    for whp_tool_role in CC AR RANLIB NM; do
        case "$whp_tool_role" in
            CC) whp_tool=$whp_cc ;;
            AR) whp_tool=$whp_ar ;;
            RANLIB) whp_tool=$whp_ranlib ;;
            NM)
                [ "$whp_nm_required" = 1 ] || continue
                whp_tool=$whp_nm
                ;;
        esac
        if [ -z "$whp_tool" ]; then
            printf 'error: archive-tool smoke requires a nonempty %s executable\n' \
                "$whp_tool_role" >&2
            return 1
        fi
        # A path is one quoted argument even when its directory contains
        # spaces. Only ambiguous bare command strings are rejected.
        case "$whp_tool" in
            */*)
                if [ ! -f "$whp_tool" ] || [ ! -x "$whp_tool" ]; then
                    printf 'error: archive-tool %s executable is unavailable: %s\n' \
                        "$whp_tool_role" "$whp_tool" >&2
                    return 1
                fi
                ;;
            *[[:space:]]*)
                printf 'error: archive-tool smoke requires one executable for %s: %s\n' \
                    "$whp_tool_role" "$whp_tool" >&2
                return 1
                ;;
            *)
                if ! command -v "$whp_tool" >/dev/null 2>&1; then
                    printf 'error: archive-tool %s executable is unavailable: %s\n' \
                        "$whp_tool_role" "$whp_tool" >&2
                    return 1
                fi
                ;;
        esac
    done

    # Reject invalid logging policy before compiling or touching probe files.
    case "${WHP_ARCHIVE_VERBOSE:-0}" in
        0|1) ;;
        *)
            printf 'error: WHP_ARCHIVE_VERBOSE must be 0 or 1: %s\n' "$WHP_ARCHIVE_VERBOSE" >&2
            return 2
            ;;
    esac

    mkdir -p "$whp_work_root" || return 1
    whp_probe_dir=$(mktemp -d "$whp_work_root/.whp-ar-smoke.XXXXXX") || return 1
    trap 'rm -rf "$whp_probe_dir"' 0
    whp_install_interrupt_traps
    whp_log="$whp_probe_dir/probe.log"

    cat > "$whp_probe_dir/member.c" <<'EOF'
int whp_archive_probe(void) { return 0; }
EOF
    cat > "$whp_probe_dir/main.c" <<'EOF'
int whp_archive_probe(void);
int main(void) { return whp_archive_probe(); }
EOF

    # This function runs inside the smoke-test subshell. Do not let a
    # terminated child become an ordinary failed capability probe.
    whp_archive_smoke_run()
    {
        if "$@" >"$whp_log" 2>&1; then
            return 0
        else
            whp_status=$?
        fi
        if whp_signal_name=$(whp_wrapped_failure_signal "$whp_status"); then
            printf 'error: QEMU archive probe %s: exit %s (possible wrapped %s)\n' \
                "$1" "$whp_status" "$whp_signal_name" >&2
            [ ! -s "$whp_log" ] || cat "$whp_log" >&2
            exit "$whp_status"
        fi
        return "$whp_status"
    }

    if ! whp_archive_smoke_run "$whp_cc" -c "$whp_probe_dir/member.c" \
        -o "$whp_probe_dir/member.o"; then
        whp_stage='compile archive member'
    elif ! whp_archive_smoke_run "$whp_ar" cr "$whp_probe_dir/libwhp-ar-smoke.a" \
        "$whp_probe_dir/member.o"; then
        whp_stage='create archive'
    elif ! whp_archive_smoke_run "$whp_ranlib" "$whp_probe_dir/libwhp-ar-smoke.a"; then
        whp_stage='index archive'
    elif ! whp_archive_smoke_run "$whp_ar" t "$whp_probe_dir/libwhp-ar-smoke.a"; then
        whp_stage='read archive table'
    elif [ -n "$whp_nm" ] && ! whp_archive_smoke_run "$whp_nm" -P -g \
            "$whp_probe_dir/libwhp-ar-smoke.a"; then
        whp_stage='inspect archive symbols'
    elif [ -n "$whp_nm" ] &&
         ! grep -Eq '(^|[[:space:]])_?whp_archive_probe[[:space:]]+T([[:space:]]|$)' \
            "$whp_log"; then
        whp_stage='verify archive symbols'
    elif ! whp_archive_smoke_run "$whp_cc" "$whp_probe_dir/main.c" \
        "$whp_probe_dir/libwhp-ar-smoke.a" -o "$whp_probe_dir/probe"; then
        whp_stage='link native host executable'
    elif ! whp_archive_smoke_run "$whp_probe_dir/probe"; then
        whp_stage='run native host executable'
    else
        whp_ar_kind=$(whp_archive_tool_family "$whp_ar")
        whp_ranlib_kind=$(whp_archive_tool_family "$whp_ranlib")
        if [ "$whp_ar_kind" != unknown ] &&
           [ "$whp_ranlib_kind" != unknown ] &&
           [ "$whp_ar_kind" != "$whp_ranlib_kind" ]; then
            printf 'warning: QEMU ar/ranlib families differ: AR=%s (%s); RANLIB=%s (%s); native objects passed, LTO indexing unverified\n' \
                "$whp_ar" "$whp_ar_kind" "$whp_ranlib" "$whp_ranlib_kind" >&2
        fi
        if [ "${WHP_ARCHIVE_VERBOSE:-0}" = 1 ]; then
            printf 'WHP archive toolchain: native link/run verified; CC=%s; AR=%s; RANLIB=%s; NM=%s\n' \
                "$whp_cc" "$whp_ar" "$whp_ranlib" "${whp_nm:-<not requested>}" >&2
            printf 'WHP archive tool families: AR=%s; RANLIB=%s\n' \
                "$whp_ar_kind" "$whp_ranlib_kind" >&2
        fi
        return 0
    fi

    printf '%s\n' \
        "error: QEMU archive toolchain failed: $whp_stage" \
        "  CC=$whp_cc" \
        "  AR=$whp_ar" \
        "  RANLIB=$whp_ranlib" \
        "  NM=${whp_nm:-<not requested>}" >&2
    if [ -s "$whp_log" ]; then
        sed 's/^/  /' "$whp_log" >&2
    fi
    return 1
)

whp_normalize_auto_switch()
(
    whp_switch_name=${1:-}
    whp_switch_value=${2:-}

    case "$whp_switch_value" in
        y) whp_switch_value=1 ;;
        n) whp_switch_value=0 ;;
        auto|0|1) ;;
        *)
            printf 'error: %s must be auto, 0, or 1\n' "$whp_switch_name" >&2
            return 1
            ;;
    esac

    printf '%s\n' "$whp_switch_value"
)

whp_require_auto_switch()
(
    whp_switch_name=${1:-}
    whp_switch_value=${2:-}

    case "$whp_switch_value" in
        auto|0|1) ;;
        *)
            printf 'error: %s must be auto, 0, or 1\n' "$whp_switch_name" >&2
            return 1
            ;;
    esac

    printf '%s\n' "$whp_switch_value"
)

whp_require_binary_switch()
(
    whp_switch_name=${1:-}
    whp_switch_value=${2:-}

    case "$whp_switch_value" in
        0|1) ;;
        *)
            printf 'error: %s must be 0 or 1\n' "$whp_switch_name" >&2
            return 1
            ;;
    esac

    printf '%s\n' "$whp_switch_value"
)

# Early bootstrap uses the system POSIX shell independently. On macOS, an
# admitted Bash can run later POSIX launchers in explicit POSIX
# mode. Bash-only children still enter through whp_exec_bash in native mode.
whp_exec_posix()
{
    if [ "$#" -eq 0 ]; then
        printf 'error: POSIX shell handoff needs a command or script\n' >&2
        return 2
    fi
    if [ "${WHP_HOST_OS:-}" = macos ] &&
       [ "${WHP_BUILD_BASH_ADMITTED:-0}" = 1 ]; then
        case "${WHP_BUILD_BASH:-}" in
            /*)
                if [ ! -x "$WHP_BUILD_BASH" ]; then
                    printf 'error: admitted POSIX Bash is no longer executable: %s\n' "$WHP_BUILD_BASH" >&2
                    return 1
                fi
                exec env -u BASH_ENV -u ENV -u POSIXLY_CORRECT -u SHELLOPTS -u BASHOPTS \
                    "$WHP_BUILD_BASH" --noprofile --norc --posix "$@" ;;
            *)
                printf 'error: admitted Bash path is invalid: %s\n' "${WHP_BUILD_BASH:-<missing>}" >&2
                return 1 ;;
        esac
    fi
    # A Zsh frontend is already selected and works in POSIX emulation.
    # Do not switch to the system dispatcher just because Bash is absent.
    if [ "${WHP_BUILD_FRONTEND_KIND:-}" = zsh ]; then
        whp_exec_zsh_posix "$@"
        return $?
    fi
    exec env -u BASH_ENV -u ENV -u POSIXLY_CORRECT -u SHELLOPTS -u BASHOPTS \
        /bin/sh "$@"
}

# A subprocess form for callers that must keep running after the launcher.
whp_run_posix()
(
    whp_exec_posix "$@"
)

# Select the Zsh POSIX dialect before parsing the first-stage wrapper.
# Do not route back through the system sh dispatcher; Bash-only children
# remain explicit Bash handoffs.
whp_exec_zsh_posix()
{
    if [ "$#" -eq 0 ] || [ -z "${WHP_BUILD_FRONTEND_SHELL:-}" ]; then
        printf 'error: Zsh frontend handoff needs a selected shell and script\n' >&2
        return 2
    fi
    exec env -u ZDOTDIR -u ENV -u BASH_ENV -u POSIXLY_CORRECT \
        -u SHELLOPTS -u BASHOPTS "$WHP_BUILD_FRONTEND_SHELL" --emulate sh -f "$@"
}

# Execute a POSIX bootstrap child under the already selected frontend.
# Standalone bootstrap calls (without a frontend) retain system sh.
whp_run_frontend_posix()
(
    case "${WHP_BUILD_FRONTEND_KIND:-bash}" in
        zsh) whp_exec_zsh_posix "$@" ;;
        *) whp_exec_posix "$@" ;;
    esac
)

# Terminal POSIX -> Bash handoff. Keep this separate from child invocations
# that return output or require validation/cleanup in the parent shell.
# Noninteractive Bash reads BASH_ENV despite --noprofile --norc; env -u
# also strips inherited shell-mode switches that can alter build semantics.
whp_exec_bash()
{
    if [ "$#" -eq 0 ]; then
        printf 'error: Bash handoff needs a command or script\n' >&2
        return 2
    fi
    whp_exec_bash_runner=${WHP_BUILD_BASH:-}
    if [ -z "$whp_exec_bash_runner" ]; then
        whp_exec_bash_runner=$(command -v bash 2>/dev/null || true)
    fi
    if [ -z "$whp_exec_bash_runner" ] ||
       ! command -v "$whp_exec_bash_runner" >/dev/null 2>&1; then
        printf 'error: GNU Bash is unavailable for shell handoff: %s\n' \
            "${whp_exec_bash_runner:-<missing>}" >&2
        return 1
    fi
    whp_exec_bash_env=$(command -v env 2>/dev/null || true)
    if [ -z "$whp_exec_bash_env" ]; then
        printf 'error: env is required for a clean Bash handoff\n' >&2
        return 1
    fi
    exec "$whp_exec_bash_env" -u BASH_ENV -u ENV -u POSIXLY_CORRECT \
        -u SHELLOPTS -u BASHOPTS \
        "$whp_exec_bash_runner" --noprofile --norc "$@"
}

# Repository default, caller override, and effective seed directory are
# independent. Only BUILD_SEEDS_DIR is a user input. Normalize it once
# before any bootstrap changes directory. Do not fall back on invalid input.
whp_select_seed_directory()
{
    WHP_SEED_DIR="$1/seeds"
    SEEDS_DIR=$WHP_SEED_DIR
    if [ -n "${BUILD_SEEDS_DIR:-}" ]; then
        case "$BUILD_SEEDS_DIR" in
            /*) whp_requested_seeds=$BUILD_SEEDS_DIR ;;
            *) whp_requested_seeds=./$BUILD_SEEDS_DIR ;;
        esac
        SEEDS_DIR=$(CDPATH= cd -P -- "$whp_requested_seeds" 2>/dev/null && pwd -P) || {
            printf 'error: BUILD_SEEDS_DIR is not an accessible directory: %s\n' "$BUILD_SEEDS_DIR" >&2
            return 1
        }
        BUILD_SEEDS_DIR=$SEEDS_DIR
        export BUILD_SEEDS_DIR
        unset whp_requested_seeds
    fi
    export WHP_SEED_DIR SEEDS_DIR
}

# One per-user machine cache root, independent of a checkout or BUILD_DIR.
# Component/provider identities are separate children; never share mutable
# build trees or install prefixes merely because their host is the same.
whp_cache_absolute_path()
(
    value=$1
    case "$value" in
        "~/"*) value=${HOME:?HOME required for tilde cache path}/${value#\~/} ;;
    esac
    case "$value" in
        *'
'*|*"$(printf '\r')"*) exit 1 ;;
        /*) printf '%s\n' "$value" ;;
        *) printf 'error: cache directory must be absolute: %s\n' "$value" >&2; exit 1 ;;
    esac
)

whp_user_cache_root()
(
    kernel=$1
    if [ -n "${WHP_CACHE_ROOT:-}" ]; then
        root=$WHP_CACHE_ROOT
    elif [ -n "${XDG_CACHE_HOME:-}" ]; then
        root=$XDG_CACHE_HOME/whp-qemu
    elif [ -n "${HOME:-}" ]; then
        case "$kernel" in
            Darwin) root=$HOME/Library/Caches/whp-qemu ;;
            *) root=$HOME/.cache/whp-qemu ;;
        esac
    else
        printf '%s\n' 'error: select WHP_CACHE_ROOT when HOME and XDG_CACHE_HOME are unavailable' >&2
        exit 1
    fi
    whp_cache_absolute_path "$root"
)

whp_configure_compiler_cache()
{
    whp_cache_provider=$1
    whp_cache_kernel=$2
    whp_cache_arch=$3
    case "$whp_cache_provider" in
        ccache) whp_cache_requested=${CCACHE_DIR:-} ;;
        sccache) whp_cache_requested=${SCCACHE_DIR:-} ;;
        *) printf 'error: unsupported cache provider: %s\n' "$whp_cache_provider" >&2; return 1 ;;
    esac
    if [ -n "${WHP_COMPILER_CACHE_ROOT:-}" ]; then
        WHP_COMPILER_CACHE_ROOT=$(whp_cache_absolute_path "$WHP_COMPILER_CACHE_ROOT") || return 1
    else
        whp_cache_base=$(whp_user_cache_root "$whp_cache_kernel") || return 1
        WHP_COMPILER_CACHE_ROOT=$whp_cache_base/compiler
    fi
    whp_cache_tag=$whp_cache_provider-$whp_cache_kernel-$whp_cache_arch
    whp_cache_dir=$(whp_cache_absolute_path "${whp_cache_requested:-$WHP_COMPILER_CACHE_ROOT/$whp_cache_tag}") || return 1
    # Only create the selected directory. Preserve old caches and existing
    # permissions; neither migration nor restarting a busy daemon is safe.
    (umask 077; mkdir -p -- "$whp_cache_dir") || return 1
    whp_cache_dir=$(CDPATH= cd -P -- "$whp_cache_dir" && pwd -P) || return 1
    case "$whp_cache_provider" in
        ccache) CCACHE_DIR=$whp_cache_dir; export CCACHE_DIR ;;
        sccache) SCCACHE_DIR=$whp_cache_dir; export SCCACHE_DIR ;;
    esac
    export WHP_COMPILER_CACHE_ROOT
    unset whp_cache_provider whp_cache_kernel whp_cache_arch whp_cache_requested \
        whp_cache_base whp_cache_tag whp_cache_dir
}

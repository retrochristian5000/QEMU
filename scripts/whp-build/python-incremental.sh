# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced by bootstrap-python.sh; no compiler or interpreter needed.
# Return changed Python sources only for forward, modification-only revisions.
# Configuration, C sources, headers, generated files and deletions stay clean.
whp_python_incremental_sources()
{
    (
        git_cmd=$1
        source_dir=$2
        old_revision=$3
        new_revision=$4
        [ "$old_revision" != "$new_revision" ] || exit 0
        "$git_cmd" -C "$source_dir" merge-base --is-ancestor \
            "$old_revision" "$new_revision" || exit 1
        nonmodified=$("$git_cmd" -C "$source_dir" diff --no-renames \
            --name-only --diff-filter=ACDRTUXB "$old_revision" "$new_revision" --) ||
            exit 1
        [ -z "$nonmodified" ] || exit 1
        changes=$("$git_cmd" -C "$source_dir" diff --no-renames --name-only \
            "$old_revision" "$new_revision" --) || exit 1
        while IFS= read -r path; do
            [ -n "$path" ] || continue
            case "$path" in
                *[!a-zA-Z0-9_./+-]*) exit 1 ;;
                Doc/*|Misc/NEWS.d/*) ;;
                Lib/*.py)
                    [ -f "$source_dir/$path" ] && [ ! -L "$source_dir/$path" ] ||
                        exit 1
                    printf '%s\n' "$path" ;;
                *) exit 1 ;;
            esac
        done <<EOF
$changes
EOF
    )
}

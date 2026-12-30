# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced by bootstrap-python.sh; no compiler or interpreter needed.
# Reuse for forward revisions with only non-build files or modified Lib sources.
# Configuration, C sources, headers, generated files and Lib deletions stay clean.
whp_python_incremental_sources()
{
    (
        git_cmd=$1
        source_dir=$2
        old_revision=$3
        new_revision=$4
        # A revision comparison cannot account for uncommitted source edits.
        dirty=$("$git_cmd" -C "$source_dir" status --porcelain --untracked-files=all) ||
            exit 1
        [ -z "$dirty" ] || exit 1
        [ "$old_revision" != "$new_revision" ] || exit 0
        "$git_cmd" -C "$source_dir" merge-base --is-ancestor \
            "$old_revision" "$new_revision" || exit 1
        # Only additions/deletions in explicitly non-build directories are safe.
        unusual=$("$git_cmd" -C "$source_dir" diff --no-renames \
            --name-only --diff-filter=CRTUXB "$old_revision" "$new_revision" --) ||
            exit 1
        [ -z "$unusual" ] || exit 1
        nonmodified=$("$git_cmd" -C "$source_dir" diff --no-renames \
            --name-only --diff-filter=AD "$old_revision" "$new_revision" --) ||
            exit 1
        while IFS= read -r path; do
            [ -n "$path" ] || continue
            case "$path" in
                *[!a-zA-Z0-9_./+-]*) exit 1 ;;
                Doc/*|Misc/NEWS.d/*|Tools/build/fortran/*) ;;
                *) exit 1 ;;
            esac
        done <<EOF_PATHS
$nonmodified
EOF_PATHS
        changes=$("$git_cmd" -C "$source_dir" diff --no-renames --name-only \
            "$old_revision" "$new_revision" --) || exit 1
        while IFS= read -r path; do
            [ -n "$path" ] || continue
            case "$path" in
                *[!a-zA-Z0-9_./+-]*) exit 1 ;;
                Doc/*|Misc/NEWS.d/*|Tools/build/fortran/*) ;;
                Lib/*.py)
                    [ -f "$source_dir/$path" ] && [ ! -L "$source_dir/$path" ] ||
                        exit 1
                    printf '%s\n' "$path" ;;
                *) exit 1 ;;
            esac
        done <<EOF_PATHS
$changes
EOF_PATHS
    )
}

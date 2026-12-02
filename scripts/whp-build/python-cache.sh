# SPDX-License-Identifier: GPL-2.0-or-later
# Only runtime/configuration failures should lead to a native rebuild.
# A pip-only problem must not fall through to compiler or configure work.
whp_python_cache_reuse()
{
    if [ "$python_clean" = 1 ]; then
        printf '%s\n' 'WHP Python rebuild reason: explicit clean request' >&2
    elif [ ! -f "$marker" ]; then
        printf '%s\n' 'WHP Python rebuild reason: no installed cache marker' >&2
    elif [ "$(cat "$marker")" != "$expected_marker" ]; then
        printf '%s\n' 'WHP Python rebuild reason: source or configuration identity changed' >&2
    elif ! python_core_usable "$cached_python" "$TOOLCHAIN_DIR"; then
        printf '%s\n' 'WHP Python rebuild reason: cached runtime failed health check' >&2
    else
        if ! ensure_pip "$cached_python"; then
            fail 'cached Python is usable but pip repair failed; refusing a native rebuild'
        fi
        return 0
    fi
    return 1
}

# Commit build-tree identity only after native Make succeeds. Installation
# and pip can be retried without discarding successfully compiled objects.
whp_python_record_compiled_tree()
{
    if [ "$python_retain_build" = 1 ]; then
        printf '%s\n' "$expected_build_identity" > "$WORK_DIR/.whp-build-identity" &&
            printf '%s\n' "$python_revision" > "$WORK_DIR/.whp-build-revision"
    fi
}

# CPython quarantines shared extensions that fail to import. Do not let
# install immediately relink those missing targets and repeat the failure.
whp_python_check_install_ready()
{
    (
        failed_modules=0
        for failed in Modules/*_failed.* build/lib.*/*_failed.*; do
            [ -f "$failed" ] || continue
            case "$failed" in
                *.so|*.sl|*.dll|*.dylib) ;;
                *) continue ;;
            esac
            original=${failed%_failed.*}.${failed##*_failed.}
            [ ! -s "$original" ] || continue
            printf 'error: Python extension failed validation: %s (quarantined as %s)\n' \
                "$original" "$failed" >&2
            failed_modules=1
        done
        [ "$failed_modules" = 0 ]
    )
}

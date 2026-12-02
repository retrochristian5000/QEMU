# SPDX-License-Identifier: GPL-2.0-or-later
# Resolve only optional POSIX host-tool features; keep PCbuild unchanged.
whp_python_optional_policy()
{
    python_readline=${WHP_PYTHON_READLINE:-auto}
    python_dbm=${WHP_PYTHON_DBM:-auto}
    python_zstd=${WHP_PYTHON_ZSTD:-auto}
    case "$python_zstd" in
        auto|yes|no) ;;
        *) fail 'WHP_PYTHON_ZSTD must be auto, yes, or no' ;;
    esac
    if [ "$build_mode" != posix ] && [ "$python_zstd" != auto ]; then
        fail 'explicit WHP_PYTHON_ZSTD selection requires the POSIX Python bootstrap'
    fi
    case "$python_readline" in
        auto)
            if [ "$build_mode" != posix ]; then
                python_readline=default
            elif [ -n "${WHP_PYTHON_READLINE_PREFIX:-}${LIBREADLINE_CFLAGS:-}${LIBREADLINE_LIBS:-}" ]; then
                [ -z "${LIBEDIT_CFLAGS:-}${LIBEDIT_LIBS:-}" ] ||
                    fail 'both Readline and libedit providers supplied; select WHP_PYTHON_READLINE explicitly'
                python_readline=readline
            elif [ -n "${LIBEDIT_CFLAGS:-}${LIBEDIT_LIBS:-}" ]; then
                python_readline=editline
            else
                python_readline=no
            fi ;;
        default|readline|editline|no) ;;
        *) fail 'WHP_PYTHON_READLINE must be auto, default, readline, editline, or no' ;;
    esac
    case "$python_dbm" in
        auto)
            if [ "$build_mode" != posix ] || [ -n "${GDBM_CFLAGS:-}${GDBM_LIBS:-}" ]; then
                python_dbm=default
            else
                python_dbm=no
            fi ;;
        default|no) ;;
        *) fail 'WHP_PYTHON_DBM must be auto, default, or no' ;;
    esac
    if [ "$build_mode" != posix ] && [ "$python_dbm" != default ]; then
        fail 'WHP_PYTHON_DBM=no requires the POSIX Python bootstrap'
    fi
}

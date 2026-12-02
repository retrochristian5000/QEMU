# SPDX-License-Identifier: GPL-2.0-or-later
# Resolve only optional POSIX host-tool features; keep PCbuild unchanged.
whp_python_optional_policy()
{
    python_readline=${WHP_PYTHON_READLINE:-auto}
    python_dbm=${WHP_PYTHON_DBM:-auto}
    python_sqlite3=${WHP_PYTHON_SQLITE3:-auto}
    case "$python_sqlite3" in
        auto|no) ;;
        *) fail 'WHP_PYTHON_SQLITE3 must be auto or no' ;;
    esac
    if [ "$build_mode" != posix ] && [ "$python_sqlite3" != auto ]; then
        fail 'WHP_PYTHON_SQLITE3=no requires the POSIX Python bootstrap'
    fi
    python_zstd=${WHP_PYTHON_ZSTD:-lean}
    case "$python_zstd" in
        lean)
            if [ "$build_mode" != posix ]; then
                python_zstd=auto
            elif [ -n "${LIBZSTD_CFLAGS:-}${LIBZSTD_LIBS:-}" ]; then
                python_zstd=yes
            else
                python_zstd=no
            fi ;;
        auto|yes|no) ;;
        *) fail 'WHP_PYTHON_ZSTD must be lean, auto, yes, or no' ;;
    esac
    python_curses=${WHP_PYTHON_CURSES:-lean}
    case "$python_curses" in
        lean)
            if [ "$build_mode" != posix ] ||
               [ -n "${CURSES_CFLAGS:-}${CURSES_LIBS:-}${PANEL_CFLAGS:-}${PANEL_LIBS:-}" ]; then
                python_curses=auto
            else
                python_curses=no
            fi ;;
        auto|ncursesw|ncurses|curses|no) ;;
        *) fail 'WHP_PYTHON_CURSES must be lean, auto, ncursesw, ncurses, curses, or no' ;;
    esac
    python_tcltk=${WHP_PYTHON_TCLTK:-lean}
    case "$python_tcltk" in
        lean)
            if [ "$build_mode" != posix ] ||
               [ -n "${TCLTK_CFLAGS:-}${TCLTK_LIBS:-}" ]; then
                python_tcltk=auto
            else
                python_tcltk=no
            fi ;;
        auto|no) ;;
        *) fail 'WHP_PYTHON_TCLTK must be lean, auto, or no' ;;
    esac
    if [ "$build_mode" != posix ] && { [ "$python_curses" != auto ] ||
        [ "$python_tcltk" != auto ]; }; then
        fail 'explicit curses or Tcl/Tk selection requires the POSIX Python bootstrap'
    fi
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

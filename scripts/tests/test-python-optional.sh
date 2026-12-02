#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
root=$(CDPATH= cd -P -- "$(dirname "$0")/../.." && pwd)
. "$root/scripts/whp-build/python-optional.sh"
fail() { printf '%s\n' "$*" >&2; exit 1; }
unset WHP_PYTHON_SQLITE3 WHP_PYTHON_READLINE WHP_PYTHON_DBM WHP_PYTHON_READLINE_PREFIX WHP_PYTHON_ZSTD WHP_PYTHON_CURSES WHP_PYTHON_TCLTK
unset LIBZSTD_CFLAGS LIBZSTD_LIBS CURSES_CFLAGS CURSES_LIBS PANEL_CFLAGS PANEL_LIBS TCLTK_CFLAGS TCLTK_LIBS
unset LIBREADLINE_CFLAGS LIBREADLINE_LIBS LIBEDIT_CFLAGS LIBEDIT_LIBS GDBM_CFLAGS GDBM_LIBS
build_mode=posix
whp_python_optional_policy
[ "$python_readline:$python_dbm" = no:no ]
(WHP_PYTHON_READLINE=default WHP_PYTHON_DBM=default; whp_python_optional_policy; [ "$python_readline:$python_dbm" = default:default ])
(WHP_PYTHON_READLINE=editline; whp_python_optional_policy; [ "$python_readline:$python_dbm" = editline:no ])
(WHP_PYTHON_READLINE_PREFIX=/native/readline; whp_python_optional_policy; [ "$python_readline" = readline ])
(LIBREADLINE_LIBS=-lreadline GDBM_LIBS=-lgdbm; whp_python_optional_policy; [ "$python_readline:$python_dbm" = readline:default ])
(LIBEDIT_LIBS=-ledit; whp_python_optional_policy; [ "$python_readline" = editline ])
(LIBEDIT_CFLAGS=-I/native/edit; whp_python_optional_policy; [ "$python_readline" = editline ])
if (LIBREADLINE_LIBS=-lreadline LIBEDIT_LIBS=-ledit; whp_python_optional_policy); then exit 1; fi
(WHP_PYTHON_READLINE=editline LIBREADLINE_LIBS=-lreadline LIBEDIT_LIBS=-ledit; whp_python_optional_policy; [ "$python_readline" = editline ])
(WHP_PYTHON_READLINE=readline LIBREADLINE_LIBS=-lreadline LIBEDIT_LIBS=-ledit; whp_python_optional_policy; [ "$python_readline" = readline ])
(WHP_PYTHON_READLINE=no WHP_PYTHON_DBM=no LIBREADLINE_LIBS=-lreadline GDBM_LIBS=-lgdbm; whp_python_optional_policy; [ "$python_readline:$python_dbm" = no:no ])
(build_mode=pcbuild; whp_python_optional_policy; [ "$python_readline:$python_dbm" = default:default ])
if (build_mode=pcbuild; WHP_PYTHON_DBM=no; whp_python_optional_policy); then exit 1; fi
if (WHP_PYTHON_READLINE=bad; whp_python_optional_policy); then exit 1; fi
if (WHP_PYTHON_DBM=bad; whp_python_optional_policy); then exit 1; fi
[ "$python_zstd:$python_curses:$python_tcltk" = no:no:no ]
(LIBZSTD_LIBS=-lzstd; whp_python_optional_policy; [ "$python_zstd" = yes ])
(CURSES_LIBS=-lncurses TCLTK_LIBS=-ltk; whp_python_optional_policy; [ "$python_curses:$python_tcltk" = auto:auto ])
(WHP_PYTHON_CURSES=ncursesw WHP_PYTHON_TCLTK=auto WHP_PYTHON_ZSTD=auto; whp_python_optional_policy; [ "$python_curses:$python_tcltk:$python_zstd" = ncursesw:auto:auto ])
(WHP_PYTHON_CURSES=no WHP_PYTHON_TCLTK=no CURSES_LIBS=-lncurses TCLTK_LIBS=-ltk; whp_python_optional_policy; [ "$python_curses:$python_tcltk" = no:no ])
(build_mode=pcbuild; whp_python_optional_policy; [ "$python_zstd:$python_curses:$python_tcltk" = auto:auto:auto ])
if (build_mode=pcbuild; WHP_PYTHON_CURSES=no; whp_python_optional_policy); then exit 1; fi
if (build_mode=pcbuild; WHP_PYTHON_TCLTK=no; whp_python_optional_policy); then exit 1; fi
if (WHP_PYTHON_CURSES=bad; whp_python_optional_policy); then exit 1; fi
if (WHP_PYTHON_TCLTK=bad; whp_python_optional_policy); then exit 1; fi
(WHP_PYTHON_ZSTD=yes; whp_python_optional_policy; [ "$python_zstd" = yes ])
(WHP_PYTHON_ZSTD=no; whp_python_optional_policy; [ "$python_zstd" = no ])
if (WHP_PYTHON_ZSTD=bad; whp_python_optional_policy); then exit 1; fi
if (build_mode=pcbuild; WHP_PYTHON_ZSTD=no; whp_python_optional_policy); then exit 1; fi
if (build_mode=pcbuild; WHP_PYTHON_ZSTD=yes; whp_python_optional_policy); then exit 1; fi
[ "$python_sqlite3" = auto ]
(WHP_PYTHON_SQLITE3=no; whp_python_optional_policy; [ "$python_sqlite3" = no ])
(WHP_PYTHON_SQLITE3=no LIBSQLITE3_LIBS=-lsqlite3; whp_python_optional_policy; [ "$python_sqlite3" = no ])
(build_mode=pcbuild; whp_python_optional_policy; [ "$python_sqlite3" = auto ])
if (WHP_PYTHON_SQLITE3=bad; whp_python_optional_policy); then exit 1; fi
if (build_mode=pcbuild; WHP_PYTHON_SQLITE3=no; whp_python_optional_policy); then exit 1; fi
printf '%s\n' 'optional Python dependency policy: passed'

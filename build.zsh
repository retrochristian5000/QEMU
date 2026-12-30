#!/usr/bin/env -S zsh -f
# SPDX-License-Identifier: GPL-2.0-or-later
# Native Zsh public launcher. Share the portable build policy without
# depending on /bin/sh to parse the first-stage launcher.
if [[ ${ZSH_EVAL_CONTEXT:-} != toplevel ]]; then
    print -u2 -r -- 'error: execute build.zsh rather than sourcing it'
    return 2
fi

emulate -R zsh
# :A resolves symbolic links and absolute paths using Zsh itself.
whp_zsh_entry=${0:A}
whp_zsh_root=${whp_zsh_entry:h}
if [[ ! -f "$whp_zsh_root/build.sh" ||
      ! -f "$whp_zsh_root/scripts/whp-build/shell-functions.sh" ]]; then
    print -u2 -r -- "error: QEMU Zsh entry does not resolve to a checkout: $whp_zsh_root"
    exit 1
fi

# Do not pass interactive startup hooks or shell-mode overrides to children.
# Executing ./build.zsh uses -f from the shebang; an explicit invocation
# should likewise use zsh -f. /etc/zshenv is still governed by Zsh.
unset ZDOTDIR ENV BASH_ENV POSIXLY_CORRECT SHELLOPTS BASHOPTS

# Zsh's native dialect is not POSIX sh. Emulate sh only for the shared
# launch policy; that policy explicitly selects child sh/Bash interpreters.
# Sourcing rather than spawning sh preserves this launcher as $0 so source
# refresh and PGO can re-enter the matching public launcher.
emulate -R sh
. "$whp_zsh_root/build.sh" "$@"

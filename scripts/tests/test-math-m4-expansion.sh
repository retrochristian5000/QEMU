#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Exercise pinned M4 source expansion and configure-time source provenance.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' 0
mkdir -p "$work/parent/export" "$work/checkout" "$work/build" "$work/bin"
git_commit() {
    git -C "$1" -c user.name=Test -c user.email=test@example.invalid \
        commit -q --allow-empty -m "$2"
}
git -C "$work/parent" init -q
git_commit "$work/parent" parent
git -C "$work/checkout" init -q
cp "$root/toolchains/mpc/m4/mpc.m4" "$work/checkout/macros.m4"
cat > "$work/checkout/configure.ac" <<'EOF'
AC_INIT([fixture],[1-dev])
AC_CONFIG_SRCDIR([configure.ac])
AC_PROG_CC
m4_include([macros.m4])
m4_define([MPC_CONFTEST], [sentinel])
MPC_COMPLEX_H
m4_if(m4_defn([MPC_CONFTEST]),[sentinel],[],[m4_fatal([macro scope leaked])])
VERSION=$PACKAGE_VERSION
MPC_GITVERSION
AC_MSG_NOTICE([RESULT=$GITVERSION|$MPC_HAVE_COMPLEX_H])
AC_OUTPUT
EOF
cat > "$work/bin/git" <<'EOF'
#!/bin/sh
printf '%s\n' called >> "$WHP_GIT_TRACE"
exit 99
EOF
chmod +x "$work/bin/git"
WHP_GIT_TRACE="$work/git-trace"
export WHP_GIT_TRACE
(cd "$work/checkout" && PATH="$work/bin:$PATH" autoconf && /bin/sh -n configure)
test ! -e "$WHP_GIT_TRACE"
git_commit "$work/checkout" one
first=$(git -C "$work/checkout" rev-parse --short HEAD)
run_configure() {
    (cd "$work/build" && /bin/sh ../checkout/configure >log &&
        grep -Fx "configure: RESULT=$1|1" log)
}
run_configure "$first"
git_commit "$work/checkout" two
second=$(git -C "$work/checkout" rev-parse --short HEAD)
test "$first" != "$second"
run_configure "$second"
cp "$work/checkout/configure" "$work/checkout/configure.ac" "$work/parent/export/"
(cd "$work/parent/export" && GIT="$work/bin/git" /bin/sh ./configure >log &&
    grep -Fx 'configure: RESULT=|1' log)
test ! -e "$WHP_GIT_TRACE"
GIT="$work/bin/git" run_configure ""
test -s "$WHP_GIT_TRACE"
rm "$WHP_GIT_TRACE"
sed 's/\[1-dev\]/[1]/' "$work/checkout/configure.ac" > "$work/release.ac"
mv "$work/release.ac" "$work/checkout/configure.ac"
(cd "$work/checkout" && autoconf)
GIT="$work/bin/git" run_configure ""
test ! -e "$WHP_GIT_TRACE"

# Exercise the actual MPFR M4 argument-presence expression in isolation.
mkdir "$work/old" "$work/new"
callback=$(grep -F 'm4_ifval([$1], [$1], [AC_DEFINE([HAVE_PTHREAD]' \
    "$root/toolchains/mpfr/m4/ax_pthread.m4")
write_callback_fixture() {
    printf '%s\n' 'AC_INIT([pthread-actions],[1])' \
        "AC_DEFUN([WHP_TEST],[$1])" \
        'WHP_TEST' 'WHP_TEST([AC_MSG_NOTICE([custom, action])])' 'AC_OUTPUT'
}
write_callback_fixture 'ifelse([$1],,[AC_DEFINE([HAVE_PTHREAD],[1],[Define if you have POSIX threads libraries and header files.])],[$1])' \
    > "$work/old/configure.ac"
# Strip leading indentation so that the comparison is about macro expansion.
callback=$(printf '%s\n' "$callback" | sed 's/^[[:space:]]*//')
write_callback_fixture "$callback" > "$work/new/configure.ac"
(cd "$work/old" && autoconf)
(cd "$work/new" && autoconf)
cmp "$work/old/configure" "$work/new/configure"
printf '%s\n' 'MPC/MPFR M4 expansion regression passed'

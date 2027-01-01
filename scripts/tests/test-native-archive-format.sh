#!/bin/sh
# Exercise the actual archive format helpers independently of the host OS.
set -eu
root=$(CDPATH= cd -P -- "$(dirname "$0")/../.." && pwd -P)
. "$root/scripts/whp-build/archive-format.sh"
work=$(mktemp -d)
work=$(CDPATH= cd -P -- "$work" && pwd -P)
trap 'rm -rf "$work"' 0
trap 'exit 1' HUP INT TERM
for name in '__.SYMDEF' '__.SYMDEF SORTED' '__.SYMDEF_64' '__.SYMDEF_64 SORTED'; do
    listing=$(printf '%s\nprobe.o' "$name")
    whp_archive_listing_valid "$listing" probe.o Darwin
    if whp_archive_listing_valid "$listing" probe.o Linux; then exit 1; fi
    if whp_archive_listing_valid "$listing
unexpected.o" probe.o Darwin; then exit 1; fi
done
printf 'abc' > "$work/original"
printf 'abc\n\n\n\n\n' > "$work/padded"
whp_archive_member_matches "$work/original" "$work/padded" Darwin
if whp_archive_member_matches "$work/original" "$work/padded" Linux; then exit 1; fi
for bad in 'abcX' 'abc\n' 'abc\n\n\n\n\n\n' 'aBc\n\n\n\n\n'; do
    printf '%b' "$bad" > "$work/bad"
    if whp_archive_member_matches "$work/original" "$work/bad" Darwin; then exit 1; fi
done
python3 - "$work" <<'PY'
import pathlib,struct,sys
root=pathlib.Path(sys.argv[1])
def member(name,data):
    h=(name.ljust(16)+'0'.ljust(12)+'0'.ljust(6)+'0'.ljust(6)+'644'.ljust(8)+str(len(data)).ljust(10)+'`\n').encode()
    return h+data+(b'\n' if len(data)%2 else b'')
def archive(name,data):
    return b'!<arch>\n'+member(name,data)+member('probe.o/',b'object')
for width in (4,8):
    code='I' if width==4 else 'Q'
    symbol=b'_whp_ranlib_probe\0'
    for sorted_ in (False,True):
        name='__.SYMDEF'+('_64' if width==8 else '')+(' SORTED' if sorted_ else '')
        raw=name.encode(); raw+=b'\0'*((-len(raw))%8)
        body=struct.pack('<'+code*4,2*width,0,8+60+len(raw)+4*width+len(symbol),len(symbol))+symbol
        (root/('bsd'+str(width)+str(sorted_))).write_bytes(archive('#1/'+str(len(raw)),raw+body))
(root/'gnu').write_bytes(archive('/',struct.pack('>II',1,8+60+8+len(b'whp_ranlib_probe\0'))+b'whp_ranlib_probe\0'))
(root/'unindexed').write_bytes(b'!<arch>\n'+member('probe.o/',b'whp_ranlib_probe\0'))
(root/'wrong-symbol').write_bytes(archive('/',struct.pack('>II',1,80)+b'unrelated\0'))
(root/'truncated').write_bytes((root/'gnu').read_bytes()[:74])
PY
for file in "$work"/bsd* "$work/gnu"; do
    whp_archive_index_has_symbol "$file" whp_ranlib_probe
done
for file in unindexed wrong-symbol truncated; do
    if whp_archive_index_has_symbol "$work/$file" whp_ranlib_probe; then
        echo "accepted invalid index: $file" >&2; exit 1
    fi
done
# Simulate a broken Apple provider without changing the actual SDK or PATH
# globally. Fallback still runs the real native compiler/archive/link probe.
fixture="$work/fixture"
mkdir -p "$fixture/seeds" "$fixture/scripts/whp-build" "$work/bad-tools" "$work/good tools"
cp "$root/seeds/ar.sh" "$root/seeds/ranlib.sh" "$fixture/seeds/"
cp "$root/scripts/whp-build/archive-format.sh" "$fixture/scripts/whp-build/"
real_cc=$(command -v cc)
real_ar=$(command -v ar)
real_ranlib=$(command -v ranlib)
cat > "$fixture/seeds/cc.sh" <<'SH'
#!/bin/sh
exec "$WHP_FIXTURE_CC" "$@"
SH
cat > "$fixture/scripts/whp-build/macos-developer-tools.sh" <<'SH'
whp_apple_find_tool() { printf '%s\n' "$WHP_FIXTURE_BAD/$1"; }
whp_apple_select_sdk() { test "${WHP_FIXTURE_BAD_SDK:-0}" = 0; }
whp_apple_require_macos_platform() { return 0; }
SH
for tool in ar ranlib; do
    printf '#!/bin/sh\nexit 42\n' > "$work/bad-tools/$tool"
done
cat > "$work/bad-tools/uname" <<'SH'
#!/bin/sh
case "$1" in -s) echo Darwin;; *) exec /usr/bin/uname "$@";; esac
SH
cat > "$work/good tools/ar" <<'SH'
#!/bin/sh
exec "$WHP_FIXTURE_AR" "$@"
SH
cat > "$work/good tools/ranlib" <<'SH'
#!/bin/sh
exec "$WHP_FIXTURE_RANLIB" "$@"
SH
chmod +x "$work/bad-tools/"* "$work/good tools/"*
(
    unset WHP_AR_SEED AR_FOR_BUILD WHP_RANLIB_SEED RANLIB_FOR_BUILD
    export WHP_FIXTURE_CC="$real_cc" WHP_FIXTURE_AR="$real_ar" WHP_FIXTURE_RANLIB="$real_ranlib"
    export WHP_FIXTURE_BAD="$work/bad-tools"
    export PATH="$work/bad-tools:$work/good tools:$PATH"
    ar=$(sh "$fixture/seeds/ar.sh" --print-seed 2>"$work/ar.err")
    [ "$ar" = "$work/good tools/ar" ]
    ranlib=$(WHP_AR_SEED="$ar" sh "$fixture/seeds/ranlib.sh" --print-seed 2>"$work/ranlib.err")
    [ "$ranlib" = "$work/good tools/ranlib" ]
    grep -Fq 'checking installed alternatives' "$work/ar.err"
    grep -Fq 'checking installed alternatives' "$work/ranlib.err"
    if WHP_FIXTURE_BAD_SDK=1 sh "$fixture/seeds/ar.sh" --print-seed >"$work/err" 2>&1; then exit 1; fi
    if WHP_AR_SEED="$work/bad-tools/ar" sh "$fixture/seeds/ar.sh" --print-seed >"$work/err" 2>&1; then exit 1; fi
)
echo 'Darwin archive metadata, strict padding, real index and automatic native fallback: PASS'

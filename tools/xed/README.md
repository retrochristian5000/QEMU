# Intel XED runtime observer

This optional runtime integration adds `-d xed` to x86 TCG. Both
translators emit a record immediately after ordinary instruction decoding,
before the instruction end is published. The observer consumes the mode,
stack width, linear PC, decoded length and already-consumed bytes. It does
not reread guest memory or execute guest instructions. Original 8086
decoding and unusual real-mode defaults are excluded.

The XED observer is a separate Apache-2.0 executable, not linked into
GPLv2 QEMU. It requires no plugin or test guest. The normal build is
unchanged; even `-d all` does not opt in.

Build from the source root (Unix-like hosts):

    tools/xed/build-observer.sh build/xed-runtime

The script fetches only the explicitly requested dependency repositories,
checks exact commit IDs, and does not overwrite existing checkouts. Set
`XED_KIT` to use an independently installed host-compatible static kit.
`CC`, `PYTHON` and `JOBS` can be set explicitly. The default pins are:

- [XED v2026.08.23](https://github.com/intelxed/xed/commit/0bcb6237345c5066726dcc08b3d87928df3b5b26)
- [mbuild v2026.08.23](https://github.com/intelxed/mbuild/commit/1b437e409221a2b5703b4d8896baa20d43e4ba1a)

For build details see https://intelxed.github.io/build-manual/.
Native Darwin arm64 kit availability must be verified independently.

For an existing guest, add `-accel tcg -d xed -D xed-runtime.log` to
the normal QEMU invocation, optionally restricting the address range with
`-dfilter`. Then run:

    build/xed-runtime/xed-observer < xed-runtime.log

The observer can also consume a live stream via the emulator's stderr
when `-D` is omitted, but logs and guest output sharing stderr should be
considered when choosing the transport. Each record is self-describing
so firmware mode switches do not require separate runs. Decode errors or
length differences are diagnostic candidates, not proof of a TCG bug:
faulting instructions, vendor extensions and CPU feature availability
are not modeled by this comparison. Missing bytes are reported separately.
No records, malformed records, unavailable bytes or candidates produce
a nonzero observer exit status. QEMU retains all execution authority.

The existing standalone XED tests and address generation checks are
unchanged. No direct library linking or guest-semantic changes are made.

License background:
https://www.gnu.org/licenses/license-compatibility.html

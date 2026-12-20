#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Native Perl seed tests without rebuilding Perl or Autotools."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
ADAPTER = ROOT / "seeds/perl.sh"


def run(env, *args):
    return subprocess.run(
        ["/bin/sh", str(ADAPTER), *args],
        env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        check=False, timeout=15,
    )


def fake(path: Path, *, output: str = "whp-perl-ok", rc: int = 0,
         autotools_output: str = "whp-perl-autotools-ok", autotools_rc: int = 0):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        "#!/bin/sh\n"
        'case "$1" in\n'
        '  --whp-perl-adapter-probe) exit 2;;\n'
        '  -e) case "$2" in\n'
        '    *whp-perl-autotools-ok*) printf "%s\\n" "' + autotools_output
        + '"; exit ' + str(autotools_rc) + ';;\n'
        '    *) printf "%s\\n" "' + output + '"; exit ' + str(rc) + ';;\n'
        '  esac;;\n'
        '  *) printf "forward:%s\\n" "$1";;\n'
        'esac\n',
        encoding="utf-8",
    )
    path.chmod(0o755)


def check():
    with tempfile.TemporaryDirectory(prefix="whp-perl-seed-") as directory:
        root = Path(directory)
        good = root / "bin" / "perl"
        bad = root / "bad"
        fake(good)
        fake(bad, output="wrong")
        env = {**os.environ, "PATH": str(root / "bin") + os.pathsep
               + "/usr/bin:/bin"}
        env.pop("PERL", None)
        env.pop("WHP_PERL_SEED", None)

        result = run(env, "--print-seed")
        assert result.returncode == 0, result.stderr
        assert result.stdout.strip() == str(good)
        assert run(env, "--check").returncode == 0
        assert run(env, "--print-autotools-seed").stdout.strip() == str(good)
        assert run(env, "--help").stdout.strip() == "forward:--help"

        # An interpreter may pass the root version check while its
        # Autotools module installation is incomplete.
        fake(bad, autotools_output="WHP Autotools Perl module Errno: missing",
             autotools_rc=42)
        limited = dict(env, WHP_PERL_SEED=str(bad))
        assert run(limited, "--print-seed").returncode == 0
        rejected = run(limited, "--print-autotools-seed")
        assert rejected.returncode != 0
        assert "Autotools Perl module preflight failed" in rejected.stderr
        assert "Errno" in rejected.stderr
        fake(bad, output="wrong")

        # On hosts with a complete system Perl, a partial PATH interpreter
        # may seed Perl itself but must not block Autotools.
        system = "/usr/bin/perl"
        if os.access(system, os.X_OK):
            system_probe = run(dict(env, PERL=system), "--print-autotools-seed")
            if system_probe.returncode == 0:
                fake(good, autotools_rc=42,
                     autotools_output="WHP Autotools Perl module Errno: missing")
                assert run(env, "--print-seed").stdout.strip() == str(good)
                fallback = run(env, "--print-autotools-seed")
                assert fallback.returncode == 0, fallback.stderr
                assert fallback.stdout.strip() == system
                assert not fallback.stderr, fallback.stderr

        # The adapter must honor an explicit executable rather than silently
        # falling through to the otherwise usable Perl on PATH.
        invalid = dict(env, WHP_PERL_SEED=str(bad))
        assert run(invalid, "--print-seed").returncode != 0
        missing = dict(env, PERL=str(root / "missing"))
        assert run(missing, "--print-seed").returncode != 0
        recursive = dict(env, WHP_PERL_SEED=str(ADAPTER))
        assert run(recursive, "--print-seed").returncode != 0

        fake(bad, rc=7)
        assert run(dict(env, WHP_PERL_SEED=str(bad)),
                   "--print-seed").returncode != 0
        assert run(dict(env, WHP_PERL_SEED="perl -w"),
                   "--print-seed").returncode != 0

        # Exercise the selected interpreter itself when present. This is not
        # required on machines running the hermetic adapter fixture.
        native = shutil.which("perl")
        if native:
            actual = dict(env, WHP_PERL_SEED=native)
            assert run(actual, "--print-seed").returncode == 0
            # Native seed must ignore external startup code and library paths.
            injected = dict(actual, PERL5OPT="-MNoSuchWHPBootstrapModule",
                            PERL5LIB=str(root / "unrelated-perl-lib"))
            checked = run(injected, "--print-seed")
            assert checked.returncode == 0, checked.stderr
            assert checked.stdout.strip() == native
            qualified = run(injected, "--print-autotools-seed")
            assert qualified.returncode == 0, qualified.stderr
            assert qualified.stdout.strip() == native
            forwarded = run(injected, "-e", 'print "native-perl-ok\\n";')
            assert forwarded.returncode == 0, forwarded.stderr
            assert forwarded.stdout.strip() == "native-perl-ok"

    print("WHP Perl seed execution and override contracts: verified")


if __name__ == "__main__":
    check()

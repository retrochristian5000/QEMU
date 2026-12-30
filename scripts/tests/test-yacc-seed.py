#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Focused native Yacc/Bison seed admission and forwarding tests."""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SEED = ROOT / "seeds" / "yacc.sh"
POWERPC = ROOT / "scripts" / "bootstrap-powerpc-toolchain-git.bash"


def invoke(arguments, env):
    return subprocess.run(
        ["/bin/sh", str(SEED), *arguments],
        env=env, capture_output=True, text=True, check=False,
    )


def fake_bison(path, banner="bison (GNU Bison) 3.8.2"):
    path.write_text(
        "#!/bin/sh\n"
        "case \"$1\" in\n"
        f"    --version) printf '%s\\n' '{banner}'; exit 0 ;;\n"
        "    --whp-yacc-adapter-probe) exit 2 ;;\n"
        "esac\n"
        "printf 'forwarded:%s\\n' \"$*\"\n",
        encoding="utf-8",
    )
    path.chmod(0o755)


with tempfile.TemporaryDirectory(prefix="whp-yacc-seed-") as temporary:
    root = Path(temporary)
    good = root / "bison-good"
    fake_bison(good)
    env = {**os.environ, "WHP_YACC_SEED": str(good)}
    for key in ("YACC", "BISON", "WHP_BISON_SEED"):
        env.pop(key, None)

    result = invoke(["--print-seed"], env)
    assert result.returncode == 0, result.stderr
    assert result.stdout.strip() == str(good)
    result = invoke(["--check"], env)
    assert result.returncode == 0, result.stderr
    assert "WHP Yacc seed (Bison):" in result.stdout
    result = invoke(["--defines=x.h", "grammar.y"], env)
    assert result.returncode == 0, result.stderr
    assert "forwarded:--defines=x.h grammar.y" in result.stdout

    old = root / "old-bison"
    fake_bison(old, "bison (GNU Bison) 2.3")
    result = invoke(["--print-seed"], {**env, "WHP_YACC_SEED": str(old)})
    assert result.returncode != 0
    assert "WHP_YACC_SEED" in result.stderr

    fake = root / "legacy-yacc"
    fake_bison(fake, "yacc 3.8.2")
    result = invoke(["--print-seed"], {**env, "WHP_YACC_SEED": str(fake)})
    assert result.returncode != 0

    result = invoke(["--print-seed"], {**env, "WHP_YACC_SEED": "bison bad"})
    assert result.returncode != 0

    result = invoke(["--print-seed"], {**env, "WHP_YACC_SEED": str(root / "missing")})
    assert result.returncode != 0

    # Source checkouts may lose executable mode; a self-reference must still
    # be rejected when the adapter is executable on PATH.
    copy = root / "yacc-adapter"
    shutil.copyfile(SEED, copy)
    copy.chmod(0o755)
    result = invoke(["--print-seed"], {**env, "WHP_YACC_SEED": str(copy)})
    assert result.returncode != 0

    # YACC without WHP override remains an explicit, validated selection.
    result = invoke(
        ["--print-seed"],
        {**env, "WHP_YACC_SEED": "", "YACC": str(good)},
    )
    assert result.returncode == 0, result.stderr
    assert result.stdout.strip() == str(good)

    result = invoke(
        ["--print-seed"],
        {**env, "WHP_YACC_SEED": "", "YACC": f"{good} -y"},
    )
    assert result.returncode == 0, result.stderr
    assert result.stdout.strip() == str(good)
    result = invoke(
        ["--print-seed"],
        {**env, "WHP_YACC_SEED": "", "YACC": f"{good} -y -d"},
    )
    assert result.returncode != 0

    # Bison-specific overrides use the same validated provider.
    for key in ("WHP_BISON_SEED", "BISON"):
        result = invoke(["--print-bison"], {**env, "WHP_YACC_SEED": "", key: str(good)})
        assert result.returncode == 0, result.stderr
        assert result.stdout.strip() == str(good)
        rejected = invoke(["--print-bison"], {**env, "WHP_YACC_SEED": "", key: str(old)})
        assert rejected.returncode != 0
        assert key in rejected.stderr
    direct = subprocess.run(
        ["/bin/sh", str(SEED.with_name("bison.sh")), "--print-bison"],
        env=env, capture_output=True, text=True, check=True)
    assert direct.stdout.strip() == str(good)

    flex = root / "flex-good"
    flex.write_text(
        "#!/bin/sh\n"
        'case "$1" in\n'
        '    --version) printf "flex 2.6.4\\n"; exit 0 ;;\n'
        '    --whp-flex-adapter-probe) exit 2 ;;\n'
        'esac\n'
        'printf "lexer:%s\\n" "$*"\n', encoding="utf-8")
    flex.chmod(0o755)
    flex_seed = SEED.with_name("flex.sh")
    for key in ("WHP_FLEX_SEED", "FLEX", "WHP_LEX_SEED", "LEX"):
        flex_env = {k: v for k, v in env.items()
                    if k not in ("WHP_FLEX_SEED", "FLEX", "WHP_LEX_SEED", "LEX")}
        flex_env[key] = str(flex)
        selected = subprocess.run(
            ["/bin/sh", str(flex_seed), "--print-flex"], env=flex_env,
            capture_output=True, text=True, check=True)
        assert selected.stdout.strip() == str(flex)
        rejected = subprocess.run(
            ["/bin/sh", str(flex_seed), "--print-seed"],
            env={**flex_env, key: str(fake)}, capture_output=True, text=True)
        assert rejected.returncode != 0 and key in rejected.stderr
    env["WHP_FLEX_SEED"] = str(flex)

    # Both GNU lanes must pass Yacc mode only through YACC.
    for bootstrap in (POWERPC, ROOT / "scripts/bootstrap-powerpc-toolchain.bash"):
        lines = bootstrap.read_text(encoding="utf-8").splitlines()
        start = next(i for i, line in enumerate(lines)
                     if 'BISON="$(/bin/sh "$SEEDS_DIR/yacc.sh" --print-seed)"' in line)
        commands = "\n".join(line.strip() for line in lines[start:start + 6])
        result = subprocess.run(
            ["/bin/sh", "-ec", commands + '\n"$BISON" grammar.y\n$YACC -d grammar.y\n"$FLEX" scan.l\n"$LEX" scan.l'],
            env={**env, "SEEDS_DIR": str(SEED.parent)},
            capture_output=True, text=True, check=False,
        )
        assert result.returncode == 0, result.stderr
        assert result.stdout.splitlines() == [
            "forwarded:grammar.y", "forwarded:-y -d grammar.y",
            "lexer:scan.l", "lexer:scan.l",
        ]

    # A keg-only Homebrew Bison can be selected without linking it into PATH.
    prefix = root / "brew-prefix"
    installed = prefix / "opt/bison/bin/bison"
    installed.parent.mkdir(parents=True)
    fake_bison(installed)
    brew = prefix / "bin/brew"
    brew.parent.mkdir(parents=True)
    brew.write_text(
        "#!/bin/sh\n"
        'case "$1" in\n'
        '  --whp-brew-adapter-probe) exit 2 ;;\n'
        '  --version) printf "Homebrew 5.2.0\\n" ;;\n'
        '  --prefix)\n'
        '    if [ "$#" -eq 1 ]; then printf "%s\\n" "$HOMEBREW_PREFIX"; exit 0; fi\n'
        '    if [ "$2" = --installed ] && [ "$3" = bison ]; then\n'
        '      printf "%s\\n" "$HOMEBREW_PREFIX/opt/bison"; exit 0\n'
        '    fi\n'
        '    exit 2 ;;\n'
        '  *) exit 2 ;;\n'
        'esac\n',
        encoding="utf-8",
    )
    brew.chmod(0o755)
    uname = root / "uname"
    uname.write_text("#!/bin/sh\nprintf 'Darwin\n'", encoding="utf-8")
    uname.chmod(0o755)
    brew_env = os.environ.copy()
    for key in ("WHP_YACC_SEED", "YACC", "WHP_BISON_SEED", "BISON", "WHP_HOMEBREW_BREW"):
        brew_env.pop(key, None)
    brew_env.update({
        "PATH": f"{root}:{prefix / 'bin'}:/usr/bin:/bin",
        "HOMEBREW_PREFIX": str(prefix),
        "WHP_BREW_SEED": str(brew),
        "WHP_MACOS_DEPENDENCY_PROVIDER": "homebrew",
    })
    selected = invoke(["--print-seed"], brew_env)
    assert selected.returncode == 0, selected.stderr
    assert selected.stdout.strip() == str(installed)
    selected = invoke(["--print-seed"],
                      {**brew_env, "WHP_MACOS_DEPENDENCY_PROVIDER": "macports"})
    assert selected.returncode != 0 or selected.stdout.strip() != str(installed)

print("Yacc seed: native Bison admission and forwarding verified")

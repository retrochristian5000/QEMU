#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Validate WHP-owned POSIX sh versus GNU Bash interpreter boundaries.

This is an L1 syntax/contract check, not a claim of full cross-host runtime
portability. Upstream QEMU scripts not owned by the WHP shell inventory are
deliberately outside this test.
"""

from __future__ import annotations

import os
import pathlib
import re
import shutil
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[2]
INVENTORY = ROOT / "scripts/whp-build/shell-inventory.bash"


def inventory_paths(text: str, variable: str) -> list[pathlib.Path]:
    match = re.search(rf"^{variable}=\(\n(.*?)^\)", text, re.M | re.S)
    if not match:
        raise RuntimeError(f"missing inventory: {variable}")
    paths = re.findall(r'"\$SOURCE_DIR/([^"\n]+)"', match.group(1))
    if not paths:
        raise RuntimeError(f"empty inventory: {variable}")
    return [ROOT / path for path in paths]


def syntax_check(interpreter: str, path: pathlib.Path, *options: str) -> None:
    result = subprocess.run(
        [interpreter, *options, "-n", str(path)],
        env={key: value for key, value in os.environ.items()
             if key not in {"BASH_ENV", "ENV", "ZDOTDIR", "SHELLOPTS", "BASHOPTS",
                            "POSIXLY_CORRECT"}},
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if result.returncode:
        raise RuntimeError(
            f"{path.relative_to(ROOT)} is not valid {interpreter} syntax: "
            f"{result.stderr.strip() or result.stdout.strip()}"
        )


def mask_single_quoted_posix_literals(source: str) -> str:
    """Blank literal string data while retaining original line positions.

    A POSIX seed may pass a *quoted* program to Bash or Zsh with -c. Its
    language-specific tokens are data to the outer /bin/sh, not Bash syntax
    accidentally executed by the POSIX launcher. Preserve double-quoted
    shell expansions for separate checks instead of stripping every quote.
    """
    output = []
    single = False
    double = False
    escaped = False
    comment = False

    for index, char in enumerate(source):
        if char == "\n":
            output.append("\n")
            comment = False
            escaped = False
            continue
        if comment:
            output.append(" ")
            continue
        if single:
            if char == "'":
                single = False
            output.append(" ")
            continue
        if escaped:
            output.append(char)
            escaped = False
            continue
        if char == "\\":
            output.append(char)
            escaped = True
            continue
        if char == '"':
            double = not double
            output.append(char)
            continue
        if char == "'" and not double:
            single = True
            output.append(" ")
            continue
        if char == "#" and not double and (
            index == 0 or source[index - 1].isspace()
        ):
            comment = True
            output.append(" ")
            continue
        output.append(char)
    return "".join(output)


def main() -> int:
    sh = "/bin/sh" if pathlib.Path("/bin/sh").is_file() else None
    dash = shutil.which("dash")
    bash = shutil.which("bash")
    if not sh or not bash:
        raise RuntimeError("shell-dialect test requires host sh and GNU Bash")

    inventory = INVENTORY.read_text(encoding="utf-8")
    posix = inventory_paths(inventory, "WHP_POSIX_BUILD_SCRIPTS")
    bash_files = inventory_paths(inventory, "WHP_BASH_BUILD_SCRIPTS")
    zsh_files = inventory_paths(inventory, "WHP_ZSH_BUILD_SCRIPTS")
    zsh = shutil.which("zsh")

    # Early bootstrap Git parsing must never field-split attacker-controlled
    # ls-tree output; ranlib must resolve symlinked seed launchers just as ar.
    git_helper = (ROOT / "scripts/whp-build/shell-functions.sh").read_text(
        encoding="utf-8"
    )
    if "set -- $whp_entry" in git_helper:
        raise RuntimeError("unsafe gitlink word splitting in POSIX bootstrap")
    if "whp_header=${whp_entry%%" not in git_helper:
        raise RuntimeError("gitlink header parsing is missing")
    ranlib_seed = (ROOT / "seeds/ranlib.sh").read_text(encoding="utf-8")
    if 'while [ -L "$entry" ]; do' not in ranlib_seed:
        raise RuntimeError("ranlib seed does not resolve symlink launchers")

    # Every seed is a POSIX launcher even if a newly added seed has not yet
    # been added to the hand-maintained build entrypoint inventory.
    seeds = sorted((ROOT / "seeds").glob("*.sh"))
    modules = sorted((ROOT / "scripts/whp-build").glob("*.sh"))
    posix = sorted(set(posix + seeds + modules +
                       [ROOT / "scripts/tests/test-python-library-inputs.sh"]))

    # Seeds are first-stage POSIX programs, not containers for Bash-specific
    # commands. Reject obvious Bash tokens that some sh parsers accept at -n
    # time but fail to execute (notably [[ ]] and array expansions).
    bash_extensions = (
        re.compile(r"(^|\s)\[\[\s"),
        re.compile(r"(^|\s)(?:source|local|declare|shopt|mapfile|readarray)\s+"),
        re.compile(r"<<<"),
        re.compile(r"\$\{[^}]+\[@\]\}"),
        re.compile(r"(^|\s)set\s+[-+]o\s+pipefail"),
    )
    # The Bash/Zsh feature smoke programs in seeds/bash.sh and seeds/zsh.sh
    # are *single-quoted arguments* passed to a child shell, not POSIX syntax.
    # Keep rejecting these tokens if they appear outside a literal.
    fixture = "value=$(bash -c '[[ -n child ]]')\n[[ -n outer ]]\n"
    fixture_lines = mask_single_quoted_posix_literals(fixture).splitlines()
    if len(fixture_lines) != 2 or any(
        pattern.search(fixture_lines[0]) for pattern in bash_extensions
    ) or not bash_extensions[0].search(fixture_lines[1]):
        raise RuntimeError("POSIX literal masking must preserve real Bash misuse")

    for seed in seeds:
        for number, line in enumerate(
            mask_single_quoted_posix_literals(
                seed.read_text(encoding="utf-8")
            ).splitlines(), 1
        ):
            if line.lstrip().startswith("#"):
                continue
            if any(pattern.search(line) for pattern in bash_extensions):
                raise RuntimeError(
                    f"{seed.relative_to(ROOT)}:{number}: "
                    "Bash-specific syntax in a POSIX seed"
                )

    for path in posix:
        if not path.is_file() or path.suffix != ".sh":
            raise RuntimeError(f"missing/non-sh POSIX shell script: {path}")
        first = path.read_text(encoding="utf-8").splitlines()[0]
        # A sourced module may have comments instead of a shebang. Scripts
        # that declare an interpreter must declare POSIX sh, never Bash.
        if first.startswith("#!") and first != "#!/bin/sh":
            raise RuntimeError(
                f"{path.relative_to(ROOT)} declares a non-POSIX interpreter: {first}"
            )
        syntax_check(sh, path)
        if dash and pathlib.Path(dash).resolve() != pathlib.Path(sh).resolve():
            syntax_check(dash, path)

    for path in bash_files:
        if not path.is_file() or path.suffix != ".bash":
            raise RuntimeError(f"missing/non-bash Bash implementation: {path}")
        first = path.read_text(encoding="utf-8").splitlines()[0]
        if first.startswith("#!") and not (
            first == "#!/bin/bash" or first == "#!/usr/bin/env bash"
        ):
            raise RuntimeError(
                f"{path.relative_to(ROOT)} declares a non-Bash interpreter: {first}"
            )
        syntax_check(bash, path)

    for path in zsh_files:
        if not path.is_file() or path.suffix != ".zsh":
            raise RuntimeError(f"missing/non-Zsh build launcher: {path}")
        if path.read_text(encoding="utf-8").splitlines()[0] != "#!/bin/zsh -f":
            raise RuntimeError(f"{path} must select native Zsh without user startup")
        if zsh:
            syntax_check(zsh, path, "-f")

    print(
        f"WHP shell dialects: {len(posix)} POSIX .sh and "
        f"{len(bash_files)} Bash .bash and {len(zsh_files)} Zsh .zsh entry contracts verified"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

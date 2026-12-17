# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise QAPI include paths through the public code generator."""

from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]

with tempfile.TemporaryDirectory(prefix="qapi-include-paths-") as tmp:
    work = Path(tmp)
    src = work / "schema"
    build = work / "build"
    src.mkdir()
    build.mkdir()
    (src / "defs.json").write_text(
        "{ 'struct': 'PathFixture', 'data': { 'value': 'str' } }\n",
        encoding="utf-8",
    )
    (src / "alias.json").symlink_to("defs.json")
    root = src / "root.json"
    command = [sys.executable, str(ROOT / "scripts/qapi-gen.py"),
               "-o", "gen", "../schema/root.json"]

    for first, second in (("defs", "alias"), ("alias", "defs")):
        root.write_text(
            f"{{ 'include': '{first}.json' }}\n"
            f"{{ 'include': '{second}.json' }}\n",
            encoding="utf-8",
        )
        result = subprocess.run(
            command, cwd=build, text=True, capture_output=True, timeout=15,
        )
        assert result.returncode == 0, result.stderr
        definitions = build / f"gen/qapi-types-{first}.h"
        assert "struct PathFixture {" in definitions.read_text(encoding="utf-8")
        assert not (build / f"gen/qapi-types-{second}.h").exists()
        for generated in (build / "gen").iterdir():
            generated.unlink()

    (src / "self.json").symlink_to("root.json")
    root.write_text("{ 'include': 'self.json' }\n", encoding="utf-8")
    result = subprocess.run(
        command, cwd=build, text=True, capture_output=True, timeout=15,
    )
    assert result.returncode == 1, (result.returncode, result.stderr)
    assert "root.json:1: inclusion loop for self.json" in result.stderr
    assert "In file included from" not in result.stderr, result.stderr

print("QAPI include paths: aliases deduplicate and cycles are diagnosed")

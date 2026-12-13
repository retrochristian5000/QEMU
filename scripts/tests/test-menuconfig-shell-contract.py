#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""POSIX menuconfig argument and schema-field parsing regressions."""

import os
import stat
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CONFIG = ROOT / "scripts/whp-config/config.py"
SHELL_MENU = ROOT / "scripts/whp-config/menuconfig.sh"
SCHEMA = ROOT / "scripts/whp-config/menu-options.def"


def run(shell: Path, config: Path, cwd: Path, *args: str,
        input_text: str = "", env=None):
    return subprocess.run(
        ["/bin/sh", str(shell), str(config), *args],
        cwd=cwd, input=input_text, text=True, env=env,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        check=False, timeout=15,
    )


def check():
    subprocess.run(["/bin/sh", "-n", str(SHELL_MENU)], check=True)
    with tempfile.TemporaryDirectory(prefix="whp-menu-shell-") as tmp:
        root = Path(tmp)
        shell = root / "menuconfig.sh"
        schema = root / "menu-options.def"
        original = SCHEMA.read_text(encoding="utf-8")
        shell.write_text(SHELL_MENU.read_text(encoding="utf-8"),
                         encoding="utf-8")
        # A label containing a glob is valid data. Its matching filenames
        # must never turn the label into extra shell positional parameters.
        lines = original.splitlines()
        assert lines[1].startswith("BUILD_QEMU_IMG|")
        fields = lines[1].split("|")
        fields[2] = "qemu-img *"
        lines[1] = "|".join(fields)
        schema.write_text("\n".join(lines) + "\n", encoding="utf-8")
        (root / "qemu-img first").write_text("")
        (root / "qemu-img second").write_text("")
        config = root / ".whpconfig"

        result = run(shell, config, root, input_text="1\ns\nq\n")
        assert result.returncode == 0, result.stderr
        saved = config.read_text(encoding="utf-8")
        assert "BUILD_QEMU_IMG=n\n" in saved, saved
        assert "WHP_CONFIG_VERSION=3\n" in saved, saved
        assert "Changed qemu-img *: y -> n" in result.stdout, result.stdout

        # The old fallback could overwrite and delete an unrelated file
        # using the predictable '.tmp.$' suffix. Preserve that file.
        legacy_save = config.with_name(config.name + ".tmp.$")
        legacy_save.write_text("unrelated data\n", encoding="utf-8")
        scratch = root / "shared scratch space"
        scratch.mkdir()
        secured = run(
            shell, config, root, input_text="s\nq\n",
            env={**os.environ, "TMPDIR": str(scratch)},
        )
        assert secured.returncode == 0, secured.stderr
        assert legacy_save.read_text(encoding="utf-8") == "unrelated data\n"
        assert stat.S_IMODE(config.stat().st_mode) == 0o600
        assert list(scratch.iterdir()) == [], list(scratch.iterdir())

        # A second positional argument must not be silently discarded.
        invalid = run(shell, config, root, "--dump", "--unrecognized")
        assert invalid.returncode == 2, invalid
        assert "only --dump" in invalid.stderr, invalid.stderr
        assert not config.with_name(config.name + ".tmp").exists()

        dump = run(shell, config, root, "--dump")
        assert dump.returncode == 0, dump.stderr
        assert "BOOTSTRAP_GAWK" in dump.stdout, dump.stdout

        # Filtering must retain global option numbers, so a selection made
        # from a short list changes the same setting as the full menu.
        tsan_number = next(
            index for index, line in enumerate(original.splitlines())
            if line.startswith("QEMU_TSAN|")
        )
        filtered = run(
            shell, config, root,
            input_text=f"f\nQEMU_TSAN\n{tsan_number}\ns\nq\n",
        )
        assert filtered.returncode == 0, filtered.stderr
        assert "QEMU_TSAN=y\n" in config.read_text(encoding="utf-8")
        assert "Changed ThreadSanitizer: n -> y" in filtered.stdout
        short_menu = filtered.stdout.split("Filter: QEMU_TSAN (a=show all)", 1)[1]
        assert "QEMU_TSAN" in short_menu, short_menu
        assert "QEMU_HOST_PGO" not in short_menu, short_menu

        missing = run(
            shell, config, root, input_text="f\nno-such-menu-entry\nq\n",
        )
        assert missing.returncode == 0, missing.stderr
        assert "No options match: no-such-menu-entry" in missing.stdout

        # AWK -v interprets escape sequences in user-provided strings.
        # Both filters and enum choices must preserve literal backslashes.
        literal_filter = r"\t"
        escaped = run(shell, config, root,
                      input_text=f"f\n{literal_filter}\nq\n")
        assert escaped.returncode == 0, escaped.stderr
        assert f"No options match: {literal_filter}" in escaped.stdout
        assert "No options match: \t" not in escaped.stdout

        schema_lines = schema.read_text(encoding="utf-8").splitlines()
        lto_number = next(
            index for index, line in enumerate(schema_lines)
            if line.startswith("QEMU_HOST_LTO|")
        )
        lto_fields = schema_lines[lto_number].split("|")
        lto_fields[5] = r"auto,thin\test,full"
        schema_lines[lto_number] = "|".join(lto_fields)
        schema.write_text("\n".join(schema_lines) + "\n", encoding="utf-8")
        config.write_text("WHP_CONFIG_VERSION=3\nQEMU_HOST_LTO=auto\n",
                          encoding="utf-8")
        literal_choice = run(shell, config, root,
                             input_text=f"{lto_number}\nq\ny\n")
        assert literal_choice.returncode == 0, literal_choice.stderr
        assert r"Changed Link-time optimization: auto -> thin\test" in literal_choice.stdout
        schema.write_text("\n".join(lines) + "\n", encoding="utf-8")

        # A checked all-target selector collapses, but never overwrites,
        # the per-target values. Hidden entries cannot be edited by number.
        all_number = next(
            index for index, line in enumerate(original.splitlines())
            if line.startswith("BUILD_QEMU_SYSTEM_ALL|")
        )
        i386_number = next(
            index for index, line in enumerate(original.splitlines())
            if line.startswith("BUILD_QEMU_SYSTEM_I386|")
        )
        config.write_text(
            "WHP_CONFIG_VERSION=3\n"
            "BUILD_QEMU_SYSTEM_ALL=n\n"
            "BUILD_QEMU_SYSTEM_I386=n\n"
            "BUILD_QEMU_SYSTEM_PPC=n\n"
            "BUILD_QEMU_SYSTEM_SPARC=n\n"
            "BUILD_QEMU_SYSTEM_MIPS=n\n"
            "BUILD_QEMU_SYSTEM_MIPSEL=n\n"
            "BUILD_QEMU_SYSTEM_MIPS64=n\n"
            "BUILD_QEMU_SYSTEM_MIPS64EL=n\n",
            encoding="utf-8",
        )
        enabled = run(
            shell, config, root,
            input_text=f"{all_number}\ns\nq\n",
        )
        assert enabled.returncode == 0, enabled.stderr
        saved = config.read_text(encoding="utf-8")
        assert "BUILD_QEMU_SYSTEM_ALL=y\n" in saved
        for key in ("I386", "PPC", "SPARC", "MIPS", "MIPSEL", "MIPS64", "MIPS64EL"):
            assert f"BUILD_QEMU_SYSTEM_{key}=n\n" in saved

        collapsed = run(shell, config, root, "--dump")
        assert collapsed.returncode == 0, collapsed.stderr
        assert "System emulators (collapsed)" in collapsed.stdout
        for key in ("I386", "PPC", "SPARC", "MIPS", "MIPSEL", "MIPS64", "MIPS64EL"):
            assert f"BUILD_QEMU_SYSTEM_{key}" not in collapsed.stdout

        blocked = run(
            shell, config, root, input_text=f"{i386_number}\nq\n",
        )
        assert "Individual emulator targets are collapsed" in blocked.stderr
        assert config.read_text(encoding="utf-8") == saved

        disabled = run(
            shell, config, root, input_text=f"{all_number}\ns\nq\n",
        )
        assert disabled.returncode == 0, disabled.stderr
        restored = run(shell, config, root, "--dump")
        assert "System emulators (expanded)" in restored.stdout
        for key in ("I386", "PPC", "SPARC", "MIPS", "MIPSEL", "MIPS64", "MIPS64EL"):
            assert f"BUILD_QEMU_SYSTEM_{key}" in restored.stdout
            assert f"BUILD_QEMU_SYSTEM_{key}=n\n" in config.read_text(encoding="utf-8")

        # Native LLVM is opt-in, with stable keys and hidden detail rows.
        llvm_number = next(
            index for index, line in enumerate(original.splitlines())
            if line.startswith("BOOTSTRAP_NATIVE_LLVM|")
        )
        pch_number = next(
            index for index, line in enumerate(original.splitlines())
            if line.startswith("NATIVE_LLVM_PCH|")
        )
        config.write_text(
            "WHP_CONFIG_VERSION=3\nBOOTSTRAP_NATIVE_LLVM=n\n"
            "NATIVE_LLVM_CXX_STANDARD=26\nNATIVE_LLVM_LINK_JOBS=3\n",
            encoding="utf-8",
        )
        default_dump = run(shell, config, root, "--dump")
        assert "Native LLVM bootstrap (collapsed)" in default_dump.stdout
        assert "NATIVE_LLVM_PCH" not in default_dump.stdout
        hidden = run(shell, config, root, input_text=f"{pch_number}\nq\n")
        assert "Native LLVM options are collapsed" in hidden.stderr

        enabled_llvm = run(
            shell, config, root, input_text=f"{llvm_number}\ns\nq\n",
        )
        assert enabled_llvm.returncode == 0, enabled_llvm.stderr
        enabled_dump = run(shell, config, root, "--dump")
        assert "Native LLVM bootstrap (expanded)" in enabled_dump.stdout
        assert "NATIVE_LLVM_PCH" in enabled_dump.stdout
        assert "NATIVE_LLVM_LINK_JOBS" in enabled_dump.stdout
        old_llvm_settings = config.read_text(encoding="utf-8")
        assert "NATIVE_LLVM_CXX_STANDARD=26\n" in old_llvm_settings
        assert "NATIVE_LLVM_LINK_JOBS=3\n" in old_llvm_settings

        disabled_llvm = run(
            shell, config, root, input_text=f"{llvm_number}\ns\nq\n",
        )
        assert disabled_llvm.returncode == 0, disabled_llvm.stderr
        assert "BOOTSTRAP_NATIVE_LLVM=n\n" in config.read_text(encoding="utf-8")
        assert "NATIVE_LLVM_CXX_STANDARD=26\n" in config.read_text(encoding="utf-8")
        assert "NATIVE_LLVM_LINK_JOBS=3\n" in config.read_text(encoding="utf-8")

        # Invalid LLVM settings must fail save without replacing the file.
        for invalid, diagnostic in (
            ("NATIVE_LLVM_LINK_JOBS=0\n", "NATIVE_LLVM_LINK_JOBS"),
            ("NATIVE_LLVM_COMPILE_JOBS=01\n", "NATIVE_LLVM_COMPILE_JOBS"),
            ("NATIVE_LLVM_TABLEGEN_JOBS=bad\n", "NATIVE_LLVM_TABLEGEN_JOBS"),
            ("BOOTSTRAP_NATIVE_LLVM=y\nNATIVE_LLVM_ASAN_AUTO_DEBUG=y\n"
             "NATIVE_LLVM_ENABLE_LLDB=n\n", "LLDB=auto or y"),
            ("BOOTSTRAP_NATIVE_LLVM=y\nNATIVE_LLVM_ASAN_AUTO_DEBUG=y\n"
             "NATIVE_LLVM_VALIDATE_ASAN=n\n", "ASan validation=auto or y"),
        ):
            old = "WHP_CONFIG_VERSION=3\n" + invalid
            config.write_text(old, encoding="utf-8")
            refused = run(shell, config, root, input_text="s\nq\n")
            assert refused.returncode == 0, refused.stderr
            assert diagnostic in refused.stderr, refused.stderr
            assert config.read_text(encoding="utf-8") == old

        # Old sccacher toggles are normalized in a scratch file, so the
        # retired menu setting never reappears after saving.
        cache_number = next(
            index for index, line in enumerate(original.splitlines())
            if line.startswith('COMPILER_CACHE|')
        )
        assert not any(
            line.startswith('BOOTSTRAP_SCCACHE|')
            for line in original.splitlines()
        )
        config.write_text(
            'WHP_CONFIG_VERSION=3\n'
            'BOOTSTRAP_SCCACHE=y\n'
            'COMPILER_CACHE=auto\n',
            encoding='utf-8',
        )
        legacy_content = config.read_text(encoding='utf-8')
        old_dump = run(shell, config, root, '--dump')
        assert 'COMPILER_CACHE' in old_dump.stdout
        assert 'managed-sccache' in old_dump.stdout
        assert 'BOOTSTRAP_SCCACHE' not in old_dump.stdout
        assert config.read_text(encoding='utf-8') == legacy_content
        upgraded = run(shell, config, root, input_text='s\nq\n')
        assert upgraded.returncode == 0, upgraded.stderr
        migrated = config.read_text(encoding='utf-8')
        assert 'COMPILER_CACHE=managed-sccache\n' in migrated
        assert 'BOOTSTRAP_SCCACHE=' not in migrated

        # Revert to the standard cache option without a second toggle.
        updated = run(
            shell, config, root,
            input_text=f'{cache_number}\ns\nq\n',
        )
        assert updated.returncode == 0, updated.stderr
        assert 'COMPILER_CACHE=none\n' in config.read_text(encoding='utf-8')

        # Conflicting retired data is never overwritten on error.
        conflicting = (
            'WHP_CONFIG_VERSION=3\nBOOTSTRAP_SCCACHE=y\n'
            'COMPILER_CACHE=none\n'
        )
        config.write_text(conflicting, encoding='utf-8')
        bad = run(shell, config, root, '--dump')
        assert bad.returncode == 2, bad
        assert 'conflicts' in bad.stderr
        assert config.read_text(encoding='utf-8') == conflicting

        # The shell fallback works with no Python runtime. Invalid settings
        # must be diagnosed before replacing the user's existing file, while
        # allowing an interactive reset and a subsequent successful save.
        for invalid, diagnostic in (
            ('QEMU_TSAN=y\nQEMU_ASAN=y\n', 'QEMU_TSAN=y'),
            ('QEMU_HOST_LINKER=lld\nBOOTSTRAP_MOLD=y\n',
             'QEMU_HOST_LINKER=lld conflicts with BOOTSTRAP_MOLD=y'),
            ('QEMU_HOST_LINKER=system\nBOOTSTRAP_MOLD=y\n',
             'QEMU_HOST_LINKER=system conflicts with BOOTSTRAP_MOLD=y'),
            ('QEMU_HOST_LTO=n\nQEMU_HOST_LTO_MODE=full\n',
             'QEMU_HOST_LTO_MODE=full'),
        ):
            old_text = 'WHP_CONFIG_VERSION=3\n' + invalid
            config.write_text(old_text, encoding='utf-8')
            refused = run(shell, config, root, input_text="s\nq\n")
            assert refused.returncode == 0, refused.stderr
            assert diagnostic in refused.stderr, refused.stderr
            assert config.read_text(encoding='utf-8') == old_text
            repaired = run(shell, config, root, input_text="r\ns\nq\n")
            assert repaired.returncode == 0, repaired.stderr
            saved = config.read_text(encoding='utf-8')
            assert "WHP_CONFIG_VERSION=3\n" in saved
            assert "QEMU_TSAN=y" not in saved
            assert "QEMU_HOST_LTO_MODE=full" not in saved
            assert "QEMU_HOST_LINKER=auto\n" in saved
            assert "BOOTSTRAP_MOLD=auto\n" in saved

    # The full semantic schema is checked by test-python-menu-fallback.py.
    # This fixture deliberately modifies only an *ephemeral* copy.
    print("WHP POSIX menu schema parsing and argument contract: verified")


if __name__ == "__main__":
    check()

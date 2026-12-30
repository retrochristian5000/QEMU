#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Isolated native compile regression for managed Perl's installed CORE headers."""

import importlib.util
import os
from pathlib import Path
import shlex
import shutil
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "whp_perl_core_headers", ROOT / "scripts" / "ensure-perl.py"
)
assert SPEC and SPEC.loader
perl = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(perl)


@unittest.skipUnless(shutil.which("cc"), "native C compiler required")
class ManagedPerlCoreHeadersTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="whp-perl-header-fixture-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.prefix = self.root / "managed prefix"
        self.archlib = self.prefix / "lib" / "perl5" / "arch"
        self.core = self.archlib / "CORE"
        self.core.mkdir(parents=True)
        self.work = self.root / "build work"
        self.compiler = shutil.which("cc")
        (self.core / "EXTERN.h").write_text(
            "#define WHP_PERL_EXTERNAL 1\n", encoding="utf-8"
        )
        (self.core / "config.h").write_text(
            "#define WHP_PERL_HEADER_CONFIG 1\n", encoding="utf-8"
        )
        (self.core / "embed.h").write_text(
            "#define WHP_PERL_EMBEDDED 1\n", encoding="utf-8"
        )
        (self.core / "perl.h").write_text(
            '#include "config.h"\n#include "embed.h"\n'
            "#if !defined(WHP_PERL_HEADER_CONFIG) || !defined(WHP_PERL_EMBEDDED)\n"
            '#error "Perl header configuration missing"\n#endif\n'
            "#ifndef WHP_PERL_CCFLAGS_OK\n"
            '#error "Perl Configure ccflags not applied"\n#endif\n'
            "#define PERL_REVISION 5\n", encoding="utf-8"
        )
        (self.core / "XSUB.h").write_text(
            "#define WHP_PERL_XS_HEADER 1\n", encoding="utf-8"
        )
        self.fake_perl = self.root / "fake installed perl"
        self.set_config()

    def set_config(self, ccflags="-DWHP_PERL_CCFLAGS_OK=1", cppflags="",
                   archlib=None):
        archlib = self.archlib if archlib is None else archlib
        # A minimal interpreter fixture emits Config's NUL-delimited fields.
        # Arguments are intentionally ignored; validation is in the real
        # source's Perl invocation and compile, not shell interpretation.
        self.fake_perl.write_text(
            "#!/bin/sh\n"
            "printf '%s\\000%s\\000%s' "
            f"{shlex.quote(str(archlib))} {shlex.quote(ccflags)} "
            f"{shlex.quote(cppflags)}\n",
            encoding="utf-8",
        )
        self.fake_perl.chmod(0o755)

    def verify(self):
        perl.validate_installed_core_headers(
            self.fake_perl, self.prefix, self.compiler, "", self.work
        )

    def test_valid_headers_compile_from_prefix_with_spaces(self):
        self.verify()
        self.assertTrue((self.work / "header-compile.log").is_file())

    def test_missing_xs_header_is_rejected_before_promotion(self):
        (self.core / "XSUB.h").unlink()
        with self.assertRaisesRegex(RuntimeError, "CORE header missing"):
            self.verify()

    def test_transitive_header_break_is_detected(self):
        (self.core / "embed.h").write_text(
            '#error "corrupt embedded header"\n', encoding="utf-8"
        )
        with self.assertRaisesRegex(RuntimeError, "CORE header compile failed"):
            self.verify()

    def test_wrong_prefix_cannot_borrow_seed_headers(self):
        other = self.root / "unrelated-perl" / "lib"
        other.mkdir(parents=True)
        self.set_config(archlib=other)
        with self.assertRaisesRegex(RuntimeError, "outside managed prefix"):
            self.verify()

    def test_malformed_perl_config_flags_fail_closed(self):
        self.set_config(ccflags='-I"unterminated')
        with self.assertRaisesRegex(RuntimeError, "Config C flags are malformed"):
            self.verify()

    def test_stamped_install_with_missing_header_is_rebuilt(self):
        build = self.root / "build"
        self.prefix = build / "deps" / "perl"
        self.archlib = self.prefix / "lib" / "perl5" / "arch"
        headers = {p.name: p.read_bytes() for p in self.core.iterdir()}
        self.core = self.archlib / "CORE"
        self.set_config()
        executable = self.prefix / "bin" / "perl"
        real_run = perl.run

        def stage(_revision, destination, **_kwargs):
            destination.mkdir(parents=True)
            for name in ("Configure", "Makefile.SH", "perl.c", "miniperlmain.c"):
                (destination / name).touch()

        def run(*args, phase="command", **kwargs):
            if phase == "Configure":
                return
            if phase == "compile":
                built = kwargs["cwd"] / "perl"
                built.touch(mode=0o755)
                return
            if phase == "install":
                executable.parent.mkdir(parents=True)
                shutil.copy2(self.fake_perl, executable)
                self.core.mkdir(parents=True)
                for name, contents in headers.items():
                    (self.core / name).write_bytes(contents)
                return
            return real_run(*args, phase=phase, **kwargs)

        with mock.patch.multiple(
            perl,
            root_perl=lambda: "/seed/perl",
            select_native_cc=lambda _: self.compiler,
            select_native_sdk=lambda _: "",
            select_seed_make=lambda: "make",
            select_native_archive_pair=lambda: ("ar", "ranlib"),
            reconcile_submodule=lambda *_, **__: "revision",
            select_bootstrap_cflags=lambda *_: "",
            select_bootstrap_ldflags=lambda *_, **__: "",
            configure_arguments=lambda *_: [],
            require_configured_toolchain=lambda *_: None,
            require_configured_ar=lambda *_: None,
            valid_perl=lambda path, *_: path.is_file(),
            run=run,
        ), mock.patch.object(perl, "stage_source", side_effect=stage) as staged, \
             mock.patch.dict(os.environ, {"WHP_GIT_SEED": "git"}):
            self.assertEqual(perl.bootstrap(build), executable)
            (self.core / "XSUB.h").unlink()
            self.assertEqual(perl.bootstrap(build), executable)
            self.assertTrue((self.core / "XSUB.h").is_file())
            self.assertEqual(perl.bootstrap(build), executable)
            self.assertEqual(staged.call_count, 2)

            backup = build / "bootstrap" / "perl-previous-install"
            shutil.copytree(self.prefix, backup)
            (self.core / "XSUB.h").unlink()
            self.assertEqual(perl.bootstrap(build), executable)
            self.assertTrue((self.core / "XSUB.h").is_file())
            self.assertFalse(backup.exists())
            self.assertEqual(staged.call_count, 2)

            # A compiler failure is not proof the installation is incomplete.
            (self.core / "embed.h").write_text('#error "test compile failure"\n')
            with self.assertRaisesRegex(RuntimeError, "CORE header compile failed"):
                perl.bootstrap(build)
            self.assertEqual(staged.call_count, 2)

    def test_symlinked_header_outside_prefix_is_rejected(self):
        (self.core / "embed.h").unlink()
        external = self.root / "external-perl-header.h"
        external.write_text("#define WHP_PERL_EMBEDDED 1\\n", encoding="utf-8")
        (self.core / "embed.h").symlink_to(external)
        with self.assertRaisesRegex(RuntimeError, "header escapes managed prefix"):
            self.verify()


class PerlPromotionPolicyTests(unittest.TestCase):
    def test_validation_precedes_marker_and_runs_on_cache_hit(self):
        text = (ROOT / "scripts" / "ensure-perl.py").read_text(encoding="utf-8")
        self.assertIn("validate_installed_core_headers(executable, prefix, cc, sdk, work)", text)
        self.assertLess(
            text.rindex("validate_installed_core_headers(executable, prefix, cc, sdk, work)"),
            text.index("temporary_marker.replace(marker_path)"),
        )
        self.assertIn("SCHEMA = \"8\"", text)


if __name__ == "__main__":
    unittest.main()

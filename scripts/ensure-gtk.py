#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build pinned GTK3/Quartz after the validated native GLib provider."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import platform
import shlex
import subprocess
import sys
import tempfile

spec = importlib.util.spec_from_file_location(
    "ensure_glib", Path(__file__).with_name("ensure-glib.py"))
glib = importlib.util.module_from_spec(spec)
spec.loader.exec_module(glib)

PROFILE = ("--default-library=shared", "--buildtype=release",
           "-Dquartz_backend=true", "-Dx11_backend=false",
           "-Dwayland_backend=false", "-Dwin32_backend=false",
           "-Dbroadway_backend=false", "-Dintrospection=false",
           "-Ddemos=false", "-Dexamples=false", "-Dtests=false",
           "-Dinstalled_tests=false", "-Dgtk_doc=false", "-Dman=false",
           "-Dcolord=no", "-Dprint_backends=file")
GTK_MODULES = ("gtk+-3.0", "gtk+-quartz-3.0", "gdk-3.0", "gdk-quartz-3.0")
INPUTS = ("cairo", "cairo-gobject", "cairo-quartz", "pango", "pangocairo",
          "gdk-pixbuf-2.0", "atk", "epoxy", "fribidi", "harfbuzz")
PROBE = r"""
#include <gtk/gtk.h>
#include <mach-o/dyld.h>
#include <stdio.h>
int main(void) {
    if (gtk_get_major_version() != 3 || gtk_get_minor_version() < 22)
        return 1;
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char *name = _dyld_get_image_name(i);
        if (name) puts(name);
    }
    return 0;
}
"""


def check_images(images, glib_prefix, gtk_prefix):
    required = {"glib", "gobject", "gio", "gtk", "gdk"}
    for name in images:
        path = Path(name)
        for family in ("glib", "gobject", "gio", "gmodule", "gthread", "gtk", "gdk"):
            stems = ("lib" + family + "-3", "lib" + family + "-quartz-3") if family in ("gtk", "gdk") else ("lib" + family + "-2.0",)
            if any(path.name.startswith(stem + ".") or path.name.startswith(stem + "-") for stem in stems):
                prefix = gtk_prefix if family in ("gtk", "gdk") else glib_prefix
                if not path.resolve().is_relative_to(prefix):
                    raise RuntimeError(f"GTK runtime selected foreign {family}: {path}")
                required.discard(family)
    if required:
        raise RuntimeError("GTK runtime probe missing: " + ", ".join(sorted(required)))


def gtk_env(glib_prefix, gtk_prefix=None):
    env = glib.pc_environment(glib_prefix)
    if gtk_prefix:
        env["PKG_CONFIG_PATH"] = str(gtk_prefix / "lib/pkgconfig") + os.pathsep + env.get("PKG_CONFIG_PATH", "")
    env["PATH"] = str(glib_prefix / "bin") + os.pathsep + env.get("PATH", "")
    for key in ("CC", "AR", "CFLAGS", "CPPFLAGS", "LDFLAGS", "OBJC", "OBJCFLAGS", "DESTDIR"):
        env.pop(key, None)
    return env


def check_modules(pc, modules, prefix, env):
    for module in modules:
        actual = Path(glib.run([*pc, "--variable=pcfiledir", module], env=env)).resolve()
        if actual != (prefix / "lib/pkgconfig").resolve():
            raise RuntimeError(f"{module} selected from {actual}, expected {prefix}")


def validate(pc, cc, cflags, ldflags, glib_prefix, prefix):
    env = gtk_env(glib_prefix, prefix)
    glib.run([*pc, "--exists", "gtk+-3.0 >= 3.22", *GTK_MODULES], env=env)
    check_modules(pc, glib.MODULES, glib_prefix, env)
    check_modules(pc, GTK_MODULES, prefix, env)
    flags = shlex.split(glib.run([*pc, "--cflags", "--libs", "gtk+-3.0"], env=env))
    with tempfile.TemporaryDirectory(prefix="whp-gtk-probe-") as tmp:
        source = Path(tmp) / "probe.c"
        binary = Path(tmp) / "probe"
        source.write_text(PROBE, encoding="utf-8")
        glib.run([*cc, *cflags, str(source), "-o", str(binary), *ldflags, *flags,
                  f"-Wl,-rpath,{prefix / 'lib'}", f"-Wl,-rpath,{glib_prefix / 'lib'}"], env=env)
        check_images(glib.run([str(binary)], env=env).splitlines(), glib_prefix, prefix)


def bootstrap(args):
    if platform.system() != "Darwin":
        raise RuntimeError("managed GTK currently supports native macOS Quartz only")
    root = Path(args.build_dir).resolve()
    glib_prefix = Path(args.glib_prefix).resolve()
    marker = glib_prefix / ".whp-glib-bootstrap"
    if (not glib_prefix.is_relative_to(root / "deps/glib") or
            not marker.is_file() or marker.is_symlink()):
        raise RuntimeError("GTK requires the validated managed GLib installation")
    cc = glib.glib_c_compiler(glib.command(args.cc), os.environ.get("WHP_GLIB_SCCACHE_MODE", "inherit"))
    ar, pc, meson, ninja = (glib.command(x) for x in
                            (args.ar, args.pkg_config, args.meson, args.ninja))
    cflags = shlex.split(args.cflags) + shlex.split(os.environ.get("CPPFLAGS", ""))
    ldflags = shlex.split(args.ldflags)
    cflags, optimization = glib.glib_build_flags(cc, cflags, ldflags, "inherit")
    profile = PROFILE + (("-Doptimization=" + optimization,) if optimization else ())
    objc, objcflags = glib.darwin_objc(cc, cflags, ldflags)
    env = gtk_env(glib_prefix)
    if len(ninja) != 1:
        raise RuntimeError("Ninja must name one executable")
    env["NINJA"] = ninja[0]
    check_modules(pc, glib.MODULES, glib_prefix, env)
    glib.run([*pc, "--exists", *INPUTS], env=env)
    inputs = {name: [glib.run([*pc, flag, name], env=env)
                     for flag in ("--modversion", "--cflags", "--libs", "--variable=pcfiledir")]
              for name in INPUTS}
    source, revision = glib.pinned_source(glib.ROOT, "toolchains/gtk",
                                         glib.command(os.environ.get("GIT", "git")),
                                         args.allow_source_init)
    identity = json.dumps({
        "schema": 1, "gtk": revision, "source": str(source),
        "glib_prefix": str(glib_prefix), "glib": marker.read_text(),
        "tools": [glib.tool_identity(x) for x in (cc, objc, ar, pc, meson, ninja, [sys.executable])],
        "cflags": cflags, "objcflags": objcflags, "ldflags": ldflags,
        "inputs": inputs, "profile": profile,
        "environment": {key: env.get(key, "") for key in
                        ("SDKROOT", "DEVELOPER_DIR", "MACOSX_DEPLOYMENT_TARGET",
                         "PKG_CONFIG_PATH", "PKG_CONFIG_LIBDIR", "PKG_CONFIG_SYSROOT_DIR",
                         "CC_LD", "OBJC_LD", "PATH", *glib.SEARCH_ENV)}
    }, sort_keys=True, indent=2) + "\n"
    key = hashlib.sha256(identity.encode()).hexdigest()[:24]
    prefix, work = root / "deps/gtk" / key, root / "bootstrap/gtk" / key
    for path in (prefix, work):
        if path.resolve() != path:
            raise RuntimeError(f"refusing symlinked GTK path: {path}")
    work.parent.mkdir(parents=True, exist_ok=True)
    with glib.cache_lock(work):
        glib.record_cache_identity(work, identity)
        stamp = prefix / ".whp-gtk-bootstrap"
        if stamp.is_symlink():
            raise RuntimeError("refusing symlinked GTK completion marker")
        if stamp.is_file() and stamp.read_text() == identity:
            validate(pc, cc, cflags, ldflags, glib_prefix, prefix)
            return prefix
        native = work.with_suffix(".ini")
        if native.is_symlink():
            raise RuntimeError("refusing symlinked GTK native file")
        native.write_text("[binaries]\nc = " + glib.machine_array(cc) +
                          "\nobjc = " + glib.machine_array(objc) +
                          "\nar = " + glib.machine_array(ar) +
                          "\npkg-config = " + glib.machine_array(pc) +
                          "\n[built-in options]\nc_args = " + glib.machine_array(cflags) +
                          "\nobjc_args = " + glib.machine_array(objcflags) +
                          "\nc_link_args = " + glib.machine_array(cflags + ldflags) +
                          "\nobjc_link_args = " + glib.machine_array(objcflags + ldflags) + "\n")
        setup = [*meson, "setup"]
        if (work / "meson-private/coredata.dat").is_file():
            setup.append("--reconfigure")
        glib.run([*setup, str(work), str(source), "--native-file", str(native),
                  "--prefix", str(prefix), "--libdir", "lib",
                  "--wrap-mode=nofallback", *profile], env=env, capture=False)
        jobs = max(1, int(os.environ.get("JOBS") or min(os.cpu_count() or 1, 8)))
        glib.run([*ninja, "-C", str(work), "-j", str(jobs)], env=env, capture=False)
        glib.run([*meson, "install", "-C", str(work), "--no-rebuild"], env=env, capture=False)
        validate(pc, cc, cflags, ldflags, glib_prefix, prefix)
        with tempfile.NamedTemporaryFile(mode="w", dir=prefix, delete=False) as tmp:
            tmp.write(identity)
            temporary = Path(tmp.name)
        try:
            temporary.replace(stamp)
        finally:
            temporary.unlink(missing_ok=True)
        return prefix


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("build-dir", "glib-prefix", "meson", "ninja", "cc", "ar", "pkg-config"):
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--allow-source-init", action="store_true")
    parser.add_argument("--cflags", default="")
    parser.add_argument("--ldflags", default="")
    try:
        print(bootstrap(parser.parse_args()))
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as exc:
        print("error: WHP GTK bootstrap failed: " + glib.describe_failure(exc), file=sys.stderr)
        if isinstance(exc, subprocess.CalledProcessError) and exc.stderr:
            print(exc.stderr, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

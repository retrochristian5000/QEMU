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
    "ensure_glib", Path(__file__).resolve().with_name("ensure-glib.py"))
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
INPUTS = ("cairo >= 1.14.0", "cairo-gobject >= 1.14.0",
          "cairo-quartz >= 1.14.0", "pango >= 1.41.0",
          "pangocairo >= 1.14.0", "gdk-pixbuf-2.0 >= 2.30.0",
          "atk >= 2.35.1", "epoxy >= 1.4", "fribidi >= 0.19.7")
GLIB_TOOLS = ("glib-compile-resources", "glib-compile-schemas",
              "glib-mkenums", "glib-genmarshal")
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
                if path.resolve().parent != prefix / "lib":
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


# Exercise actual symbols so the loader cannot discard GLib-dependent
# libraries merely because they appeared on the pkg-config link line.
INPUT_PROBE = r"""
#include <glib-object.h>
#include <pango/pangocairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <atk/atk.h>
#include <cairo-gobject.h>
#include <mach-o/dyld.h>
#include <stdio.h>

int main(void)
{
    printf("%d %s %lu %lu %lu\n", pango_version(), atk_get_version(),
           (unsigned long)gdk_pixbuf_get_type(),
           (unsigned long)cairo_gobject_context_get_type(),
           (unsigned long)G_TYPE_OBJECT);
    PangoFontMap *map = pango_cairo_font_map_get_default();
    if (!map)
        return 1;
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char *name = _dyld_get_image_name(i);
        if (name) puts(name);
    }
    return 0;
}
"""


def check_input_images(images, glib_prefix):
    found = False
    for image in images:
        path = Path(image)
        if any(path.name.startswith("lib" + family + "-2.0.")
               for family in ("glib", "gobject", "gio", "gmodule", "gthread")):
            if path.resolve().parent != glib_prefix / "lib":
                raise RuntimeError(
                    f"GTK prerequisite loads foreign GLib family dylib: {path}; "
                    "rebuild the supporting library against the selected GLib first")
            if path.name.startswith("libglib-2.0."):
                found = True
    if not found:
        raise RuntimeError("GTK prerequisite probe did not load managed GLib")


def check_inputs(pc, cc, cflags, ldflags, glib_prefix, env):
    check_modules(pc, glib.MODULES, glib_prefix, env)
    for tool in GLIB_TOOLS:
        path = glib_prefix / "bin" / tool
        if not path.is_file() or not os.access(path, os.X_OK):
            raise RuntimeError(f"GTK requires managed GLib tool: {path}")
    for requirement in INPUTS:
        glib.run([*pc, "--print-errors", "--exists", requirement], env=env)
    flags = shlex.split(glib.run(
        [*pc, "--cflags", "--libs", "gobject-2.0", *INPUTS], env=env))
    with tempfile.TemporaryDirectory(prefix="whp-gtk-inputs-") as tmp:
        source, binary = Path(tmp) / "probe.c", Path(tmp) / "probe"
        source.write_text(INPUT_PROBE, encoding="utf-8")
        glib.run([*cc, *cflags, str(source), "-o", str(binary), *ldflags,
                  *flags, f"-Wl,-rpath,{glib_prefix / 'lib'}"], env=env)
        check_input_images(glib.run([str(binary)], env=env).splitlines(), glib_prefix)


def bootstrap(args):
    if platform.system() != "Darwin":
        raise RuntimeError("managed GTK currently supports native macOS Quartz only")
    root = Path(args.build_dir).resolve()
    dep_root = glib.dependency_root(root, args.install_prefix)
    glib_prefix = Path(args.glib_prefix).resolve()
    marker = glib_prefix / ".whp-glib-bootstrap"
    if (not glib.selected_glib_prefix(dep_root, glib_prefix, args.install_prefix) or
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
    gettext = glib.gettext_provider()
    if gettext:
        bin_dir = str(Path(gettext["prefix"]) / "bin")
        env["PATH"] = os.pathsep.join([str(glib_prefix / "bin"), bin_dir, env["PATH"]])
    catalog_option, catalog_tool = glib.translation_catalog_profile(env)
    profile += (catalog_option,)
    if not env.get("OBJC_LD") and env.get("CC_LD"):
        env["OBJC_LD"] = env["CC_LD"]
    if len(ninja) != 1:
        raise RuntimeError("Ninja must name one executable")
    env["NINJA"] = ninja[0]
    check_inputs(pc, cc, cflags, ldflags, glib_prefix, env)
    if args.check_only:
        return None
    inputs = {name: [glib.run([*pc, flag, name], env=env)
                     for flag in ("--modversion", "--cflags", "--libs", "--variable=pcfiledir")]
              for name in INPUTS}
    source, revision = glib.pinned_source(glib.ROOT, "toolchains/gtk",
                                         glib.command(os.environ.get("GIT", "git")),
                                         args.allow_source_init)
    identity = json.dumps({
        **glib.dependency_location_identity(root, dep_root, args.install_prefix),
        "schema": 2, "gtk": revision, "source": str(source),
        "gettext": gettext, "catalog_tool": catalog_tool,
        "helper": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        "glib_helper": hashlib.sha256(Path(glib.__file__).read_bytes()).hexdigest(),
        "glib_tools": [glib.tool_identity([str(glib_prefix / "bin" / name)])
                       for name in GLIB_TOOLS],
        "glib_prefix": str(glib_prefix), "glib": marker.read_text(),
        "tools": [glib.tool_identity(x) for x in (cc, objc, ar, pc, meson, ninja, [sys.executable])],
        "cflags": cflags, "objcflags": objcflags, "ldflags": ldflags,
        "inputs": inputs, "profile": profile,
        "environment": {key: env.get(key, "") for key in
                        ("SDKROOT", "DEVELOPER_DIR", "MACOS_SDK_VERSION", "MACOS_SDK_VERSION_RAW", "MACOS_SDK_BUILD_VERSION", "MACOSX_DEPLOYMENT_TARGET",
                         "PKG_CONFIG_PATH", "PKG_CONFIG_LIBDIR", "PKG_CONFIG_SYSROOT_DIR",
                         "CC_LD", "OBJC_LD", "PATH", *glib.SEARCH_ENV)}
    }, sort_keys=True, indent=2) + "\n"
    key = hashlib.sha256(identity.encode()).hexdigest()[:24]
    prefix = dep_root if args.install_prefix else dep_root / "gtk" / key
    work = root / "bootstrap/gtk" / key
    for path in (prefix, work):
        if path.resolve() != path:
            raise RuntimeError(f"refusing symlinked GTK path: {path}")
    work.parent.mkdir(parents=True, exist_ok=True)
    with glib.dependency_install_lock(work, prefix, root, args.install_prefix):
        if marker.read_text() != json.loads(identity)["glib"]:
            raise RuntimeError("managed GLib changed during consumer preparation")
        if args.install_prefix:
            glib.claim_runtime_provider(prefix, "gtk", GTK_MODULES)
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
        if args.install_prefix:
            stamp.unlink(missing_ok=True)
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
    parser.add_argument("--install-prefix", default="", help="opt-in final private dependency root")
    parser.add_argument("--allow-source-init", action="store_true")
    parser.add_argument("--check-only", action="store_true",
                        help="validate prerequisite providers without building")
    parser.add_argument("--cflags", default="")
    parser.add_argument("--ldflags", default="")
    try:
        result = bootstrap(parser.parse_args())
        if result is not None:
            print(result)
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as exc:
        print("error: WHP GTK bootstrap failed: " + glib.describe_failure(exc), file=sys.stderr)
        if isinstance(exc, subprocess.CalledProcessError) and exc.stderr:
            print(exc.stderr, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

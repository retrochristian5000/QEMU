#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Prepare the pinned native macOS PulseAudio client with private GLib."""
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

sys.path.insert(0, str(Path(__file__).resolve().parent))
from bootstrap_env import seed_directory

spec = importlib.util.spec_from_file_location(
    "ensure_glib", Path(__file__).resolve().with_name("ensure-glib.py"))
glib = importlib.util.module_from_spec(spec)
spec.loader.exec_module(glib)

PROFILE = ("--buildtype=release", "--default-library=shared",
           "-Ddaemon=false", "-Dclient=true", "-Dglib=enabled",
           "-Dauto_features=disabled", "-Dgtk=disabled", "-Dx11=disabled",
           "-Dtests=disabled", "-Dman=false", "-Ddoxygen=disabled",
           "-Dbashcompletiondir=no", "-Dzshcompletiondir=no")
MODULES = ("libpulse", "libpulse-simple", "libpulse-mainloop-glib")
PROBE = r"""
#include <pulse/pulseaudio.h>
#include <pulse/simple.h>
#include <pulse/glib-mainloop.h>
#include <mach-o/dyld.h>
#include <stdio.h>

int main(void)
{
    pa_glib_mainloop *loop = pa_glib_mainloop_new(NULL);
    if (!loop)
        return 1;
    pa_context *context = pa_context_new(pa_glib_mainloop_get_api(loop), "whp-probe");
    if (!context)
        return 2;
    if (!pa_get_library_version() || !pa_sample_spec_valid(
            &(pa_sample_spec){ PA_SAMPLE_S16LE, 44100, 2 }))
        return 3;
    pa_context_unref(context);
    pa_glib_mainloop_free(loop);
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char *name = _dyld_get_image_name(i);
        if (name) puts(name);
    }
    return 0;
}
"""


def check_images(images, glib_prefix, pulse_prefix):
    required = {"libglib-2.0", "libpulse", "libpulse-mainloop-glib", "libpulsecommon"}
    for name in images:
        path = Path(name)
        for family in ("libpulse-mainloop-glib", "libpulse-simple", "libpulsecommon",
                       "libpulse", "libglib-2.0", "libgobject-2.0", "libgio-2.0",
                       "libgmodule-2.0", "libgthread-2.0"):
            if path.name.startswith(family + ".") or path.name.startswith(family + "-"):
                prefix = pulse_prefix if family.startswith("libpulse") else glib_prefix
                allowed = {prefix / "lib"}
                if family == "libpulsecommon":
                    allowed.add(prefix / "lib/pulseaudio")
                if path.resolve().parent not in allowed:
                    raise RuntimeError(f"foreign runtime library {family}: {path}")
                required.discard(family)
                break
    if required:
        raise RuntimeError("missing runtime libraries: " + ", ".join(sorted(required)))


def check_modules(pc, modules, prefix, env):
    for module in modules:
        actual = Path(glib.run([*pc, "--variable=pcfiledir", module], env=env)).resolve()
        if actual != (prefix / "lib/pkgconfig").resolve():
            raise RuntimeError(f"{module} resolved to {actual}, expected {prefix}")


def validate(pc, cc, cflags, ldflags, env, glib_prefix, prefix):
    probe_env = env.copy()
    probe_env["PKG_CONFIG_PATH"] = os.pathsep.join(
        [str(prefix / "lib/pkgconfig"), env["PKG_CONFIG_PATH"]])
    check_modules(pc, glib.MODULES, glib_prefix, probe_env)
    check_modules(pc, MODULES, prefix, probe_env)
    flags = shlex.split(glib.run([*pc, "--cflags", "--libs", *MODULES],
                                env=probe_env))
    with tempfile.TemporaryDirectory(prefix="whp-pulse-probe-") as tmp:
        source, binary = Path(tmp) / "probe.c", Path(tmp) / "probe"
        source.write_text(PROBE, encoding="utf-8")
        glib.run([*cc, *cflags, str(source), "-o", str(binary), *ldflags,
                  *flags, f"-Wl,-rpath,{prefix / 'lib'}",
                  f"-Wl,-rpath,{glib_prefix / 'lib'}"], env=probe_env)
        check_images(glib.run([str(binary)], env=probe_env).splitlines(),
                     glib_prefix, prefix)


def bootstrap(args):
    if platform.system() != "Darwin":
        raise RuntimeError("managed PulseAudio currently supports native macOS only")
    root = Path(args.build_dir).resolve()
    dep_root = glib.dependency_root(root, args.install_prefix)
    glib_prefix = Path(args.glib_prefix).resolve()
    marker = glib_prefix / ".whp-glib-bootstrap"
    if (not glib.selected_glib_prefix(dep_root, glib_prefix, args.install_prefix) or
            not marker.is_file() or marker.is_symlink()):
        raise RuntimeError("PulseAudio requires validated private GLib")
    cc, ar, pc, meson, ninja = (glib.command(x) for x in
                                (args.cc, args.ar, args.pkg_config, args.meson, args.ninja))
    cflags = shlex.split(args.cflags) + shlex.split(os.environ.get("CPPFLAGS", ""))
    ldflags = shlex.split(args.ldflags)
    glib.validate_managed_flags(cflags + ldflags, "PulseAudio flags")
    cflags, optimization = glib.glib_build_flags(cc, cflags, ldflags, "inherit")
    gettext = glib.gettext_provider()
    if gettext:
        cflags += ["-I" + str(Path(gettext["prefix"]) / "include")]
        ldflags += ["-L" + str(Path(gettext["prefix"]) / "lib")]
    profile = PROFILE + (("-Doptimization=" + optimization,) if optimization else ())
    env = glib.pc_environment(glib_prefix)
    if gettext:
        env["PATH"] = os.pathsep.join([str(Path(gettext["prefix"]) / "bin"),
                                       env.get("PATH", "")])
    catalog_option, catalog_tool = glib.translation_catalog_profile(env)
    profile += (catalog_option,)
    # The Autoconf phase may already have selected GNU M4. Use its seed
    # contract rather than letting Meson silently pick a different m4.
    m4_path = glib.run(["/bin/sh", str(seed_directory(glib.ROOT) / "gnum4.sh"),
                        "--print-seed"], env=env)
    m4 = glib.command(shlex.quote(m4_path))
    if len(ninja) != 1:
        raise RuntimeError("Ninja must name a single executable")
    env["NINJA"] = ninja[0]
    for key in ("CC", "AR", "CFLAGS", "CPPFLAGS", "LDFLAGS", "DESTDIR",
                "GIT_DESCRIBE_FOR_BUILD"):
        env.pop(key, None)
    check_modules(pc, glib.MODULES, glib_prefix, env)
    glib.run([*pc, "--print-errors", "--exists", "sndfile >= 1.0.20"], env=env)
    if args.check_only:
        # Link and execute a harmless libsndfile query with the artifact
        # compiler/SDK; pkg-config presence alone does not establish ABI.
        flags = shlex.split(glib.run([*pc, "--cflags", "--libs", "sndfile"], env=env))
        with tempfile.TemporaryDirectory(prefix="whp-sndfile-input-") as tmp:
            source, binary = Path(tmp) / "probe.c", Path(tmp) / "probe"
            source.write_text("#include <sndfile.h>\nint main(void) { return sf_version_string() == 0; }\n",
                              encoding="utf-8")
            glib.run([*cc, *cflags, str(source), "-o", str(binary), *ldflags, *flags], env=env)
            glib.run([str(binary)], env=env)
        return None
    inputs = {flag: glib.run([*pc, flag, "sndfile"], env=env)
              for flag in ("--modversion", "--cflags", "--libs", "--variable=pcfiledir")}
    git = glib.command(os.environ.get("GIT", "git"))
    source, revision = glib.pinned_source(glib.ROOT, "toolchains/pulseaudio",
                                         git, args.allow_source_init, shallow=False)
    try:
        version = glib.run([*git, "-C", str(source), "describe",
                            "--match=v[0-9]*", "HEAD"], env=env)
    except subprocess.CalledProcessError as exc:
        if glib.is_signal_failure(exc):
            raise
        raise RuntimeError("PulseAudio needs reachable version tags; initialize full Git history") from exc
    env["GIT_DESCRIBE_FOR_BUILD"] = version
    identity = json.dumps({
        **glib.dependency_location_identity(root, dep_root, args.install_prefix),
        "schema": 1, "source": str(source), "revision": revision, "version": version,
        "helper": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        "glib_helper": hashlib.sha256(Path(glib.__file__).read_bytes()).hexdigest(),
        "glib_prefix": str(glib_prefix), "glib": marker.read_text(),
        "tools": [glib.tool_identity(x) for x in (cc, ar, pc, meson, ninja, git, m4)],
        "cflags": cflags, "ldflags": ldflags, "profile": profile,
        "sndfile": inputs, "gettext": gettext, "catalog_tool": catalog_tool,
        "environment": {key: env.get(key, "") for key in
                        ("SDKROOT", "DEVELOPER_DIR", "MACOS_SDK_VERSION", "MACOS_SDK_VERSION_RAW", "MACOS_SDK_BUILD_VERSION", "MACOSX_DEPLOYMENT_TARGET",
                         "PKG_CONFIG_PATH", "PKG_CONFIG_LIBDIR", "PKG_CONFIG_SYSROOT_DIR",
                         "CC_LD", "PATH", *glib.SEARCH_ENV)}
    }, sort_keys=True, indent=2) + "\n"
    key = hashlib.sha256(identity.encode()).hexdigest()[:24]
    prefix = dep_root if args.install_prefix else dep_root / "pulseaudio" / key
    work = root / "bootstrap/pulseaudio" / key
    for path in (prefix, work):
        if path.resolve() != path:
            raise RuntimeError(f"refusing symlinked PulseAudio path: {path}")
    work.parent.mkdir(parents=True, exist_ok=True)
    with glib.dependency_install_lock(work, prefix, root, args.install_prefix):
        if marker.read_text() != json.loads(identity)["glib"]:
            raise RuntimeError("managed GLib changed during consumer preparation")
        if args.install_prefix:
            glib.claim_runtime_provider(prefix, "pulseaudio", MODULES)
        glib.record_cache_identity(work, identity)
        stamp = prefix / ".whp-pulse-bootstrap"
        if stamp.is_symlink():
            raise RuntimeError("refusing symlinked PulseAudio completion marker")
        if stamp.is_file() and stamp.read_text() == identity:
            validate(pc, cc, cflags, ldflags, env, glib_prefix, prefix)
            return prefix
        native = work.with_suffix(".ini")
        if native.is_symlink():
            raise RuntimeError("refusing symlinked PulseAudio native file")
        native.write_text("[binaries]\nc = " + glib.machine_array(cc) +
                          "\nar = " + glib.machine_array(ar) +
                          "\npkg-config = " + glib.machine_array(pc) +
                          "\nm4 = " + glib.machine_array(m4) +
                          "\n[built-in options]\nc_args = " + glib.machine_array(cflags) +
                          "\nc_link_args = " + glib.machine_array(cflags + ldflags +
                              [f"-Wl,-rpath,{glib_prefix / 'lib'}"]) + "\n",
                          encoding="utf-8")
        setup = [*meson, "setup"]
        if (work / "meson-private/coredata.dat").is_file():
            setup.append("--reconfigure")
        glib.run([*setup, str(work), str(source), "--native-file", str(native),
                  "--prefix", str(prefix), "--libdir", "lib",
                  "--wrap-mode=nodownload", *profile], env=env, capture=False)
        jobs = max(1, int(os.environ.get("JOBS") or min(os.cpu_count() or 1, 8)))
        glib.run([*ninja, "-C", str(work), "-j", str(jobs)], env=env, capture=False)
        if args.install_prefix:
            stamp.unlink(missing_ok=True)
        glib.run([*meson, "install", "-C", str(work), "--no-rebuild"], env=env, capture=False)
        validate(pc, cc, cflags, ldflags, env, glib_prefix, prefix)
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8",
                                         dir=prefix, delete=False) as tmp:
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
        print("error: WHP PulseAudio bootstrap failed: " + glib.describe_failure(exc), file=sys.stderr)
        if isinstance(exc, subprocess.CalledProcessError) and exc.stderr:
            print(exc.stderr, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

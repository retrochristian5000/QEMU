#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise actual dependency stage environments and source archive boundaries."""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from unittest.mock import patch

root=Path(__file__).resolve().parents[2]
def helper(name):
    spec=importlib.util.spec_from_file_location(name, root/"scripts"/f"ensure-{name}.py")
    module=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module
bash, sed, make = map(helper, ("bash","sed","make"))
from bootstrap_env import clean_git_environment

with tempfile.TemporaryDirectory(prefix="whp-stage-env-") as d:
    work=Path(d)
    include=work/"foreign include"
    include.mkdir()
    (include/"stdlib.h").write_text('#error stale include directory reached native compilation\n')
    macro=work/"selected macros"
    macro.mkdir()
    poison=dict(os.environ, MAKEFLAGS="-n", GNUMAKEFLAGS="-n",
                CPATH=str(include), LIBRARY_PATH="/foreign/lib",
                CONFIG_SITE="/foreign/config.site", ac_cv_func_malloc_0_nonnull="no",
                gl_cv_func_readlink_works="no", am_cv_CC_dependencies_compiler_type="wrong",
                lt_cv_sys_max_cmd_len="1", ac_env_CC_value="/foreign/cc",
                M4PATH="/foreign/m4", AUTOM4TE_CFG="/foreign/autom4te.cfg",
                ACLOCAL_PATH="/foreign/macros", PKG_CONFIG_SYSROOT_DIR="/foreign/sysroot",
                CCC_OVERRIDE_OPTIONS="+-fsyntax-only", CMAKE_TOOLCHAIN_FILE="/old/toolchain.cmake",
                GUILE_LIBS="-lforeign", GUILE_CFLAGS="-I/foreign",
                CPPFLAGS="-DWRONG", CFLAGS="-arch wrong", LIBS="-lwrong",
                WHP_GNUM4_SEED="/selected/m4", WHP_SED_SEED="/selected/sed",
                WHP_MAKE_SEED="/selected/make", WHP_CACHE_ROOT="/selected/cache")
    with patch.dict(os.environ,poison,clear=True):
        bash_env=bash.bash_bootstrap_environment("cc","/bin/sh")
        sed_env=sed.sed_bootstrap_environment(poison,"cc","make","/selected/sed",
                                            "/selected/m4","/bin/sh","/selected/autopoint",str(macro))
        make_env=make.make_bootstrap_environment(poison)
    stale=("MAKEFLAGS","GNUMAKEFLAGS","CPATH","LIBRARY_PATH","CONFIG_SITE",
           "ac_cv_func_malloc_0_nonnull","gl_cv_func_readlink_works",
           "am_cv_CC_dependencies_compiler_type","lt_cv_sys_max_cmd_len",
           "ac_env_CC_value","M4PATH","AUTOM4TE_CFG","PKG_CONFIG_SYSROOT_DIR",
           "CCC_OVERRIDE_OPTIONS","CMAKE_TOOLCHAIN_FILE","CPPFLAGS","CFLAGS","LIBS")
    for env in (bash_env,sed_env,make_env):
        assert not set(env).intersection(stale), set(env).intersection(stale)
        for name in ("WHP_GNUM4_SEED","WHP_MAKE_SEED","WHP_CACHE_ROOT","PATH"):
            assert env[name]==poison[name]
    assert sed_env["M4"]=="/selected/m4" and sed_env["AUTOPOINT"]=="/selected/autopoint"
    assert sed_env["ACLOCAL_PATH"]==str(macro)
    assert sed_env["CONFIG_SHELL"]==sed_env["SHELL"]=="/bin/sh"
    assert "ACLOCAL_PATH" not in bash_env and "ACLOCAL_PATH" not in make_env
    assert "GUILE_LIBS" not in make_env and "GUILE_CFLAGS" not in make_env
    explicit=sed.sed_bootstrap_environment(dict(poison,WHP_SED_ACLOCAL_PATH=str(macro)),
                                          "cc","make","sed","m4","/bin/sh","autopoint",str(macro))
    assert explicit["ACLOCAL_PATH"]==str(macro)
    try:
        sed.sed_bootstrap_environment(dict(poison,WHP_SED_ACLOCAL_PATH="relative"),
                                     "cc","make","sed","m4","/bin/sh","autopoint","")
    except RuntimeError as exc:
        assert "WHP_SED_ACLOCAL_PATH" in str(exc)
    else:
        raise AssertionError("relative stage-specific macro directory accepted")
    # Reproduce real stale environment behavior before checking each fixed stage.
    cc=shutil.which("cc")
    make_cmd=shutil.which("gmake") or shutil.which("make")
    assert cc and make_cmd
    c=work/"probe.c"
    c.write_text("#include <stdlib.h>\nint main(void) { return 0; }\n")
    assert subprocess.run([cc,str(c),"-o",str(work/"bad")],env=poison,
                          capture_output=True).returncode!=0
    (work/"Makefile").write_text("all:\n\tprintf built > result\n")
    subprocess.run([make_cmd],cwd=work,env=poison,capture_output=True,check=True)
    assert not (work/"result").exists(), "MAKEFLAGS=-n should reproduce skipped build"
    for env in (bash_env,sed_env,make_env):
        subprocess.run([cc,str(c),"-o",str(work/"ok")],env=env,capture_output=True,check=True)
        subprocess.run([str(work/"ok")],env=env,check=True)
        subprocess.run([make_cmd],cwd=work,env=env,capture_output=True,check=True)
        assert (work/"result").read_text()=="built"
        (work/"result").unlink()
    # Source checkout overrides can redirect Git -C to a previous dependency.
    git=shutil.which("git")
    assert git
    git_env=clean_git_environment(os.environ)
    for name in ("current","previous"):
        repo=work/name
        repo.mkdir()
        subprocess.run([git,"init","-q",str(repo)],env=git_env,check=True)
        (repo/"identity").write_text(name)
        subprocess.run([git,"-C",str(repo),"add","identity"],env=git_env,check=True)
        subprocess.run([git,"-C",str(repo),"-c","user.name=Test","-c","user.email=test@example.invalid",
                        "commit","-qm","fixture"],env=git_env,check=True)
    stale_git=dict(os.environ,GIT_DIR=str(work/"previous/.git"),GIT_WORK_TREE=str(work/"previous"))
    # Before isolation an ordinary git -C itself reads the wrong worktree.
    assert subprocess.check_output([git,"-C",str(work/"current"),"show","HEAD:identity"],
                                   env=stale_git,text=True)=="previous"
    with patch.dict(os.environ,stale_git,clear=True):
        for module,fn in ((bash,bash.copy_bash_source),(make,make.copy_source)):
            with patch.object(module,"SUBMODULE_DIR",work/"current"),patch.object(module,"git_checkout_available",return_value=True):
                target=work/(module.__name__+"-archive")
                fn("HEAD",target)
                assert (target/"identity").read_text()=="current"
        sed.extract_git_archive(work/"current","HEAD",work/"sed-archive")
        assert (work/"sed-archive/identity").read_text()=="current"
    assert poison["MAKEFLAGS"]=="-n" and poison["CPATH"]==str(include)
print("Bash, sed and Make stage environment, real compile/make, and Git archive handoffs passed")

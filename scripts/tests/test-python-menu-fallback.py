#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import importlib.util
import os
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
CONFIG = ROOT / 'scripts' / 'whp-config' / 'config.py'
SCHEMA = ROOT / 'scripts' / 'whp-config' / 'menu-options.def'
SHELL_MENU = ROOT / 'scripts' / 'whp-config' / 'menuconfig.sh'
BUILD = ROOT / 'build.sh'


def load_config():
    spec = importlib.util.spec_from_file_location('whp_shell_menu_config', CONFIG)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


def schema_rows():
    rows = []
    for raw in SCHEMA.read_text(encoding='utf-8').splitlines():
        if not raw or raw.startswith('#'):
            continue
        key, section, label, kind, default, choices, group = raw.split('|', 6)
        rows.append((
            key,
            section,
            label,
            kind,
            default,
            tuple(filter(None, choices.split(','))),
            group,
        ))
    return rows


config = load_config()
expected = [
    (
        option.key,
        option.section,
        option.label,
        option.kind,
        option.default,
        option.choices,
        option.group,
    )
    for option in config.OPTIONS
]
assert schema_rows() == expected, 'shell menu schema drifted from config.py'

python_option = config.OPTION_BY_KEY['BOOTSTRAP_PYTHON']
assert python_option.section == 'Host features'
assert python_option.kind == 'choice'
assert python_option.default == 'auto'
assert python_option.choices == ('auto', 'y', 'n')

build = BUILD.read_text(encoding='utf-8')
menu = build.index('if [ "${1:-}" = menuconfig ]; then')
bootstrap = build.index('PYTHON=$(/bin/sh "$SOURCE_DIR/scripts/bootstrap-python.sh")')
assert menu < bootstrap, 'menuconfig still depends on bootstrapping Python first'
assert 'WHP_MENUCONFIG_SHELL=' in build
assert 'BOOTSTRAP_PYTHON' in build
assert 'elif [ "$BOOTSTRAP_PYTHON" = 1 ]; then' in build
assert 'if [ "$BOOTSTRAP_PYTHON" = 0 ]; then' in build

job_keys = ('WHP_PYTHON_JOBS', 'WHP_PYTHON_COMPILEALL_JOBS')
for key in job_keys:
    option = config.OPTION_BY_KEY[key]
    assert option.default == 'auto'
    for value in ('auto', '1', '2', '8'):
        config.validate_value(option, value)
    for value in ('0', '01', '-1', 'all', ''):
        try:
            config.validate_value(option, value)
        except ValueError:
            pass
        else:
            raise AssertionError(f'{key} accepted {value!r}')

# Exercise the actual early reader without selecting or building a runtime.
start = build.index('whp_config_python_setting()')
end = build.index('# Explicit PYTHON remains authoritative.', start)
reader = build[start:end]
keys = (*job_keys, 'WHP_PYTHON_TEST_MODULES', 'WHP_PYTHON_ALLOCATOR',
        'WHP_PYTHON_DARWIN_ARCH')
env = {k: v for k, v in os.environ.items() if k not in keys}
with tempfile.TemporaryDirectory() as tmp:
    profile = pathlib.Path(tmp) / '.whpconfig'
    profile.write_text('WHP_PYTHON_JOBS=3\n'
                       ' WHP_PYTHON_JOBS = 4 \n'
                       'WHP_PYTHON_COMPILEALL_JOBS=1\n'
                       'WHP_PYTHON_TEST_MODULES=n\n'
                       'WHP_PYTHON_ALLOCATOR=mimalloc\n'
                       'WHP_PYTHON_DARWIN_ARCH=arm64e\n'
                       'OTHER=$(exit 99)\n')
    script = ('set -eu\nWHP_USER_CONFIG="$1"\n' + reader +
              '\nprintf "%s\\n" "$WHP_PYTHON_JOBS" '
              '"$WHP_PYTHON_COMPILEALL_JOBS" "$WHP_PYTHON_TEST_MODULES" '
              '"$WHP_PYTHON_ALLOCATOR" "$WHP_PYTHON_DARWIN_ARCH"\n')
    cmd = ['/bin/sh', '-c', script, 'test', str(profile)]
    assert subprocess.check_output(cmd, env=env, text=True).splitlines() == [
        '4', '1', 'n', 'mimalloc', 'arm64e']
    assert subprocess.check_output(cmd, env=dict(env, WHP_PYTHON_JOBS='2'),
                                   text=True).splitlines()[0] == '2'
    profile.unlink()
    assert subprocess.check_output(cmd, env=env, text=True).splitlines() == [
        'auto', 'auto', 'auto', 'default', 'native']

bootstrap_source = (ROOT / 'scripts/bootstrap-python.sh').read_text()
start = bootstrap_source.index('resolve_python_jobs()')
end = bootstrap_source.index('# Do not infer the pointer-authentication ABI', start)
job_policy = bootstrap_source[start:end]
for global_jobs, native, bytecode, expected in (
    ('', 'auto', 'auto', '1 1'),
    ('1', 'auto', 'auto', '1 1'),
    ('32', 'auto', 'auto', '2 2'),
    ('32', '4', '1', '4 1'),
    ('1', 'auto', '3', '1 3'),
    ('2', '0', 'auto', None),
    ('2', 'auto', '0', None),
    ('2', '01', 'auto', None),
):
    result = subprocess.run(
        ['/bin/sh', '-c',
         'set -eu\nfail() { echo "$*" >&2; exit 1; }\n'
         'build_mode=posix\n' + job_policy +
         '\nprintf "%s %s\\n" "$python_jobs" "$python_compileall_jobs"'],
        env=dict(env, JOBS=global_jobs, WHP_PYTHON_JOBS=native,
                 WHP_PYTHON_COMPILEALL_JOBS=bytecode),
        text=True, capture_output=True)
    if expected is None:
        assert result.returncode != 0
    else:
        assert result.returncode == 0, result.stderr
        assert result.stdout.strip() == expected

make_job = bootstrap_source.index('set -- "-j$python_jobs"')
make_call = bootstrap_source.index('"$bootstrap_make" "$@"', make_job)
assert 'set -- "$@" -W "$PYTHON_SOURCE_DIR/$changed_source"' in bootstrap_source[make_job:make_call]
assert '"COMPILEALL_OPTS=-j$python_compileall_jobs"' in bootstrap_source
marker = bootstrap_source.split('expected_config=$(cat <<EOF', 1)[1].split('EOF', 1)[0]
assert 'python_jobs' not in marker and 'python_compileall_jobs' not in marker
for path in (SHELL_MENU, BUILD, ROOT / 'scripts/bootstrap-python.sh'):
    subprocess.run(['/bin/sh', '-n', str(path)], check=True)
print('WHP no-Python menuconfig fallback: verified')

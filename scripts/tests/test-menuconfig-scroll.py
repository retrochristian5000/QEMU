#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import importlib.util
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
CONFIG_DIR = ROOT / 'scripts' / 'whp-config'
CONFIG_TOOL = CONFIG_DIR / 'config.py'
MENU_TOOL = CONFIG_DIR / 'menuconfig.py'
sys.path.insert(0, str(CONFIG_DIR))


def load_config_module():
    spec = importlib.util.spec_from_file_location('whp_config_scroll', CONFIG_TOOL)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


def load_menu_module():
    spec = importlib.util.spec_from_file_location('whp_menuconfig_scroll', MENU_TOOL)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class FakeScreen:
    def __init__(self, keys, height=10, width=120):
        self.keys = list(keys)
        self.height = height
        self.width = width
        self.frames = []
        self.current = []

    def keypad(self, enabled):
        del enabled

    def erase(self):
        if self.current:
            self.frames.append(self.current)
        self.current = []

    def getmaxyx(self):
        return self.height, self.width

    def addnstr(self, y, x, text, limit, attr=0):
        self.current.append((y, x, str(text)[:limit], attr))

    def refresh(self):
        pass

    def getch(self):
        if not self.keys:
            raise AssertionError('menu requested more input than the test supplied')
        return self.keys.pop(0)


class MenuconfigScrollTests(unittest.TestCase):
    def test_selection_is_kept_inside_viewport(self):
        menu = load_menu_module()
        self.assertEqual(menu._scroll_top(20, 0, 0, 5), 0)
        self.assertEqual(menu._scroll_top(20, 5, 0, 5), 1)
        self.assertEqual(menu._scroll_top(20, 12, 8, 5), 8)
        self.assertEqual(menu._scroll_top(20, 3, 8, 5), 3)
        self.assertEqual(menu._scroll_top(20, 19, 3, 5), 15)

    def test_viewport_clamps_to_bounds(self):
        menu = load_menu_module()
        self.assertEqual(menu._scroll_top(3, 2, 100, 10), 0)
        self.assertEqual(menu._scroll_top(20, 19, 100, 5), 15)
        self.assertEqual(menu._scroll_top(20, 0, -5, 5), 0)
        self.assertEqual(menu._scroll_top(20, 10, 7, 0), 0)

    def test_invalid_menu_save_is_shown_and_user_can_quit(self):
        config = load_config_module()
        menu = load_menu_module()
        if menu.curses is None:
            self.skipTest('curses unavailable')

        state = config.ConfigState(config.default_values(), {})
        state.values['QEMU_TSAN'] = 'y'
        state.values['QEMU_ASAN'] = 'y'
        screen = FakeScreen([ord('s'), ord('q')])
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            with mock.patch.object(menu.curses, 'curs_set', return_value=None):
                menu._run(screen, path, state)
            if screen.current:
                screen.frames.append(screen.current)
            self.assertFalse(path.exists())
            self.assertTrue(any(
                'Cannot save: QEMU_TSAN=y' in text
                for frame in screen.frames for _, _, text, _ in frame
            ))

    def test_save_message_persists_across_navigation_without_restoring_values(self):
        config = load_config_module()
        menu = load_menu_module()
        if menu.curses is None:
            self.skipTest('curses unavailable')

        state = config.ConfigState(config.default_values(), {})
        first_key = config.OPTIONS[0].key
        original = state.values[first_key]
        screen = FakeScreen([ord('s'), menu.curses.KEY_DOWN, ord('q')])

        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            with mock.patch.object(menu.curses, 'curs_set', return_value=None):
                menu._run(screen, path, state)
            if screen.current:
                screen.frames.append(screen.current)

            saved_text = f'Saved {path}'
            footer_y = screen.height - 2
            saved_frames = [
                frame for frame in screen.frames
                if any(y == footer_y and text == saved_text for y, _, text, _ in frame)
            ]
            self.assertGreaterEqual(len(saved_frames), 2)
            self.assertEqual(state.values[first_key], original)


    def test_filtered_menu_preserves_only_matching_context(self):
        menu = load_menu_module()
        rows = menu._flatten_items('PC speaker')
        self.assertEqual([row[0] for row in rows],
                         ['section', 'group', 'option', 'option'])
        self.assertEqual(rows[0][1], 'QEMU hardware')
        self.assertEqual(rows[1][1], 'PC speaker')
        self.assertEqual(
            [row[2].key for row in rows if row[0] == 'option'],
            ['I386_AUDIO_PCSPK', 'PPC_AUDIO_PCSPK'],
        )
        self.assertEqual(menu._flatten_items('no-such-configuration-option'), [])

    def test_section_positions_stay_consistent_when_filtered(self):
        menu = load_menu_module()
        rows = menu._flatten_items()
        selectable = menu._selectable_positions(rows)
        sections = menu._section_positions(rows, selectable)
        self.assertEqual(len(sections), len(menu.whp_config.sections()))
        self.assertEqual(sections[0], 0)
        self.assertEqual(sorted(set(sections)), sections)

    def test_find_edit_and_revert_clear_unsaved_flag(self):
        config = load_config_module()
        menu = load_menu_module()
        if menu.curses is None:
            self.skipTest('curses unavailable')

        state = config.ConfigState(config.default_values(), {})
        initial = dict(state.values)
        screen = FakeScreen([ord('/'), ord(' '), ord(' '), ord(' '), ord('q')])
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            with mock.patch.object(menu.curses, 'curs_set', return_value=None), \
                 mock.patch.object(menu, '_edit_string', return_value='QEMU_HOST_LTO_MODE'):
                menu._run(screen, path, state)
            self.assertEqual(state.values, initial)
            self.assertFalse(path.exists())
            self.assertTrue(any(
                'Filter: QEMU_HOST_LTO_MODE' in text
                for frame in screen.frames for _, _, text, _ in frame
            ))
            self.assertEqual(screen.current[-1][2], 'Saved')

    def test_find_reports_no_match_without_losing_previous_selection(self):
        config = load_config_module()
        menu = load_menu_module()
        if menu.curses is None:
            self.skipTest('curses unavailable')

        state = config.ConfigState(config.default_values(), {})
        screen = FakeScreen([ord('/'), ord('q')])
        with tempfile.TemporaryDirectory() as td:
            with mock.patch.object(menu.curses, 'curs_set', return_value=None), \
                 mock.patch.object(menu, '_edit_string', return_value='missing-xyz'):
                menu._run(screen, pathlib.Path(td) / '.whpconfig', state)
        self.assertTrue(any(
            'No settings match' in text
            for frame in [*screen.frames, screen.current]
            for _, _, text, _ in frame
        ))

    def test_conflicting_edits_report_problem_before_save(self):
        config = load_config_module()
        menu = load_menu_module()
        if menu.curses is None:
            self.skipTest('curses unavailable')

        state = config.ConfigState(config.default_values(), {})
        screen = FakeScreen([
            ord('/'), ord(' '), ord('/'), ord(' '), ord('q'), ord('q'),
        ])
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            with mock.patch.object(menu.curses, 'curs_set', return_value=None), \
                 mock.patch.object(menu, '_edit_string',
                                   side_effect=['QEMU_TSAN', 'QEMU_ASAN']):
                menu._run(screen, path, state)
            self.assertFalse(path.exists())
        self.assertTrue(any(
            'Conflict (fix before saving)' in text
            for frame in screen.frames for _, _, text, _ in frame
        ))


    def test_inactive_subordinate_options_match_shell_and_preserve_values(self):
        import subprocess

        config = load_config_module()
        values = config.default_values()
        children = {
            'QEMU_PGO_TRAIN_SCRIPT': 'manual',
            'QEMU_TEST_SCOPE': 'full',
            'INSTALL_RUNTIME_BASH': 'y',
            'WHP_DTC_FETCH_MISSING': 'y',
        }
        values.update(children)
        values.update({
            'QEMU_HOST_PGO': 'off', 'RUN_TESTS': 'n',
            'INSTALL_AFTER_BUILD': 'n', 'QEMU_FDT_MODE': 'system',
        })
        shell = CONFIG_DIR / 'menuconfig.sh'
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            for enabled in (False, True):
                if enabled:
                    values.update({
                        'QEMU_HOST_PGO': 'on', 'RUN_TESTS': 'y',
                        'INSTALL_AFTER_BUILD': 'y', 'QEMU_FDT_MODE': 'internal',
                    })
                config.save_config(path, config.ConfigState(values))
                output = subprocess.run(
                    ['/bin/sh', str(shell), str(path), '--dump'],
                    capture_output=True, text=True, check=True,
                ).stdout
                visible = {o.key for o in config.visible_options(values)}
                for child, original in children.items():
                    self.assertEqual(child in visible, enabled, child)
                    self.assertEqual(child in output, enabled, child)
                    self.assertEqual(config.load_config(path).values[child], original)
            values['QEMU_DOWNLOAD_DEPENDENCIES'] = 'n'
            config.save_config(path, config.ConfigState(values))
            output = subprocess.run(
                ['/bin/sh', str(shell), str(path), '--dump'],
                capture_output=True, text=True, check=True,
            ).stdout
            self.assertNotIn('WHP_DTC_FETCH_MISSING', output)
            self.assertNotIn('WHP_DTC_FETCH_MISSING',
                             {o.key for o in config.visible_options(values)})

    def test_tristate_exports_derive_from_option_definitions(self):
        config = load_config_module()
        values = config.default_values()
        values.update({'BOOTSTRAP_GLIB': 'auto', 'QEMU_WERROR': 'auto',
                       'WHP_DTC_FETCH_MISSING': 'auto',
                       'I386_AUDIO_SB16': 'y'})
        assignments = config.shell_assignments(config.ConfigState(values), {})
        for key in ('BOOTSTRAP_GLIB', 'QEMU_WERROR', 'WHP_DTC_FETCH_MISSING'):
            self.assertIn(f"{key}='auto'", assignments)
        self.assertIn("I386_AUDIO_SB16='y'", assignments)
        self.assertNotIn('I386_AUDIO_SB16', config.SHELL_TRI_STATE_KEYS)

    def test_all_emulators_collapses_individual_rows_without_changing_values(self):
        config = load_config_module()
        menu = load_menu_module()
        values = config.default_values()
        individual = {
            key: values[key] for key in config.SYSTEM_EMULATOR_KEYS
        }
        self.assertEqual(values['BUILD_QEMU_SYSTEM_ALL'], 'n')
        expanded = menu._flatten_items(values=values)
        expanded_keys = [
            option.key for kind, _, option in expanded if kind == 'option'
        ]
        self.assertTrue(set(individual).issubset(expanded_keys))

        values['BUILD_QEMU_SYSTEM_ALL'] = 'y'
        collapsed = menu._flatten_items(values=values)
        collapsed_keys = [
            option.key for kind, _, option in collapsed if kind == 'option'
        ]
        self.assertIn('BUILD_QEMU_SYSTEM_ALL', collapsed_keys)
        self.assertTrue(set(individual).isdisjoint(collapsed_keys))
        self.assertEqual(
            menu._flatten_items('qemu-system-i386', values), [],
        )
        self.assertEqual(
            {key: values[key] for key in individual}, individual,
        )

        values['BUILD_QEMU_SYSTEM_ALL'] = 'n'
        restored_keys = [
            option.key for kind, _, option
            in menu._flatten_items(values=values) if kind == 'option'
        ]
        self.assertTrue(set(individual).issubset(restored_keys))
        self.assertEqual(
            {key: values[key] for key in individual}, individual,
        )

    def test_toggle_all_emulators_reflows_curses_menu(self):
        config = load_config_module()
        menu = load_menu_module()
        if menu.curses is None:
            self.skipTest('curses unavailable')

        values = config.default_values()
        snapshot = dict(values)
        state = config.ConfigState(values, {})
        screen = FakeScreen(
            [ord('/'), ord(' '), ord(' '), ord('q')],
            height=20, width=120,
        )
        with tempfile.TemporaryDirectory() as td:
            with mock.patch.object(menu.curses, 'curs_set', return_value=None), \
                 mock.patch.object(menu, '_edit_string', return_value='System emulators'):
                menu._run(screen, pathlib.Path(td) / '.whpconfig', state)
        frames = [*screen.frames, screen.current]
        self.assertTrue(any(
            'System emulators (collapsed)' in text
            for frame in frames for _, _, text, _ in frame
        ))
        self.assertTrue(any(
            'System emulators (expanded)' in text
            for frame in frames for _, _, text, _ in frame
        ))
        self.assertEqual(state.values, snapshot)
        self.assertEqual(screen.current[-1][2], 'Saved')


    def test_llvm_group_expands_and_collapses_without_losing_settings(self):
        config = load_config_module()
        menu = load_menu_module()
        values = config.default_values()
        values['NATIVE_LLVM_CXX_STANDARD'] = '26'
        values['NATIVE_LLVM_LINK_JOBS'] = '3'
        snapshot = {key: values[key] for key in config.NATIVE_LLVM_DETAIL_KEYS}
        collapsed = menu._flatten_items(values=values)
        self.assertIn(
            'BOOTSTRAP_NATIVE_LLVM',
            [option.key for kind, _, option in collapsed if kind == 'option'],
        )
        self.assertFalse(set(snapshot).intersection(
            option.key for kind, _, option in collapsed if kind == 'option'
        ))
        self.assertEqual(menu._flatten_items('Native LLVM precompiled headers', values), [])
        values['BOOTSTRAP_NATIVE_LLVM'] = 'y'
        expanded = menu._flatten_items(values=values)
        self.assertTrue(set(snapshot).issubset(
            option.key for kind, _, option in expanded if kind == 'option'
        ))
        values['BOOTSTRAP_NATIVE_LLVM'] = 'n'
        self.assertEqual(
            {key: values[key] for key in snapshot}, snapshot,
        )

    def test_llvm_parent_reflows_curses_without_changing_preferences(self):
        config = load_config_module()
        menu = load_menu_module()
        if menu.curses is None:
            self.skipTest('curses unavailable')
        values = config.default_values()
        values['NATIVE_LLVM_CXX_STANDARD'] = '26'
        state = config.ConfigState(values, {})
        snapshot = dict(values)
        screen = FakeScreen([ord('/'), ord(' '), ord(' '), ord('q')],
                            height=20, width=130)
        with tempfile.TemporaryDirectory() as td:
            path = pathlib.Path(td) / '.whpconfig'
            with mock.patch.object(menu.curses, 'curs_set', return_value=None), \
                 mock.patch.object(menu, '_edit_string',
                                   return_value='Native LLVM bootstrap'):
                menu._run(screen, path, state)
        all_frames = [*screen.frames, screen.current]
        self.assertTrue(any(
            'Native LLVM bootstrap (expanded)' in text
            for frame in all_frames for _, _, text, _ in frame
        ))
        self.assertTrue(any(
            'Native LLVM bootstrap (collapsed)' in text
            for frame in all_frames for _, _, text, _ in frame
        ))
        self.assertEqual(state.values, snapshot)
        self.assertFalse(path.exists())

if __name__ == '__main__':
    unittest.main()

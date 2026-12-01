#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check optional media bootstrap selection without building dependencies."""

import itertools
import pathlib
import subprocess

SOURCE = pathlib.Path(__file__).resolve().parents[1] / "whp-build/host-libraries.sh"


def main():
    cases = 0
    for host, cocoa, coreaudio, video, audio, jack, mode in itertools.product(
        ("macos", "linux"), ("auto", "1", "0"), ("auto", "1", "0"),
        ("auto", "1", "0"), ("auto", "1", "0"), ("auto", "1", "0"),
        ("auto", "1", "0"),
    ):
        env = dict(
            WHP_HOST_OS=host, MACOS_ENABLE_COCOA=cocoa,
            MACOS_ENABLE_COREAUDIO=coreaudio, QEMU_ENABLE_SDL=video,
            QEMU_ENABLE_SDL_AUDIO=audio, QEMU_ENABLE_JACK=jack,
        )
        native_video_audio = host == "macos" and cocoa == coreaudio == "1"
        native_audio = host == "macos" and coreaudio == "1"
        sdl_needed = mode == "1" or (mode == "auto" and (
            "1" in (video, audio) or
            ((video, audio) != ("0", "0") and not native_video_audio)
        ))
        jack_needed = mode == "1" or (mode == "auto" and (
            jack == "1" or (jack != "0" and not native_audio)
        ))
        result = subprocess.run(
            ["/bin/sh", "-c",
             '. "$1"; if whp_optional_media_bootstrap_needed sdl "$2"; '
             'then echo yes; else echo no; fi; '
             'if whp_optional_media_bootstrap_needed jack "$2"; '
             'then echo yes; else echo no; fi',
             "test", str(SOURCE), mode],
            env=env, check=True, capture_output=True, text=True,
        )
        expected = ["yes" if needed else "no"
                    for needed in (sdl_needed, jack_needed)]
        assert result.stdout.splitlines() == expected, (env, mode, result.stdout)
        cases += 1
    print(f"Optional media bootstrap policy: {cases} combinations passed")


if __name__ == "__main__":
    main()

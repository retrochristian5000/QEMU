#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Send a completed QEMU LPT capture through a local USB CUPS queue."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile


def command(args, timeout=60):
    env = dict(os.environ, LC_ALL="C")
    return subprocess.run(args, env=env, check=True, capture_output=True,
                          text=True, timeout=timeout).stdout


def usb_queue(queue):
    if not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.-]*", queue):
        raise ValueError("Specify a single CUPS queue name")
    output = command(["lpstat", "-h", "localhost", "-v", queue])
    prefix = f"device for {queue}: "
    uris = [line[len(prefix):].strip() for line in output.splitlines()
            if line.startswith(prefix)]
    if len(uris) != 1 or not uris[0].startswith("usb://"):
        raise ValueError("Selected queue is not a local usb:// CUPS queue")
    return uris[0]


def bridge(capture, queue, language, submit=False):
    capture = Path(capture).resolve(strict=True)
    if not capture.is_file() or not capture.stat().st_size:
        raise ValueError("Expected a completed, nonempty capture file")
    with capture.open("rb") as stream:
        magic = stream.read(5)
    if language == "postscript" and not magic.startswith(b"%!"):
        raise ValueError("Capture does not start with a PostScript header")
    if language == "pdf" and magic != b"%PDF-":
        raise ValueError("Capture does not start with a PDF header")
    if language not in ("postscript", "pdf"):
        raise ValueError("Unsupported capture language")

    uri = usb_queue(queue)
    if not submit:
        return f"USB queue verified: {queue} ({uri}); no job submitted"

    with tempfile.TemporaryDirectory(prefix="qemu-lpt-usb-") as directory:
        document = capture
        if language == "postscript":
            document = Path(directory) / "job.pdf"
            command(["gs", "-dSAFER", "-dBATCH", "-dNOPAUSE",
                     "-sDEVICE=pdfwrite", "-sOutputFile=" + str(document),
                     "-f", str(capture)], timeout=120)
            with document.open("rb") as stream:
                if stream.read(5) != b"%PDF-":
                    raise ValueError("Conversion did not produce a PDF")
        # Do not use raw mode: the installed queue must render for the printer.
        # Do not retry submission automatically after an ambiguous failure.
        return command(["lp", "-h", "localhost", "-d", queue,
                        str(document)]).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--queue", required=True)
    parser.add_argument("--language", choices=("postscript", "pdf"),
                        required=True)
    parser.add_argument("--submit", action="store_true",
                        help="explicitly submit a physical print job")
    args = parser.parse_args()
    try:
        print(bridge(args.capture, args.queue, args.language, args.submit))
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        parser.exit(1, f"lpt-usb: {exc}; check queue before retrying\n")


if __name__ == "__main__":
    main()

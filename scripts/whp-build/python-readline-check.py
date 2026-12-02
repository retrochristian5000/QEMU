# SPDX-License-Identifier: GPL-2.0-or-later
"""Check a managed interpreter's readline backend without terminal I/O."""
import importlib.util
import sys
import sysconfig


def check_history(module, expected):
    actual = getattr(module, "backend", None)
    version = getattr(module, "_READLINE_LIBRARY_VERSION", "unknown")
    if actual != expected:
        flags = sysconfig.get_config_var("MODULE_READLINE_LDFLAGS")
        location = getattr(module, "__file__", "built-in")
        raise RuntimeError(
            f"readline backend mismatch: expected {expected!r}, "
            f"loaded {actual!r} (library {version!r}); "
            f"module={location!r}, configured linker flags={flags!r}. "
            "Select WHP_PYTHON_READLINE=editline for libedit, "
            "or provide an actual GNU Readline installation via "
            "WHP_PYTHON_READLINE_PREFIX."
        )
    # Older libedit builds may not expose clear_history(). Work relative
    # to the existing history length in this disposable interpreter.
    before = module.get_current_history_length()
    value = "whp-readline-probe"
    module.add_history(value)
    after = module.get_current_history_length()
    item = module.get_history_item(before + 1) if after == before + 1 else None
    if after != before + 1 or item != value:
        raise RuntimeError(
            f"readline history probe failed for {actual} ({version}): "
            f"length {before} -> {after}, item {item!r}"
        )


def main(expected):
    if expected == "no":
        spec = importlib.util.find_spec("readline")
        if spec is not None:
            raise RuntimeError(f"readline unexpectedly present: {spec.origin}")
        return
    import readline

    check_history(readline, expected)


if __name__ == "__main__":
    main(sys.argv[1])

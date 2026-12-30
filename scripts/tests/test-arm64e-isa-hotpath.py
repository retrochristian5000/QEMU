#!/usr/bin/env python3
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
piix = (ROOT / "hw/isa/piix-irq.c").read_text(encoding="utf-8")
ich9 = (ROOT / "hw/isa/lpc_ich9.c").read_text(encoding="utf-8")

# The legacy fast path and MIRQ0-aware path must both sample the effective
# PIC pin before/after updating the PIRQ bit. The old direct assignment
# assertion rejected the correct MIRQ0 implementation before LLVM compiled.
start = piix.index("static void piix_set_pci_irq_level(PIIXState *s")
end = piix.index("\n}\n", start) + 3
piix_level = piix[start:end]
assert "static bool piix_get_irq_pic_level(uint64_t levels, int pic_irq)" in piix
for name in ("old_level", "new_level"):
    assert re.search(
        rf"{name}\s*=\s*s->mirq0_secondary_ide\s*"
        r"\?\s*piix_mirq0_pic_level\(s, pic_irq\)\s*"
        r":\s*piix_get_irq_pic_level\(s->pic_levels, pic_irq\);",
        piix_level,
    ), f"missing PIIX ISA {name} fast/MIRQ0 routing contract"
assert (piix_level.index("old_level =") <
        piix_level.index("piix_set_pci_irq_level_internal(") <
        piix_level.index("new_level ="))
assert "if (old_level != new_level)" in piix_level
assert "qemu_set_irq(s->isa_irqs_in[pic_irq], new_level);" in piix_level
assert "piix_set_irq_pic(s, pic_irq);" not in piix_level

# Exercise production C routines, not only structural source tokens. The
# shared harness checks route decoding, wired-OR levels and dispatch counts.
subprocess.run([sys.executable, str(ROOT / "scripts/tests/test-piix3-mirq0.py")],
               check=True)

for token in (
    "static bool ich9_lpc_pic_has_pirq_source",
    "static bool ich9_lpc_pic_has_other_source",
    "if (!pic_dis &&",
    "!ich9_lpc_pic_has_other_source(lpc, pic_irq, pirq)",
    "if (apic_gsi != lpc->sci_gsi || !lpc->sci_level)",
):
    assert token in ich9, f"missing ICH9 ISA hot-path contract: {token}"

start = ich9.index("static void ich9_lpc_set_irq")
end = ich9.index("\n}\n", start) + 3
ich9_set = ich9[start:end]
assert "ich9_lpc_update_pic" not in ich9_set
assert "ich9_lpc_update_apic" not in ich9_set

start = ich9.index("static void ich9_set_sci")
end = ich9.index("\n}\n", start) + 3
sci = ich9[start:end]
assert "pci_bus_get_irq_level" in sci
assert "ich9_lpc_pic_has_pirq_source" in sci

print("ARM64e ISA IRQ hot-path audit passed")

/*
 * Intel 8741 UPI-41 program execution subset.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Intel MCS-48 and UPI-41 Assembly Language Manual, 9800255D,
 * December 1978, chapters 3 and 4. Implement polling and DBB transfer
 * instructions first. Do not silently execute UPI-41A-only opcodes
 * or pretend to execute the unimplemented instruction set.
 */

#include "qemu/osdep.h"
#include "hw/input/intel-8741-program.h"

#define PROGRAM_MASK (INTEL_8741_PROGRAM_SIZE - 1)

void intel_8741_program_reset(Intel8741Program *s)
{
    /* Deterministic initialization for the experimental core. */
    memset(s, 0, sizeof(*s));
    /* Quasi-bidirectional ports reset to released (high) outputs. */
    memset(s->port_latch, 0xff, sizeof(s->port_latch));
    memset(s->port_input, 0xff, sizeof(s->port_input));
    s->test_input[0] = true;
    s->test_input[1] = true;
}

void intel_8741_program_set_port_input(Intel8741Program *s,
                                       unsigned int port, uint8_t levels)
{
    assert(port == 1 || port == 2);
    s->port_input[port - 1] = levels;
}

uint8_t intel_8741_program_get_port_latch(const Intel8741Program *s,
                                          unsigned int port)
{
    assert(port == 1 || port == 2);
    return s->port_latch[port - 1];
}

void intel_8741_program_set_test_input(Intel8741Program *s,
                                       unsigned int pin, bool level)
{
    assert(pin < 2);
    s->test_input[pin] = level;
}

uint8_t intel_8741_program_psw(const Intel8741Program *s,
                               const Intel8741Core *core)
{
    return (s->psw & ~(INTEL_8741_PSW_F0 | INTEL_8741_PSW_FIXED)) |
           INTEL_8741_PSW_FIXED |
           ((core->status & INTEL_8741_F0) ? INTEL_8741_PSW_F0 : 0);
}

static void intel_8741_write_psw(Intel8741Program *s, Intel8741Core *core,
                                uint8_t value)
{
    s->psw = value & ~(INTEL_8741_PSW_F0 | INTEL_8741_PSW_FIXED);
    intel_8741_mcu_set_f0(core, !!(value & INTEL_8741_PSW_F0));
}

static uint8_t *intel_8741_reg(Intel8741Program *s, unsigned int reg)
{
    return &s->ram[(s->psw & INTEL_8741_PSW_BS ? 24 : 0) + reg];
}

static uint8_t *intel_8741_indirect(Intel8741Program *s, unsigned int reg)
{
    return &s->ram[*intel_8741_reg(s, reg) & (INTEL_8741_RAM_SIZE - 1)];
}

static void intel_8741_add(Intel8741Program *s, uint8_t value, bool with_carry)
{
    unsigned int carry = with_carry && (s->psw & INTEL_8741_PSW_C);
    unsigned int sum = s->acc + value + carry;
    unsigned int low = (s->acc & 0xf) + (value & 0xf) + carry;

    s->psw &= ~(INTEL_8741_PSW_C | INTEL_8741_PSW_AC);
    if (sum > UINT8_MAX) {
        s->psw |= INTEL_8741_PSW_C;
    }
    if (low > 0xf) {
        s->psw |= INTEL_8741_PSW_AC;
    }
    s->acc = sum;
}

static void intel_8741_timer_increment(Intel8741Program *s)
{
    if (++s->timer == 0) {
        s->timer_flag = true;
        if (s->timer_irq_enabled) {
            s->timer_irq_pending = true;
        }
    }
}

/*
 * Advance the timer for completed machine cycles. The polling interpreter
 * has no independent oscillator. In counter mode the supplied T1 level
 * is constant throughout an instruction, so sample it once per step.
 */
static void intel_8741_timer_advance(Intel8741Program *s, unsigned int cycles)
{
    if (s->timer_mode == INTEL_8741_TIMER_RUNNING) {
        s->timer_prescaler += cycles;
        if (s->timer_prescaler >= 32) {
            s->timer_prescaler -= 32;
            intel_8741_timer_increment(s);
        }
    } else if (s->timer_mode == INTEL_8741_COUNTER_RUNNING) {
        if (s->counter_t1 && !s->test_input[1]) {
            intel_8741_timer_increment(s);
        }
        s->counter_t1 = s->test_input[1];
    }
}

/*
 * Machine cycles for the implemented original UPI-41 subset.
 * Intel manual 9800255D, Appendix A, instruction summary.
 */
static unsigned int intel_8741_instruction_cycles(uint8_t op)
{
    if ((op & 0xf8) == 0xb8 || (op & 0xf8) == 0xe8 ||
        (op & 0x1f) == 0x12) {
        return 2; /* MOV Rn,#data; DJNZ; JB */
    }

    switch (op) {
    case 0x03: case 0x13: case 0x23: /* Immediate accumulator operands */
    case 0x43: case 0x53: case 0xd3: /* Logical immediate operands */
    case 0xa3: case 0xb3: case 0xe3: /* Program memory lookups */
    case 0xb0: case 0xb1:             /* MOV @Rn,#data */
    case 0x09: case 0x0a:             /* IN A,Pp */
    case 0x39: case 0x3a:             /* OUTL Pp,A */
    case 0x89: case 0x8a: case 0x99: case 0x9a: /* Port masks */
    case 0x16:                        /* JTF */
    case 0xc6: case 0x96: case 0xe6: case 0xf6:
    case 0xb6: case 0x76: case 0x26: case 0x36:
    case 0x46: case 0x56: case 0x86: case 0xd6: /* Conditional jumps */
    case 0x14: case 0x34: case 0x54: case 0x74: /* CALL */
    case 0x04: case 0x24: case 0x44: case 0x64: /* JMP */
    case 0x83: case 0x93:             /* RET/RETR */
        return 2;
    default:
        return 1;
    }
}

static void intel_8741_push_pc(Intel8741Program *s, Intel8741Core *core,
                               uint16_t pc)
{
    unsigned int sp = s->psw & INTEL_8741_PSW_SP;

    s->ram[8 + 2 * sp] = pc;
    s->ram[9 + 2 * sp] = (pc >> 8) |
                         (intel_8741_program_psw(s, core) & 0xf0);
    s->psw = (s->psw & ~INTEL_8741_PSW_SP) | ((sp + 1) & 7);
}

/* Original UPI-41 write interrupt uses IBF, not an external INT pin. */
static bool intel_8741_interrupt(Intel8741Program *s, Intel8741Core *core)
{
    unsigned int vector;

    if (s->irq_active) {
        return false;
    }
    if (s->write_irq_enabled && (core->status & INTEL_8741_IBF)) {
        vector = 3;
    } else if (s->timer_irq_enabled && s->timer_irq_pending) {
        vector = 7;
        s->timer_irq_pending = false;
    } else {
        return false;
    }

    intel_8741_push_pc(s, core, s->pc);
    s->irq_active = true;
    s->pc = vector;
    intel_8741_timer_advance(s, 2);
    s->cycles += 2;
    return true;
}

Intel8741StepResult intel_8741_program_step(Intel8741Program *s,
                                           Intel8741Core *core,
                                           const uint8_t *rom,
                                           size_t rom_size)
{
    uint16_t next;
    uint8_t op, value;
    unsigned int sp, cycles;
    uint8_t *reg;
    bool command, taken;

    if (!rom || rom_size != INTEL_8741_PROGRAM_SIZE ||
        s->pc >= INTEL_8741_PROGRAM_SIZE) {
        return INTEL_8741_STEP_INVALID;
    }

    if (intel_8741_interrupt(s, core)) {
        return INTEL_8741_STEP_OK;
    }

    op = rom[s->pc];
    cycles = intel_8741_instruction_cycles(op);
    next = (s->pc + 1) & PROGRAM_MASK;

    /* Contiguous register opcode groups all address the active bank. */
    switch (op & 0xf8) {
    case 0x18: /* INC Rn */
        ++*intel_8741_reg(s, op & 7);
        goto complete;
    case 0xc8: /* DEC Rn */
        --*intel_8741_reg(s, op & 7);
        goto complete;
    case 0x28: /* XCH A,Rn */
        reg = intel_8741_reg(s, op & 7);
        value = *reg;
        *reg = s->acc;
        s->acc = value;
        goto complete;
    case 0xa8: /* MOV Rn,A */
        *intel_8741_reg(s, op & 7) = s->acc;
        goto complete;
    case 0xb8: /* MOV Rn,#data */
        *intel_8741_reg(s, op & 7) = rom[next];
        next = (next + 1) & PROGRAM_MASK;
        goto complete;
    case 0xf8: /* MOV A,Rn */
        s->acc = *intel_8741_reg(s, op & 7);
        goto complete;
    case 0xe8: /* DJNZ Rn,addr */
        taken = --*intel_8741_reg(s, op & 7) != 0;
        goto branch;
    case 0x48: /* ORL A,Rn */
        s->acc |= *intel_8741_reg(s, op & 7);
        goto complete;
    case 0x58: /* ANL A,Rn */
        s->acc &= *intel_8741_reg(s, op & 7);
        goto complete;
    case 0xd8: /* XRL A,Rn */
        s->acc ^= *intel_8741_reg(s, op & 7);
        goto complete;
    case 0x68: /* ADD A,Rn */
    case 0x78: /* ADDC A,Rn */
        intel_8741_add(s, *intel_8741_reg(s, op & 7), (op & 0x10) != 0);
        goto complete;
    default:
        break;
    }

    if ((op & 0x1f) == 0x12) { /* JB bit,addr */
        taken = (s->acc & (1u << (op >> 5))) != 0;
        goto branch;
    }

    switch (op) {
    case 0x00: /* NOP */
        break;
    case 0x27: /* CLR A */
        s->acc = 0;
        break;
    case 0x37: /* CPL A */
        s->acc = ~s->acc;
        break;
    case 0x47: /* SWAP A */
        s->acc = (s->acc << 4) | (s->acc >> 4);
        break;
    case 0x22: /* IN A,DBB */
        if (!intel_8741_mcu_read(core, &value, &command)) {
            return INTEL_8741_STEP_HANDSHAKE;
        }
        s->acc = value;
        break;
    case 0x02: /* OUT DBB,A */
        if (!intel_8741_mcu_write(core, s->acc)) {
            return INTEL_8741_STEP_HANDSHAKE;
        }
        break;
    case 0x09: /* IN A,P1 */
    case 0x0a: /* IN A,P2 */
        value = (op & 3) - 1;
        s->acc = s->port_latch[value] & s->port_input[value];
        break;
    case 0x39: /* OUTL P1,A */
    case 0x3a: /* OUTL P2,A */
        s->port_latch[(op & 3) - 1] = s->acc;
        break;
    case 0x89: /* ORL P1,#data */
    case 0x8a: /* ORL P2,#data */
        s->port_latch[(op & 3) - 1] |= rom[next];
        next = (next + 1) & PROGRAM_MASK;
        break;
    case 0x99: /* ANL P1,#data */
    case 0x9a: /* ANL P2,#data */
        s->port_latch[(op & 3) - 1] &= rom[next];
        next = (next + 1) & PROGRAM_MASK;
        break;
    case 0x23: /* MOV A,#data */
        s->acc = rom[next];
        next = (next + 1) & PROGRAM_MASK;
        break;
    case 0xc5: /* SEL RB0 */
        s->psw &= ~INTEL_8741_PSW_BS;
        break;
    case 0xd5: /* SEL RB1 */
        s->psw |= INTEL_8741_PSW_BS;
        break;
    case 0xc7: /* MOV A,PSW */
        s->acc = intel_8741_program_psw(s, core);
        break;
    case 0xd7: /* MOV PSW,A */
        intel_8741_write_psw(s, core, s->acc);
        break;
    case 0x85: /* CLR F0 */
        intel_8741_mcu_set_f0(core, false);
        break;
    case 0x95: /* CPL F0 */
        intel_8741_mcu_set_f0(core, !(core->status & INTEL_8741_F0));
        break;
    case 0xa5: /* CLR F1 */
        intel_8741_mcu_set_f1(core, false);
        break;
    case 0xb5: /* CPL F1 */
        intel_8741_mcu_set_f1(core, !(core->status & INTEL_8741_F1));
        break;
    case 0x97: /* CLR C */
        s->psw &= ~INTEL_8741_PSW_C;
        break;
    case 0xa7: /* CPL C */
        s->psw ^= INTEL_8741_PSW_C;
        break;
    case 0x67: /* RRC A */
        value = s->acc & 1;
        s->acc = (s->acc >> 1) | (s->psw & INTEL_8741_PSW_C);
        s->psw = (s->psw & ~INTEL_8741_PSW_C) | (value << 7);
        break;
    case 0x77: /* RR A */
        s->acc = (s->acc >> 1) | (s->acc << 7);
        break;
    case 0xe7: /* RL A */
        s->acc = (s->acc << 1) | (s->acc >> 7);
        break;
    case 0xf7: /* RLC A */
        value = s->acc & 0x80;
        s->acc = (s->acc << 1) | !!(s->psw & INTEL_8741_PSW_C);
        s->psw = (s->psw & ~INTEL_8741_PSW_C) | value;
        break;
    case 0x17: /* INC A */
        s->acc++;
        break;
    case 0x07: /* DEC A */
        s->acc--;
        break;
    case 0xa0: /* MOV @R0,A */
    case 0xa1: /* MOV @R1,A */
        *intel_8741_indirect(s, op & 1) = s->acc;
        break;
    case 0xb0: /* MOV @R0,#data */
    case 0xb1: /* MOV @R1,#data */
        *intel_8741_indirect(s, op & 1) = rom[next];
        next = (next + 1) & PROGRAM_MASK;
        break;
    case 0xf0: /* MOV A,@R0 */
    case 0xf1: /* MOV A,@R1 */
        s->acc = *intel_8741_indirect(s, op & 1);
        break;
    case 0x10: /* INC @R0 */
    case 0x11: /* INC @R1 */
        ++*intel_8741_indirect(s, op & 1);
        break;
    case 0x20: /* XCH A,@R0 */
    case 0x21: /* XCH A,@R1 */
        reg = intel_8741_indirect(s, op & 1);
        value = *reg;
        *reg = s->acc;
        s->acc = value;
        break;
    case 0x30: /* XCHD A,@R0 */
    case 0x31: /* XCHD A,@R1 */
        reg = intel_8741_indirect(s, op & 1);
        value = *reg;
        *reg = (value & 0xf0) | (s->acc & 0x0f);
        s->acc = (s->acc & 0xf0) | (value & 0x0f);
        break;
    case 0x40: /* ORL A,@R0 */
    case 0x41: /* ORL A,@R1 */
        s->acc |= *intel_8741_indirect(s, op & 1);
        break;
    case 0x50: /* ANL A,@R0 */
    case 0x51: /* ANL A,@R1 */
        s->acc &= *intel_8741_indirect(s, op & 1);
        break;
    case 0xd0: /* XRL A,@R0 */
    case 0xd1: /* XRL A,@R1 */
        s->acc ^= *intel_8741_indirect(s, op & 1);
        break;
    case 0x43: /* ORL A,#data */
        s->acc |= rom[next];
        next = (next + 1) & PROGRAM_MASK;
        break;
    case 0x53: /* ANL A,#data */
        s->acc &= rom[next];
        next = (next + 1) & PROGRAM_MASK;
        break;
    case 0xd3: /* XRL A,#data */
        s->acc ^= rom[next];
        next = (next + 1) & PROGRAM_MASK;
        break;
    case 0xa3: /* MOVP A,@A */
        s->acc = rom[(next & 0x300) | s->acc];
        break;
    case 0xe3: /* MOVP3 A,@A */
        s->acc = rom[0x300 | s->acc];
        break;
    case 0xb3: /* JMPP @A */
        next = (next & 0x300) | rom[(next & 0x300) | s->acc];
        break;
    case 0x03: /* ADD A,#data */
    case 0x13: /* ADDC A,#data */
        intel_8741_add(s, rom[next], (op & 0x10) != 0);
        next = (next + 1) & PROGRAM_MASK;
        break;
    case 0x60: /* ADD A,@R0 */
    case 0x61: /* ADD A,@R1 */
    case 0x70: /* ADDC A,@R0 */
    case 0x71: /* ADDC A,@R1 */
        intel_8741_add(s, *intel_8741_indirect(s, op & 1), (op & 0x10) != 0);
        break;
    case 0x05: /* EN I: enable host write interrupt */
    case 0x15: /* DIS I */
    case 0x25: /* EN TCNTI */
    case 0x35: /* DIS TCNTI */
    case 0x42: /* MOV A,T */
    case 0x62: /* MOV T,A */
    case 0x45: /* STRT CNT */
    case 0x55: /* STRT T */
    case 0x65: /* STOP TCNT */
        /* Apply timer register changes after accounting for this cycle. */
        break;
    case 0x16: /* JTF */
        intel_8741_timer_advance(s, cycles);
        taken = s->timer_flag;
        s->timer_flag = false;
        goto branch;
    case 0xc6: /* JZ */
    case 0x96: /* JNZ */
        taken = (s->acc == 0) == (op == 0xc6);
        goto branch;
    case 0xe6: /* JNC */
    case 0xf6: /* JC */
        taken = !!(s->psw & INTEL_8741_PSW_C) == (op == 0xf6);
        goto branch;
    case 0xb6: /* JF0 */
    case 0x76: /* JF1 */
        taken = !!(core->status & (op == 0xb6 ?
                                  INTEL_8741_F0 : INTEL_8741_F1));
        goto branch;
    case 0x26: /* JNT0 */
    case 0x36: /* JT0 */
    case 0x46: /* JNT1 */
    case 0x56: /* JT1 */
        taken = s->test_input[(op >> 6) & 1] == !!(op & 0x10);
        goto branch;
    case 0x86: /* JOBF */
    case 0xd6: /* JNIBF */
        taken = op == 0x86 ? !!(core->status & INTEL_8741_OBF) :
                             !(core->status & INTEL_8741_IBF);
branch:
        if (taken) {
            next = (next & 0x300) | rom[next];
        } else {
            next = (next + 1) & PROGRAM_MASK;
        }
        break;
    case 0x14: /* CALL page 0 */
    case 0x34: /* CALL page 1 */
    case 0x54: /* CALL page 2 */
    case 0x74: /* CALL page 3 */
        value = rom[next];
        next = (next + 1) & PROGRAM_MASK;
        intel_8741_push_pc(s, core, next);
        next = ((op & 0x60) << 3) | value;
        break;
    case 0x83: /* RET */
    case 0x93: /* RETR */
        sp = (s->psw - 1) & INTEL_8741_PSW_SP;
        s->psw = (s->psw & ~INTEL_8741_PSW_SP) | sp;
        next = (s->ram[8 + 2 * sp] |
                (s->ram[9 + 2 * sp] << 8)) & PROGRAM_MASK;
        if (op == 0x93) {
            intel_8741_write_psw(s, core,
                                 (s->ram[9 + 2 * sp] & 0xf0) | sp);
            s->irq_active = false;
        }
        break;
    case 0x04: /* JMP page 0 */
    case 0x24: /* JMP page 1 */
    case 0x44: /* JMP page 2 */
    case 0x64: /* JMP page 3 */
        next = ((op & 0x60) << 3) | rom[next];
        break;
    default:
        return INTEL_8741_STEP_UNSUPPORTED;
    }

complete:
    if (op != 0x16) {
        intel_8741_timer_advance(s, cycles);
    }

    switch (op) {
    case 0x05:
        s->write_irq_enabled = true;
        break;
    case 0x15:
        s->write_irq_enabled = false;
        break;
    case 0x25:
        s->timer_irq_enabled = true;
        break;
    case 0x35:
        s->timer_irq_enabled = false;
        s->timer_irq_pending = false;
        break;
    case 0x42:
        s->acc = s->timer;
        break;
    case 0x62:
        s->timer = s->acc;
        break;
    case 0x45:
        if (s->timer_mode != INTEL_8741_COUNTER_RUNNING) {
            s->counter_t1 = s->test_input[1];
        }
        s->timer_mode = INTEL_8741_COUNTER_RUNNING;
        break;
    case 0x55:
        s->timer_prescaler = 0;
        s->timer_mode = INTEL_8741_TIMER_RUNNING;
        break;
    case 0x65:
        s->timer_mode = INTEL_8741_TIMER_STOPPED;
        break;
    default:
        break;
    }
    s->pc = next;
    s->cycles += cycles;
    return INTEL_8741_STEP_OK;
}

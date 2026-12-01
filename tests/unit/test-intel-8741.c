/*
 * Intel 8741 host-interface and AT&T keyboard transfer tests.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/input/intel-8741.h"
#include "hw/input/intel-8741-program.h"
#include "hw/input/att-kbd302.h"

static void test_host_transfer(void)
{
    Intel8741Core s;
    uint8_t value = 0xee;
    bool command = false;

    intel_8741_core_reset(&s);
    g_assert_cmphex(intel_8741_status(&s), ==, 0);
    g_assert_false(intel_8741_host_read(&s, &value));
    g_assert_false(intel_8741_mcu_read(&s, &value, &command));
    g_assert_cmphex(value, ==, 0xee);
    g_assert_false(command);

    intel_8741_mcu_set_f0(&s, true);
    g_assert_true(intel_8741_host_write(&s, 0x05, true));
    g_assert_cmphex(intel_8741_status(&s), ==,
                    INTEL_8741_IBF | INTEL_8741_F0 | INTEL_8741_F1);
    g_assert_false(intel_8741_host_write(&s, 0xff, false));
    g_assert_false(intel_8741_mcu_write(&s, 0xff));
    g_assert_true(intel_8741_mcu_read(&s, &value, &command));
    g_assert_cmphex(value, ==, 0x05);
    g_assert_true(command);
    g_assert_cmphex(intel_8741_status(&s), ==,
                    INTEL_8741_F0 | INTEL_8741_F1);

    g_assert_true(intel_8741_host_write(&s, 0x12, false));
    g_assert_true(intel_8741_mcu_read(&s, &value, &command));
    g_assert_cmphex(value, ==, 0x12);
    g_assert_false(command);
    intel_8741_mcu_set_f1(&s, true);
    intel_8741_mcu_set_f0(&s, false);
    g_assert_cmphex(intel_8741_status(&s), ==, INTEL_8741_F1);
}

static void test_mcu_transfer(void)
{
    Intel8741Core s;
    uint8_t value = 0;
    bool command = true;

    intel_8741_core_reset(&s);
    g_assert_true(intel_8741_mcu_write(&s, 0xab));
    g_assert_cmphex(intel_8741_status(&s), ==, INTEL_8741_OBF);
    g_assert_false(intel_8741_mcu_write(&s, 0xcd));
    g_assert_false(intel_8741_host_write(&s, 0xef, true));
    g_assert_false(intel_8741_mcu_read(&s, &value, &command));
    g_assert_cmphex(value, ==, 0);
    g_assert_true(command);
    g_assert_true(intel_8741_host_read(&s, &value));
    g_assert_cmphex(value, ==, 0xab);
    g_assert_cmphex(intel_8741_status(&s), ==, 0);
    g_assert_false(intel_8741_host_read(&s, &value));
    g_assert_true(intel_8741_mcu_write(&s, 0x55));
    intel_8741_core_reset(&s);
    g_assert_cmphex(intel_8741_status(&s), ==, 0);
    g_assert_false(intel_8741_host_read(&s, &value));
    g_assert_true(intel_8741_host_write(&s, 0x11, true));
    intel_8741_core_reset(&s);
    g_assert_false(intel_8741_mcu_read(&s, &value, &command));
    g_assert_cmphex(intel_8741_status(&s), ==, 0);
}

/* Exercise the future board bridge's handshake using actual keyboard bytes.
 * This is not an implementation of AT&T controller firmware.
 */
static void test_keyboard_transfer(void)
{
    Intel8741Core s;
    AttKbd302Core kbd;
    uint8_t value;

    intel_8741_core_reset(&s);
    att_kbd302_core_reset(&kbd);
    g_assert_true(att_kbd302_core_key(&kbd, 0x60, true));
    g_assert_true(att_kbd302_core_key(&kbd, 0x60, false));

    g_assert_true(att_kbd302_core_read(&kbd, &value));
    g_assert_true(intel_8741_mcu_write(&s, value));
    g_assert_cmphex(intel_8741_status(&s), ==, INTEL_8741_OBF);
    g_assert_false(intel_8741_mcu_write(&s, 0xe0));
    g_assert_cmpuint(kbd.count, ==, 1);
    g_assert_true(intel_8741_host_read(&s, &value));
    g_assert_cmphex(value, ==, 0x60);

    g_assert_true(att_kbd302_core_read(&kbd, &value));
    g_assert_true(intel_8741_mcu_write(&s, value));
    g_assert_true(intel_8741_host_read(&s, &value));
    g_assert_cmphex(value, ==, 0xe0);
    g_assert_false(att_kbd302_core_read(&kbd, &value));
    g_assert_cmphex(intel_8741_status(&s), ==, 0);
}

static void test_program_echo(void)
{
    /* Poll for input, read it, echo it, then wait for the host to read. */
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0xd6, 0x00, /* JNIBF 0 */
        0x22,       /* IN A,DBB */
        0x02,       /* OUT DBB,A */
        0x86, 0x04, /* JOBF 4 */
        0x04, 0x00, /* JMP 0 */
    };
    Intel8741Core core;
    Intel8741Program cpu;
    uint8_t value = 0;

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmpuint(cpu.pc, ==, 0);
    g_assert_true(intel_8741_host_write(&core, 0x6a, false));
    for (unsigned int i = 0; i < 4; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmpuint(cpu.pc, ==, 4);
    g_assert_cmphex(intel_8741_status(&core), ==, INTEL_8741_OBF);
    g_assert_true(intel_8741_host_read(&core, &value));
    g_assert_cmphex(value, ==, 0x6a);
    for (unsigned int i = 0; i < 2; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmpuint(cpu.pc, ==, 0);
}

static void test_program_errors(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0x22, 0x02, 0xe5, 0x23, 0x55, 0x64, 0xaa,
    };
    Intel8741Core core;
    Intel8741Program cpu;

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom) - 1),
                    ==, INTEL_8741_STEP_INVALID);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_HANDSHAKE);
    g_assert_cmpuint(cpu.pc, ==, 0);
    g_assert_true(intel_8741_host_write(&core, 0xa5, true));
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(cpu.acc, ==, 0xa5);
    g_assert_cmpuint(cpu.pc, ==, 1);
    g_assert_true(intel_8741_host_write(&core, 0x12, false));
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_HANDSHAKE);
    g_assert_cmpuint(cpu.pc, ==, 1);
    g_assert_cmphex(core.dbb, ==, 0x12);
    intel_8741_core_reset(&core);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_UNSUPPORTED);
    g_assert_cmpuint(cpu.pc, ==, 2);
    cpu.pc = 3;
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(cpu.acc, ==, 0x55);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(cpu.pc, ==, 0x3aa);
}

static void test_program_registers(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0xb8, 0x43, /* MOV R0,#43h (bank 0) */
        0xb0, 0x5a, /* MOV @R0,#5ah: RAM[3] */
        0xfb,       /* MOV A,R3 */
        0xd5,       /* SEL RB1 */
        0xbb, 0xff, /* MOV R3,#ffh */
        0x1b,       /* INC R3: wraps to zero */
        0xcb,       /* DEC R3: wraps to ffh */
        0x2b,       /* XCH A,R3 */
        0xb9, 0xc8, /* MOV R1,#c8h */
        0xa1,       /* MOV @R1,A: RAM[8] */
        0xf1,       /* MOV A,@R1 */
        0xc5,       /* SEL RB0 */
        0xfb,       /* MOV A,R3 */
    };
    Intel8741Core core;
    Intel8741Program cpu;

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    for (unsigned int i = 0; i < 13; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmphex(cpu.ram[0], ==, 0x43);
    g_assert_cmphex(cpu.ram[3], ==, 0x5a);
    g_assert_cmphex(cpu.ram[27], ==, 0x5a);
    g_assert_cmphex(cpu.ram[8], ==, 0xff);
    g_assert_cmphex(cpu.acc, ==, 0x5a);
    g_assert_cmphex(intel_8741_program_psw(&cpu, &core), ==, 0x08);
}

static void test_program_psw(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0x23, 0xf7, /* MOV A,#f7h */
        0xd7,       /* MOV PSW,A */
        0xc7,       /* MOV A,PSW: bit 3 reads one */
        0x85,       /* CLR F0 */
        0x95,       /* CPL F0 */
        0xb5,       /* CPL F1 */
        0xa5,       /* CLR F1 */
        0x97,       /* CLR C */
        0xa7,       /* CPL C */
    };
    Intel8741Core core;
    Intel8741Program cpu;

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    for (unsigned int i = 0; i < 3; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmphex(cpu.acc, ==, 0xff);
    g_assert_cmphex(intel_8741_status(&core), ==, INTEL_8741_F0);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(intel_8741_program_psw(&cpu, &core), ==, 0xdf);
    intel_8741_mcu_set_f0(&core, true);
    g_assert_cmphex(intel_8741_program_psw(&cpu, &core), ==, 0xff);
    for (unsigned int i = 0; i < 5; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmphex(intel_8741_status(&core), ==, 0);
    g_assert_cmphex(intel_8741_program_psw(&cpu, &core), ==, 0xdf);
}

static void test_program_add(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0x03, 0x01, /* ADD A,#1 */
        0x13, 0x00, /* ADDC A,#0 */
    };
    Intel8741Core core;
    Intel8741Program cpu;

    intel_8741_core_reset(&core);
    for (unsigned int a = 0; a <= UINT8_MAX; a++) {
        intel_8741_program_reset(&cpu);
        cpu.acc = a;
        cpu.psw = INTEL_8741_PSW_BS | 3 | INTEL_8741_PSW_C;
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
        g_assert_cmphex(cpu.acc, ==, (a + 1) & 0xff);
        g_assert_cmphex(cpu.psw, ==,
                        INTEL_8741_PSW_BS | 3 |
                        (a == 255 ? INTEL_8741_PSW_C : 0) |
                        ((a & 15) == 15 ? INTEL_8741_PSW_AC : 0));
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
        g_assert_cmphex(cpu.acc, ==, a == 255 ? 1 : a + 1);
        g_assert_cmphex(cpu.psw, ==, INTEL_8741_PSW_BS | 3);
    }
}

static void test_program_startup(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        [0] = 0x34, 0x20, /* CALL 120h */
        0x47,             /* SWAP A */
        [0x120] = 0x27,   /* CLR A */
        0x37,             /* CPL A */
        0x54, 0x40,       /* CALL 240h */
        0x83,             /* RET */
        [0x240] = 0x23, 0x12, /* MOV A,#12h */
        0x97,                 /* CLR C */
        0x85,                 /* CLR F0 */
        0x83,                 /* RET */
        [0x3ff] = 0x14,       /* CALL with operand wrapping to address 0 */
    };
    Intel8741Core core;
    Intel8741Program cpu;
    static const uint16_t pcs[] = {
        0x120, 0x121, 0x122, 0x240, 0x242, 0x243, 0x244, 0x124, 2, 3,
    };

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    cpu.psw = INTEL_8741_PSW_C | INTEL_8741_PSW_AC | INTEL_8741_PSW_BS;
    intel_8741_mcu_set_f0(&core, true);
    for (unsigned int i = 0; i < ARRAY_SIZE(pcs); i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom,
                        sizeof(rom)), ==, INTEL_8741_STEP_OK);
        g_assert_cmpuint(cpu.pc, ==, pcs[i]);
    }
    g_assert_cmphex(cpu.ram[8], ==, 2);
    g_assert_cmphex(cpu.ram[9], ==, 0xf0);
    g_assert_cmphex(cpu.ram[10], ==, 0x24);
    g_assert_cmphex(cpu.ram[11], ==, 0xf1);
    g_assert_cmphex(cpu.acc, ==, 0x21);
    g_assert_cmphex(cpu.psw, ==, INTEL_8741_PSW_AC | INTEL_8741_PSW_BS);
    g_assert_false(core.status & INTEL_8741_F0);

    cpu.pc = 0x3ff;
    cpu.psw |= 7;
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom,
                    sizeof(rom)), ==, INTEL_8741_STEP_OK);
    g_assert_cmpuint(cpu.pc, ==, 0x34);
    g_assert_cmphex(cpu.ram[22], ==, 1);
    g_assert_cmphex(cpu.ram[23], ==, 0x50);
    g_assert_cmpuint(cpu.psw & INTEL_8741_PSW_SP, ==, 0);
}

static void test_program_rotate(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0x67, 0x77, 0xe7, 0xf7,
    };
    Intel8741Core core;
    Intel8741Program cpu;

    intel_8741_core_reset(&core);
    for (unsigned int a = 0; a <= UINT8_MAX; a++) {
        for (unsigned int c = 0; c < 2; c++) {
            const uint8_t expected[] = {
                (a >> 1) | (c << 7),
                (a >> 1) | ((a & 1) << 7),
                (a << 1) | (a >> 7),
                (a << 1) | c,
            };
            const bool carry[] = { a & 1, c, c, a >> 7 };

            for (unsigned int op = 0; op < ARRAY_SIZE(expected); op++) {
                intel_8741_program_reset(&cpu);
                cpu.pc = op;
                cpu.acc = a;
                cpu.psw = INTEL_8741_PSW_AC | INTEL_8741_PSW_BS | 3 |
                          (c ? INTEL_8741_PSW_C : 0);
                g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom,
                                sizeof(rom)), ==, INTEL_8741_STEP_OK);
                g_assert_cmphex(cpu.acc, ==, expected[op]);
                g_assert_cmphex(cpu.psw, ==,
                    INTEL_8741_PSW_AC | INTEL_8741_PSW_BS | 3 |
                    (carry[op] ? INTEL_8741_PSW_C : 0));
                g_assert_cmpuint(cpu.pc, ==, op + 1);
            }
        }
    }
}

static void test_program_branches(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        [0x100] = 0xc6, 0x40, /* JZ */
        0x96, 0x40,           /* JNZ */
        0xe6, 0x40,           /* JNC */
        0xf6, 0x40,           /* JC */
        0xb6, 0x40,           /* JF0 */
        0x76, 0x40,           /* JF1 */
        [0x110] = 0x12, 0x40, 0x32, 0x40, 0x52, 0x40, 0x72, 0x40,
        0x92, 0x40, 0xb2, 0x40, 0xd2, 0x40, 0xf2, 0x40,
        [0x120] = 0xe8, 0x20, 0xe9, 0x22, 0xea, 0x24, 0xeb, 0x26,
        0xec, 0x28, 0xed, 0x2a, 0xee, 0x2c, 0xef, 0x2e,
    };
    Intel8741Core core;
    Intel8741Program cpu;

    for (unsigned int state = 0; state < 2; state++) {
        for (unsigned int op = 0; op < 6; op++) {
            uint16_t pc = 0x100 + op * 2;
            bool taken = op < 4 ? state == (op & 1) : state != 0;

            intel_8741_core_reset(&core);
            intel_8741_program_reset(&cpu);
            cpu.pc = pc;
            cpu.acc = state;
            cpu.psw = state ? INTEL_8741_PSW_C : 0;
            intel_8741_mcu_set_f0(&core, state);
            intel_8741_mcu_set_f1(&core, state);
            g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom,
                            sizeof(rom)), ==, INTEL_8741_STEP_OK);
            g_assert_cmpuint(cpu.pc, ==, taken ? 0x140 : pc + 2);
        }
    }

    for (unsigned int bit = 0; bit < 8; bit++) {
        for (unsigned int a = 0; a <= UINT8_MAX; a++) {
            uint16_t pc = 0x110 + bit * 2;

            intel_8741_core_reset(&core);
            intel_8741_program_reset(&cpu);
            cpu.pc = pc;
            cpu.acc = a;
            g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom,
                            sizeof(rom)), ==, INTEL_8741_STEP_OK);
            g_assert_cmpuint(cpu.pc, ==,
                             a & (1u << bit) ? 0x140 : pc + 2);
            g_assert_cmphex(cpu.acc, ==, a);
        }
    }

    for (unsigned int bank = 0; bank < 2; bank++) {
        for (unsigned int reg = 0; reg < 8; reg++) {
            for (unsigned int count = 0; count < 3; count++) {
                uint16_t pc = 0x120 + reg * 2;
                unsigned int slot = (bank ? 24 : 0) + reg;

                intel_8741_core_reset(&core);
                intel_8741_program_reset(&cpu);
                cpu.pc = pc;
                cpu.psw = INTEL_8741_PSW_C |
                          (bank ? INTEL_8741_PSW_BS : 0);
                cpu.ram[slot] = count;
                g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom,
                                sizeof(rom)), ==, INTEL_8741_STEP_OK);
                g_assert_cmphex(cpu.ram[slot], ==, (uint8_t)(count - 1));
                g_assert_cmpuint(cpu.pc, ==, count == 1 ? pc + 2 : pc);
                g_assert_cmphex(cpu.psw, ==, INTEL_8741_PSW_C |
                                (bank ? INTEL_8741_PSW_BS : 0));
            }
        }
    }
}

static void test_program_ports(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0x23, 0xf0, /* MOV A,#f0h */
        0x39,       /* OUTL P1,A */
        0x09,       /* IN A,P1 */
        0x89, 0x05, /* ORL P1,#05h */
        0x99, 0x7f, /* ANL P1,#7fh */
        0x3a,       /* OUTL P2,A */
        0x0a,       /* IN A,P2 */
        0x8a, 0x0f, /* ORL P2,#0fh */
        0x9a, 0x7f, /* ANL P2,#7fh */
    };
    Intel8741Core core;
    Intel8741Program cpu;

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    g_assert_cmphex(intel_8741_program_get_port_latch(&cpu, 1), ==, 0xff);
    g_assert_cmphex(intel_8741_program_get_port_latch(&cpu, 2), ==, 0xff);
    intel_8741_program_set_port_input(&cpu, 1, 0xaf);
    intel_8741_program_set_port_input(&cpu, 2, 0x7f);
    for (unsigned int i = 0; i < 3; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmphex(cpu.acc, ==, 0xa0);
    g_assert_cmphex(intel_8741_program_get_port_latch(&cpu, 1), ==, 0xf0);
    for (unsigned int i = 0; i < 4; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmphex(intel_8741_program_get_port_latch(&cpu, 1), ==, 0x75);
    g_assert_cmphex(intel_8741_program_get_port_latch(&cpu, 2), ==, 0xa0);
    g_assert_cmphex(cpu.acc, ==, 0x20);
    for (unsigned int i = 0; i < 2; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmphex(intel_8741_program_get_port_latch(&cpu, 2), ==, 0x2f);
    g_assert_cmphex(intel_8741_status(&core), ==, 0);
    intel_8741_program_reset(&cpu);
    g_assert_cmphex(intel_8741_program_get_port_latch(&cpu, 1), ==, 0xff);
    g_assert_cmphex(intel_8741_program_get_port_latch(&cpu, 2), ==, 0xff);
}

static void test_program_cycles(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0x00,             /* NOP */
        0x23, 0x01,       /* MOV A,#1 */
        0x39,             /* OUTL P1,A */
        0xc6, 0x20,       /* JZ (not taken) */
        0x96, 0x0a,       /* JNZ (taken) */
        [0x0a] = 0x14, 0x20, /* CALL 20h */
        0x22, 0x02, 0x01, /* IN DBB; OUT DBB; unsupported */
        [0x20] = 0x83,    /* RET */
    };
    static const unsigned int totals[] = { 1, 3, 5, 7, 9, 11, 13 };
    Intel8741Core core;
    Intel8741Program cpu;

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    g_assert_cmpuint(cpu.cycles, ==, 0);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom) - 1),
                    ==, INTEL_8741_STEP_INVALID);
    g_assert_cmpuint(cpu.cycles, ==, 0);
    for (unsigned int i = 0; i < ARRAY_SIZE(totals); i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
        g_assert_cmpuint(cpu.cycles, ==, totals[i]);
    }
    g_assert_cmphex(cpu.pc, ==, 0x0c);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_HANDSHAKE);
    g_assert_cmpuint(cpu.cycles, ==, 13);
    g_assert_true(intel_8741_host_write(&core, 0x37, false));
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmpuint(cpu.cycles, ==, 14);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmpuint(cpu.cycles, ==, 15);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_UNSUPPORTED);
    g_assert_cmpuint(cpu.cycles, ==, 15);
    intel_8741_program_reset(&cpu);
    g_assert_cmpuint(cpu.cycles, ==, 0);
}

static void test_program_timer(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0x23, 0xff, /* MOV A,#ffh */
        0x62,       /* MOV T,A */
        0x55,       /* STRT T */
        [0x40] = 0x16, 0x50, /* JTF 50h */
        0x16, 0x50,         /* JTF again */
        [0x50] = 0x42,      /* MOV A,T */
        0x65,               /* STOP TCNT */
        0x55,               /* STRT T */
        0x22,               /* IN A,DBB (blocked) */
        0x01,               /* Undefined */
    };
    Intel8741Core core;
    Intel8741Program cpu;

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    for (unsigned int i = 0; i < 3; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmphex(cpu.timer, ==, 0xff);
    g_assert_cmpuint(cpu.timer_prescaler, ==, 0);
    for (unsigned int i = 0; i < 31; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmphex(cpu.timer, ==, 0xff);
    g_assert_false(cpu.timer_flag);
    cpu.pc = 0x40;
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(cpu.pc, ==, 0x50);
    g_assert_cmphex(cpu.timer, ==, 0);
    g_assert_false(cpu.timer_flag);
    g_assert_cmpuint(cpu.timer_prescaler, ==, 1);
    cpu.pc = 0x42;
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(cpu.pc, ==, 0x44);
    cpu.pc = 0x50;
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(cpu.acc, ==, 0);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmpint(cpu.timer_mode, ==, INTEL_8741_TIMER_STOPPED);
    cpu.pc = 4;
    for (unsigned int i = 0; i < 32; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmphex(cpu.timer, ==, 0);
    cpu.pc = 0x52;
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmpuint(cpu.timer_prescaler, ==, 0);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_HANDSHAKE);
    g_assert_cmpuint(cpu.timer_prescaler, ==, 0);
    cpu.pc = 0x54;
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_UNSUPPORTED);
    g_assert_cmpuint(cpu.timer_prescaler, ==, 0);
    intel_8741_program_reset(&cpu);
    g_assert_cmpint(cpu.timer_mode, ==, INTEL_8741_TIMER_STOPPED);
    g_assert_false(cpu.timer_flag);
}

static void test_program_counter(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0x45, 0x00, 0x00, 0x00, 0x00, 0x65, 0x00,
    };
    Intel8741Core core;
    Intel8741Program cpu;
    static const bool levels[] = { false, false, true, false };
    static const uint8_t expected[] = { 0xff, 0xff, 0xff, 0 };

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    cpu.timer = 0xfe;
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    for (unsigned int i = 0; i < ARRAY_SIZE(levels); i++) {
        intel_8741_program_set_test_input(&cpu, 1, levels[i]);
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
        g_assert_cmphex(cpu.timer, ==, expected[i]);
    }
    g_assert_true(cpu.timer_flag);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    intel_8741_program_set_test_input(&cpu, 1, true);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    intel_8741_program_set_test_input(&cpu, 1, false);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(cpu.timer, ==, 0);
    g_assert_true(cpu.timer_flag);
}

static void test_program_test_pins(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0x26, 0x20, /* JNT0 */
        0x36, 0x20, /* JT0 */
        0x46, 0x20, /* JNT1 */
        0x56, 0x20, /* JT1 */
    };
    Intel8741Core core;
    Intel8741Program cpu;

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    for (unsigned int i = 0; i < 4; i++) {
        for (unsigned int level = 0; level < 2; level++) {
            bool taken = level == (i & 1);

            cpu.pc = i * 2;
            intel_8741_program_set_test_input(&cpu, i / 2, level);
            g_assert_cmpint(
                intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                ==, INTEL_8741_STEP_OK);
            g_assert_cmpuint(cpu.pc, ==, taken ? 0x20 : i * 2 + 2);
        }
    }
}

static void test_program_interrupts(void)
{
    static const uint8_t rom[INTEL_8741_PROGRAM_SIZE] = {
        0x05, 0x25, 0x00, /* EN I; EN TCNTI; NOP */
        0x22, 0x97, 0x85, 0x93, /* write ISR: IN DBB; CLR C/F0; RETR */
        0x93,             /* timer ISR: RETR */
        [0x20] = 0x00, 0x35, 0x15, /* NOP; DIS TCNTI; DIS I */
    };
    Intel8741Core core;
    Intel8741Program cpu;

    intel_8741_core_reset(&core);
    intel_8741_program_reset(&cpu);
    g_assert_false(cpu.write_irq_enabled);
    g_assert_false(cpu.timer_irq_enabled);
    for (unsigned int i = 0; i < 2; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    cpu.pc = 0x20;
    cpu.psw = INTEL_8741_PSW_C | INTEL_8741_PSW_BS;
    intel_8741_mcu_set_f0(&core, true);
    cpu.timer_mode = INTEL_8741_TIMER_RUNNING;
    cpu.timer = 0xff;
    cpu.timer_prescaler = 31;
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_true(cpu.timer_irq_pending);
    g_assert_true(cpu.timer_flag);
    g_assert_true(intel_8741_host_write(&core, 0x5a, true));
    /* Host write wins; timer remains pending throughout the write ISR. */
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(cpu.pc, ==, 3);
    g_assert_true(cpu.irq_active);
    g_assert_cmpuint(cpu.cycles, ==, 5);
    for (unsigned int i = 0; i < 4; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_cmphex(cpu.pc, ==, 0x21);
    g_assert_cmphex(cpu.acc, ==, 0x5a);
    g_assert_cmphex(intel_8741_program_psw(&cpu, &core), ==, 0xb8);
    g_assert_false(cpu.irq_active);
    g_assert_true(cpu.timer_irq_pending);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(cpu.pc, ==, 7);
    g_assert_false(cpu.timer_irq_pending);
    g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                    ==, INTEL_8741_STEP_OK);
    g_assert_cmphex(cpu.pc, ==, 0x21);
    for (unsigned int i = 0; i < 2; i++) {
        g_assert_cmpint(intel_8741_program_step(&cpu, &core, rom, sizeof(rom)),
                        ==, INTEL_8741_STEP_OK);
    }
    g_assert_false(cpu.timer_irq_enabled);
    g_assert_false(cpu.write_irq_enabled);
    g_assert_true(cpu.timer_flag);
    intel_8741_program_reset(&cpu);
    g_assert_false(cpu.irq_active);
    g_assert_false(cpu.timer_irq_pending);
}

static void test_program_logic(void)
{
    static const struct {
        uint8_t reg_op, indirect_op, immediate_op, expected;
    } cases[] = {
        { 0x48, 0x40, 0x43, 0xff },
        { 0x58, 0x50, 0x53, 0x00 },
        { 0xd8, 0xd0, 0xd3, 0xff },
    };
    Intel8741Core core;
    Intel8741Program cpu;
    uint8_t rom[INTEL_8741_PROGRAM_SIZE] = { 0 };

    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        for (unsigned int bank = 0; bank < 2; bank++) {
            for (unsigned int form = 0; form < 3; form++) {
                unsigned int base = bank ? 24 : 0;
                unsigned int count = form == 0 ? 8 : form == 1 ? 2 : 1;

                for (unsigned int reg = 0; reg < count; reg++) {
                    uint8_t psw;

                    intel_8741_program_reset(&cpu);
                    intel_8741_core_reset(&core);
                    cpu.acc = 0xa5;
                    cpu.psw = INTEL_8741_PSW_C | INTEL_8741_PSW_AC |
                              (bank ? INTEL_8741_PSW_BS : 0);
                    intel_8741_mcu_set_f0(&core, true);
                    if (form == 0) {
                        rom[0] = cases[i].reg_op + reg;
                        cpu.ram[base + reg] = 0x5a;
                    } else if (form == 1) {
                        rom[0] = cases[i].indirect_op + reg;
                        cpu.ram[base + reg] = 0x70;
                        cpu.ram[0x30] = 0x5a;
                    } else {
                        rom[0] = cases[i].immediate_op;
                        rom[1] = 0x5a;
                    }
                    psw = intel_8741_program_psw(&cpu, &core);
                    g_assert_cmpint(intel_8741_program_step(
                        &cpu, &core, rom, sizeof(rom)), ==, INTEL_8741_STEP_OK);
                    g_assert_cmphex(cpu.acc, ==, cases[i].expected);
                    g_assert_cmpuint(cpu.pc, ==, form == 2 ? 2 : 1);
                    g_assert_cmpuint(cpu.cycles, ==, form == 2 ? 2 : 1);
                    g_assert_cmphex(intel_8741_program_psw(&cpu, &core), ==, psw);
                    g_assert_cmphex(core.status, ==, INTEL_8741_F0);
                }
            }
        }
    }
}

static void test_program_lookup(void)
{
    static const struct {
        uint16_t pc;
        uint8_t opcode;
        uint16_t table;
        uint16_t expected_pc;
        uint8_t expected_acc;
    } cases[] = {
        { 0x150, 0xa3, 0x17e, 0x151, 0x42 },
        { 0x1ff, 0xa3, 0x27e, 0x200, 0x42 },
        { 0x3ff, 0xa3, 0x07e, 0x000, 0x42 },
        { 0x150, 0xe3, 0x37e, 0x151, 0x42 },
        { 0x150, 0xb3, 0x17e, 0x142, 0x7e },
        { 0x1ff, 0xb3, 0x27e, 0x242, 0x7e },
        { 0x3ff, 0xb3, 0x07e, 0x042, 0x7e },
    };
    Intel8741Core core;
    Intel8741Program cpu;
    uint8_t rom[INTEL_8741_PROGRAM_SIZE];

    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        memset(rom, 0, sizeof(rom));
        intel_8741_program_reset(&cpu);
        intel_8741_core_reset(&core);
        cpu.pc = cases[i].pc;
        cpu.acc = 0x7e;
        rom[cpu.pc] = cases[i].opcode;
        rom[cases[i].table] = 0x42;
        g_assert_cmpint(intel_8741_program_step(
            &cpu, &core, rom, sizeof(rom)), ==, INTEL_8741_STEP_OK);
        g_assert_cmphex(cpu.pc, ==, cases[i].expected_pc);
        g_assert_cmphex(cpu.acc, ==, cases[i].expected_acc);
        g_assert_cmpuint(cpu.cycles, ==, 2);
    }
}

static void test_program_xchd(void)
{
    Intel8741Core core;
    Intel8741Program cpu;
    uint8_t rom[INTEL_8741_PROGRAM_SIZE] = { 0x30, 0x31 };

    for (unsigned int bank = 0; bank < 2; bank++) {
        intel_8741_program_reset(&cpu);
        intel_8741_core_reset(&core);
        cpu.psw = bank ? INTEL_8741_PSW_BS : 0;
        cpu.ram[(bank ? 24 : 0)] = 0x70;
        cpu.ram[(bank ? 24 : 0) + 1] = 0x71;
        cpu.ram[0x30] = 0xc6;
        cpu.ram[0x31] = 0xd3;
        cpu.acc = 0xa5;
        g_assert_cmpint(intel_8741_program_step(
            &cpu, &core, rom, sizeof(rom)), ==, INTEL_8741_STEP_OK);
        g_assert_cmphex(cpu.acc, ==, 0xa6);
        g_assert_cmphex(cpu.ram[0x30], ==, 0xc5);
        g_assert_cmpint(intel_8741_program_step(
            &cpu, &core, rom, sizeof(rom)), ==, INTEL_8741_STEP_OK);
        g_assert_cmphex(cpu.acc, ==, 0xa3);
        g_assert_cmphex(cpu.ram[0x31], ==, 0xd6);
        g_assert_cmpuint(cpu.cycles, ==, 2);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/intel-8741/host-transfer", test_host_transfer);
    g_test_add_func("/intel-8741/mcu-transfer", test_mcu_transfer);
    g_test_add_func("/intel-8741/keyboard-transfer", test_keyboard_transfer);
    g_test_add_func("/intel-8741/program-echo", test_program_echo);
    g_test_add_func("/intel-8741/program-errors", test_program_errors);
    g_test_add_func("/intel-8741/program-registers", test_program_registers);
    g_test_add_func("/intel-8741/program-psw", test_program_psw);
    g_test_add_func("/intel-8741/program-add", test_program_add);
    g_test_add_func("/intel-8741/program-logic", test_program_logic);
    g_test_add_func("/intel-8741/program-lookup", test_program_lookup);
    g_test_add_func("/intel-8741/program-xchd", test_program_xchd);
    g_test_add_func("/intel-8741/program-startup", test_program_startup);
    g_test_add_func("/intel-8741/program-rotate", test_program_rotate);
    g_test_add_func("/intel-8741/program-branches", test_program_branches);
    g_test_add_func("/intel-8741/program-ports", test_program_ports);
    g_test_add_func("/intel-8741/program-test-pins", test_program_test_pins);
    g_test_add_func("/intel-8741/program-cycles", test_program_cycles);
    g_test_add_func("/intel-8741/program-timer", test_program_timer);
    g_test_add_func("/intel-8741/program-counter", test_program_counter);
    g_test_add_func("/intel-8741/program-interrupts", test_program_interrupts);
    return g_test_run();
}

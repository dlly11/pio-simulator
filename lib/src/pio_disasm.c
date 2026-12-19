/* SPDX-License-Identifier: MIT */
#include "pio_debug.h"
#include "pio_operands.h"
#include "pio_sim_internal.h"

#include <stdio.h>

#define BASE_LEN 48U

static bool format_irq(char *base, uint8_t arg, bool wait)
{
    uint8_t mode = arg & PIO_IRQ_MODE_MASK;
    const char *neighbor = "";
    if (mode == PIO_IRQ_NEXT || mode == PIO_IRQ_PREV) {
#if PIO_SIM_HAS_IRQ_PREVNEXT
        neighbor = mode == PIO_IRQ_PREV ? "prev " : "next ";
#else
        return false;
#endif
    }
    const char *relative = mode == PIO_IRQ_REL ? " rel" : "";
    if (wait) {
        (void)snprintf(base, BASE_LEN, "wait %u irq %s%u%s", (unsigned)arg >> 7U, neighbor,
                       arg & 7U, relative);
    } else {
        if ((arg & 0x80U) != 0U || (arg & 0x60U) == 0x60U) {
            return false;
        }
        const char *action = (arg & 0x40U) ? "clear" : ((arg & 0x20U) ? "wait" : "set");
        (void)snprintf(base, BASE_LEN, "irq %s%s %u%s", neighbor, action, arg & 7U, relative);
    }
    return true;
}

static bool format_fifo(char *base, uint8_t arg)
{
    bool pull = (arg & 0x80U) != 0U;
#if PIO_SIM_HAS_RXFIFO_MOV
    if ((arg & PIO_MOV_RXFIFO_BIT) != 0U) {
        bool literal = (arg & PIO_MOV_RXFIFO_IDX) != 0U;
        if ((arg & 0x64U) != 0U || (!literal && (arg & 3U) != 0U)) {
            return false;
        }
        int index = literal ? '0' + (int)(arg & 3U) : 'y';
        if (pull) {
            (void)snprintf(base, BASE_LEN, "mov osr, rxfifo[%c]", index);
        } else {
            (void)snprintf(base, BASE_LEN, "mov rxfifo[%c], isr", index);
        }
        return true;
    }
#endif
    if ((arg & 31U) != 0U) {
        return false;
    }
    const char *cond = pull ? " ifempty" : " iffull";
    (void)snprintf(base, BASE_LEN, "%s%s %s", pull ? "pull" : "push", (arg & 64U) ? cond : "",
                   (arg & 32U) ? "block" : "noblock");
    return true;
}

static bool format_wait(char *base, uint8_t arg, uint8_t gpio_base)
{
    uint8_t source = (arg >> 5U) & 3U;
    unsigned index = arg & 31U;
    if (source == PIO_WAIT_IRQ) {
        return format_irq(base, arg, true);
    }
    if (source == PIO_WAIT_GPIO) {
        index += gpio_base;
    }
    if (source == PIO_WAIT_GPIO || source == PIO_WAIT_PIN) {
        (void)snprintf(base, BASE_LEN, "wait %u %s %u", (unsigned)arg >> 7U,
                       source == PIO_WAIT_GPIO ? "gpio" : "pin", index);
        return true;
    }
#if PIO_SIM_HAS_WAIT_JMPPIN
    if (index < 4U) {
        (void)snprintf(base, BASE_LEN, "wait %u jmppin + %u", (unsigned)arg >> 7U, index);
        return true;
    }
#endif
    return false;
}

static bool format_mnemonic(char *base, uint16_t word, uint8_t gpio_base)
{
    static const char *const cond[] = {"", "!x ", "x-- ", "!y ", "y-- ", "x!=y ", "pin ", "!osre "};
    static const char *const op[] = {"", "!", "::", NULL};
    uint8_t arg = (uint8_t)word;
    unsigned a = arg >> 5U;
    unsigned b = arg & 31U;
    switch (word >> 13U) {
    case PIO_OP_JMP:
        (void)snprintf(base, BASE_LEN, "jmp %s%u", cond[a], b);
        break;
    case PIO_OP_WAIT:
        return format_wait(base, arg, gpio_base);
    case PIO_OP_IN:
        if (pio_sources[a] == NULL) {
            return false;
        }
        (void)snprintf(base, BASE_LEN, "in %s, %u", pio_sources[a],
                       (unsigned)pio_decode_shift_count(arg));
        break;
    case PIO_OP_OUT:
        (void)snprintf(base, BASE_LEN, "out %s, %u", pio_out_destinations[a],
                       (unsigned)pio_decode_shift_count(arg));
        break;
    case PIO_OP_PUSHPULL:
        return format_fifo(base, arg);
    case PIO_OP_MOV:
        if (pio_sources[b & 7U] == NULL || op[b >> 3U] == NULL || pio_mov_destinations[a] == NULL) {
            return false;
        }
        if (arg == 0x42U) {
            (void)snprintf(base, BASE_LEN, "nop");
        } else {
            (void)snprintf(base, BASE_LEN, "mov %s, %s%s", pio_mov_destinations[a], op[b >> 3U],
                           pio_sources[b & 7U]);
        }
        break;
    case PIO_OP_IRQ:
        return format_irq(base, arg, false);
    case PIO_OP_SET:
        if (pio_set_destinations[a] == NULL) {
            return false;
        }
        (void)snprintf(base, BASE_LEN, "set %s, %u", pio_set_destinations[a], b);
        break;
    default:
        return false;
    }
    return true;
}

static bool disassemble(uint16_t word, const pio_sm_config *config, uint8_t gpio_base, char *text,
                        size_t size)
{
    if (text == NULL || size == 0U ||
        (config != NULL && (config->sideset_total_bits > 5U ||
                            (config->sideset_opt && config->sideset_total_bits == 0U)))) {
        return false;
    }
    pio_side_delay_t ds = pio_decode_side_delay(config, (uint8_t)((word >> 8U) & 31U));
    char base[BASE_LEN];
    /* Preserve reserved bits and inactive optional side-set data on reassembly. */
    if ((!ds.side_en && ds.side_val != 0U) || !format_mnemonic(base, word, gpio_base)) {
        int len = snprintf(text, size, ".word 0x%04x", word);
        return len >= 0 && (size_t)len < size;
    }
    char side[12] = "";
    char delay[8] = "";
    if (ds.side_en) {
        (void)snprintf(side, sizeof(side), " side %u", ds.side_val);
    }
    if (ds.delay != 0U) {
        (void)snprintf(delay, sizeof(delay), " [%u]", ds.delay);
    }
    int len = snprintf(text, size, "%s%s%s", base, side, delay);
    return len >= 0 && (size_t)len < size;
}

bool pio_sim_disassemble(uint16_t word, const pio_sm_config *config, char *text, size_t size)
{
    return disassemble(word, config, 0, text, size);
}

bool pio_sim_sm_disassemble(const pio_sim_t *pio, uint8_t sm, uint16_t word, char *text,
                            size_t size)
{
    if (pio == NULL || sm >= PIO_SIM_NUM_SM) {
        return false;
    }
    uint8_t gpio_base = 0;
#if PIO_SIM_HAS_GPIO_BASE
    gpio_base = pio_sim_get_gpio_base(pio);
#endif
    return disassemble(word, &pio->sm[sm].config, gpio_base, text, size);
}

static const char *stall_description(pio_stall_t reason)
{
    switch (reason) {
    case PIO_STALL_TX:
        return "TX FIFO empty";
    case PIO_STALL_RX:
        return "RX FIFO full";
    case PIO_STALL_REFILL:
        return "waiting one clock for autopull";
    case PIO_STALL_PIN:
        return "waiting for pin level";
    case PIO_STALL_IRQ:
        return "waiting for IRQ flag";
    case PIO_STALL_NONE:
        return "running";
    }
    return "unknown stall";
}

bool pio_sim_describe_stall(const pio_sim_t *pio, uint8_t sm, char *text, size_t size)
{
    if (pio == NULL || sm >= PIO_SIM_NUM_SM || text == NULL || size == 0U) {
        return false;
    }
    const pio_sm_t *s = &pio->sm[sm];
    char insn[64];
    if (!s->stalled || !pio_sim_sm_disassemble(pio, sm, s->last_insn, insn, sizeof(insn))) {
        text[0] = '\0';
        return false;
    }
    int n = snprintf(text, size, "SM%u PC %u (%s) %s", sm, s->last_pc, insn,
                     stall_description(s->stall_reason));
    return n >= 0 && (size_t)n < size;
}

/* SPDX-License-Identifier: MIT */
#include "pio_debug.h"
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

static bool format_wait(char *base, uint8_t arg)
{
    uint8_t source = (arg >> 5U) & 3U;
    unsigned index = arg & 31U;
    if (source == PIO_WAIT_IRQ) {
        return format_irq(base, arg, true);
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

static bool format_mnemonic(char *base, uint16_t word)
{
    static const char *const cond[] = {"", "!x ", "x-- ", "!y ", "y-- ", "x!=y ", "pin ", "!osre "};
    static const char *const src[] = {"pins", "x", "y", "null", NULL, "status", "isr", "osr"};
    static const char *const out[] = {"pins", "x", "y", "null", "pindirs", "pc", "isr", "exec"};
    static const char *const mov[] = {"pins", "x", "y", "pindirs", "exec", "pc", "isr", "osr"};
    static const char *const op[] = {"", "!", "::", NULL};
    uint8_t arg = (uint8_t)word;
    unsigned a = arg >> 5U;
    unsigned b = arg & 31U;
    switch (word >> 13U) {
    case PIO_OP_JMP:
        (void)snprintf(base, BASE_LEN, "jmp %s%u", cond[a], b);
        break;
    case PIO_OP_WAIT:
        return format_wait(base, arg);
    case PIO_OP_IN:
        if (src[a] == NULL) {
            return false;
        }
        (void)snprintf(base, BASE_LEN, "in %s, %u", src[a], b == 0U ? 32U : b);
        break;
    case PIO_OP_OUT:
        (void)snprintf(base, BASE_LEN, "out %s, %u", out[a], b == 0U ? 32U : b);
        break;
    case PIO_OP_PUSHPULL:
        return format_fifo(base, arg);
    case PIO_OP_MOV:
        if (src[b & 7U] == NULL || op[b >> 3U] == NULL ||
            (!PIO_SIM_HAS_MOV_PINDIRS && a == PIO_MOV_DST_PINDIRS)) {
            return false;
        }
        if (arg == 0x42U) {
            (void)snprintf(base, BASE_LEN, "nop");
        } else {
            (void)snprintf(base, BASE_LEN, "mov %s, %s%s", mov[a], op[b >> 3U], src[b & 7U]);
        }
        break;
    case PIO_OP_IRQ:
        return format_irq(base, arg, false);
    case PIO_OP_SET:
        if (a > 2U && a != PIO_DST_PINDIRS) {
            return false;
        }
        (void)snprintf(base, BASE_LEN, "set %s, %u", out[a], b);
        break;
    default:
        return false;
    }
    return true;
}

bool pio_sim_disassemble(uint16_t word, const pio_sm_config *config, char *text, size_t size)
{
    if (text == NULL || size == 0U ||
        (config != NULL && (config->sideset_total_bits > 5U ||
                            (config->sideset_opt && config->sideset_total_bits == 0U)))) {
        return false;
    }
    pio_side_delay_t ds = pio_decode_side_delay(config, (uint8_t)((word >> 8U) & 31U));
    char base[BASE_LEN];
    /* Preserve reserved bits and inactive optional side-set data on reassembly. */
    if ((!ds.side_en && ds.side_val != 0U) || !format_mnemonic(base, word)) {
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

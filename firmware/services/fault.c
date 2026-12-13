/*
 * Fault capture (ARMv7-M ARM B1.5.6, B3.2.15; PM0214 4.4.x).
 *
 * On exception entry the core pushes r0-r3, r12, lr, pc, xPSR onto the
 * stack that was in use (MSP or PSP) and puts an EXC_RETURN value in LR.
 * Bit 2 of EXC_RETURN says which stack: 0 = MSP, 1 = PSP. The handlers
 * below are naked so no compiler prologue moves the stack before we look
 * at it; they pass the frame address on to fault_capture() in C.
 *
 * The handlers then switch MSP to a separate 1 KB emergency stack before
 * running any C. After a stack overflow the normal stack has no room left,
 * and pushing onto it again would only fault once more.
 *
 * Fault status registers:
 *   CFSR  = UFSR[31:16] | BFSR[15:8] | MMFSR[7:0]   what went wrong
 *   HFSR  FORCED = a configurable fault escalated to HardFault
 *   MMFAR / BFAR  faulting data address, valid only if MMARVALID / BFARVALID
 */

#include "fault.h"

#include <stdio.h>
#include <string.h>

#include "eventlog.h"
#include "memstat.h"
#include "mpu.h"
#include "nvic.h"
#include "stm32f4xx.h"
#include "sysinfo.h"
#include "systick.h"
#include "uart.h"

#define FAULT_MAGIC 0xFA017C03UL     /* change when the record layout changes */

#define SRAM_BASE_ADDR  0x20000000UL
#define BT_SCAN_WORDS   128U        /* how far up the stack to look */

extern uint32_t _etext[];

/* Used only from the fault handlers. Not .noinit: no need to survive. */
uint64_t g_fault_stack[128] __attribute__((used));   /* 1 KB, 8-byte aligned */

static fault_record_t s_rec __attribute__((section(".noinit")));

const char *const fault_test_names[FAULT_TEST_COUNT] = {
    [FAULT_TEST_DIV0]      = "div0",
    [FAULT_TEST_UNDEF]     = "undef",
    [FAULT_TEST_UNALIGNED] = "unaligned",
    [FAULT_TEST_BUS]       = "bus",
    [FAULT_TEST_NULL]      = "null",
    [FAULT_TEST_HARD]      = "hard",
    [FAULT_TEST_STACK]     = "stack",
};

/* ---- capture (runs in the fault handler) ------------------------------ */

void fault_capture(const uint32_t *frame, uint32_t exc_return, uint32_t type)
    __attribute__((noreturn, used));

#define FAULT_HANDLER(name, type)                       \
    __attribute__((naked)) void name(void)              \
    {                                                   \
        __asm volatile(                                 \
            "tst   lr, #4          \n"                  \
            "ite   eq              \n"                  \
            "mrseq r0, msp         \n"                  \
            "mrsne r0, psp         \n"                  \
            "mov   r1, lr          \n"                  \
            "movs  r2, %[t]        \n"                  \
            "ldr   r3, =g_fault_stack + 1024 \n"        \
            "msr   msp, r3         \n"                  \
            "b     fault_capture   \n"                  \
            ".ltorg                \n"                  \
            :: [t] "i" (type));                         \
    }

FAULT_HANDLER(HardFault_Handler,  FAULT_HARD)
FAULT_HANDLER(MemManage_Handler,  FAULT_MEMMANAGE)
FAULT_HANDLER(BusFault_Handler,   FAULT_BUS)
FAULT_HANDLER(UsageFault_Handler, FAULT_USAGE)

static char *put_str(char *p, const char *s)
{
    while (*s != '\0') {
        *p++ = *s++;
    }
    return p;
}

static char *put_hex(char *p, uint32_t v)
{
    static const char k_hex[] = "0123456789ABCDEF";
    *p++ = '0';
    *p++ = 'x';
    for (int shift = 28; shift >= 0; shift -= 4) {
        *p++ = k_hex[(v >> shift) & 0xFU];
    }
    return p;
}

/* A plausible return address: odd (Thumb), inside .text, and the
   instruction just before it is a BL or BLX. */
static bool is_return_address(uint32_t v)
{
    if ((v & 1U) == 0U) {
        return false;
    }
    uint32_t ra = v & ~1UL;
    if (ra < 0x08000000UL + 4U || ra > (uint32_t)_etext) {
        return false;
    }
    const uint16_t *hw = (const uint16_t *)ra;
    uint16_t h1 = hw[-2], h2 = hw[-1];
    bool bl   = ((h1 & 0xF800U) == 0xF000U) && ((h2 & 0xD000U) == 0xD000U);
    bool blxr = (h2 & 0xFF87U) == 0x4780U;
    return bl || blxr;
}

__attribute__((weak)) bool fault_task_guard_hit(uint32_t sp, uint32_t exc_return)
{
    (void)sp;
    (void)exc_return;
    return false;
}

void fault_capture(const uint32_t *frame, uint32_t exc_return, uint32_t type)
{
    /* The guard region may hold the frame we are about to read. We reset
       at the end anyway, so simply turn the MPU off. */
    mpu_disable();

    uint32_t sp  = (uint32_t)frame;
    uint32_t top = memstat_stack_top();
    uint32_t flags = 0U;
    uint32_t frame_words = ((exc_return & 0x10U) == 0U) ? 26U : 8U;
    if ((exc_return & 0x10U) == 0U) {
        flags |= FAULT_FLAG_FP_FRAME;
    }

    /* MSTKERR/STKERR: the core could not push the exception frame, so the
       words at SP are whatever was in RAM before, not the registers. */
    if ((SCB->CFSR & (SCB_CFSR_MSTKERR_Msk | SCB_CFSR_STKERR_Msk)) != 0U) {
        flags |= FAULT_FLAG_FRAME_LOST;
    }

    memset(s_rec.bt, 0, sizeof s_rec.bt);
    memset(s_rec.bt_rep, 0, sizeof s_rec.bt_rep);
    s_rec.bt_count = 0U;
    if (sp < SRAM_BASE_ADDR || sp + 32U > top || (sp & 3U) != 0U) {
        /* SP points outside SRAM: reading the frame would fault again. */
        flags |= FAULT_FLAG_SP_INVALID;
        s_rec.r0 = s_rec.r1 = s_rec.r2 = s_rec.r3 = 0U;
        s_rec.r12 = s_rec.lr = s_rec.pc = s_rec.xpsr = 0U;
    } else {
        s_rec.r0   = frame[0];
        s_rec.r1   = frame[1];
        s_rec.r2   = frame[2];
        s_rec.r3   = frame[3];
        s_rec.r12  = frame[4];
        s_rec.lr   = frame[5];
        s_rec.pc   = frame[6];
        s_rec.xpsr = frame[7];

        /* Heuristic call stack: words above the exception frame that look
           like return addresses. Not exact (stale values and saved
           function pointers can match), but usually shows the callers. */
        const uint32_t *p   = frame + frame_words;
        const uint32_t *end = p + BT_SCAN_WORDS;
        if ((uint32_t)end > top) {
            end = (const uint32_t *)top;
        }
        for (; p < end; p++) {
            if (!is_return_address(*p)) {
                continue;
            }
            uint32_t ra = *p & ~1UL;
            uint32_t n  = s_rec.bt_count;
            if (n != 0U && s_rec.bt[n - 1U] == ra) {
                if (s_rec.bt_rep[n - 1U] < 255U) {
                    s_rec.bt_rep[n - 1U]++;     /* recursion: count, don't repeat */
                }
            } else if (n < 8U) {
                s_rec.bt[n] = ra;
                s_rec.bt_count = n + 1U;
            } else {
                break;
            }
        }
    }
    if ((flags & FAULT_FLAG_FRAME_LOST) != 0U) {
        /* Keep the backtrace (it scans what really is on the stack) but not
           the "registers": they are stale RAM, e.g. a stack fill pattern. */
        s_rec.r0 = s_rec.r1 = s_rec.r2 = s_rec.r3 = 0U;
        s_rec.r12 = s_rec.lr = s_rec.pc = s_rec.xpsr = 0U;
    }
    if (sp < memstat_guard_base() + MEMSTAT_STACK_GUARD_SIZE + 32U
        && sp >= memstat_guard_base() - 256U) {
        flags |= FAULT_FLAG_STACK_OVF;              /* main stack (MSP) */
    } else if (fault_task_guard_hit(sp, exc_return)) {
        flags |= FAULT_FLAG_STACK_OVF;              /* task stack (PSP) */
    }

    s_rec.type       = type;
    s_rec.flags      = flags;
    s_rec.exc_return = exc_return;
    s_rec.sp         = sp;
    s_rec.cfsr       = SCB->CFSR;
    s_rec.hfsr       = SCB->HFSR;
    s_rec.mmfar      = SCB->MMFAR;
    s_rec.bfar       = SCB->BFAR;
    s_rec.time_ms    = systick_millis();
    s_rec.boot       = sysinfo_boot_count();
    s_rec.reported   = 0U;
    s_rec.count++;
    s_rec.magic      = FAULT_MAGIC;

    /* One line on the console. No printf (it may use the heap or a
       corrupted stack), no interrupts (we are above all of them): stop
       the USART's DMA and interrupt sources and write DR directly. */
    USART_TypeDef *u = USART2;
    if ((u->CR1 & USART_CR1_UE) != 0U) {
        u->CR3 &= ~(USART_CR3_DMAT | USART_CR3_DMAR);
        u->CR1 &= ~(USART_CR1_TXEIE | USART_CR1_TCIE);

        char line[96];
        char *p = line;
        p = put_str(p, "\r\n*** ");
        p = put_str(p, fault_type_name(type));
        p = put_str(p, " pc=");
        p = put_hex(p, s_rec.pc);
        p = put_str(p, " cfsr=");
        p = put_hex(p, s_rec.cfsr);
        p = put_str(p, " - resetting\r\n");
        uart_write(u, line, (size_t)(p - line));
        uart_flush(u);
    }

    nvic_system_reset();
}

/* ---- normal-context API ----------------------------------------------- */

void fault_init(bool cold)
{
    if (cold || s_rec.magic != FAULT_MAGIC) {
        memset(&s_rec, 0, sizeof s_rec);
    }

    /* Without these enables, every configurable fault escalates straight
       to HardFault and the specific cause is harder to read. */
    SCB->SHCSR |= SCB_SHCSR_MEMFAULTENA_Msk
                | SCB_SHCSR_BUSFAULTENA_Msk
                | SCB_SHCSR_USGFAULTENA_Msk;
    /* Integer divide by zero returns 0 by default; make it trap instead. */
    SCB->CCR |= SCB_CCR_DIV_0_TRP_Msk;
    __DSB();
    __ISB();
}

bool fault_get_last(fault_record_t *out)
{
    if (s_rec.magic != FAULT_MAGIC || s_rec.type == 0U) {
        return false;
    }
    *out = s_rec;
    return true;
}

void fault_clear(void)
{
    uint32_t count = (s_rec.magic == FAULT_MAGIC) ? s_rec.count : 0U;
    memset(&s_rec, 0, sizeof s_rec);
    s_rec.count = count;
    s_rec.magic = FAULT_MAGIC;
}

uint32_t fault_count(void)
{
    return (s_rec.magic == FAULT_MAGIC) ? s_rec.count : 0U;
}

const char *fault_type_name(uint32_t type)
{
    switch (type) {
    case FAULT_HARD:      return "HardFault";
    case FAULT_MEMMANAGE: return "MemManage";
    case FAULT_BUS:       return "BusFault";
    case FAULT_USAGE:     return "UsageFault";
    default:              return "none";
    }
}

typedef struct {
    uint32_t    mask;
    const char *text;
} bit_desc_t;

static const bit_desc_t k_cfsr_bits[] = {
    { 1UL << 0,  "MMFSR.IACCVIOL: instruction fetch from no-execute region" },
    { 1UL << 1,  "MMFSR.DACCVIOL: data access violation (MPU)" },
    { 1UL << 3,  "MMFSR.MUNSTKERR: MPU fault on exception return unstacking" },
    { 1UL << 4,  "MMFSR.MSTKERR: MPU fault while stacking (stack overflow?)" },
    { 1UL << 5,  "MMFSR.MLSPERR: MPU fault during lazy FP state save" },
    { 1UL << 8,  "BFSR.IBUSERR: bus error on instruction fetch" },
    { 1UL << 9,  "BFSR.PRECISERR: precise data bus error" },
    { 1UL << 10, "BFSR.IMPRECISERR: imprecise data bus error (PC is approximate)" },
    { 1UL << 11, "BFSR.UNSTKERR: bus error on exception return unstacking" },
    { 1UL << 12, "BFSR.STKERR: bus error while stacking (stack overflow?)" },
    { 1UL << 13, "BFSR.LSPERR: bus error during lazy FP state save" },
    { 1UL << 16, "UFSR.UNDEFINSTR: undefined instruction" },
    { 1UL << 17, "UFSR.INVSTATE: invalid state (ARM mode / bit0 of target clear)" },
    { 1UL << 18, "UFSR.INVPC: invalid EXC_RETURN on exception return" },
    { 1UL << 19, "UFSR.NOCP: coprocessor access while disabled (FPU off?)" },
    { 1UL << 24, "UFSR.UNALIGNED: unaligned access" },
    { 1UL << 25, "UFSR.DIVBYZERO: integer divide by zero" },
};

static const bit_desc_t k_hfsr_bits[] = {
    { 1UL << 1,  "HFSR.VECTTBL: bus fault reading the vector table" },
    { 1UL << 30, "HFSR.FORCED: configurable fault escalated (handler disabled or fault in fault)" },
    { 1UL << 31, "HFSR.DEBUGEVT: debug event" },
};

void fault_print_report(const fault_record_t *r, fault_print_t print)
{
    char buf[112];

    snprintf(buf, sizeof buf, "%s (fault #%lu, boot %lu, uptime %lu ms)\r\n",
             fault_type_name(r->type), (unsigned long)r->count,
             (unsigned long)r->boot, (unsigned long)r->time_ms);
    print(buf);
    bool regs_ok = (r->flags & (FAULT_FLAG_SP_INVALID | FAULT_FLAG_FRAME_LOST)) == 0U;
    if (regs_ok) {
        snprintf(buf, sizeof buf, "  PC   0x%08lX  LR   0x%08lX  xPSR 0x%08lX\r\n",
                 (unsigned long)r->pc, (unsigned long)r->lr, (unsigned long)r->xpsr);
        print(buf);
        snprintf(buf, sizeof buf, "  R0   0x%08lX  R1   0x%08lX  R2   0x%08lX  R3 0x%08lX\r\n",
                 (unsigned long)r->r0, (unsigned long)r->r1,
                 (unsigned long)r->r2, (unsigned long)r->r3);
        print(buf);
        snprintf(buf, sizeof buf, "  R12  0x%08lX  ", (unsigned long)r->r12);
        print(buf);
    } else {
        print("  PC/LR/R0-R3/R12/xPSR not available: the exception frame was not stacked\r\n  ");
    }
    snprintf(buf, sizeof buf, "SP   0x%08lX (%s)  EXC_RETURN 0x%08lX\r\n",
             (unsigned long)r->sp, (r->exc_return & 4U) ? "PSP" : "MSP",
             (unsigned long)r->exc_return);
    print(buf);
    snprintf(buf, sizeof buf, "  CFSR 0x%08lX  HFSR 0x%08lX\r\n",
             (unsigned long)r->cfsr, (unsigned long)r->hfsr);
    print(buf);

    uint32_t exc = r->xpsr & 0x1FFU;    /* IPSR part of the stacked xPSR */
    if ((r->flags & FAULT_FLAG_SP_INVALID) != 0U) {
        snprintf(buf, sizeof buf, "  -> SP 0x%08lX is outside SRAM: stack frame not readable\r\n",
                 (unsigned long)r->sp);
    } else if ((r->flags & FAULT_FLAG_FRAME_LOST) != 0U) {
        snprintf(buf, sizeof buf, "  Context: unknown (frame lost)%s\r\n",
                 (r->flags & FAULT_FLAG_FP_FRAME) ? ", FPU state active" : "");
    } else if (exc == 0U) {
        snprintf(buf, sizeof buf, "  Context: thread mode (main loop)%s\r\n",
                 (r->flags & FAULT_FLAG_FP_FRAME) ? ", FPU state stacked" : "");
    } else if (exc >= 16U) {
        snprintf(buf, sizeof buf, "  Context: interrupt handler, IRQ %lu (exception %lu)\r\n",
                 (unsigned long)(exc - 16U), (unsigned long)exc);
    } else {
        snprintf(buf, sizeof buf, "  Context: system exception %lu\r\n", (unsigned long)exc);
    }
    print(buf);
    if ((r->flags & FAULT_FLAG_STACK_OVF) != 0U) {
        if (r->sp < memstat_stack_top() && r->sp >= memstat_guard_base() - 256U) {
            snprintf(buf, sizeof buf, "  -> STACK OVERFLOW: SP 0x%08lX reached the guard at 0x%08lX\r\n",
                     (unsigned long)r->sp, (unsigned long)memstat_guard_base());
        } else {
            snprintf(buf, sizeof buf, "  -> STACK OVERFLOW: task SP 0x%08lX reached its MPU guard"
                     " (task name in the event log)\r\n", (unsigned long)r->sp);
        }
        print(buf);
    }

    for (size_t i = 0; i < sizeof k_cfsr_bits / sizeof k_cfsr_bits[0]; i++) {
        if ((r->cfsr & k_cfsr_bits[i].mask) != 0U) {
            snprintf(buf, sizeof buf, "  -> %s\r\n", k_cfsr_bits[i].text);
            print(buf);
        }
    }
    for (size_t i = 0; i < sizeof k_hfsr_bits / sizeof k_hfsr_bits[0]; i++) {
        if ((r->hfsr & k_hfsr_bits[i].mask) != 0U) {
            snprintf(buf, sizeof buf, "  -> %s\r\n", k_hfsr_bits[i].text);
            print(buf);
        }
    }
    if ((r->cfsr & SCB_CFSR_MMARVALID_Msk) != 0U) {
        snprintf(buf, sizeof buf, "  MMFAR 0x%08lX (faulting address)\r\n", (unsigned long)r->mmfar);
        print(buf);
    }
    if ((r->cfsr & SCB_CFSR_BFARVALID_Msk) != 0U) {
        snprintf(buf, sizeof buf, "  BFAR  0x%08lX (faulting address)\r\n", (unsigned long)r->bfar);
        print(buf);
    }
    if (r->bt_count != 0U) {
        print("  Call stack (heuristic, innermost first):");
        for (uint32_t i = 0; i < r->bt_count && i < 8U; i++) {
            if (r->bt_rep[i] != 0U) {
                snprintf(buf, sizeof buf, " 0x%08lX(x%u)", (unsigned long)r->bt[i],
                         (unsigned)r->bt_rep[i] + 1U);
            } else {
                snprintf(buf, sizeof buf, " 0x%08lX", (unsigned long)r->bt[i]);
            }
            print(buf);
        }
        print("\r\n");
    }
    print("  Look up addresses with: arm-none-eabi-addr2line -f -e <elf> <addr>\r\n");
}

bool fault_boot_report(fault_print_t print)
{
    fault_record_t r;
    if (!fault_get_last(&r) || r.reported != 0U) {
        return false;
    }
    s_rec.reported = 1U;

    print("\r\n*** Fault in previous run: ");
    fault_print_report(&r, print);
    eventlog_add(EV_FAULT, r.pc);

    /* The CFSR/HFSR bits are sticky (write 1 to clear). Clear them so the
       next fault starts from a clean state. */
    SCB->CFSR = SCB->CFSR;
    SCB->HFSR = SCB->HFSR;
    return true;
}

/* ---- deliberate faults ------------------------------------------------- */

/* Unbounded recursion with a 64-byte local array per call: walks the stack
   down until a store lands in the MPU guard. The array and the use of the
   return value stop the compiler from turning it into a loop. */
static volatile uint32_t s_recurse_limit = UINT32_MAX;   /* never reached */

__attribute__((noinline)) static uint32_t recurse(uint32_t depth)
{
    volatile uint32_t pad[16];
    if (depth >= s_recurse_limit) {
        return depth;
    }
    for (uint32_t i = 0; i < 16U; i++) {
        pad[i] = depth + i;
    }
    return recurse(depth + 1U) + pad[depth & 15U];
}

void fault_trigger(fault_test_t which)
{
    switch (which) {
    case FAULT_TEST_DIV0: {
        volatile uint32_t a = 1U, b = 0U;
        volatile uint32_t c = a / b;            /* UDIV with DIV_0_TRP set */
        (void)c;
        break;
    }
    case FAULT_TEST_UNDEF:
        __asm volatile ("udf #0");              /* permanently undefined */
        break;
    case FAULT_TEST_UNALIGNED: {
        /* Plain LDR/STR may be unaligned on the M4, but LDM/STM/LDRD never. */
        static uint32_t buf[4];
        uint32_t addr = (uint32_t)&buf[0] + 1U;
        __asm volatile ("ldm %0, {r1, r2}" :: "r" (addr) : "r1", "r2", "memory");
        break;
    }
    case FAULT_TEST_BUS:
        /* 0x2003_0000 is past the end of SRAM: no slave answers there.
           A load is a precise bus error, so BFAR holds the address. */
        (void)*(volatile uint32_t *)0x20030000UL;
        break;
    case FAULT_TEST_NULL: {
        /* Calling through a NULL function pointer: BLX to an address with
           bit 0 clear asks for ARM state, which the M4 does not have. */
        void (*volatile fn)(void) = NULL;
        fn();
        break;
    }
    case FAULT_TEST_STACK:
        (void)recurse(0U);
        break;
    case FAULT_TEST_HARD:
        /* With the BusFault handler disabled, a bus error escalates to
           HardFault with HFSR.FORCED set. */
        SCB->SHCSR &= ~SCB_SHCSR_BUSFAULTENA_Msk;
        __DSB();
        __ISB();
        (void)*(volatile uint32_t *)0x20030000UL;
        break;
    default:
        break;
    }
}

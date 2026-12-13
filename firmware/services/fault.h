#ifndef FAULT_H
#define FAULT_H

/*
 * Cortex-M4 fault capture.
 *
 * HardFault, MemManage, BusFault and UsageFault handlers record the stacked
 * registers and the fault status registers (CFSR, HFSR, MMFAR, BFAR) into a
 * .noinit record, print one line on the console (polled, no interrupts),
 * and reset the chip. On the next boot fault_boot_report() prints the full
 * decode and logs an event, so the evidence survives the reset.
 */

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    FAULT_HARD = 1,
    FAULT_MEMMANAGE,
    FAULT_BUS,
    FAULT_USAGE,
} fault_type_t;

typedef struct {
    uint32_t magic;
    uint32_t type;              /* fault_type_t */
    uint32_t r0, r1, r2, r3, r12, lr, pc, xpsr;     /* stacked frame */
    uint32_t exc_return;        /* LR on handler entry */
    uint32_t sp;                /* stack pointer holding the frame */
    uint32_t cfsr, hfsr, mmfar, bfar;
    uint32_t time_ms;           /* uptime at the fault */
    uint32_t boot;              /* boot count at the fault */
    uint32_t reported;          /* boot report already printed */
    uint32_t count;             /* faults since power-on */
    uint32_t flags;             /* FAULT_FLAG_* */
    uint32_t bt_count;
    uint32_t bt[8];             /* candidate return addresses, innermost first */
    uint8_t  bt_rep[8];         /* extra consecutive repeats (recursion) */
} fault_record_t;

#define FAULT_FLAG_SP_INVALID   (1UL << 0)  /* frame not in SRAM: regs not read */
#define FAULT_FLAG_STACK_OVF    (1UL << 1)  /* SP in/below the stack guard */
#define FAULT_FLAG_FP_FRAME     (1UL << 2)  /* extended frame with FPU state */
#define FAULT_FLAG_FRAME_LOST   (1UL << 3)  /* stacking failed: frame is stale RAM */

/* Weak hook, default false. The FreeRTOS build returns true when a fault
   taken on the process stack hit the running task's MPU stack guard. */
bool fault_task_guard_hit(uint32_t sp, uint32_t exc_return);

typedef void (*fault_print_t)(const char *s);

/* Enable the configurable fault handlers and divide-by-zero trapping.
   cold = true discards any old record. */
void  fault_init(bool cold);

/* True if a fault record from an earlier boot exists. */
bool  fault_get_last(fault_record_t *out);
void  fault_clear(void);
uint32_t fault_count(void);

/* Print the decoded record through print(). */
void  fault_print_report(const fault_record_t *r, fault_print_t print);

/* Called once after the console is up: reports a fault from the previous
   boot (first time only) and logs it. Returns true if one was reported. */
bool  fault_boot_report(fault_print_t print);

/* Deliberately trigger a fault (for "fault test"). Does not return. */
typedef enum {
    FAULT_TEST_DIV0 = 0,
    FAULT_TEST_UNDEF,
    FAULT_TEST_UNALIGNED,
    FAULT_TEST_BUS,
    FAULT_TEST_NULL,
    FAULT_TEST_HARD,
    FAULT_TEST_STACK,
    FAULT_TEST_COUNT
} fault_test_t;

extern const char *const fault_test_names[FAULT_TEST_COUNT];

void  fault_trigger(fault_test_t which);

const char *fault_type_name(uint32_t type);

#endif /* FAULT_H */

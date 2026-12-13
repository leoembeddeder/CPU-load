/* Memory commands: usage summary and a guarded hex dump. */

#include "commands.h"

#include <ctype.h>

#include "cli.h"
#include "cli_args.h"
#include "memstat.h"

static uint32_t pct10(uint32_t part, uint32_t whole)
{
    return (whole != 0U) ? (uint32_t)(((uint64_t)part * 1000U) / whole) : 0U;
}

static cli_status_t mem_info(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    mem_usage_t m;
    memstat_get(&m);

    uint32_t p = pct10(m.flash_used, m.flash_size);
    cli_printf("Flash  %6lu / %lu bytes used (%lu.%lu %%), sector 7 reserved for the log\r\n",
               (unsigned long)m.flash_used, (unsigned long)m.flash_size,
               (unsigned long)(p / 10U), (unsigned long)(p % 10U));
    cli_printf("RAM    .data %lu  .bss %lu  .noinit %lu bytes\r\n",
               (unsigned long)m.data, (unsigned long)m.bss, (unsigned long)m.noinit);
    cli_printf("Heap   0x%08lX..0x%08lX, %lu bytes in use (newlib _sbrk)\r\n",
               (unsigned long)m.heap_start, (unsigned long)m.heap_break,
               (unsigned long)(m.heap_break - m.heap_start));
    cli_printf("Free   %lu bytes between heap and stack guard\r\n", (unsigned long)m.ram_free);
    p = pct10(m.stack_peak, m.stack_usable);
    cli_printf("Stack  0x%08lX..0x%08lX, %lu usable, peak %lu (%lu.%lu %%), SP 0x%08lX (%lu in use)\r\n",
               (unsigned long)(m.guard_base + m.guard_size), (unsigned long)m.stack_top,
               (unsigned long)m.stack_usable, (unsigned long)m.stack_peak,
               (unsigned long)(p / 10U), (unsigned long)(p % 10U),
               (unsigned long)m.sp, (unsigned long)(m.stack_top - m.sp));
    cli_printf("Guard  0x%08lX, %lu bytes, MPU no-access: %s\r\n",
               (unsigned long)m.guard_base, (unsigned long)m.guard_size,
               m.guard_enabled ? "armed" : "NOT armed");
    return CLI_OK;
}

static cli_status_t mem_read(int argc, char *argv[])
{
    uint32_t addr, words = 16U;
    cli_status_t st = cli_arg_u32("addr", argv[0], 0U, 0xFFFFFFFFUL, &addr);
    if (st != CLI_OK) {
        return st;
    }
    if (argc == 2) {
        st = cli_arg_u32("words", argv[1], 1U, 64U, &words);
        if (st != CLI_OK) {
            return st;
        }
    }
    const char *why = memstat_check_read(addr, words * 4U);
    if (why != NULL) {
        return cli_error(CLI_ERR_ARG, "0x%08lX: %s", (unsigned long)addr, why);
    }

    const volatile uint32_t *p = (const volatile uint32_t *)addr;
    for (uint32_t i = 0; i < words; i += 4U) {
        uint32_t n = (words - i < 4U) ? (words - i) : 4U;
        uint32_t w[4] = { 0U, 0U, 0U, 0U };
        cli_printf("%08lX:", (unsigned long)(addr + i * 4U));
        for (uint32_t k = 0; k < 4U; k++) {
            if (k < n) {
                w[k] = p[i + k];
                cli_printf(" %08lX", (unsigned long)w[k]);
            } else {
                cli_puts("         ");
            }
        }
        cli_puts("  ");
        for (uint32_t k = 0; k < n * 4U; k++) {
            char c = (char)((w[k / 4U] >> ((k % 4U) * 8U)) & 0xFFU);    /* little endian */
            cli_printf("%c", isprint((unsigned char)c) ? c : '.');
        }
        cli_puts("\r\n");
    }
    return CLI_OK;
}

static const cli_cmd_t k_cmds[] = {
    { "mem info", "",               "flash/RAM/heap/stack usage",           0U, 0U, mem_info },
    { "mem read", "<addr> [words]", "hex dump of flash/SRAM (1..64 words)", 1U, 2U, mem_read },
    /* Name used in the project specification. */
    { "memory status", "",          "same as 'mem info'",                   0U, 0U, mem_info },
};

void cmd_mem_register(void)
{
    (void)cli_register(k_cmds, sizeof k_cmds / sizeof k_cmds[0]);
}

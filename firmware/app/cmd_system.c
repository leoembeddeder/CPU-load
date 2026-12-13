/* System-level commands: identification, clocks, uptime, reset. */

#include "commands.h"

#include "cli.h"
#include "fault.h"
#include "nvic.h"
#include "rcc.h"
#include "serial.h"
#include "stm32f4xx.h"
#include "sysinfo.h"
#include "systick.h"
#include "version.h"

static cli_status_t system_info(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    sysinfo_chip_t chip;
    sysinfo_read_chip(&chip);

    cli_puts("Firmware  " FW_NAME " v" FW_VERSION " (" FW_VARIANT "), built " __DATE__ " " __TIME__ "\r\n");
    cli_puts("Compiler  GCC " __VERSION__ "\r\n");
    cli_printf("Device    0x%03X %s, rev 0x%04X (%s)\r\n",
               chip.dev_id, sysinfo_dev_name(chip.dev_id),
               chip.rev_id, sysinfo_rev_name(chip.dev_id, chip.rev_id));
    cli_printf("UID       %08lX-%08lX-%08lX\r\n", (unsigned long)chip.uid[2],
               (unsigned long)chip.uid[1], (unsigned long)chip.uid[0]);
    cli_printf("Flash     %lu KB, SRAM 128 KB\r\n", (unsigned long)chip.flash_kb);
    cli_printf("Core      CPUID 0x%08lX (Cortex-M4 r%lup%lu), FPU %s\r\n",
               (unsigned long)chip.cpuid,
               (unsigned long)((chip.cpuid >> 20) & 0xFU),
               (unsigned long)(chip.cpuid & 0xFU),
               ((SCB->CPACR & (0xFUL << 20)) != 0U) ? "enabled" : "disabled");
    cli_printf("Clock     SYSCLK %lu Hz (%s)%s\r\n", (unsigned long)rcc_get_sysclk(),
               rcc_sysclk_source_str(),
               (sysinfo_clock_status() == RCC_OK) ? "" : " - PLL init FAILED");
    uint32_t flags = sysinfo_reset_flags();
    cli_printf("Reset     %s (RCC_CSR 0x%08lX), boot #%lu%s\r\n",
               rcc_reset_cause_str(flags), (unsigned long)flags,
               (unsigned long)sysinfo_boot_count(),
               sysinfo_cold_start() ? " (cold start)" : "");
    cli_printf("Faults    %lu since power-on\r\n", (unsigned long)fault_count());
    return CLI_OK;
}

static cli_status_t system_uptime(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    /* newlib-nano printf has no %llu, so split the 64-bit value first. */
    uint64_t ms   = systick_uptime_ms();
    uint32_t secs = (uint32_t)(ms / 1000U);
    uint32_t frac = (uint32_t)(ms % 1000U);
    cli_printf("Uptime %lu d %02lu:%02lu:%02lu.%03lu (%lu s), boot #%lu\r\n",
               (unsigned long)(secs / 86400U), (unsigned long)((secs / 3600U) % 24U),
               (unsigned long)((secs / 60U) % 60U), (unsigned long)(secs % 60U),
               (unsigned long)frac, (unsigned long)secs,
               (unsigned long)sysinfo_boot_count());
    return CLI_OK;
}

static cli_status_t system_clocks(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    cli_printf("SYSCLK %lu Hz (%s)\r\n", (unsigned long)rcc_get_sysclk(), rcc_sysclk_source_str());
    cli_printf("HCLK   %lu Hz\r\n", (unsigned long)rcc_get_hclk());
    cli_printf("PCLK1  %lu Hz\r\n", (unsigned long)rcc_get_pclk1());
    cli_printf("PCLK2  %lu Hz\r\n", (unsigned long)rcc_get_pclk2());
    return CLI_OK;
}

static cli_status_t system_version(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    cli_puts(FW_NAME " v" FW_VERSION " (" FW_VARIANT "), built " __DATE__ " " __TIME__ "\r\n");
    return CLI_OK;
}

static cli_status_t system_reset(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    cli_puts("resetting...\r\n");
    serial_flush();                 /* make sure the message leaves the pin */
    nvic_system_reset();
}

static const cli_cmd_t k_cmds[] = {
    { "system info",    "", "chip IDs, firmware, reset cause",   0U, 0U, system_info },
    { "system uptime",  "", "time since reset",                  0U, 0U, system_uptime },
    { "system clocks",  "", "show the clock tree frequencies",   0U, 0U, system_clocks },
    { "system version", "", "show firmware version and build",   0U, 0U, system_version },
    { "system reset",   "", "controlled software reset",         0U, 0U, system_reset },
};

void cmd_system_register(void)
{
    (void)cli_register(k_cmds, sizeof k_cmds / sizeof k_cmds[0]);
}

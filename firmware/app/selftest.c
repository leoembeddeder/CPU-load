/*
 * On-target unit tests.
 *
 * The ring buffer, CLI parser and CRC unit wrapper are pure logic, so they could be tested on
 * the PC as well; running them on the MCU checks them with the real
 * compiler, flags and memory barriers that ship in the firmware.
 * Triggered by the "debug selftest" command.
 */

#include "selftest.h"

#include <stdbool.h>
#include <string.h>

#include "cli.h"
#include "cli_args.h"
#include "console.h"
#include "crc.h"
#include "ringbuf.h"
#include "simsensor.h"

static uint32_t s_checks;
static uint32_t s_failures;

#define CHECK(cond)                                                         \
    do {                                                                    \
        s_checks++;                                                         \
        if (!(cond)) {                                                      \
            s_failures++;                                                   \
            console_printf("  FAIL %s:%d: %s\r\n", __func__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static void test_init(void)
{
    ringbuf_t rb;
    uint8_t mem[16];

    CHECK(rb_init(&rb, mem, 16U));
    CHECK(!rb_init(&rb, mem, 0U));
    CHECK(!rb_init(&rb, mem, 12U));         /* not a power of two */
    CHECK(!rb_init(&rb, NULL, 16U));
    CHECK(rb_init(&rb, mem, 1U));           /* 2^0 is valid */
}

static void test_fifo_order_and_full(void)
{
    ringbuf_t rb;
    uint8_t mem[8];
    uint8_t b = 0U;

    (void)rb_init(&rb, mem, 8U);
    CHECK(rb_is_empty(&rb));
    CHECK(rb_space(&rb) == 8U);
    CHECK(!rb_get(&rb, &b));                /* empty */

    for (uint8_t i = 0U; i < 8U; i++) {
        CHECK(rb_put(&rb, (uint8_t)(i + 10U)));
    }
    CHECK(rb_count(&rb) == 8U);             /* all 8 slots usable */
    CHECK(!rb_put(&rb, 99U));               /* full */

    for (uint8_t i = 0U; i < 8U; i++) {
        CHECK(rb_get(&rb, &b) && b == (uint8_t)(i + 10U));
    }
    CHECK(rb_is_empty(&rb));
}

static void test_index_wraparound(void)
{
    ringbuf_t rb;
    uint8_t mem[8];
    uint8_t b = 0U;

    (void)rb_init(&rb, mem, 8U);
    /* Start the free-running counters just below 2^32 */
    rb.head = 0xFFFFFFFCUL;
    rb.tail = 0xFFFFFFFCUL;

    for (uint8_t i = 0U; i < 8U; i++) {
        CHECK(rb_put(&rb, i));
    }
    CHECK(rb.head == 4U);                   /* counter wrapped */
    CHECK(rb_count(&rb) == 8U);
    CHECK(!rb_put(&rb, 0xAAU));

    for (uint8_t i = 0U; i < 8U; i++) {
        CHECK(rb_get(&rb, &b) && b == i);
    }
    CHECK(rb_count(&rb) == 0U);
}

static void test_block_io_and_contig(void)
{
    ringbuf_t rb;
    uint8_t mem[8];
    uint8_t out[8];
    const uint8_t *p = NULL;
    static const uint8_t data[6] = { 1, 2, 3, 4, 5, 6 };

    (void)rb_init(&rb, mem, 8U);
    CHECK(rb_write(&rb, data, 6U) == 6U);
    CHECK(rb_read(&rb, out, 4U) == 4U);     /* tail now at index 4 */
    CHECK(memcmp(out, data, 4U) == 0);

    CHECK(rb_write(&rb, data, 6U) == 6U);   /* wraps: idx 6,7,0,1,2,3 */
    CHECK(rb_write(&rb, data, 6U) == 0U);   /* full (2 + 6 = 8) */

    uint32_t n = rb_peek_contig(&rb, &p);
    CHECK(n == 4U);                         /* idx 4..7 before the wrap */
    CHECK(p == &mem[4] && p[0] == 5U && p[1] == 6U);
    rb_advance(&rb, n);

    n = rb_peek_contig(&rb, &p);
    CHECK(n == 4U && p == &mem[0]);         /* remainder after wrap */
    CHECK(p[0] == 3U && p[3] == 6U);
    rb_advance(&rb, 100U);                  /* clamps to what is there */
    CHECK(rb_is_empty(&rb));
}

static void test_high_water(void)
{
    ringbuf_t rb;
    uint8_t mem[16];
    uint8_t b;

    (void)rb_init(&rb, mem, 16U);
    for (uint8_t i = 0U; i < 5U; i++) {
        (void)rb_put(&rb, i);
    }
    (void)rb_get(&rb, &b);
    (void)rb_get(&rb, &b);
    (void)rb_put(&rb, 0U);
    CHECK(rb.high_water == 5U);
}

/* ---- CLI ------------------------------------------------------------------ */

static void test_tokenizer(void)
{
    char *argv[4];
    char b1[] = "  led   blink\t200  ";
    char b2[] = "echo \"a b\" c";
    char b3[] = "x \"q\\\"t\" \"\\\\\"";      /* x "q\"t" "\\"  */
    char b4[] = "echo \"oops";
    char b5[] = "a b c d e";
    char b6[] = "   ";
    char b7[] = "\"ab\"cd";

    CHECK(cli_tokenize(b1, argv, 4) == 3);
    CHECK(strcmp(argv[0], "led") == 0 && strcmp(argv[1], "blink") == 0 &&
          strcmp(argv[2], "200") == 0);

    CHECK(cli_tokenize(b2, argv, 4) == 3);
    CHECK(strcmp(argv[1], "a b") == 0 && strcmp(argv[2], "c") == 0);

    CHECK(cli_tokenize(b3, argv, 4) == 3);
    CHECK(strcmp(argv[1], "q\"t") == 0 && strcmp(argv[2], "\\") == 0);

    CHECK(cli_tokenize(b4, argv, 4) == CLI_TOK_ERR_QUOTE);
    CHECK(cli_tokenize(b5, argv, 4) == CLI_TOK_ERR_TOO_MANY);
    CHECK(cli_tokenize(b6, argv, 4) == 0);

    CHECK(cli_tokenize(b7, argv, 4) == 1);
    CHECK(strcmp(argv[0], "abcd") == 0);
}

static void test_parse_numbers(void)
{
    uint32_t v = 0U;
    static const char *const k_choices[] = { "poll", "irq", "dma" };
    size_t idx = 99U;

    CHECK(cli_parse_u32("42", 0U, 100U, &v) && v == 42U);
    CHECK(cli_parse_u32("0x1F", 0U, 100U, &v) && v == 31U);
    CHECK(cli_parse_u32("0XfF", 0U, 1000U, &v) && v == 255U);
    CHECK(cli_parse_u32("4294967295", 0U, UINT32_MAX, &v) && v == UINT32_MAX);
    CHECK(!cli_parse_u32("4294967296", 0U, UINT32_MAX, &v));   /* overflow */
    CHECK(!cli_parse_u32("", 0U, 100U, &v));
    CHECK(!cli_parse_u32("0x", 0U, 100U, &v));
    CHECK(!cli_parse_u32("12a", 0U, 100U, &v));
    CHECK(!cli_parse_u32("-5", 0U, 100U, &v));
    CHECK(!cli_parse_u32("101", 0U, 100U, &v));                /* range */
    CHECK(!cli_parse_u32("9", 10U, 100U, &v));

    CHECK(cli_parse_choice("IRQ", k_choices, 3U, &idx) && idx == 1U);
    CHECK(!cli_parse_choice("fast", k_choices, 3U, &idx));
    CHECK(!cli_parse_choice("dm", k_choices, 3U, &idx));       /* no prefixes */
}

/* Output sink so dispatcher tests don't print to the console. */
static char   s_cap[256];
static size_t s_cap_len;

static void capture(const char *s, size_t len)
{
    for (size_t i = 0; i < len && s_cap_len < sizeof s_cap - 1U; i++) {
        s_cap[s_cap_len++] = s[i];
    }
    s_cap[s_cap_len] = '\0';
}

static cli_status_t run_captured(const char *line)
{
    s_cap_len = 0U;
    s_cap[0] = '\0';
    return cli_execute(line);
}

static void test_dispatcher(void)
{
    cli_output_t prev = cli_set_output(capture);

    CHECK(run_captured("") == CLI_OK);
    CHECK(run_captured("nosuchcmd") == CLI_ERR_UNKNOWN);
    CHECK(strncmp(s_cap, "ERR 1: ", 7U) == 0);
    CHECK(run_captured("led") == CLI_ERR_UNKNOWN);             /* group only */
    CHECK(strstr(s_cap, "blink") != NULL);                     /* lists subcommands */
    CHECK(run_captured("led sparkle") == CLI_ERR_UNKNOWN);
    CHECK(run_captured("led blink 10") == CLI_ERR_ARG);        /* below 50 ms */
    CHECK(strncmp(s_cap, "ERR 3: ", 7U) == 0);
    CHECK(run_captured("led blink 100 200") == CLI_ERR_ARGC);
    CHECK(run_captured("serial mode") == CLI_ERR_ARGC);
    CHECK(run_captured("serial mode fast") == CLI_ERR_ARG);
    CHECK(run_captured("debug echo \"open") == CLI_ERR_PARSE);
    CHECK(run_captured("LED STATUS") == CLI_OK);               /* case-insensitive */
    CHECK(run_captured("debug echo \"a b\" c") == CLI_OK);
    CHECK(strstr(s_cap, "[a b] [c]") != NULL);
    CHECK(run_captured("help serial") == CLI_OK);
    CHECK(strstr(s_cap, "serial mode") != NULL && strstr(s_cap, "led") == NULL);

    (void)cli_set_output(prev);
}

/* Reference values from a bitwise CRC-32/MPEG-2 on the PC
   (poly 0x04C11DB7, init 0xFFFFFFFF, words MSB first, no final XOR). */
static void test_crc(void)
{
    static const uint32_t one[] = { 0x12345678UL };
    static const uint32_t two[] = { 0x12345678UL, 0xDEADBEEFUL };

    CHECK(crc32_words(one, 1U) == 0xDF8A8A2BUL);
    CHECK(crc32_words(two, 2U) == 0xD92B271BUL);
    CHECK(crc32_words(two, 0U) == 0xFFFFFFFFUL);        /* init value */
    crc32_begin();
    crc32_feed(&two[0], 1U);
    crc32_feed(&two[1], 1U);
    CHECK(crc32_result() == 0xD92B271BUL);              /* split == whole */
}

/* Argument checks of the Module 5 commands. Only commands that are
   rejected or read-only, so running the self-test changes nothing. */
/* On-chip ADC: values in the range a working board can produce. Reads
   the cached measurement, so it never touches the ADC itself (the sensor
   task owns it in the FreeRTOS build). */
static void test_adc_plausible(void)
{
    sim_values_t v;
    sim_get(&v);
    CHECK(v.vdda_mv >= 2700U && v.vdda_mv <= 3600U);     /* Nucleo LDO: 3.3 V */
    int32_t t = v.temp_injected ? v.temp_cc - 2000 : v.temp_cc;
    CHECK(t > 0 && t < 8500);                            /* 0..85 C die */
}

static void test_diag_commands(void)
{
    cli_output_t prev = cli_set_output(capture);

    CHECK(run_captured("gpio read PZ1") == CLI_ERR_ARG);
    CHECK(run_captured("gpio read PA16") == CLI_ERR_ARG);
    CHECK(run_captured("gpio read pc13") == CLI_OK);
    CHECK(strstr(s_cap, "PC13 = ") != NULL);
    CHECK(run_captured("gpio write PA2 1") == CLI_ERR_EXEC);   /* console pin */
    CHECK(strstr(s_cap, "reserved") != NULL);
    CHECK(run_captured("gpio write PA5 2") == CLI_ERR_ARG);
    CHECK(run_captured("gpio mode PA5 input") == CLI_ERR_EXEC); /* LED pin */
    CHECK(run_captured("gpio mode PA6 af") == CLI_ERR_ARG);
    CHECK(run_captured("gpio status J") == CLI_ERR_ARG);
    CHECK(run_captured("timer start 0") == CLI_ERR_ARG);
    CHECK(run_captured("timer start 10001") == CLI_ERR_ARG);
    CHECK(run_captured("log read 0") == CLI_ERR_ARG);
    CHECK(run_captured("log read 65") == CLI_ERR_ARG);
    CHECK(run_captured("fault test segv") == CLI_ERR_ARG);
    CHECK(run_captured("system uptime") == CLI_OK);
    CHECK(strstr(s_cap, "Uptime ") != NULL);
    CHECK(run_captured("memory status") == CLI_OK);         /* spec names */
    CHECK(strstr(s_cap, "Stack ") != NULL);
    CHECK(run_captured("system statistics") == CLI_OK);
    CHECK(strstr(s_cap, "CPU load") != NULL);
    CHECK(run_captured("task list now") == CLI_ERR_ARGC);
    CHECK(run_captured("system uptime") == CLI_OK);
    CHECK(strstr(s_cap, "Uptime ") != NULL);
    CHECK(run_captured("mem read 0x08000001") == CLI_ERR_ARG);      /* unaligned */
    CHECK(run_captured("mem read 0x40004400") == CLI_ERR_ARG);      /* peripheral */
    CHECK(run_captured("mem read 0x2001F000") == CLI_ERR_ARG);      /* stack guard */
    CHECK(run_captured("mem read 0x0807FFFC 2") == CLI_ERR_ARG);    /* runs off flash */
    CHECK(run_captured("mem read 0x08000000 65") == CLI_ERR_ARG);
    CHECK(run_captured("mem read 0x08000000 1") == CLI_OK);
    CHECK(strstr(s_cap, "08000000: 20020000") != NULL);             /* initial MSP */
    CHECK(run_captured("fault test stack now") == CLI_ERR_ARGC);
    CHECK(run_captured("telemetry start 50") == CLI_ERR_ARG);
    CHECK(run_captured("watchdog test nobody") == CLI_ERR_ARG);
    CHECK(run_captured("sim inject fire") == CLI_ERR_ARG);
    CHECK(run_captured("telemetry once") == CLI_OK);
    CHECK(strncmp(s_cap, "$TLM,1,", 7U) == 0);
    {
        /* Recompute the checksum the way the PC does. */
        const char *star = strchr(s_cap, '*');
        uint8_t cs = 0U;
        for (const char *p = s_cap + 1; star != NULL && p < star; p++) {
            cs ^= (uint8_t)*p;
        }
        char hex[5] = { '0', 'x', '?', '?', '\0' };
        uint32_t sent = 0U;
        if (star != NULL) {
            hex[2] = star[1];
            hex[3] = star[2];
        }
        CHECK(star != NULL && cli_parse_u32(hex, 0U, 255U, &sent) && sent == cs);
    }

    (void)cli_set_output(prev);
}

uint32_t selftest_run(void)
{
    s_checks = 0U;
    s_failures = 0U;

    test_init();
    test_fifo_order_and_full();
    test_index_wraparound();
    test_block_io_and_contig();
    test_high_water();
    test_tokenizer();
    test_parse_numbers();
    test_dispatcher();
    test_crc();
    test_adc_plausible();
    test_diag_commands();

    console_printf("selftest (ringbuf, cli, crc, diag): %lu checks, %lu failed -> %s\r\n",
                   (unsigned long)s_checks, (unsigned long)s_failures,
                   s_failures == 0U ? "PASS" : "FAIL");
    return s_failures;
}

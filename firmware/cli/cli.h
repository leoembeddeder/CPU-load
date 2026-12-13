#ifndef CLI_H
#define CLI_H

/*
 * Command-line interface engine.
 *
 *   line --> tokenizer --> dispatcher --> handler
 *            (argv[])      (table lookup,  (module code, gets only its
 *                           arg count       own arguments)
 *                           check)
 *
 * Commands are grouped by their first word ("serial status", "serial mode")
 * and live in tables owned by the modules that implement them. Each module
 * registers its table at start-up, so adding a command never touches the
 * engine.
 *
 * Every error is reported as one line:   ERR <code>: <message>
 * so a host program can detect failures without parsing free text.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CLI_MAX_ARGS     12U    /* tokens per line, including command words */
#define CLI_LINE_MAX     96U
#define CLI_MAX_TABLES   16U
#define CLI_ARGS_ANY     0xFFU

typedef enum {
    CLI_OK          = 0,
    CLI_ERR_UNKNOWN = 1,    /* no such command / subcommand */
    CLI_ERR_ARGC    = 2,    /* wrong number of arguments */
    CLI_ERR_ARG     = 3,    /* argument invalid or out of range */
    CLI_ERR_EXEC    = 4,    /* command understood but failed */
    CLI_ERR_PARSE   = 5,    /* line could not be tokenised */
} cli_status_t;

typedef cli_status_t (*cli_handler_t)(int argc, char *argv[]);

typedef struct {
    const char   *name;       /* one or more words, e.g. "serial mode" */
    const char   *usage;      /* argument synopsis, e.g. "<poll|irq|dma>" */
    const char   *help;       /* one-line description */
    uint8_t       min_args;   /* arguments after the command words */
    uint8_t       max_args;   /* or CLI_ARGS_ANY */
    cli_handler_t handler;    /* receives only the arguments */
} cli_cmd_t;

typedef void (*cli_output_t)(const char *s, size_t len);

void         cli_init(cli_output_t out);
cli_output_t cli_set_output(cli_output_t out);      /* returns the previous */
bool         cli_register(const cli_cmd_t *table, size_t count);

cli_status_t cli_execute(const char *line);

/* Output helpers for command handlers */
void         cli_puts(const char *s);
void         cli_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
cli_status_t cli_error(cli_status_t code, const char *fmt, ...)
                       __attribute__((format(printf, 2, 3)));

/* Split buf in place into argv. Returns argc (>= 0) or a negative value:
   CLI_TOK_ERR_QUOTE for an unterminated "...", CLI_TOK_ERR_TOO_MANY when
   there are more than max_args tokens. Supports "quoted strings" with
   \" and \\ escapes inside the quotes. */
#define CLI_TOK_ERR_QUOTE     (-1)
#define CLI_TOK_ERR_TOO_MANY  (-2)
int cli_tokenize(char *buf, char *argv[], int max_args);

#endif /* CLI_H */

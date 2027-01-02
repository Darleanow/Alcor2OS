/**
 * @file sdk/vega/vega.c
 * @brief Entry points of the library.
 */

#include <stdarg.h>
#include <stdio.h>
#include <vega/internal/exec.h>
#include <vega/internal/expand.h>
#include <vega/internal/host.h>
#include <vega/parse.h>
#include <vega/vega.h>

#define STATUS_SYNTAX_ERROR 2

const vega_host_ops_t *vega_host;

void                   vega_init(const vega_host_ops_t *ops)
{
  vega_host = ops;
}

void vega_error(const char *format, ...)
{
  va_list args;
  va_start(args, format);
  (void)fputs("vega: ", stderr);
  (void)vfprintf(stderr, format, args);
  (void)fputc('\n', stderr);
  va_end(args);
}

int vega_run(const char *script)
{
  parse_error_t error;
  ast_t        *root = vega_parse(script, &error);
  if(error.failed) {
    vega_error("%s", error.message);
    expand_set_status(STATUS_SYNTAX_ERROR);
    return STATUS_SYNTAX_ERROR;
  }
  exec_clear_interrupt();
  int status = vega_exec(root);
  ast_free(root);
  return status;
}

bool vega_is_complete(const char *script)
{
  parse_error_t error;
  ast_free(vega_parse(script, &error));
  return !error.incomplete;
}

/**
 * @file apps/vega/host.c
 * @brief The interpreter has no builtin: cd, pwd... are those of the shell.
 */

#include <stdbool.h>
#include <vega/host.h>

static bool cli_is_builtin(const char *name)
{
  (void)name;
  return false;
}

static int cli_run_builtin(int argc, char *const argv[])
{
  (void)argc;
  (void)argv;
  return -1;
}

const vega_host_ops_t vega_cli_host = {
    .is_builtin  = cli_is_builtin,
    .run_builtin = cli_run_builtin,
};

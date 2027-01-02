/**
 * @file vega/vega.h
 * @brief vega, the script language of Alcor2. See user/sdk/vega/README.md.
 */

#ifndef VEGA_H
#define VEGA_H

#include <stdbool.h>

#define VEGA_VERSION "0.1.0"

/**
 * @brief Run a script.
 *
 * @return Status of the last command, 0 without any, 2 after a syntax error.
 */
int vega_run(const char *script);

/** @brief Whether more lines would not change what a script is. False inside of
 * quotes, a block or a heredoc. */
bool vega_is_complete(const char *script);

/** @brief Set a variable, for the scripts that run next.
 * @return 0, or -1 without a name. */
int vega_setvar(const char *name, const char *value);

/** @brief Give the terminal @p fd to each command while it runs, so that Ctrl-C
 * ends the command and not the caller. */
void vega_own_terminal(int fd);

/** @brief Stop the script that runs, as soon as its current command ends. Can
 * be called from a signal handler. */
void vega_interrupt(void);

#endif /* VEGA_H */

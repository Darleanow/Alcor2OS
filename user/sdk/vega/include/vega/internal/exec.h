/**
 * @file vega/internal/exec.h
 * @brief Runs the syntax tree.
 */

#ifndef VEGA_EXEC_H
#define VEGA_EXEC_H

#include <vega/ast.h>

/** @return Status of the last command. */
int vega_exec(const ast_t *node);

/** @brief Forget a previous vega_interrupt(). */
void exec_clear_interrupt(void);

#endif /* VEGA_EXEC_H */

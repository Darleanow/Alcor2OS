/**
 * @file vega/host.h
 * @brief What a program that runs vega scripts provides.
 */

#ifndef VEGA_HOST_H
#define VEGA_HOST_H

#include <stdbool.h>

/** @brief Longest path of a program. */
#define MAX_PATH 256

typedef struct vega_host_ops
{
  bool (*is_builtin)(const char *name);

  /** argv[0] is the name, a NULL follows the last argument.
   * @return The status of the command. */
  int (*run_builtin)(int argc, char *const argv[]);
} vega_host_ops_t;

/** @brief To call first. @p ops is kept, not copied. */
void vega_init(const vega_host_ops_t *ops);

#endif /* VEGA_HOST_H */

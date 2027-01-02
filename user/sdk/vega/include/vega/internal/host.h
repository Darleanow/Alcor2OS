/**
 * @file vega/internal/host.h
 * @brief What the files of the runtime share.
 */

#ifndef VEGA_INTERNAL_HOST_H
#define VEGA_INTERNAL_HOST_H

#include <vega/host.h>

extern const vega_host_ops_t *vega_host;

/** @brief Print "vega: ", the message and a newline on the error output. */
__attribute__((format(printf, 1, 2))) void vega_error(const char *format, ...);

#endif /* VEGA_INTERNAL_HOST_H */

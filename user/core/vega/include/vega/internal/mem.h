/**
 * @file vega/internal/mem.h
 * @brief Allocations. Like in other shells, the program ends when there is no
 * memory: nothing has to check.
 */

#ifndef VEGA_MEM_H
#define VEGA_MEM_H

#include <stddef.h>

/** @brief Resize @p old, which can be NULL. */
void *mem_resize(void *old, size_t size);

/** @brief Allocate and fill with zeros. */
void *mem_new(size_t size);

/** @brief Copy the first @p len characters of @p text. */
char *mem_text(const char *text, size_t len);

#endif /* VEGA_MEM_H */

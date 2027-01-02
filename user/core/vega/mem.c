/**
 * @file core/vega/mem.c
 * @brief Allocations that do not fail.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vega/internal/mem.h>

void *mem_resize(void *old, size_t size)
{
  void *mem = realloc(old, size);
  if(!mem) {
    (void)fputs("vega: out of memory\n", stderr);
    exit(1);
  }
  return mem;
}

void *mem_new(size_t size)
{
  return memset(mem_resize(NULL, size), 0, size);
}

char *mem_text(const char *text, size_t len)
{
  char *copy = mem_resize(NULL, len + 1);
  memcpy(copy, text, len);
  copy[len] = '\0';
  return copy;
}

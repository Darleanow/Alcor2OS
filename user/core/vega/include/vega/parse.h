/**
 * @file vega/parse.h
 * @brief From the text of a script to its syntax tree.
 */

#ifndef VEGA_PARSE_H
#define VEGA_PARSE_H

#include <stdbool.h>
#include <vega/ast.h>

typedef struct
{
  bool failed;
  bool incomplete; /* the text ends too early: more of it could be right */
  char message[80];
} parse_error_t;

/** @return The tree to give to ast_free(), NULL if the script is empty or
 * wrong: see @p error. */
ast_t *vega_parse(const char *script, parse_error_t *error);

#endif /* VEGA_PARSE_H */

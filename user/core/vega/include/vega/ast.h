/**
 * @file vega/ast.h
 * @brief Syntax tree of a script.
 *
 * Words are kept as they are in the source, with their quotes: the runtime
 * expands them each time that it runs the node, and never changes the tree.
 */

#ifndef VEGA_AST_H
#define VEGA_AST_H

#include <stdbool.h>

typedef struct ast ast_t;

/** @brief Growing list of words, with a NULL after the last one. */
typedef struct
{
  char **items;
  int    count;
} words_t;

typedef enum
{
  REDIR_OUT,        /* >   file */
  REDIR_APPEND,     /* >>  file */
  REDIR_IN,         /* <   file */
  REDIR_HERESTRING, /* <<< text */
  REDIR_HEREDOC,    /* <<  END, lines, END */
  REDIR_HEREDOC_RAW /* <<  'END': the lines are not expanded */
} redir_kind_t;

/** @brief Redirections of a command, applied in the order of the source. */
typedef struct redir
{
  redir_kind_t  kind;
  char         *target; /* a file, or the text itself */
  struct redir *next;
} redir_t;

/** @brief A function. Shared by the tree that defines it, the table of the
 * functions and the calls in progress. */
typedef struct fn
{
  int        owners;
  char      *name;
  words_t    params;
  ast_t     *body;
  struct fn *next; /* in the table */
} fn_t;

typedef enum
{
  AST_CMD,
  AST_AND,   /* left && right */
  AST_OR,    /* left || right */
  AST_SEQ,   /* left ; right */
  AST_PIPE,  /* a | b | ... */
  AST_IF,    /* if cond { } else { } */
  AST_WHILE, /* while cond { } */
  AST_FOR,   /* for name in words { } */
  AST_FN,    /* fn name(params) { } */
  AST_LET    /* let name value */
} ast_kind_t;

/** @brief A node. The body of a block is NULL when it is empty. */
struct ast
{
  ast_kind_t kind;
  union
  {
    struct
    {
      words_t  argv;
      redir_t *redirs;
      bool     fail_fast; /* name! */
    } cmd;
    struct
    {
      ast_t *left, *right;
    } binop;
    struct
    {
      ast_t **stages;
      int     count;
    } pipe;
    struct
    {
      ast_t *cond, *then_body, *else_body;
    } if_;
    struct
    {
      ast_t *cond, *body;
    } while_;
    struct
    {
      char   *name;
      words_t words;
      ast_t  *body;
    } for_;
    struct
    {
      char *name, *value;
    } let;
    fn_t *fn;
  } u;
};

/** @brief Node with everything else at zero. */
ast_t *ast_new(ast_kind_t kind);

/** @brief Free a tree, which can be incomplete or NULL. */
void ast_free(ast_t *node);

/** @brief Add a word. The list owns it. */
void words_push(words_t *words, char *word);
void words_free(words_t *words);

/** @brief Drop one owner of a function, the last one frees it. */
void fn_release(fn_t *fn);

#endif /* VEGA_AST_H */

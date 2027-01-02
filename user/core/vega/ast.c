/**
 * @file core/vega/ast.c
 * @brief Life of the syntax tree.
 */

#include <stdlib.h>
#include <vega/ast.h>
#include <vega/internal/mem.h>

ast_t *ast_new(ast_kind_t kind)
{
  ast_t *node = mem_new(sizeof(*node));
  node->kind  = kind;
  return node;
}

void words_push(words_t *words, char *word)
{
  size_t slots = (size_t)words->count + 2; /* with the word and the NULL */
  words->items = mem_resize((void *)words->items, slots * sizeof(char *));
  words->items[words->count++] = word;
  words->items[words->count]   = NULL;
}

void words_free(words_t *words)
{
  for(int i = 0; i < words->count; i++)
    free(words->items[i]);
  free((void *)words->items);
}

void fn_release(fn_t *fn)
{
  if(!fn || --fn->owners > 0)
    return;
  free(fn->name);
  words_free(&fn->params);
  ast_free(fn->body);
  free(fn);
}

static void free_redirs(redir_t *redir)
{
  while(redir) {
    redir_t *next = redir->next;
    free(redir->target);
    free(redir);
    redir = next;
  }
}

void ast_free(ast_t *node)
{
  if(!node)
    return;
  switch(node->kind) {
  case AST_CMD:
    words_free(&node->u.cmd.argv);
    free_redirs(node->u.cmd.redirs);
    break;
  case AST_AND:
  case AST_OR:
  case AST_SEQ:
    ast_free(node->u.binop.left);
    ast_free(node->u.binop.right);
    break;
  case AST_PIPE:
    for(int i = 0; i < node->u.pipe.count; i++)
      ast_free(node->u.pipe.stages[i]);
    free((void *)node->u.pipe.stages);
    break;
  case AST_IF:
    ast_free(node->u.if_.cond);
    ast_free(node->u.if_.then_body);
    ast_free(node->u.if_.else_body);
    break;
  case AST_WHILE:
    ast_free(node->u.while_.cond);
    ast_free(node->u.while_.body);
    break;
  case AST_FOR:
    free(node->u.for_.name);
    words_free(&node->u.for_.words);
    ast_free(node->u.for_.body);
    break;
  case AST_FN:
    fn_release(node->u.fn);
    break;
  case AST_LET:
    free(node->u.let.name);
    free(node->u.let.value);
    break;
  }
  free(node);
}

/**
 * @file core/vega/parse.c
 * @brief Recursive descent parser.
 *
 *   list     := and_or? ((';' | newline) and_or?)*
 *   and_or   := pipeline (('&&' | '||') pipeline)*
 *   pipeline := unit ('|' unit)*
 *   unit     := if | while | for | fn | let | command
 *   if       := 'if' and_or block ('else' (if | block))?
 *   while    := 'while' and_or block
 *   for      := 'for' name 'in' word* block
 *   fn       := 'fn' name '(' name* ')' block
 *   let      := 'let' name word
 *   block    := '{' list '}'
 *   command  := (word | redirection)+
 *
 * The keywords are ordinary words anywhere else than at the start of a unit.
 *
 * After an error the functions return what they have: each node belongs to its
 * parent at once, and vega_parse() frees the whole tree.
 */

#include <stdlib.h>
#include <string.h>
#include <vega/internal/lexer.h>
#include <vega/internal/mem.h>
#include <vega/parse.h>

static ast_t *parse_list(lexer_t *lex);
static ast_t *parse_and_or(lexer_t *lex);

static void   fail_here(lexer_t *lex)
{
  if(lex->kind == TOK_EOF) {
    lex_fail(lex, true, "unexpected end of input");
    return;
  }
  const char *name = lex_token_name(lex->kind);
  if(lex->kind == TOK_WORD)
    name = lex->word;
  else if(lex->kind == TOK_SEMI && lex->cur[-1] == '\n')
    name = "newline";
  lex_fail(lex, false, "syntax error near '%s'", name);
}

static void expect(lexer_t *lex, tok_kind_t kind)
{
  if(lex->kind == kind)
    lex_next(lex);
  else
    fail_here(lex);
}

static bool accept_keyword(lexer_t *lex, const char *keyword)
{
  if(lex->kind != TOK_WORD || strcmp(lex->word, keyword) != 0)
    return false;
  lex_next(lex);
  return true;
}

static char *take_word(lexer_t *lex)
{
  if(lex->kind == TOK_WORD)
    return lex_take_word(lex);
  fail_here(lex);
  return NULL;
}

/* A name is used as it is written. */
static char *take_name(lexer_t *lex)
{
  if(lex->kind == TOK_WORD && strpbrk(lex->word, "'\"\\$"))
    lex_fail(lex, false, "bad name: %s", lex->word);
  return take_word(lex);
}

static ast_t *required(lexer_t *lex, ast_t *node)
{
  if(!node)
    fail_here(lex);
  return node;
}

static ast_t *parse_block(lexer_t *lex)
{
  expect(lex, TOK_LBRACE);
  ast_t *body = parse_list(lex);
  expect(lex, TOK_RBRACE);
  return body;
}

static ast_t *parse_if(lexer_t *lex)
{
  ast_t *node           = ast_new(AST_IF);
  node->u.if_.cond      = required(lex, parse_and_or(lex));
  node->u.if_.then_body = parse_block(lex);
  if(accept_keyword(lex, "else"))
    node->u.if_.else_body =
        accept_keyword(lex, "if") ? parse_if(lex) : parse_block(lex);
  return node;
}

static ast_t *parse_while(lexer_t *lex)
{
  ast_t *node         = ast_new(AST_WHILE);
  node->u.while_.cond = required(lex, parse_and_or(lex));
  node->u.while_.body = parse_block(lex);
  return node;
}

static ast_t *parse_for(lexer_t *lex)
{
  ast_t *node       = ast_new(AST_FOR);
  node->u.for_.name = take_name(lex);
  if(!accept_keyword(lex, "in"))
    fail_here(lex);
  while(lex->kind == TOK_WORD)
    words_push(&node->u.for_.words, lex_take_word(lex));
  node->u.for_.body = parse_block(lex);
  return node;
}

static ast_t *parse_fn(lexer_t *lex)
{
  fn_t *fn   = mem_new(sizeof(*fn));
  fn->owners = 1;
  fn->name   = take_name(lex);
  expect(lex, TOK_LPAREN);
  while(lex->kind == TOK_WORD)
    words_push(&fn->params, take_name(lex));
  expect(lex, TOK_RPAREN);
  fn->body = parse_block(lex);

  ast_t *node = ast_new(AST_FN);
  node->u.fn  = fn;
  return node;
}

static ast_t *parse_let(lexer_t *lex)
{
  ast_t *node       = ast_new(AST_LET);
  node->u.let.name  = take_name(lex);
  node->u.let.value = take_word(lex);
  return node;
}

/* The quotes around the end word are not in the line that ends the text. */
static void parse_heredoc(lexer_t *lex, redir_t *redir)
{
  redir->kind = REDIR_HEREDOC;
  if(lex->kind != TOK_WORD) {
    fail_here(lex);
    return;
  }
  char  *end = lex->word;
  size_t len = strlen(end);
  if(*end == '\'' || *end == '"') {
    redir->kind  = REDIR_HEREDOC_RAW;
    end[len - 1] = '\0';
    end++;
  }
  redir->target = lex_take_heredoc(lex, end);
  lex_next(lex);
}

static redir_t *parse_redir(lexer_t *lex)
{
  redir_t   *redir = mem_new(sizeof(*redir));
  tok_kind_t kind  = lex->kind;
  lex_next(lex);
  if(kind == TOK_HEREDOC) {
    parse_heredoc(lex, redir);
    return redir;
  }
  redir->kind   = kind == TOK_REDIR_OUT      ? REDIR_OUT
                  : kind == TOK_REDIR_APPEND ? REDIR_APPEND
                  : kind == TOK_REDIR_IN     ? REDIR_IN
                                             : REDIR_HERESTRING;
  redir->target = take_word(lex);
  return redir;
}

static bool at_redir(const lexer_t *lex)
{
  return lex->kind >= TOK_REDIR_OUT && lex->kind <= TOK_HERESTRING;
}

static ast_t *parse_command(lexer_t *lex)
{
  if(lex->kind != TOK_WORD && !at_redir(lex))
    return NULL;
  ast_t    *node = ast_new(AST_CMD);
  words_t  *argv = &node->u.cmd.argv;
  redir_t **last = &node->u.cmd.redirs;
  for(;;) {
    if(lex->kind == TOK_WORD) {
      words_push(argv, lex_take_word(lex));
    } else if(at_redir(lex)) {
      *last = parse_redir(lex);
      last  = &(*last)->next;
    } else {
      break;
    }
  }

  size_t len = argv->count > 0 ? strlen(argv->items[0]) : 0;
  if(len > 1 && argv->items[0][len - 1] == '!') {
    argv->items[0][len - 1] = '\0';
    node->u.cmd.fail_fast   = true;
  }
  return node;
}

static ast_t *parse_unit(lexer_t *lex)
{
  if(accept_keyword(lex, "if"))
    return parse_if(lex);
  if(accept_keyword(lex, "while"))
    return parse_while(lex);
  if(accept_keyword(lex, "for"))
    return parse_for(lex);
  if(accept_keyword(lex, "fn"))
    return parse_fn(lex);
  if(accept_keyword(lex, "let"))
    return parse_let(lex);
  return parse_command(lex);
}

static void add_stage(ast_t *pipe, ast_t *stage)
{
  size_t size         = ((size_t)pipe->u.pipe.count + 1) * sizeof(ast_t *);
  pipe->u.pipe.stages = mem_resize((void *)pipe->u.pipe.stages, size);
  pipe->u.pipe.stages[pipe->u.pipe.count++] = stage;
}

static ast_t *parse_pipeline(lexer_t *lex)
{
  ast_t *first = parse_unit(lex);
  if(!first || lex->kind != TOK_PIPE)
    return first;
  ast_t *pipe = ast_new(AST_PIPE);
  add_stage(pipe, first);
  while(lex->kind == TOK_PIPE) {
    lex_next(lex);
    add_stage(pipe, required(lex, parse_unit(lex)));
  }
  return pipe;
}

static ast_t *join(ast_kind_t kind, ast_t *left, ast_t *right)
{
  ast_t *node         = ast_new(kind);
  node->u.binop.left  = left;
  node->u.binop.right = right;
  return node;
}

static ast_t *parse_and_or(lexer_t *lex)
{
  ast_t *left = parse_pipeline(lex);
  while(left && (lex->kind == TOK_AND || lex->kind == TOK_OR)) {
    ast_kind_t kind = lex->kind == TOK_AND ? AST_AND : AST_OR;
    lex_next(lex);
    left = join(kind, left, required(lex, parse_pipeline(lex)));
  }
  return left;
}

static ast_t *parse_list(lexer_t *lex)
{
  ast_t *left = parse_and_or(lex);
  while(lex->kind == TOK_SEMI) {
    lex_next(lex);
    ast_t *right = parse_and_or(lex);
    if(left && right)
      left = join(AST_SEQ, left, right);
    else if(right)
      left = right;
  }
  return left;
}

ast_t *vega_parse(const char *script, parse_error_t *error)
{
  lexer_t lex;
  lex_init(&lex, script);
  ast_t *root = parse_list(&lex);
  if(lex.kind != TOK_EOF)
    fail_here(&lex);

  free(lex.word);
  *error = lex.error;
  if(!error->failed)
    return root;
  ast_free(root);
  return NULL;
}

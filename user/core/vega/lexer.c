/**
 * @file core/vega/lexer.c
 * @brief Splits a script into tokens.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vega/internal/lexer.h>
#include <vega/internal/mem.h>

/* An operator comes before the ones that it starts with. */
static const struct
{
  const char *text;
  tok_kind_t  kind;
} operators[] = {
    {"&&",  TOK_AND         },
    {"||",  TOK_OR          },
    {"|",   TOK_PIPE        },
    {";",   TOK_SEMI        },
    {"\n",  TOK_SEMI        },
    {">>",  TOK_REDIR_APPEND},
    {">",   TOK_REDIR_OUT   },
    {"<<<", TOK_HERESTRING  },
    {"<<",  TOK_HEREDOC     },
    {"<",   TOK_REDIR_IN    },
    {"{",   TOK_LBRACE      },
    {"}",   TOK_RBRACE      },
    {"(",   TOK_LPAREN      },
    {")",   TOK_RPAREN      },
};

#define OPERATOR_COUNT (sizeof(operators) / sizeof(operators[0]))

const char *lex_token_name(tok_kind_t kind)
{
  for(size_t i = 0; i < OPERATOR_COUNT; i++)
    if(operators[i].kind == kind)
      return operators[i].text;
  return "";
}

void lex_fail(lexer_t *lex, bool incomplete, const char *format, ...)
{
  if(lex->error.failed)
    return;
  lex->error.failed     = true;
  lex->error.incomplete = incomplete;
  va_list args;
  va_start(args, format);
  (void)vsnprintf(lex->error.message, sizeof(lex->error.message), format, args);
  va_end(args);
}

static const char *after(const char *p, char end)
{
  const char *found = strchr(p, end);
  return found ? found + 1 : NULL;
}

static const char *skip_parentheses(const char *p)
{
  p++;
  while(p && *p != ')') {
    if(*p == '\0')
      return NULL;
    p = *p == '(' ? skip_parentheses(p) : lex_skip(p);
  }
  return p ? p + 1 : NULL;
}

static const char *skip_double_quotes(const char *p)
{
  p++;
  while(p && *p != '"') {
    if(*p == '\0')
      return NULL;
    p = *p == '\'' ? p + 1 : lex_skip(p);
  }
  return p ? p + 1 : NULL;
}

const char *lex_skip(const char *p)
{
  if(*p == '\\' && p[1])
    return p + 2;
  if(*p == '\'')
    return after(p + 1, '\'');
  if(*p == '"')
    return skip_double_quotes(p);
  if(*p == '$' && p[1] == '(')
    return skip_parentheses(p + 1);
  if(*p == '$' && p[1] == '{') {
    size_t len = strcspn(p, "}\"'\n");
    return p[len] == '}' ? p + len + 1 : p + 2; /* else it is only text */
  }
  return p + 1;
}

static void read_word(lexer_t *lex)
{
  const char *start = lex->cur;
  const char *p     = start;
  while(p && *p && !strchr(" \t\n|&;<>(){}", *p))
    p = lex_skip(p);
  if(!p) {
    lex_fail(lex, true, "unterminated quote or $(");
    return;
  }
  lex->kind = TOK_WORD;
  lex->word = mem_text(start, (size_t)(p - start));
  lex->cur  = p;
}

void lex_next(lexer_t *lex)
{
  free(lex->word);
  lex->word = NULL;
  lex->kind = TOK_EOF;
  if(lex->error.failed)
    return;

  lex->cur += strspn(lex->cur, " \t");
  if(*lex->cur == '#')
    lex->cur += strcspn(lex->cur, "\n");
  if(*lex->cur == '\0')
    return;

  if(*lex->cur == '\n' && lex->after_heredoc) {
    lex->cur           = lex->after_heredoc;
    lex->after_heredoc = NULL;
    lex->kind          = TOK_SEMI;
    return;
  }
  for(size_t i = 0; i < OPERATOR_COUNT; i++) {
    size_t len = strlen(operators[i].text);
    if(strncmp(lex->cur, operators[i].text, len) == 0) {
      lex->cur += len;
      lex->kind = operators[i].kind;
      return;
    }
  }
  if(*lex->cur == '&')
    lex_fail(lex, false, "'&' (background) is not supported");
  else
    read_word(lex);
}

void lex_init(lexer_t *lex, const char *script)
{
  *lex = (lexer_t) {.cur = script};
  lex_next(lex);
}

char *lex_take_word(lexer_t *lex)
{
  char *word = lex->word;
  lex->word  = NULL;
  lex_next(lex);
  return word;
}

char *lex_take_heredoc(lexer_t *lex, const char *end)
{
  /* With two of them on a line, the second is below the first. */
  const char *body = lex->after_heredoc;
  if(!body)
    body = after(lex->cur, '\n');

  size_t end_len = strlen(end);
  for(const char *line = body; line && *line; line = after(line, '\n')) {
    size_t len = strcspn(line, "\n");
    if(len == end_len && strncmp(line, end, len) == 0) {
      lex->after_heredoc = line + len + (line[len] == '\n');
      return mem_text(body, (size_t)(line - body));
    }
  }
  lex_fail(lex, true, "unterminated heredoc, '%s' is missing", end);
  return NULL;
}

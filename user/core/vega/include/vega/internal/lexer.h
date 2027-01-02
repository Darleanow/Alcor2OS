/**
 * @file vega/internal/lexer.h
 * @brief Splits a script into tokens.
 */

#ifndef VEGA_LEXER_H
#define VEGA_LEXER_H

#include <vega/parse.h>

typedef enum
{
  TOK_EOF,
  TOK_WORD,
  TOK_PIPE,
  TOK_AND,
  TOK_OR,
  TOK_SEMI, /* or a newline */
  TOK_REDIR_OUT,
  TOK_REDIR_APPEND,
  TOK_REDIR_IN,
  TOK_HEREDOC,
  TOK_HERESTRING,
  TOK_LBRACE,
  TOK_RBRACE,
  TOK_LPAREN,
  TOK_RPAREN
} tok_kind_t;

typedef struct
{
  tok_kind_t    kind;          /* current token */
  char         *word;          /* its text for a TOK_WORD, with the quotes */
  const char   *cur;           /* what follows it */
  const char   *after_heredoc; /* where the next line is, if not just below */
  parse_error_t error;
} lexer_t;

/** @brief Start with the first token. */
void lex_init(lexer_t *lex, const char *script);

/** @brief Go to the next token. After an error there are only TOK_EOF. */
void lex_next(lexer_t *lex);

/** @brief Take the text of the current word, and go to the next token. */
char *lex_take_word(lexer_t *lex);

/** @brief Take the lines below the current one, up to @p end.
 * @return NULL if the script ends before. */
char *lex_take_heredoc(lexer_t *lex, const char *end);

/** @brief Keep the first error. */
__attribute__((format(printf, 3, 4))) void
    lex_fail(lexer_t *lex, bool incomplete, const char *format, ...);

/** @brief Text of an operator. */
const char *lex_token_name(tok_kind_t kind);

/**
 * @brief Skip a character of a word, or what goes together: an escape, quotes,
 * ${...}, $(...).
 *
 * @return NULL if the end is missing.
 */
const char *lex_skip(const char *p);

#endif /* VEGA_LEXER_H */

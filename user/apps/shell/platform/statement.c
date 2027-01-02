/**
 * @file platform/statement.c
 * @brief Reads lines until they are a complete vega statement.
 */

#include <boxdraw.h>
#include <shell/shell.h>
#include <stdio.h>
#include <theme.h>
#include <vega/vega.h>

int sh_read_complete_statement(char *buf, size_t size)
{
  size_t pos = 0;
  buf[0]     = '\0';

  /* Static bottom-line prompt - same every time: ╰─ $  */
  char prompt[128];
  sh_format_prompt(prompt, sizeof prompt);

  /* Continuation prompt for multi-line input: │ »  (indented) */
  char cont_prompt[64];
  (void)snprintf(
      cont_prompt, sizeof cont_prompt,
      THEME_ANSI_DIM BD_V " " THEME_ANSI_RESET /* │ space */
      THEME_ANSI_SUCCESS_B "\xc2\xbb" THEME_ANSI_RESET " "
  ); /* »  (U+00BB Latin-1) */

  const char *cur_prompt = prompt;

  while(1) {
    /* Top decorative line only for primary prompt, not continuation. */
    if(cur_prompt == prompt)
      sh_write_prompt_header();

    int len = sh_read_line(buf + pos, size - pos, cur_prompt);
    if(len == RL_EOF)
      return RL_EOF;
    if(len == RL_INTERRUPT)
      return 0;
    if(len == RL_CLEAR) {
      sh_clear();
      cur_prompt = prompt; /* reset to primary so header is shown */
      continue;
    }

    pos += (size_t)len;
    if(pos >= size - 2) {
      sh_puts("vega: statement too long\n");
      return 0;
    }

    buf[pos++] = '\n';
    buf[pos]   = '\0';

    if(vega_is_complete(buf))
      return (int)pos;

    cur_prompt = cont_prompt;
  }
}

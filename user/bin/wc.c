/**
 * @file user/bin/wc.c
 * @brief Count lines, words and bytes.
 */

#include <ctype.h>
#include <fcntl.h>
#include <grendizer.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef struct
{
  unsigned long long lines;
  unsigned long long words;
  unsigned long long bytes;
  unsigned long long chars; /* the same as bytes: no UTF-8 */
  unsigned long long longest_line;
} counts_t;

/* What the options ask for. */
static int  show_lines, show_words, show_bytes, show_chars, show_longest;

static void print_counts(counts_t c, const char *name)
{
  if(show_lines)
    printf("%llu ", c.lines);
  if(show_words)
    printf("%llu ", c.words);
  if(show_bytes)
    printf("%llu ", c.bytes);
  if(show_chars)
    printf("%llu ", c.chars);
  if(show_longest)
    printf("%llu ", c.longest_line);
  printf("%s\n", name);
}

static int count_fd(int fd, counts_t *out)
{
  unsigned char      buf[64 * 1024];
  ssize_t            n;
  int                in_word = 0;
  unsigned long long line    = 0;

  *out = (counts_t) {0};
  while((n = read(fd, buf, sizeof(buf))) > 0) {
    out->bytes += (unsigned long long)n;
    for(ssize_t i = 0; i < n; i++) {
      if(buf[i] == '\n') {
        out->lines++;
        line = 0;
      } else if(++line > out->longest_line) {
        out->longest_line = line;
      }
      int space = isspace(buf[i]);
      if(!space && !in_word)
        out->words++;
      in_word = !space;
    }
  }
  out->chars = out->bytes;
  return n < 0 ? -1 : 0;
}

static int count_file(const char *path, counts_t *out)
{
  int is_stdin = strcmp(path, "-") == 0;
  int fd       = is_stdin ? STDIN_FILENO : open(path, O_RDONLY);
  if(fd < 0) {
    (void)fprintf(stderr, "wc: cannot open '%s'\n", path);
    return -1;
  }
  int result = count_fd(fd, out);
  if(result < 0)
    (void)fprintf(stderr, "wc: read error on '%s'\n", path);
  if(!is_stdin)
    close(fd);
  return result;
}

int main(int argc, char *argv[])
{
  gr_opt opts[] = {
      GR_FLAG('c', "bytes", &show_bytes, "print the byte counts"),
      GR_FLAG('m', "chars", &show_chars, "print the character counts"),
      GR_FLAG('l', "lines", &show_lines, "print the newline counts"),
      GR_FLAG('w', "words", &show_words, "print the word counts"),
      GR_FLAG('L', "max-line-length", &show_longest, "print the longest line"),
      GR_END
  };
  gr_spec spec =
      {.program = "wc", .usage = "[options] [file...]", .options = opts};
  gr_rest rest;
  int     rc = gr_parse(&spec, argc, argv, &rest, NULL, 0);
  if(rc != GR_OK)
    return (rc == GR_HELP) ? 0 : 1;
  if(!show_lines && !show_words && !show_bytes && !show_chars && !show_longest)
    show_lines = show_words = show_bytes = 1;

  counts_t c;
  if(rest.argc == 0) {
    if(count_file("-", &c) < 0)
      return 1;
    print_counts(c, "");
    return 0;
  }

  counts_t total   = {0};
  int      counted = 0;
  for(int i = 0; i < rest.argc; i++) {
    if(count_file(rest.argv[i], &c) < 0)
      continue;
    print_counts(c, rest.argv[i]);
    total.lines += c.lines;
    total.words += c.words;
    total.bytes += c.bytes;
    total.chars += c.chars;
    if(c.longest_line > total.longest_line)
      total.longest_line = c.longest_line;
    counted++;
  }
  if(counted > 1)
    print_counts(total, "total");
  return counted < rest.argc;
}

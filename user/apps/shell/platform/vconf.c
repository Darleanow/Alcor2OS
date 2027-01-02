/**
 * @file platform/vconf.c
 * @brief Runs the configuration script, without showing what it prints.
 */

#include <fcntl.h>
#include <shell/shell.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vega/vega.h>

static char *read_file(const char *path)
{
  int fd = open(path, O_RDONLY);
  if(fd < 0)
    return NULL;
  struct stat st;
  char       *text = NULL;
  if(fstat(fd, &st) == 0)
    text = malloc((size_t)st.st_size + 1);
  if(text) {
    ssize_t len             = read(fd, text, (size_t)st.st_size);
    text[len > 0 ? len : 0] = '\0';
  }
  close(fd);
  return text;
}

void sh_source_vconf(const char *path)
{
  char *script = read_file(path);
  if(!script)
    return;
  int screen = dup(STDOUT_FILENO);
  int null   = open("/dev/null", O_WRONLY);
  if(screen >= 0 && null >= 0)
    dup2(null, STDOUT_FILENO);
  (void)vega_run(script);
  if(screen >= 0)
    dup2(screen, STDOUT_FILENO);
  close(null);
  close(screen);
  free(script);
}

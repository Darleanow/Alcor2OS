/**
 * @file cp.c
 * @brief Copy one or more source files to a destination file or directory.
 *
 * Usage: cp <source> [source ...] <dest>
 *
 * When the destination is an existing directory each source is copied into it
 * preserving the source basename.  When a single source is given and the
 * destination is not a directory the source is copied directly to that path.
 * Copying multiple sources to a non-directory destination is an error.
 */

#include <grendizer.h>

#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static int copy_data(int src, int dst)
{
  char    buf[64 * 1024];
  ssize_t n;
  while((n = read(src, buf, sizeof buf)) > 0) {
    ssize_t done = 0;
    while(done < n) {
      ssize_t written = write(dst, buf + done, (size_t)(n - done));
      if(written <= 0)
        return 1;
      done += written;
    }
  }
  return n < 0;
}

static int copy_file(const char *src, const char *dst)
{
  int in = open(src, O_RDONLY);
  if(in < 0) {
    perror(src);
    return 1;
  }

  struct stat from, to;
  if(fstat(in, &from) < 0 || !S_ISREG(from.st_mode)) {
    (void)fprintf(stderr, "cp: cannot copy '%s' as a regular file\n", src);
    close(in);
    return 1;
  }

  int out = open(dst, O_WRONLY | O_CREAT, 0644);
  if(out < 0) {
    perror(dst);
    close(in);
    return 1;
  }

  int rc = 1;
  if(fstat(out, &to) < 0) {
    perror(dst);
  } else if(from.st_dev == to.st_dev && from.st_ino == to.st_ino) {
    (void)fprintf(stderr, "cp: '%s' and '%s' are the same file\n", src, dst);
  } else if(S_ISREG(to.st_mode) && ftruncate(out, 0) < 0) {
    perror(dst);
  } else {
    rc = copy_data(in, out);
    if(rc)
      (void)fprintf(stderr, "cp: error copying '%s' to '%s'\n", src, dst);
  }
  close(in);
  if(close(out) < 0) {
    perror(dst);
    return 1;
  }
  return rc;
}

int main(int argc, char *argv[])
{
  gr_opt  opts[] = {GR_END};
  gr_spec spec   = {
        .program = "cp",
        .usage   = "<source> [source ...] <dest>",
        .options = opts,
        .epilog  = "When <dest> is a directory, each source is copied into it.\n"
                   "When a single source is given, <dest> may be a new file path."
  };
  gr_rest rest;
  int     rc = gr_parse(&spec, argc, argv, &rest, NULL, 0);
  if(rc != GR_OK)
    return (rc == GR_HELP) ? 0 : 1;

  if(rest.argc < 2) {
    (void)fprintf(stderr, "cp: missing operand\n");
    return 1;
  }

  const char *dst  = rest.argv[rest.argc - 1];
  int         nsrc = rest.argc - 1;

  struct stat st;
  int         dst_is_dir = (stat(dst, &st) == 0 && S_ISDIR(st.st_mode));

  if(!dst_is_dir && nsrc > 1) {
    (void)fprintf(stderr, "cp: target '%s' is not a directory\n", dst);
    return 1;
  }

  if(!dst_is_dir)
    return copy_file(rest.argv[0], dst);

  int exit_code = 0;
  for(int i = 0; i < nsrc; i++) {
    const char *src = rest.argv[i];
    char        path[4096];
    int         n = snprintf(path, sizeof path, "%s/%s", dst, gr_basename(src));
    if(n < 0 || (size_t)n >= sizeof path) {
      (void)fprintf(stderr, "cp: path too long for '%s'\n", src);
      exit_code = 1;
      continue;
    }
    if(copy_file(src, path))
      exit_code = 1;
  }
  return exit_code;
}

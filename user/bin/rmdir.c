/**
 * @file user/bin/rmdir.c
 * @brief Remove empty directories.
 */

#include <dirent.h>
#include <errno.h>
#include <grendizer.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int verbose;
static int dry_run;

/* Remove a file or an empty directory. */
static int remove_one(const char *path, int is_dir)
{
  if(verbose || dry_run)
    printf(
        "rmdir: %sremoving %s'%s'\n", dry_run ? "[dry-run] " : "",
        is_dir ? "directory " : "", path
    );
  if(dry_run || (is_dir ? rmdir(path) : unlink(path)) == 0)
    return 0;
  return -errno;
}

static int fail(const char *path, int error)
{
  (void)fprintf(
      stderr, "rmdir: failed to remove '%s': %s\n", path, strerror(error)
  );
  return -1;
}

static int remove_tree(const char *path)
{
  DIR *dir = opendir(path);
  if(!dir)
    return fail(path, errno);

  const struct dirent *entry;
  int                  result = 0;
  while((entry = readdir(dir)) != NULL) {
    if(strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
      continue;
    char child[PATH_MAX];
    int  len = snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
    if(len < 0 || len >= (int)sizeof(child)) {
      result = fail(path, ENAMETOOLONG);
    } else if(entry->d_type == DT_DIR) {
      if(remove_tree(child) < 0)
        result = -1;
    } else {
      int error = remove_one(child, 0);
      if(error)
        result = fail(child, -error);
    }
  }
  closedir(dir);
  if(result < 0)
    return -1;
  int error = remove_one(path, 1);
  return error ? fail(path, -error) : 0;
}

/* a/b/c, then a/b, then a. It is fine if one of them still has files. */
static int remove_parents(char *path)
{
  for(;;) {
    const char *slash = strrchr(path, '/');
    if(!slash || slash == path)
      return 0;
    path[slash - path] = '\0';
    int error          = remove_one(path, 1);
    if(error == -ENOTEMPTY || error == -EEXIST)
      return 0;
    if(error)
      return fail(path, -error);
  }
}

static int remove_argument(const char *argument, int parents, int content)
{
  char path[PATH_MAX];
  int  len = snprintf(path, sizeof(path), "%s", argument);
  if(len <= 0 || len >= (int)sizeof(path))
    return fail(argument, len == 0 ? ENOENT : ENAMETOOLONG);
  while(len > 1 && path[len - 1] == '/')
    path[--len] = '\0';

  int error = 0;
  if(content) {
    if(remove_tree(path) < 0)
      return -1;
  } else {
    error = remove_one(path, 1);
  }
  if(error)
    return fail(path, -error);
  return parents ? remove_parents(path) : 0;
}

int main(int argc, char *argv[])
{
  int    parents = 0;
  int    content = 0;

  gr_opt opts[] = {
      GR_FLAG(
          'p', "parents", &parents,
          "remove directory and its ancestors (e.g. rmdir -p a/b/c removes "
          "a/b/c, a/b, then a)"
      ),
      GR_FLAG(
          'v', "verbose", &verbose,
          "print a diagnostic for each directory processed"
      ),
      GR_FLAG(
          'n', "dry-run", &dry_run,
          "show what would be removed and ask for confirmation before acting"
      ),
      GR_FLAG(
          'c', "content", &content,
          "recursively remove directory content before removing the directory "
          "itself"
      ),
      GR_END
  };

  gr_spec spec =
      {.program = "rmdir", .usage = "[options] <dir> [...]", .options = opts};

  gr_rest rest;

  int     rc = gr_parse(&spec, argc, argv, &rest, NULL, 0);
  if(rc != GR_OK)
    return (rc == GR_HELP) ? 0 : 1;

  if(rest.argc == 0) {
    (void)fprintf(
        stderr, "rmdir: missing operand\n"
                "Try 'rmdir --help' for more information.\n"
    );
    return 1;
  }

  if(dry_run) {
    for(int i = 0; i < rest.argc; i++)
      (void)remove_argument(rest.argv[i], parents, content);
    dry_run = 0;

    printf("Proceed? [y/N] ");
    (void)fflush(stdout);
    int ch = getchar();
    if(ch != 'y' && ch != 'Y')
      return 0;
  }

  int exit_code = 0;
  for(int i = 0; i < rest.argc; i++) {
    if(remove_argument(rest.argv[i], parents, content) < 0)
      exit_code = 1;
  }
  return exit_code;
}

/**
 * @file platform/complete.c
 * @brief Finds the commands and the files that start with some text.
 */

#include <dirent.h>
#include <shell/shell.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* A name that is too long is ignored: completing a part of it is wrong. */
static void add(comp_result_t *out, const char *name)
{
  if(out->count >= COMP_MAX || strlen(name) >= COMP_NAME_MAX)
    return;
  for(int i = 0; i < out->count; i++)
    if(strcmp(out->entries[i], name) == 0)
      return;
  memcpy(out->entries[out->count++], name, strlen(name) + 1);
}

/* Add the files of @p dir that start with @p prefix, after @p shown. */
static void add_files(
    comp_result_t *out, const char *dir, const char *shown, const char *prefix
)
{
  DIR *d = opendir(dir);
  if(!d)
    return;
  const struct dirent *entry;
  while((entry = readdir(d)) != NULL) {
    const char *name = entry->d_name;
    if(strncmp(name, prefix, strlen(prefix)) != 0 ||
       (name[0] == '.' && prefix[0] != '.'))
      continue;
    char candidate[MAX_PATH];
    (void)snprintf(
        candidate, sizeof(candidate), "%s%s%s", shown, name,
        entry->d_type == DT_DIR ? "/" : ""
    );
    add(out, candidate);
  }
  closedir(d);
}

static void add_commands(comp_result_t *out, const char *prefix)
{
  const char *const *builtins = sh_builtin_list();
  for(int i = 0; builtins[i]; i++)
    if(strncmp(builtins[i], prefix, strlen(prefix)) == 0)
      add(out, builtins[i]);
  add_files(out, "/init", "", prefix);
  add_files(out, "/bin", "", prefix);
  add_files(out, "/usr/bin", "", prefix);
}

static void add_paths(comp_result_t *out, const char *prefix)
{
  const char *slash = strrchr(prefix, '/');
  if(!slash) {
    add_files(out, ".", "", prefix);
    return;
  }
  char dir[MAX_PATH]; /* with the '/' */
  int  len = (int)(slash - prefix) + 1;
  if(len >= (int)sizeof(dir))
    return;
  (void)snprintf(dir, sizeof(dir), "%.*s", len, prefix);
  add_files(out, dir, dir, slash + 1);
}

void sh_complete(const char *prefix, bool is_command, comp_result_t *out)
{
  memset(out, 0, sizeof(*out));
  if(is_command && !strchr(prefix, '/'))
    add_commands(out, prefix);
  else
    add_paths(out, prefix);
  if(out->count == 0)
    return;

  memcpy(out->common, out->entries[0], COMP_NAME_MAX);
  for(int i = 1; i < out->count; i++) {
    size_t same = 0;
    while(out->common[same] && out->common[same] == out->entries[i][same])
      same++;
    out->common[same] = '\0';
  }
}

/* Runs ls on a real directory. */

#include "test_common.h"
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../user/lib/grendizer.c"

#define main ls_main
#include "../../user/bin/ls.c"
#undef main

#define DIR_COLOR  THEME_ANSI_PRIMARY_B
#define FILE_COLOR THEME_ANSI_TEXT
#define END        THEME_ANSI_RESET

static char tmp[] = "/tmp/test_ls_XXXXXX";
static char output[100000];

static int ls(const char *option, const char *path)
{
  char *argv[] = {"ls", (char *)option, (char *)path, NULL};
  FILE *file   = tmpfile();
  list.count   = 0;
  fflush(stdout);
  int out = dup(STDOUT_FILENO), err = dup(STDERR_FILENO);
  dup2(fileno(file), STDOUT_FILENO);
  dup2(fileno(file), STDERR_FILENO);
  int status = ls_main(3, argv);
  fflush(stdout);
  dup2(out, STDOUT_FILENO);
  dup2(err, STDERR_FILENO);
  close(out);
  close(err);
  rewind(file);
  output[fread(output, 1, sizeof(output) - 1, file)] = '\0';
  fclose(file);
  return status;
}

static void create(const char *name)
{
  char path[300];
  snprintf(path, sizeof(path), "%s/%s", tmp, name);
  close(open(path, O_CREAT | O_WRONLY, 0644));
}

static int setup(void **state)
{
  (void)state;
  char path[300];
  assert_non_null(mkdtemp(tmp));
  snprintf(path, sizeof(path), "%s/empty", tmp);
  mkdir(path, 0755);
  create("b");
  create("aaa");
  create(".hidden");
  return 0;
}

static int teardown(void **state)
{
  (void)state;
  char command[300];
  snprintf(command, sizeof(command), "rm -r %s", tmp);
  return system(command);
}

static void columns(void **state)
{
  (void)state;
  assert_int_equal(ls("--", tmp), 0);
  assert_string_equal(
      output, DIR_COLOR "empty/  " END FILE_COLOR "aaa     " END FILE_COLOR
                        "b" END "\n"
  );
}

static void one_per_line(void **state)
{
  (void)state;
  assert_int_equal(ls("-1", tmp), 0);
  assert_string_equal(
      output, DIR_COLOR "empty/" END "\n" FILE_COLOR "aaa" END "\n" FILE_COLOR
                        "b" END "\n"
  );
}

static void hidden_files(void **state)
{
  (void)state;
  assert_int_equal(ls("-a", tmp), 0);
  assert_non_null(strstr(output, "./"));
  assert_non_null(strstr(output, "../"));
  assert_non_null(strstr(output, ".hidden"));
}

static void nothing_to_list(void **state)
{
  (void)state;
  char path[300];
  snprintf(path, sizeof(path), "%s/empty", tmp);
  assert_int_equal(ls("--", path), 0);
  assert_string_equal(output, "");
  assert_int_equal(ls("--", "/no/such/dir"), 1);
  assert_string_equal(output, "ls: /no/such/dir: No such file or directory\n");
}

/* More than the 1024 entries of the first version */
static void many_files(void **state)
{
  (void)state;
  for(int i = 0; i < 1500; i++) {
    char name[20];
    snprintf(name, sizeof(name), "f%04d", i);
    create(name);
  }
  assert_int_equal(ls("-1", tmp), 0);
  int lines = 0;
  for(const char *p = output; *p; p++)
    lines += *p == '\n';
  assert_int_equal(lines, 1503);
  assert_non_null(strstr(output, "f1499"));
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test(columns),         cmocka_unit_test(one_per_line),
      cmocka_unit_test(hidden_files),    cmocka_unit_test(nothing_to_list),
      cmocka_unit_test(many_files),
  };
  return cmocka_run_group_tests(tests, setup, teardown);
}

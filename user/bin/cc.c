/**
 * @file cc.c
 * @brief Compiler driver installed as /bin/cc, /bin/clang, /bin/c++ and
 * /usr/bin/cxx.
 *
 * Thin wrapper around /bin/clang.real. Derives C/C++ mode from argv[0] and
 * input file extensions; injects all include and link search paths explicitly
 * so Clang needs no auto-detection. argv[0] forwarded to clang.real must be
 * an absolute path - LLVM's getMainExecutable() has no procfs fallback.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define REAL_CLANG "/bin/clang.real"

/* Canonical paths on the Alcor2 guest disk. Kept in one place so the wrapper
 * and scripts/disk.sh agree on the layout. */
#define SYS_LIB       "/usr/lib"
#define SYS_INC       "/usr/include"
#define CLANG_RES     "/usr/lib/clang/18"
#define CLANG_RES_INC CLANG_RES "/include"
#define CXX_INC       "/usr/include/c++/v1"

static int wants_cxx(int argc, char *argv[])
{
  const char *prog = argv[0] ? argv[0] : "";
  const char *base = strrchr(prog, '/');
  base             = base ? base + 1 : prog;

  if(strstr(base, "++") || !strcmp(base, "cxx"))
    return 1;

  for(int i = 1; i < argc; i++) {
    const char *a = argv[i];
    if(!a || a[0] == '-')
      continue;
    const char *dot = strrchr(a, '.');
    if(!dot)
      continue;
    if(!strcmp(dot, ".cpp") || !strcmp(dot, ".cc") || !strcmp(dot, ".cxx") ||
       !strcmp(dot, ".c++") || !strcmp(dot, ".C"))
      return 1;
  }
  return 0;
}

static void push(char **fwd, int *n, const char *a)
{
  fwd[(*n)++] = (char *)a;
}

int main(int argc, char *argv[])
{
  /* Worst-case size: our own injected flags (~24) + every user arg. */
  int    cap = argc + 32;
  char **fwd = (char **)malloc((size_t)cap * sizeof(*fwd));
  if(!fwd) {
    (void)fprintf(stderr, "cc: out of memory\n");
    return 1;
  }

  int cxx = wants_cxx(argc, argv);
  int n   = 0;

  /* argv[0]: absolute path + driver basename for mode (see file comment). */
  push(fwd, &n, cxx ? "/bin/clang++" : "/bin/clang");

  /* Same options as user/clang.cfg: static musl, LLVM's libraries, lld. */
  push(fwd, &n, "--target=x86_64-linux-musl");
  push(fwd, &n, "-static");
  push(fwd, &n, "-fuse-ld=lld");
  push(fwd, &n, "-rtlib=compiler-rt");
  push(fwd, &n, "-unwindlib=libunwind");
  push(fwd, &n, "-stdlib=libc++");
  push(fwd, &n, "-resource-dir=" CLANG_RES);

  /* Tell Clang where to look for crt files (-B/usr/lib for crt1.o etc., -B/bin
   * for ld.lld). No --sysroot - we provide every search path explicitly below
   * so Clang's auto-detection can't sneak in surprise directories that would
   * cause include loops. */
  push(fwd, &n, "-B" SYS_LIB);
  push(fwd, &n, "-B/bin");

  /* Headers - fully explicit. -nostdinc disables ALL of Clang's default
   * search paths (resource dir, target-derived sysroot includes, /usr/local,
   * etc.). We then add back exactly what's on disk, in the right order:
   *
   *   1. libc++ (only for C++; defines C++ headers like <iostream>)
   *   2. Clang resource dir (provides <stddef.h>, <stdint.h>, <stdarg.h>, ...)
   *   3. musl libc (provides <stdio.h>, <string.h>, ...)
   *
   * Order matters: libc++ first so its <stdio.h> wrapper (which does
   * #include_next <stdio.h>) properly chains down to musl's. */
  push(fwd, &n, "-nostdinc");
  if(cxx) {
    push(fwd, &n, "-isystem");
    push(fwd, &n, CXX_INC);
  }
  push(fwd, &n, "-isystem");
  push(fwd, &n, CLANG_RES_INC);
  push(fwd, &n, "-isystem");
  push(fwd, &n, SYS_INC);

  /* Libraries are searched here. */
  push(fwd, &n, "-L" SYS_LIB);

  /* lld-specific tweaks: avoid mmap-output (filesystems with limited mmap
   * support) and allow two workers on the single CPU. User flags follow
   * so -Wl,--threads=1 can still select serial linking. */
  push(fwd, &n, "-Wl,--threads=2");
  push(fwd, &n, "-Wl,--no-mmap-output-file");

  /* User arguments, verbatim. */
  for(int i = 1; i < argc; i++)
    push(fwd, &n, argv[i]);

  fwd[n] = NULL;

  execv(REAL_CLANG, fwd);
  (void)fprintf(stderr, "cc: cannot exec %s\n", REAL_CLANG);
  free(fwd);
  return 127;
}

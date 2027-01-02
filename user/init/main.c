/**
 * @file user/init/main.c
 * @brief The process 1: runs the shell, and reaps the processes without parent.
 */

#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#define SHELL "/init/shell"

int main(void)
{
  for(;;) {
    pid_t shell = fork();
    if(shell == 0) {
      execl(SHELL, "shell", (char *)NULL);
      perror(SHELL);
      _exit(127);
    }

    int status = 0;
    while(wait(&status) != shell)
      ;
    if(shell < 0 || status != 0)
      sleep(1); /* not too fast when it cannot start */
  }
}

/* Run as a static musl program with one virtual CPU. */
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

static atomic_int ready;
static _Thread_local int local = 17;

static void *worker(void *arg)
{
  int valid = local == 17 && getpid() == *(int *)arg;
  local = 41;
  atomic_store(&ready, 1);
  while(atomic_load(&ready) == 1)
    ;
  return valid && local == 41 ? arg : NULL;
}

int main(void)
{
  int pid = getpid();
  local = 23;
  for(int i = 0; i < 80; i++) {
    pthread_t thread;
    void *result;
    atomic_store(&ready, 0);
    if(pthread_create(&thread, NULL, worker, &pid))
      goto fail;
    /* Neither side yields. The timer must schedule both threads. */
    while(!atomic_load(&ready))
      ;
    atomic_store(&ready, 2);
    if(pthread_join(thread, &result) || result != &pid || local != 23)
      goto fail;
  }
  write(1, "pthread PASS\n", 13);
  return 0;
fail:
  write(1, "pthread FAIL\n", 13);
  return 1;
}

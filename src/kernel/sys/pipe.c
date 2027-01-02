/**
 * @file src/kernel/sys/pipe.c
 * @brief Anonymous pipes backed by a fixed-size ring buffer.
 *
 * Pipes live in the open file table as VFS_KIND_PIPE_RD / VFS_KIND_PIPE_WR
 * entries; per-process file descriptors point at those entries the same way
 * file fds do. End-of-pipe lifetime is reference-counted via the OFT
 * refcount, so fork-inheritance and dup/dup2 work the same as for files.
 */

#include <alcor2/drivers/console.h>
#include <alcor2/errno.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/proc/sched.h>

#define PIPE_BUF_SIZE 65536
#define MAX_PIPES     64

/** @brief Writes up to this size are not mixed with others (POSIX PIPE_BUF). */
#define PIPE_ATOMIC 4096

typedef struct pipe
{
  u8  *buffer;
  u64  read_pos; /**< Bytes read so far, modulo the size for the index. */
  u64  write_pos;
  bool read_open;
  bool write_open;
} pipe_t;

static pipe_t pipes[MAX_PIPES];

/* The address of a pipe is its wait channel, for readers and writers. */
static void pipe_changed(const pipe_t *p)
{
  proc_wakeup(p);
  proc_io_event();
}

static u64 pipe_used(const pipe_t *p)
{
  return p->write_pos - p->read_pos;
}

static u64 pipe_space(const pipe_t *p)
{
  return PIPE_BUF_SIZE - pipe_used(p);
}

void *pipe_alloc_obj(void)
{
  for(int i = 0; i < MAX_PIPES; i++) {
    pipe_t *p = &pipes[i];
    if(p->buffer)
      continue;
    *p = (pipe_t) {.buffer     = kmalloc(PIPE_BUF_SIZE),
                   .read_open  = true,
                   .write_open = true};
    return p->buffer ? p : NULL;
  }
  return NULL;
}

bool pipe_poll_read_ready(const void *pipe)
{
  const pipe_t *p = pipe;
  return p && p->read_open && (pipe_used(p) > 0 || !p->write_open);
}

bool pipe_poll_write_ready(const void *pipe)
{
  const pipe_t *p = pipe;
  return p && p->write_open && (pipe_space(p) > 0 || !p->read_open);
}

static void pipe_close_end(pipe_t *p, bool *end)
{
  *end = false;
  pipe_changed(p);
  if(!p->read_open && !p->write_open && p->buffer) {
    kfree(p->buffer);
    p->buffer = NULL;
  }
}

void pipe_rd_release(void *pipe)
{
  pipe_t *p = pipe;
  if(p)
    pipe_close_end(p, &p->read_open);
}

void pipe_wr_release(void *pipe)
{
  pipe_t *p = pipe;
  if(p)
    pipe_close_end(p, &p->write_open);
}

/** @brief Bytes of a transfer that fit before the end of the ring. */
static u64 until_wrap(u64 position, u64 size)
{
  u64 left = PIPE_BUF_SIZE - position % PIPE_BUF_SIZE;
  return size < left ? size : left;
}

i64 pipe_read_obj(void *pipe, void *buf, u64 count)
{
  pipe_t *p = pipe;
  if(!p || !p->read_open)
    return -EBADF;

  while(pipe_used(p) == 0 && p->write_open) {
    i64 ret = proc_wait(p, 0);
    if(ret < 0)
      return ret;
  }

  u64 size = pipe_used(p);
  if(size > count)
    size = count;
  u64 first = until_wrap(p->read_pos, size);
  kmemcpy(buf, p->buffer + p->read_pos % PIPE_BUF_SIZE, first);
  kmemcpy((u8 *)buf + first, p->buffer, size - first);
  p->read_pos += size;
  if(size)
    pipe_changed(p);
  return (i64)size;
}

i64 pipe_write_obj(void *pipe, const void *buf, u64 count)
{
  pipe_t *p = pipe;
  if(!p || !p->write_open)
    return -EBADF;

  const u8 *src     = buf;
  u64       written = 0;
  u64       needed  = count <= PIPE_ATOMIC ? count : 1;
  while(written < count) {
    while(pipe_space(p) < needed && p->read_open) {
      i64 ret = proc_wait(p, 0);
      if(ret < 0)
        return written ? (i64)written : ret;
    }
    if(!p->read_open)
      return written ? (i64)written : -EPIPE;

    u64 size = count - written;
    if(size > pipe_space(p))
      size = pipe_space(p);
    u64 first = until_wrap(p->write_pos, size);
    kmemcpy(p->buffer + p->write_pos % PIPE_BUF_SIZE, src + written, first);
    kmemcpy(p->buffer, src + written + first, size - first);
    p->write_pos += size;
    written += size;
    pipe_changed(p);
  }
  return (i64)written;
}

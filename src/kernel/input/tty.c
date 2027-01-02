/**
 * @file src/kernel/input/tty.c
 * @brief Input side of the terminal: key bytes, line editing and Ctrl-C.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/arch/pit.h>
#include <alcor2/drivers/fb_console.h>
#include <alcor2/errno.h>
#include <alcor2/kstdlib.h>
#include <alcor2/ktermios.h>
#include <alcor2/proc/proc.h>
#include <alcor2/tty.h>

#define INPUT_SIZE 1024

/** @brief One unit of the VTIME timeout: a tenth of a second. */
#define VTIME_NS 100000000ull

/* Written by the keyboard interrupt, read by the syscalls. */
static u8           input[INPUT_SIZE];
static volatile u32 input_head;
static volatile u32 input_tail;

void                tty_input(u8 byte)
{
  if(proc_interrupt(byte)) {
    input_tail = input_head;
    proc_io_event();
    return;
  }
  if(input_head - input_tail == INPUT_SIZE)
    return;
  input[input_head % INPUT_SIZE] = byte;
  input_head                     = input_head + 1;
  proc_io_event();
}

static bool next_byte(u8 *byte)
{
  cpu_disable_interrupts(); /* Ctrl-C empties the queue */
  bool available = input_head != input_tail;
  if(available) {
    *byte      = input[input_tail % INPUT_SIZE];
    input_tail = input_tail + 1;
  }
  cpu_enable_interrupts();
  return available;
}

static void echo(const proc_t *p, const char *s, u64 len)
{
  if(p->termios.c_lflag & KTERM_ECHO)
    fb_console_write(s, len);
}

/** @brief Erase the last character of the line, which can be several bytes. */
static void erase_character(proc_t *p)
{
  if(p->kbd_edit_len == 0)
    return;
  do {
    p->kbd_edit_len--;
  } while(p->kbd_edit_len > 0 &&
          ((u8)p->kbd_edit[p->kbd_edit_len] & 0xC0) == 0x80);
  echo(p, "\b \b", 3);
}

/** @brief Make the edited line available to @ref tty_read. */
static void finish_line(proc_t *p)
{
  kmemcpy(p->kbd_ready, p->kbd_edit, p->kbd_edit_len);
  p->kbd_ready_len = p->kbd_edit_len;
  p->kbd_edit_len  = 0;
}

/**
 * @brief Edit the line with the bytes received so far.
 * @return @c true once a line, or the end of the input, can be read.
 */
static bool edit_line(proc_t *p)
{
  const u8 *cc = p->termios.c_cc;
  u8        c;
  while(p->kbd_ready_len == 0 && !p->kbd_eof && next_byte(&c)) {
    if(c == cc[KTERM_VERASE] || c == '\b') {
      erase_character(p);
    } else if(c == cc[KTERM_VKILL]) {
      while(p->kbd_edit_len > 0)
        erase_character(p);
    } else if(c == cc[KTERM_VEOF]) {
      p->kbd_eof = p->kbd_edit_len == 0;
      finish_line(p);
    } else if(c == '\r' || c == '\n') {
      echo(p, "\r\n", 2);
      p->kbd_edit[p->kbd_edit_len++] = '\n';
      finish_line(p);
    } else if(p->kbd_edit_len < PROC_KBD_LINE_CAP - 1) {
      p->kbd_edit[p->kbd_edit_len++] = (char)c;
      if(c >= ' ' || c == '\t')
        echo(p, (const char *)&c, 1);
    }
  }
  return p->kbd_ready_len > 0 || p->kbd_eof;
}

static i64 read_line(proc_t *p, char *buf, u64 count)
{
  for(;;) {
    u32 events = proc_io_events();
    if(edit_line(p))
      break;
    i64 ret = proc_wait_io(events, 0);
    if(ret < 0)
      return ret;
  }
  p->kbd_eof = false;
  if(count > p->kbd_ready_len)
    count = p->kbd_ready_len;
  kmemcpy(buf, p->kbd_ready, count);
  p->kbd_ready_len -= (u32)count;
  for(u32 i = 0; i < p->kbd_ready_len; i++)
    p->kbd_ready[i] = p->kbd_ready[count + i];
  return (i64)count;
}

/* VMIN bytes are wanted. VTIME limits the wait for each byte, or only between
 * two bytes when VMIN is not 0. */
static i64 read_raw(const proc_t *p, char *buf, u64 count)
{
  u64 min   = p->termios.c_cc[KTERM_VMIN];
  u64 vtime = p->termios.c_cc[KTERM_VTIME] * VTIME_NS;
  u64 len   = 0;
  while(len < count) {
    u32 events = proc_io_events();
    if(next_byte((u8 *)&buf[len])) {
      len++;
      continue;
    }
    bool timed = vtime && (min == 0 || len > 0);
    if(len >= min && (len > 0 || !timed))
      break;
    i64 ret = proc_wait_io(events, timed ? pit_get_ns() + vtime : 0);
    if(ret == -ETIMEDOUT)
      break;
    if(ret < 0)
      return len ? (i64)len : ret;
  }
  return (i64)len;
}

i64 tty_read(proc_t *p, char *buf, u64 count)
{
  if(!p)
    return -EIO;
  if(count == 0)
    return 0;
  return p->termios.c_lflag & KTERM_ICANON ? read_line(p, buf, count)
                                           : read_raw(p, buf, count);
}

bool tty_readable(proc_t *p)
{
  if(p && (p->termios.c_lflag & KTERM_ICANON))
    return edit_line(p);
  return input_head != input_tail;
}

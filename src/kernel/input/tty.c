/**
 * @file src/kernel/input/tty.c
 * @brief Input side of the terminal: key bytes, line editing and Ctrl-C.
 *
 * There is one terminal, which belongs to the session of the process 1.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/arch/pit.h>
#include <alcor2/drivers/fb_console.h>
#include <alcor2/errno.h>
#include <alcor2/kstdlib.h>
#include <alcor2/ktermios.h>
#include <alcor2/proc/proc.h>
#include <alcor2/proc/signal.h>
#include <alcor2/sys/user.h>
#include <alcor2/tty.h>

#define INPUT_SIZE 1024
#define LINE_SIZE  256

/** @brief One unit of the VTIME timeout: a tenth of a second. */
#define VTIME_NS 100000000ull

static k_termios_t termios;

/** @brief Process group that the interrupt keys reach. */
static u64 foreground = INIT_PID;

/* Written by the keyboard interrupt, read by the syscalls. */
static u8            input[INPUT_SIZE];
static volatile u32  input_head;
static volatile u32  input_tail;
static volatile bool line_dropped; /**< Forget the line too. */

/** @brief Line being typed, then read when it is complete. */
static struct
{
  char text[LINE_SIZE];
  u32  start, end;
  bool complete;
} line;

void tty_init(void)
{
  ktermios_init_default(&termios);
}

static void drop_input(void)
{
  input_tail   = input_head;
  line_dropped = true;
}

/** @brief Signal of an interrupt key, 0 for the others. */
static int key_signal(u8 byte)
{
  if(byte == 0 || !(termios.c_lflag & KTERM_ISIG))
    return 0;
  if(byte == termios.c_cc[KTERM_VINTR])
    return SIGINT;
  return byte == termios.c_cc[KTERM_VQUIT] ? SIGQUIT : 0;
}

void tty_input(u8 byte)
{
  int signum = key_signal(byte);
  if(signum) {
    drop_input();
    (void)proc_signal_group(foreground, signum);
  } else if(input_head - input_tail < INPUT_SIZE) {
    input[input_head % INPUT_SIZE] = byte;
    input_head                     = input_head + 1;
  }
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

static void echo(const char *s, u64 len)
{
  if(termios.c_lflag & KTERM_ECHO)
    fb_console_write(s, len);
}

static void new_line(void)
{
  line.start    = 0;
  line.end      = 0;
  line.complete = false;
}

static void obey_drop(void)
{
  if(line_dropped) {
    line_dropped = false;
    new_line();
  }
}

/** @brief Erase the last character of the line, which can be several bytes. */
static void erase_character(void)
{
  if(line.end == line.start)
    return;
  do {
    line.end--;
  } while(line.end > line.start && ((u8)line.text[line.end] & 0xC0) == 0x80);
  echo("\b \b", 3);
}

/** @brief Edit the line with the bytes received so far. */
static bool edit_line(void)
{
  const u8 *cc = termios.c_cc;
  u8        c;
  obey_drop();
  while(!line.complete && next_byte(&c)) {
    if(c == cc[KTERM_VERASE] || c == '\b') {
      erase_character();
    } else if(c == cc[KTERM_VKILL]) {
      while(line.end > line.start)
        erase_character();
    } else if(c == cc[KTERM_VEOF]) {
      line.complete = true;
    } else if(c == '\r' || c == '\n') {
      echo("\r\n", 2);
      line.text[line.end++] = '\n';
      line.complete         = true;
    } else if(line.end < LINE_SIZE - 1) {
      line.text[line.end++] = (char)c;
      if(c >= ' ' || c == '\t')
        echo((const char *)&c, 1);
    }
  }
  return line.complete;
}

static i64 read_line(char *buf, u64 count)
{
  for(;;) {
    u32 events = proc_io_events();
    if(edit_line())
      break;
    i64 ret = proc_wait_io(events, 0);
    if(ret < 0)
      return ret;
  }
  if(count > line.end - line.start)
    count = line.end - line.start;
  kmemcpy(buf, line.text + line.start, count);
  line.start += (u32)count;
  if(line.start == line.end)
    new_line(); /* an empty one was the end of the input */
  return (i64)count;
}

/** @brief Next byte without editing, first what is left of a line. */
static bool take_byte(u8 *byte)
{
  obey_drop();
  if(line.start < line.end) {
    *byte = (u8)line.text[line.start++];
    return true;
  }
  new_line();
  return next_byte(byte);
}

/* VMIN bytes are wanted. VTIME limits the wait for each byte, or only between
 * two bytes when VMIN is not 0. */
static i64 read_raw(char *buf, u64 count)
{
  u64 min   = termios.c_cc[KTERM_VMIN];
  u64 vtime = termios.c_cc[KTERM_VTIME] * VTIME_NS;
  u64 len   = 0;
  while(len < count) {
    u32 events = proc_io_events();
    if(take_byte((u8 *)&buf[len])) {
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

i64 tty_read(char *buf, u64 count)
{
  if(count == 0)
    return 0;
  return termios.c_lflag & KTERM_ICANON ? read_line(buf, count)
                                        : read_raw(buf, count);
}

bool tty_readable(void)
{
  if(termios.c_lflag & KTERM_ICANON)
    return edit_line();
  obey_drop();
  return line.start < line.end || input_head != input_tail;
}

/** @brief Give the terminal to a group of the session that owns it. */
static i64 set_foreground(u64 pgid)
{
  if(proc_group_session(pgid) != INIT_PID)
    return -EPERM;
  foreground = pgid;
  return 0;
}

i64 tty_ioctl(u64 request, u64 arg)
{
  switch(request) {
  case KTERM_TCGETS:
    return copy_to_user(arg, &termios, KTERM_WIRE_SZ);
  case KTERM_TCSETSF:
    drop_input();
    return copy_from_user(&termios, arg, KTERM_WIRE_SZ);
  case KTERM_TCSETS:
  case KTERM_TCSETSW:
    return copy_from_user(&termios, arg, KTERM_WIRE_SZ);
  case KTERM_TIOCGPGRP:
  case KTERM_TIOCSPGRP: {
    if(proc_leader(proc_current())->sid != INIT_PID)
      return -ENOTTY;
    u32 pgid = (u32)foreground;
    if(request == KTERM_TIOCGPGRP)
      return copy_to_user(arg, &pgid, sizeof(pgid));
    i64 ret = copy_from_user(&pgid, arg, sizeof(pgid));
    return ret < 0 ? ret : set_foreground(pgid);
  }
  default:
    return -ENOTTY;
  }
}

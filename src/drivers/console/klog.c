/**
 * @file src/drivers/console/klog.c
 * @brief Formatted messages, and the log on the debug port.
 */

#include <alcor2/arch/io.h>
#include <alcor2/drivers/klog.h>
#include <alcor2/types.h>

#define DEBUGCON_PORT 0xE9

void klog_putc(char c)
{
  outb(DEBUGCON_PORT, (u8)c);
}

static void put_string(void (*put)(char c), const char *s)
{
  for(s = s ? s : "(null)"; *s; s++)
    put(*s);
}

static void put_number(void (*put)(char c), u64 value, u32 base)
{
  char digits[20]; /* of the largest u64 in base 10 */
  int  count = 0;
  do {
    digits[count++] = "0123456789abcdef"[value % base];
    value /= base;
  } while(value > 0);
  while(count > 0)
    put(digits[--count]);
}

void kvprintf(void (*put)(char c), const char *fmt, va_list args)
{
  for(; *fmt; fmt++) {
    if(*fmt != '%' || !fmt[1]) {
      put(*fmt);
      continue;
    }
    fmt++;
    bool is_long = *fmt == 'l' && fmt[1];
    if(is_long)
      fmt++;
    switch(*fmt) {
    case 's':
      put_string(put, va_arg(args, const char *));
      break;
    case 'c':
      put((char)va_arg(args, int));
      break;
    case 'd': {
      i64 value = is_long ? va_arg(args, i64) : va_arg(args, int);
      if(value < 0)
        put('-');
      put_number(put, value < 0 ? -(u64)value : (u64)value, 10);
      break;
    }
    case 'u':
    case 'x':
      put_number(
          put, is_long ? va_arg(args, u64) : va_arg(args, u32),
          *fmt == 'u' ? 10 : 16
      );
      break;
    case '%':
      put('%');
      break;
    default: /* shows the mistake */
      put('%');
      put(*fmt);
      break;
    }
  }
}

void klogf(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  kvprintf(klog_putc, fmt, args);
  va_end(args);
}

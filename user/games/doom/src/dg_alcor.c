/**
 * @file src/dg_alcor.c
 * @brief doomgeneric on Alcor2: the DG_* hooks and the mouse.
 *
 * The framebuffer has the pixel format of DG_ScreenBuffer. stdin is raw, with
 * the FR layout (ZQSD) and the key-release events of the kernel.
 */

#include "d_event.h"
#include "doomgeneric.h"
#include "doomkeys.h"

#include <alcor2/alcor_fb_user.h>
#include <alcor2/arch/pit.h>
#include <alcor2/drivers/mouse.h>
#include <alcor2/fb_console_ioctl.h>
#include <alcor2/kbd.h>

#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/** @brief Largest upscale: 1600x1000, more only costs time. */
#define MAX_SCALE 5u

/** @brief Bytes of input read at once, each makes at most one event. */
#define INPUT_SIZE 256

/* Key bindings of the engine (m_controls.c). */
extern int  key_right, key_left, key_up, key_down;
extern int  key_strafeleft, key_straferight;
extern int  key_fire, key_use, key_strafe, key_speed;
extern int  key_menu_up, key_menu_down, key_menu_left, key_menu_right;

extern int  mousebfire, mousebstrafe, mousebforward, mousebuse;

static void apply_alcor_key_bindings(void)
{
  /* Z/S walk, Q/D strafe, the arrows and the mouse turn, A fires, E opens. */
  key_up    = 'z';
  key_down  = 's';
  key_left  = KEY_LEFTARROW;
  key_right = KEY_RIGHTARROW;

  key_strafeleft  = 'q';
  key_straferight = 'd';
  key_fire        = 'a';
  key_use         = 'e';
  key_speed       = KEY_RSHIFT;
  key_strafe      = KEY_RALT;

  /* Left button fires, right button opens. */
  mousebfire    = 0;
  mousebstrafe  = -1;
  mousebuse     = 1;
  mousebforward = -1;

  key_menu_up    = 'z';
  key_menu_down  = 's';
  key_menu_left  = KEY_LEFTARROW;
  key_menu_right = KEY_RIGHTARROW;
}

static uint32_t      *s_fb;    /* where the image starts on the screen */
static uint32_t       s_pitch; /* pixels from a row of the screen to the next */
static uint32_t       s_scale; /* screen pixels per Doom pixel */

static struct termios s_saved_tio;
static bool           s_raw_mode;
static uint32_t       s_saved_layout;
static int            s_mouse_fd = -1;

static struct
{
  unsigned char key;
  bool          pressed;
} s_events[INPUT_SIZE];
static int  s_event_count;
static int  s_event_next;
static bool s_held[256]; /* by Doom key */

/** @brief Doom key of a character, without Shift and Ctrl. */
static unsigned char character_key(uint8_t c)
{
  switch(c) {
  case '\n':
    return KEY_ENTER;
  case '\b':
    return KEY_BACKSPACE;
  case KEY_ENTER:
  case KEY_TAB:
  case KEY_ESCAPE:
    return c;
  default:
    break;
  }
  if(c >= 'A' && c <= 'Z')
    return c - 'A' + 'a';
  if(c >= 1 && c <= 26) /* Ctrl + letter */
    return c - 1 + 'a';
  return c;
}

/** @brief Doom key of the sequence "ESC [ number last" or "ESC O last". */
static unsigned char sequence_key(int number, uint8_t last)
{
  switch(last) {
  case 'A':
    return KEY_UPARROW;
  case 'B':
    return KEY_DOWNARROW;
  case 'C':
    return KEY_RIGHTARROW;
  case 'D':
    return KEY_LEFTARROW;
  case 'P':
  case 'Q':
  case 'R':
  case 'S':
    return KEY_F1 + (last - 'P');
  case '~':
    if(number == 15)
      return KEY_F5;
    if(number >= 17 && number <= 21)
      return KEY_F6 + (number - 17);
    if(number == 23 || number == 24)
      return KEY_F11 + (number - 23);
    return 0;
  default:
    return 0;
  }
}

/** @brief Read the key at the start of @p buf. @return The bytes it takes. */
static int read_key(const uint8_t *buf, int n, unsigned char *key)
{
  if(n < 3 || buf[0] != KEY_ESCAPE || (buf[1] != '[' && buf[1] != 'O')) {
    *key = character_key(buf[0]);
    return 1;
  }
  int i      = 2;
  int number = 0;
  for(; i < n - 1 && buf[i] >= '0' && buf[i] <= '9'; i++)
    number = number * 10 + (buf[i] - '0');
  *key = sequence_key(number, buf[i]);
  return i + 1;
}

/** @brief Turn the input into events, a repeated key gives only one. */
static void read_events(void)
{
  uint8_t buf[INPUT_SIZE];
  int     n = (int)read(STDIN_FILENO, buf, sizeof buf);

  s_event_count = 0;
  s_event_next  = 0;
  for(int i = 0; i < n;) {
    /* The kernel sends a 0 before the key when it is released. */
    bool pressed = buf[i] != 0;
    if(!pressed && ++i == n)
      break;

    unsigned char key = 0;
    i += read_key(buf + i, n - i, &key);
    if(key == 0 || s_held[key] == pressed)
      continue;
    s_held[key]                     = pressed;
    s_events[s_event_count].key     = key;
    s_events[s_event_count].pressed = pressed;
    s_event_count++;
  }
}

static void restore_terminal(void)
{
  /* The console repaints the whole screen. sig_handler calls this too: the
   * ioctl of musl is a bare system call, hence safe.
   * NOLINTNEXTLINE(bugprone-signal-handler,cert-msc54-cpp,cert-sig30-c) */
  ioctl(STDOUT_FILENO, FB_CONSOLE_RECLAIM, 0);

  uint32_t off = 0;
  ioctl(STDIN_FILENO, ALCOR2_IOC_TIMER_FAST, &off);
  ioctl(STDIN_FILENO, ALCOR2_IOC_KBD_RELEASE_EVENTS, &off);
  ioctl(STDIN_FILENO, ALCOR2_IOC_KBD_SET_LAYOUT, &s_saved_layout);
  if(s_raw_mode)
    tcsetattr(STDIN_FILENO, TCSANOW, &s_saved_tio);
  if(s_mouse_fd >= 0) {
    ioctl(s_mouse_fd, ALCOR2_IOC_MOUSE_SET_RELATIVE, &off);
    close(s_mouse_fd);
    s_mouse_fd = -1;
  }
}

/** @brief How much faster than the mouse the player turns. */
#define MOUSE_TURN_GAIN 6

/** @brief Largest motion per tick: QEMU sends a burst when it grabs. */
#define MOUSE_DX_CLAMP 200

/**
 * @brief Post the motion and the buttons of the mouse since the last call.
 *
 * Without news nothing is posted: the loop runs many times per tick and would
 * fill the event queue of Doom.
 */
static void feed_mouse_events(void)
{
  alcor2_mouse_event_t pkt;
  int                  accum_dx = 0;
  int                  buttons  = 0;
  bool                 got      = false;

  if(s_mouse_fd < 0)
    return;
  while(read(s_mouse_fd, &pkt, sizeof pkt) == (ssize_t)sizeof pkt) {
    accum_dx += pkt.dx;
    buttons = pkt.buttons;
    got     = true;
  }
  if(!got)
    return;

  if(accum_dx > MOUSE_DX_CLAMP)
    accum_dx = MOUSE_DX_CLAMP;
  if(accum_dx < -MOUSE_DX_CLAMP)
    accum_dx = -MOUSE_DX_CLAMP;

  event_t ev = {
      .type  = ev_mouse,
      .data1 = buttons, /* bit 0 left, 1 right, 2 middle, as in Doom */
      .data2 = accum_dx * MOUSE_TURN_GAIN,
  };
  D_PostEvent(&ev);
}

static void sig_handler(int sig)
{
  restore_terminal();
  const char msg[] = "doom: terminated by signal\n";
  (void)write(STDERR_FILENO, msg, sizeof(msg) - 1);
  (void)signal(sig, SIG_DFL);
  (void)raise(sig);
}

static void die(const char *msg)
{
  (void)write(STDERR_FILENO, msg, strlen(msg));
  _exit(1);
}

void DG_Init(void)
{
  alcor_fb_info_t info;
  if(alcor_fb_info(&info) < 0)
    die("doom: cannot get the size of the screen\n");
  uint32_t *fb = alcor_fb_mmap();
  if(fb == (void *)-1)
    die("doom: cannot map the screen\n");

  /* The largest scale that fits, centred. */
  uint32_t sx = info.width / DOOMGENERIC_RESX;
  uint32_t sy = info.height / DOOMGENERIC_RESY;
  s_scale     = sx < sy ? sx : sy;
  if(s_scale < 1)
    die("doom: the screen is too small\n");
  if(s_scale > MAX_SCALE)
    s_scale = MAX_SCALE;
  uint32_t left = (info.width - DOOMGENERIC_RESX * s_scale) / 2;
  uint32_t top  = (info.height - DOOMGENERIC_RESY * s_scale) / 2;
  s_pitch       = info.pitch / sizeof(uint32_t);
  s_fb          = fb + (size_t)top * s_pitch + left;

  /* Keep the cursor and the text of the console off the image. */
  ioctl(STDOUT_FILENO, FB_CONSOLE_YIELD, 0);

  /* DG_SleepMs(1) lasts 1 ms instead of 4. */
  uint32_t on = 1;
  ioctl(STDIN_FILENO, ALCOR2_IOC_TIMER_FAST, &on);

  tcgetattr(STDIN_FILENO, &s_saved_tio);
  struct termios raw = s_saved_tio;
  raw.c_lflag &= (tcflag_t) ~(ICANON | ECHO | ISIG);
  raw.c_cc[VMIN]  = 0;
  raw.c_cc[VTIME] = 0;
  tcsetattr(STDIN_FILENO, TCSANOW, &raw);
  s_raw_mode = true;

  uint32_t fr = KBD_LAYOUT_FR;
  ioctl(STDIN_FILENO, ALCOR2_IOC_KBD_GET_LAYOUT, &s_saved_layout);
  ioctl(STDIN_FILENO, ALCOR2_IOC_KBD_SET_LAYOUT, &fr);
  ioctl(STDIN_FILENO, ALCOR2_IOC_KBD_RELEASE_EVENTS, &on);

  /* Without a mouse the game still runs. */
  s_mouse_fd = open("/dev/mouse", O_RDONLY | O_NONBLOCK);
  if(s_mouse_fd >= 0)
    ioctl(s_mouse_fd, ALCOR2_IOC_MOUSE_SET_RELATIVE, &on);

  (void)atexit(restore_terminal);
  (void)signal(SIGSEGV, sig_handler);
  (void)signal(SIGABRT, sig_handler);
  (void)signal(SIGTERM, sig_handler);
  (void)signal(SIGINT, sig_handler);
}

void DG_DrawFrame(void)
{
  uint32_t        row[DOOMGENERIC_RESX * MAX_SCALE];
  const size_t    row_bytes = sizeof(uint32_t) * DOOMGENERIC_RESX * s_scale;
  const uint32_t *src       = DG_ScreenBuffer;
  uint32_t       *dst       = s_fb;

  for(int y = 0; y < DOOMGENERIC_RESY; y++) {
    uint32_t *out = row;
    for(int x = 0; x < DOOMGENERIC_RESX; x++) {
      uint32_t pixel = *src++ | 0xFF000000u;
      for(uint32_t i = 0; i < s_scale; i++)
        *out++ = pixel;
    }
    for(uint32_t i = 0; i < s_scale; i++) {
      memcpy(dst, row, row_bytes);
      dst += s_pitch;
    }
  }
}

void DG_SleepMs(uint32_t ms)
{
  struct timespec ts = {
      .tv_sec  = (time_t)(ms / 1000u),
      .tv_nsec = (long)((ms % 1000u) * 1000000L),
  };
  nanosleep(&ts, NULL);
}

uint32_t DG_GetTicksMs(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)((uint64_t)ts.tv_sec * 1000u +
                    (uint64_t)ts.tv_nsec / 1000000u);
}

int DG_GetKey(int *pressed, unsigned char *key)
{
  if(s_event_next == s_event_count)
    read_events();
  if(s_event_next == s_event_count)
    return 0;
  *pressed = s_events[s_event_next].pressed;
  *key     = s_events[s_event_next].key;
  s_event_next++;
  return 1;
}

void DG_SetWindowTitle(const char *) {}

/* Game data, the first one found is used. */
static const char *const s_wads[] = {
    "/games/doom/freedoom1.wad", "/games/doom/freedoom2.wad",
    "/games/doom/doom1.wad",     "/games/doom/doom.wad",
    "/games/doom/doom2.wad",     "/games/doom/plutonia.wad",
    "/games/doom/tnt.wad",
};

static const char *find_wad(void)
{
  for(size_t i = 0; i < sizeof s_wads / sizeof s_wads[0]; i++)
    if(access(s_wads[i], R_OK) == 0)
      return s_wads[i];
  return s_wads[0]; /* Doom prints the error */
}

int main(int argc, char **argv)
{
  apply_alcor_key_bindings();

  /* Add "-iwad file" unless the caller did. */
  char **args = calloc((size_t)argc + 3, sizeof *args);
  if(!args)
    die("doom: out of memory\n");
  bool has_iwad = false;
  for(int i = 0; i < argc; i++) {
    args[i] = argv[i];
    if(strcmp(argv[i], "-iwad") == 0)
      has_iwad = true;
  }
  if(!has_iwad) {
    args[argc++] = "-iwad";
    args[argc++] = (char *)find_wad();
  }

  doomgeneric_Create(argc, args);
  for(;;) {
    feed_mouse_events();
    doomgeneric_Tick();
  }
}

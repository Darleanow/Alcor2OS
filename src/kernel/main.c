/**
 * @file src/kernel/main.c
 * @brief Kernel entry point: start every subsystem, then the first program.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/arch/gdt.h>
#include <alcor2/arch/idt.h>
#include <alcor2/arch/pic.h>
#include <alcor2/arch/pit.h>
#include <alcor2/arch/rtc.h>
#include <alcor2/drivers/ata.h>
#include <alcor2/drivers/console.h>
#include <alcor2/drivers/dev_nodes.h>
#include <alcor2/drivers/fb_console.h>
#include <alcor2/drivers/fb_user.h>
#include <alcor2/drivers/keyboard.h>
#include <alcor2/drivers/mouse.h>
#include <alcor2/fs/block_cache.h>
#include <alcor2/fs/blockdev.h>
#include <alcor2/fs/ext2.h>
#include <alcor2/fs/file_cache.h>
#include <alcor2/fs/initfs.h>
#include <alcor2/fs/ramfs.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/kstdlib.h>
#include <alcor2/limine.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/elf.h>
#include <alcor2/proc/proc.h>
#include <alcor2/proc/sched.h>
#include <alcor2/sys/syscall.h>
#include <alcor2/types.h>

LIMINE_BASE_REVISION(3)
LIMINE_REQUESTS_START

USED SECTION(
    ".limine_requests"
) static volatile struct limine_framebuffer_request fb_request = {
    .id       = LIMINE_FRAMEBUFFER_REQUEST_ID,
    .revision = 0,
};

USED SECTION(
    ".limine_requests"
) static volatile struct limine_memmap_request memmap_request = {
    .id       = LIMINE_MEMMAP_REQUEST_ID,
    .revision = 0,
};

USED SECTION(
    ".limine_requests"
) static volatile struct limine_hhdm_request hhdm_request = {
    .id       = LIMINE_HHDM_REQUEST_ID,
    .revision = 0,
};

USED SECTION(
    ".limine_requests"
) static volatile struct limine_module_request module_request = {
    .id       = LIMINE_MODULE_REQUEST_ID,
    .revision = 0,
};

LIMINE_REQUESTS_END

/** @brief Print boot banner. */
static void print_banner(void)
{
  console_print("\n");
  console_print("    ___    __                ___\n");
  console_print("   /   |  / /________  _____/__ \\\n");
  console_print("  / /| | / / ___/ __ \\/ ___/_/ /\n");
  console_print(" / ___ |/ / /__/ /_/ / /   / __/\n");
  console_print("/_/  |_/_/\\___/\\____/_/   /____/\n");
  console_print("\n");
  console_printf("Alcor2 OS %s\n", ALCOR2_VERSION);
}

/** @brief Start what the rest needs: the console and the memory. */
static void init_early(
    struct limine_framebuffer *fb, struct limine_memmap_response *memmap,
    const struct limine_hhdm_response *hhdm
)
{
  console_init(fb->address, fb->width, fb->height, fb->pitch, fb->bpp);
  console_set_theme((console_theme_t) {
      .foreground = 0xA6A6A6,
      .background = 0x000000,
  });
  console_clear();
  print_banner();

  console_printf(
      "Framebuffer: %dx%d @ %dbpp\n", (int)fb->width, (int)fb->height,
      (int)fb->bpp
  );

  pmm_init(memmap, hhdm->offset);
  console_printf(
      "PMM: %dMB total, %dMB free\n", (int)(pmm_get_total() / 1024 / 1024),
      (int)(pmm_get_free() / 1024 / 1024)
  );

  vmm_init(hhdm->offset);
  console_print("VMM initialized.\n");

  fb_user_boot_init(fb, memmap, hhdm->offset);

  heap_init();
  ramfs_init();
  initfs_init();

  /* fb_console takes over the framebuffer with cell-grid + ANSI/CSI parsing.
   * Allocates via kmalloc, so it must run after heap_init. Falls back to the
   * boot logger if allocation fails. */
  if(!fb_console_init(fb->address, fb->width, fb->height, fb->pitch, fb->bpp))
    console_print("[fb_console] init failed; staying on boot logger.\n");
}

/** @brief Put the programs that Limine loaded from /boot/bin on /init. */
static void init_programs(void)
{
  static const char dir[] = "/boot/bin/";
  static const char ext[] = ".elf";
  const u64         fixed = sizeof(dir) - 1 + sizeof(ext) - 1;

  const struct limine_module_response *modules = module_request.response;
  for(u64 i = 0; modules && i < modules->module_count; i++) {
    const struct limine_file *file   = modules->modules[i];
    u64                       length = kstrlen(file->path);
    if(length <= fixed || length - fixed >= VFS_NAME_MAX)
      continue;
    char name[VFS_NAME_MAX];
    kstrncpy(name, file->path + sizeof(dir) - 1, length - fixed + 1);
    if(initfs_register(name, file->address, file->size) < 0)
      console_printf("[INIT] Cannot add %s to /init\n", name);
  }
  if(vfs_mount(NULL, "/init", "initfs") < 0)
    console_print("[INIT] Cannot mount /init\n");
}

static void init_interrupts(void)
{
  pic_init();
  pit_init(PIT_TICK_HZ);
  rtc_init();
  pit_enable_sched();
  console_print("PIC/PIT initialized.\n");

  keyboard_init();
  console_print("Keyboard initialized.\n");
}

static void init_input(void)
{
  mouse_init();
  if(fb_request.response && fb_request.response->framebuffer_count > 0) {
    const struct limine_framebuffer *fb = fb_request.response->framebuffers[0];
    mouse_set_screen((u32)fb->width, (u32)fb->height);
  }

  if(!mouse_ps2_init())
    console_print("[INIT] No PS/2 mouse - /dev/mouse will be quiet.\n");
}

static i64 ata0_bd_read(void *ctx, u64 lba, u32 count, void *buf)
{
  return ata_read((u8)(u64)ctx, lba, count, buf);
}
static i64 ata0_bd_write(void *ctx, u64 lba, u32 count, const void *buf)
{
  return ata_write((u8)(u64)ctx, lba, count, buf);
}

/** @brief Mount the disk on `/`, or the programs of the ISO without one. */
static void mount_root(void)
{
  static blockdev_t  ata0_dev = {.read = ata0_bd_read, .write = ata0_bd_write};
  const ata_drive_t *hda      = ata_get_drive(0);
  if(hda && hda->present) {
    ata0_dev.sectors = hda->sectors;
    ext2_init(block_cache_init(&ata0_dev));
    if(vfs_mount("/dev/hda", "/", "ext2") == 0) {
      console_print("[INIT] Mounted /dev/hda (ext2) on /\n");
      return;
    }
    console_print("[INIT] /dev/hda is not ext2, / is read-only\n");
  } else {
    console_print("[INIT] No disk, / is read-only\n");
  }
  vfs_mount(NULL, "/", "initfs");
}

static void init_storage(void)
{
  ata_init();
  mount_root();
  vfs_mount(NULL, "/dev", "ramfs");
  dev_nodes_init();
}

static const char *current_name(void)
{
  const proc_t *p = proc_current();
  return p ? proc_name(p) : NULL;
}

/** @brief Entry point, from Limine. */
void kmain(void)
{
  if(!LIMINE_BASE_REVISION_OK || !fb_request.response ||
     fb_request.response->framebuffer_count < 1 || !memmap_request.response ||
     !hhdm_request.response) {
    cpu_halt();
  }

  init_early(
      fb_request.response->framebuffers[0], memmap_request.response,
      hhdm_request.response
  );

  gdt_init();
  idt_init();
  cpu_enable_sse();
  cpu_init_pat();
  syscall_init();
  init_interrupts();

  vfs_init();
  vfs_set_file_cache_invalidator(file_cache_invalidate);
  init_storage();
  init_programs();
  init_input();

  proc_init();
  idt_set_proc_hooks((idt_proc_hooks_t) {
      .current_name = current_name,
      .exit         = proc_exit_group,
      .page_fault   = proc_handle_page_fault,
  });
  cpu_enable_interrupts();

  static const char first[] = "/init/init";
  console_printf("[INIT] Starting %s\n", first);
  console_printf(
      "[INIT] Cannot start it: error %d\n", (int)proc_start_first(first)
  );
  cpu_halt();
}

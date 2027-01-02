#include "test_common.h"
#include <alcor2/types.h>
#include <string.h>

// Prevent inline functions from headers by mocking them out entirely
#define ALCOR2_IO_H
#include <alcor2/arch/io.h>
#define ALCOR2_VMM_H
#define ALCOR2_PCI_H

u8    inb(u16 p);
void  outb(u16 p, u8 v);
u16   inw(u16 p);
void  outw(u16 p, u16 v);
u32   inl(u16 p);
void  outl(u16 p, u32 v);
void  io_wait(void);

void *phys_to_virt(u64 phys);
u64   vmm_get_hhdm(void);

typedef struct
{
  u16 vendor_id;
  u16 device_id;
  u32 bar[6];
} pci_device_t;
#define PCI_CLASS_STORAGE 0x01
#define PCI_SUBCLASS_IDE  0x01
bool        pci_find_device(u8 class_code, u8 subclass, pci_device_t *dev);
void        pci_enable_bus_master(const pci_device_t *dev);

static u8   ata_status      = 0x40; // READY
static bool expect_identify = false;
static bool g_no_drq        = false; /* the drive never asks for data */
static bool g_atapi         = false;

u8          inb(u16 p)
{
  if(p == 0x1F7 || p == 0x3F6)
    return ata_status;
  if(p == 0x1F4)
    return g_atapi ? 0x14 : 0;
  if(p == 0x1F5)
    return g_atapi ? 0xEB : 0;
  if(p == 0x177 || p == 0x376)
    return 0xFF; // Secondary missing
  return 0;
}

void outb(u16 p, u8 v)
{
  if(p == 0x1F7) {
    if(v == 0xEC) {           // IDENTIFY
      ata_status      = 0x58; // READY | DRQ
      expect_identify = true;
    } else {
      ata_status = g_no_drq ? 0x40 : 0x48; // READY | DRQ
    }
  }
}

u16 inw(u16 p)
{
  if(p == 0x1F0 && expect_identify) {
    static int identify_word = 0;
    u16        val           = 0;
    if(identify_word == 49)
      val = (1 << 8); // DMA
    else if(identify_word == 83)
      val = (1 << 10); // LBA48
    else if(identify_word == 60)
      val = 1000; // sectors (low)
    else if(identify_word == 61)
      val = 0; // sectors (high)
    else if(identify_word == 100)
      val = 1000;
    else if(identify_word == 101)
      val = 0;
    else if(identify_word == 102)
      val = 0;
    else if(identify_word == 103)
      val = 0;

    identify_word++;
    if(identify_word == 256) {
      identify_word   = 0;
      expect_identify = false;
      ata_status      = 0x40;
    }
    return val;
  }
  return 0;
}

void outw(u16 p, u16 v)
{
  (void)p;
  (void)v;
}
u16 insw(u16 p, void *buf, u32 cnt)
{
  (void)p;
  (void)buf;
  (void)cnt;
  return 0;
}
void outsw(u16 p, const void *buf, u32 cnt)
{
  (void)p;
  (void)buf;
  (void)cnt;
}
u32 inl(u16 p)
{
  (void)p;
  return 0;
}
void outl(u16 p, u32 v)
{
  (void)p;
  (void)v;
}
u32 insl(u16 p, void *buf, u32 cnt)
{
  (void)p;
  (void)buf;
  (void)cnt;
  return 0;
}
void outsl(u16 p, const void *buf, u32 cnt)
{
  (void)p;
  (void)buf;
  (void)cnt;
}
void  io_wait(void) {}

void *phys_to_virt(u64 p)
{
  return (void *)(uintptr_t)p;
}
u64 vmm_get_hhdm(void)
{
  return 0;
}
static bool         g_pci_found = false;
static pci_device_t g_pci_dev;
bool                pci_find_device(u8 c, u8 s, pci_device_t *o)
{
  (void)c;
  (void)s;
  if(g_pci_found && o) {
    *o = g_pci_dev;
  }
  return g_pci_found;
}
void pci_enable_bus_master(const pci_device_t *d)
{
  (void)d;
}

void pit_sleep_ms(u32 ms)
{
  (void)ms;
}
void *kmalloc(u64 size)
{
  (void)size;
  return NULL;
}
void kfree(void *ptr)
{
  (void)ptr;
}
void *kmemcpy(void *d, const void *s, u64 n)
{
  return memcpy(d, s, n);
}

// Mocks for ata.c
void console_print(const char *s)
{
  (void)s;
}
void console_printf(const char *fmt, ...)
{
  (void)fmt;
}
void cpu_pause(void) {}
void cpu_disable_interrupts(void) {}
void cpu_enable_interrupts(void) {}
#include <alcor2/proc/proc.h>
static proc_t g_cur_proc;
static bool   g_has_proc = false;
proc_t       *proc_current(void)
{
  return g_has_proc ? &g_cur_proc : NULL;
}
void proc_block(proc_t *p)
{
  (void)p;
}
void proc_wake(proc_t *p)
{
  (void)p;
}
/* proc_schedule: defined after ata.c include to access 'channels' */
static void do_schedule_irq_sim(void);
void        proc_schedule(void)
{
  do_schedule_irq_sim();
}
static u64 g_ticks = 0;
u64        pit_get_ticks(void)
{
  return g_ticks;
}
void pic_unmask(u8 irq)
{
  (void)irq;
}
void irq_register(u8 irq, void (*h)(u8))
{
  (void)irq;
  (void)h;
}
void *pmm_alloc(void)
{
  static char buf[4096];
  return buf;
}
void *pmm_alloc_pages(u64 n)
{
  (void)n;
  static char buf[65536];
  return buf;
}
void pmm_free(void *p)
{
  (void)p;
}
void pmm_free_pages(void *p, u64 n)
{
  (void)p;
  (void)n;
}

#include "../../src/drivers/ata/ata.c"

static bool g_advance_ticks =
    false; /* when true, proc_schedule advances ticks */
static void do_schedule_irq_sim(void)
{
  if(g_advance_ticks) {
    g_ticks += 600; /* jump past TIMEOUT_TICKS=500 */
    return;
  }
  for(int i = 0; i < 2; i++) {
    if(channels[i].state == ATA_STATE_PENDING) {
      channels[i].state  = ATA_STATE_IDLE;
      channels[i].status = 0x40;
    }
  }
}

static int setup(void **state)
{
  (void)state;
  g_has_proc  = false;
  g_ticks     = 0;
  g_pci_found = false;
  g_no_drq    = false;
  g_atapi     = false;
  memset(&g_cur_proc, 0, sizeof(g_cur_proc));
  memset(&g_pci_dev, 0, sizeof(g_pci_dev));
  ata_init();
  /* Reset cache between tests */
  for(int i = 0; i < CACHE_NUM_ENTRIES; i++)
    g_ata_cache[i].block_lba = CACHE_INVALID_LBA;
  g_cache_inited  = 0;
  g_cache_counter = 0;
  return 0;
}

static void test_ata_init(void **state)
{
  (void)state;
  ata_drive_t *d = ata_get_drive(0);
  assert_non_null(d);
  assert_true(d->present);
  assert_int_equal(d->sectors, 1000);
}

static void test_ata_read(void **state)
{
  (void)state;
  u8  buf[512] = {0};
  i64 res      = ata_read(0, 0, 1, buf);
  assert_int_equal(res, 0);
}

static void test_stream_read(void **state)
{
  (void)state;
  static u8        bounce[DMA_BOUNCE_BYTES], dst[DMA_BOUNCE_BYTES];
  static ata_prd_t table[2];
  channels[0].prdt   = table;
  channels[0].dma_ok = drives[0].dma = g_has_proc = true;
  bounce_virt[0]                                  = bounce;
  bounce_phys[0]                                  = 0x12000;
  memset(bounce, 0x5a, sizeof bounce);
  assert_int_equal(ata_read(0, 3, DMA_MAX_SECTORS, dst), 0);
  assert_memory_equal(dst, bounce, sizeof dst);
  assert_int_equal(g_cache_counter, 0);
  assert_int_equal(table[0].byte_count, 0xe000);
  assert_int_equal(table[0].flags, 0);
  assert_int_equal(table[1].phys_addr, 0x20000);
  assert_int_equal(table[1].byte_count, 0x2000);
  assert_int_equal(table[1].flags, PRD_EOT);
  setup_prdt(&channels[0], 0x20000, DMA_BOUNCE_BYTES);
  assert_int_equal(table[0].byte_count, 0);
  assert_int_equal(table[0].flags, PRD_EOT);
  channels[0].dma_ok = g_has_proc = false;
  bounce_virt[0]                  = NULL;
}

static void test_ata_write(void **state)
{
  (void)state;
  u8  buf[512] = {0};
  i64 res      = ata_write(0, 0, 1, buf);
  assert_int_equal(res, 0);
}

/* trim_string */
static void trim_string_trailing_spaces(void **state)
{
  (void)state;
  char s[16];
  memcpy(s, "hello   ", 8);
  trim_string(s, 8);
  assert_string_equal(s, "hello");
}

static void trim_string_all_spaces(void **state)
{
  (void)state;
  char s[8];
  memset(s, ' ', 8);
  trim_string(s, 8);
  assert_int_equal(s[0], '\0');
}

static void trim_string_no_trailing(void **state)
{
  (void)state;
  char s[8] = "abc";
  trim_string(s, 3);
  assert_string_equal(s, "abc");
}

static void trim_string_null_bytes(void **state)
{
  (void)state;
  char s[8] = "ab\0\0\0\0\0";
  trim_string(s, 7);
  assert_string_equal(s, "ab");
}

/* ata_read error paths */
static void ata_read_bad_drive_einval(void **state)
{
  (void)state;
  u8 buf[512];
  assert_int_equal((i64)ata_read(4, 0, 1, buf), -EINVAL);
}

static void ata_read_null_buf_einval(void **state)
{
  (void)state;
  assert_int_equal((i64)ata_read(0, 0, 1, NULL), -EINVAL);
}

static void ata_read_zero_count_einval(void **state)
{
  (void)state;
  u8 buf[512];
  assert_int_equal((i64)ata_read(0, 0, 0, buf), -EINVAL);
}

static void ata_read_lba_beyond_sectors_einval(void **state)
{
  (void)state;
  u8 buf[512];
  /* drive 0 has 1000 sectors; lba=999, count=2 overflows */
  assert_int_equal((i64)ata_read(0, 999, 2, buf), -EINVAL);
}

static void ata_read_drive_not_present_enodev(void **state)
{
  (void)state;
  u8 buf[512];
  /* drive 2 is on secondary channel (0x177 returns 0xFF = absent) */
  assert_int_equal((i64)ata_read(2, 0, 1, buf), -ENODEV);
}

/* ata_write error paths */
static void ata_write_bad_drive_einval(void **state)
{
  (void)state;
  u8 buf[512] = {0};
  assert_int_equal((i64)ata_write(5, 0, 1, buf), -EINVAL);
}

static void ata_write_null_buf_einval(void **state)
{
  (void)state;
  assert_int_equal((i64)ata_write(0, 0, 1, NULL), -EINVAL);
}

static void ata_write_zero_count_einval(void **state)
{
  (void)state;
  u8 buf[512] = {0};
  assert_int_equal((i64)ata_write(0, 0, 0, buf), -EINVAL);
}

static void ata_write_lba_beyond_sectors_einval(void **state)
{
  (void)state;
  u8 buf[512] = {0};
  assert_int_equal((i64)ata_write(0, 1000, 1, buf), -EINVAL);
}

static void ata_write_drive_not_present_enodev(void **state)
{
  (void)state;
  u8 buf[512] = {0};
  assert_int_equal((i64)ata_write(2, 0, 1, buf), -ENODEV);
}

/* ata_get_drive: secondary channel drives not present - returns NULL */
static void ata_get_drive_secondary_null(void **state)
{
  (void)state;
  /* The secondary channel stays busy, nothing is attached to it */
  assert_null(ata_get_drive(2));
  assert_null(ata_get_drive(3));
  /* out of range */
  assert_null(ata_get_drive(4));
}

/* cache functions */
static void cache_init_once_idempotent(void **state)
{
  (void)state;
  cache_init_once();
  cache_init_once(); /* second call is noop */
  assert_int_equal(g_cache_inited, 1);
}

static void cache_lookup_miss(void **state)
{
  (void)state;
  cache_init_once();
  assert_null(cache_lookup(0, 42));
}

static void cache_lookup_hit(void **state)
{
  (void)state;
  cache_init_once();
  g_ata_cache[0].block_lba = 8;
  g_ata_cache[0].drive     = 0;
  g_ata_cache[0].last_used = 1;
  ata_cache_entry_t *e     = cache_lookup(0, 8);
  assert_non_null(e);
  assert_int_equal(e->block_lba, 8);
}

static void cache_alloc_prefers_free_slot(void **state)
{
  (void)state;
  cache_init_once();
  ata_cache_entry_t *e = cache_alloc();
  assert_non_null(e);
  assert_int_equal(e->block_lba, CACHE_INVALID_LBA);
}

static void cache_alloc_evicts_lru_when_full(void **state)
{
  (void)state;
  cache_init_once();
  /* Fill all entries with different last_used values */
  for(int i = 0; i < CACHE_NUM_ENTRIES; i++) {
    g_ata_cache[i].block_lba = (u64)(i + 1);
    g_ata_cache[i].drive     = 0;
    g_ata_cache[i].last_used = (u64)(i + 1);
  }
  ata_cache_entry_t *e = cache_alloc();
  assert_non_null(e);
  /* Should evict entry with last_used=1 (oldest) */
  assert_int_equal(e->block_lba, 1);
}

static void cache_invalidate_range_invalidates_overlap(void **state)
{
  (void)state;
  cache_init_once();
  g_ata_cache[0].block_lba = 0;
  g_ata_cache[0].drive     = 0;
  /* Invalidate range overlapping block_lba=0 */
  cache_invalidate_range(0, 0, CACHE_BLOCK_SECTORS);
  assert_int_equal(g_ata_cache[0].block_lba, CACHE_INVALID_LBA);
}

static void cache_invalidate_range_skips_different_drive(void **state)
{
  (void)state;
  cache_init_once();
  g_ata_cache[0].block_lba = 0;
  g_ata_cache[0].drive     = 1; /* different drive */
  cache_invalidate_range(0, 0, CACHE_BLOCK_SECTORS);
  /* Should not be invalidated */
  assert_int_equal(g_ata_cache[0].block_lba, 0);
}

static void cache_invalidate_range_skips_non_overlapping(void **state)
{
  (void)state;
  cache_init_once();
  g_ata_cache[0].block_lba = 1000; /* far away */
  g_ata_cache[0].drive     = 0;
  cache_invalidate_range(0, 0, 1); /* only lba 0 */
  assert_int_equal(g_ata_cache[0].block_lba, 1000);
}

/* ata_irq */
static void ata_irq_clears_state(void **state)
{
  (void)state;
  channels[0].state  = ATA_STATE_PENDING;
  channels[0].waiter = NULL;
  ata_irq(0);
  assert_int_equal(channels[0].state, ATA_STATE_IDLE);
}

static void ata_irq_out_of_range_noop(void **state)
{
  (void)state;
  ata_channel_t before[2];
  memcpy(before, channels, sizeof(before));
  ata_irq(2);
  assert_memory_equal(channels, before, sizeof(before));
}

static void ata_irq_wakes_waiter(void **state)
{
  (void)state;
  static proc_t p;
  channels[0].state  = ATA_STATE_PENDING;
  channels[0].waiter = &p;
  ata_irq(0);
  assert_null(channels[0].waiter);
  assert_int_equal(channels[0].state, ATA_STATE_IDLE);
}

/* wait_irq with proc: proc_schedule simulates IRQ completing */
static void wait_irq_with_proc_completes(void **state)
{
  (void)state;
  g_has_proc  = true;
  u8 buf[512] = {0};
  /* ata_read will call ata_read_raw -> pio_read -> wait_irq with proc */
  assert_int_equal(ata_read(0, 0, 1, buf), 0);
}

/* ata_read with proc path also works for writes */
static void ata_write_with_proc(void **state)
{
  (void)state;
  g_has_proc  = true;
  u8 buf[512] = {0};
  assert_int_equal(ata_write(0, 0, 1, buf), 0);
}

/* LBA48: drive with lba48=true, high LBA triggers ext commands */
static void ata_read_lba48_path(void **state)
{
  (void)state;
  /* Force lba48 on drive 0 */
  drives[0].lba48   = true;
  drives[0].sectors = LBA28_LIMIT + 100;
  u8 buf[512]       = {0};
  /* Read at LBA28_LIMIT triggers LBA48 commands */
  assert_int_equal(ata_read(0, LBA28_LIMIT, 1, buf), 0);
  /* Restore */
  drives[0].lba48   = true; /* keep as detected */
  drives[0].sectors = 1000;
}

/* The drive never raises DRQ: the write gives up after its retries */
static void ata_write_pio_drq_fail(void **state)
{
  (void)state;
  g_no_drq    = true;
  u8 buf[512] = {0};
  assert_int_equal(ata_write(0, 0, 1, buf), -EIO);
}

static void channel_released_after_read(void **state)
{
  (void)state;
  u8 buf[512] = {0};
  assert_int_equal(ata_read(0, 0, 1, buf), 0);
  assert_false(channels[0].busy);
}

/* ata_read: last sector of the disk */
static void ata_read_partial_block_at_eof(void **state)
{
  (void)state;
  u8 buf[512] = {0};
  assert_int_equal(ata_read(0, 999, 1, buf), 0);
}

/* ata_read: cache hit on second read */
static void ata_read_cache_hit_on_second_read(void **state)
{
  (void)state;
  u8 buf1[512] = {0};
  u8 buf2[512] = {0};
  /* First read populates cache */
  assert_int_equal(ata_read(0, 0, 1, buf1), 0);
  /* Second read should hit cache */
  assert_int_equal(ata_read(0, 0, 1, buf2), 0);
}

static void ata_write_invalidates_cache(void **state)
{
  (void)state;
  u8 rbuf[512] = {0};
  u8 wbuf[512] = {1};
  ata_read(0, 0, 1, rbuf);
  assert_non_null(cache_lookup(0, 0));
  ata_write(0, 0, 1, wbuf);
  assert_null(cache_lookup(0, 0));
}

/* ata_init with PCI DMA: bar4 == 0 -> DMA disabled */
static void ata_init_dma_bar4_zero_disabled(void **state)
{
  (void)state;
  g_pci_found      = true;
  g_pci_dev.bar[4] = 0; /* bar4 & 0xFFFC = 0 -> BAR4 invalid */
  ata_init();           /* calls init_dma internally */
  assert_false(channels[0].dma_ok);
  g_pci_found = false;
}

/* Bit 0 of BAR4 marks an I/O port, it is not part of the address */
static void ata_init_dma_success(void **state)
{
  (void)state;
  g_pci_found      = true;
  g_pci_dev.bar[4] = 0xC001;
  ata_init();
  assert_true(channels[0].dma_ok);
  assert_int_equal(channels[0].bmi, 0xC000);
  assert_int_equal(channels[1].bmi, 0xC008);
}

/* dma_transfer: count > DMA_MAX_SECTORS -> -EINVAL */
static void dma_transfer_too_many_sectors(void **state)
{
  (void)state;
  /* DMA_MAX_SECTORS = 128 */
  u8 buf[512] = {0};
  /* Ensure DMA enabled */
  channels[0].dma_ok = true;
  drives[0].dma      = true;
  i64 r = dma_transfer(&drives[0], 0, 200, buf, false); /* 200 > 128 */
  assert_int_equal(r, -EINVAL);
  channels[0].dma_ok = false;
  drives[0].dma      = false;
}

/* dma_transfer: bounce_virt == NULL -> -ENOMEM */
static void dma_transfer_no_bounce_enomem(void **state)
{
  (void)state;
  u8 buf[512]        = {0};
  channels[0].dma_ok = true;
  drives[0].dma      = true;
  void *saved        = bounce_virt[0];
  bounce_virt[0]     = NULL; /* no bounce buffer */
  i64 r              = dma_transfer(&drives[0], 0, 1, buf, false);
  assert_int_equal(r, -ENOMEM);
  bounce_virt[0]     = saved;
  channels[0].dma_ok = false;
  drives[0].dma      = false;
}

/* Without a process, the end of the transfer is polled */
static void dma_transfer_success_read(void **state)
{
  (void)state;
  static u8  fake_bounce[65536];
  static u64 fake_prdt[2];
  channels[0].dma_ok    = true;
  channels[0].bmi       = 0x10;
  channels[0].prdt      = (void *)fake_prdt;
  channels[0].prdt_phys = 0x1000;
  bounce_virt[0]        = fake_bounce;
  bounce_phys[0]        = 0x2000;
  drives[0].dma         = true;
  memset(fake_bounce, 0x5A, sizeof(fake_bounce));

  u8 buf[512] = {0};
  assert_int_equal(dma_transfer(&drives[0], 0, 1, buf, false), 0);
  assert_memory_equal(buf, fake_bounce, sizeof(buf));

  drives[0].dma  = false;
  bounce_virt[0] = NULL;
}

/* With a process, both directions go through the bounce buffer */
static void ata_read_write_with_dma(void **state)
{
  (void)state;
  static u8  fake_bounce[65536];
  static u64 fake_prdt[2];
  channels[0].dma_ok    = true;
  channels[0].bmi       = 0x10;
  channels[0].prdt      = (void *)fake_prdt;
  channels[0].prdt_phys = 0x1000;
  bounce_virt[0]        = fake_bounce;
  bounce_phys[0]        = 0x2000;
  drives[0].dma         = true;
  g_has_proc            = true;
  memset(fake_bounce, 0x5A, sizeof(fake_bounce));

  u8 rbuf[512] = {0};
  assert_int_equal(ata_read(0, 0, 1, rbuf), 0);
  assert_memory_equal(rbuf, fake_bounce, sizeof(rbuf));

  u8 wbuf[512];
  memset(wbuf, 0xA5, sizeof(wbuf));
  assert_int_equal(ata_write(0, 0, 1, wbuf), 0);
  assert_memory_equal(fake_bounce, wbuf, sizeof(wbuf));

  drives[0].dma  = false;
  bounce_virt[0] = NULL;
}

/* wait_irq with proc: deadline exceeded -> ETIMEDOUT */
static void wait_irq_with_proc_deadline_timeout(void **state)
{
  (void)state;
  g_has_proc         = true;
  g_advance_ticks    = true; /* proc_schedule advances ticks past deadline */
  channels[0].waiter = &g_cur_proc;
  channels[0].state  = ATA_STATE_PENDING;
  channels[0].dma_ok = false;
  g_ticks            = 0;
  i64 r              = wait_irq(&channels[0]);
  assert_int_equal(r, -ETIMEDOUT);
  channels[0].waiter = NULL;
  g_has_proc         = false;
  g_advance_ticks    = false;
  g_ticks            = 0;
}

/* A CD drive is recognized by its signature and refused by ata_read */
static void ata_identify_atapi_detected(void **state)
{
  (void)state;
  assert_false(drives[0].atapi);
  g_atapi = true;
  ata_init();
  assert_true(drives[0].atapi);

  u8 buf[512];
  assert_int_equal(ata_read(0, 0, 1, buf), -ENODEV);
  drives[0].atapi = false;
}

/* wait_irq: no proc, status without BSY -> returns 0 immediately */
static void wait_irq_no_proc_ready(void **state)
{
  (void)state;
  /* channel 0 waiter = NULL (no proc set up), status = 0x40 (READY, no BSY) */
  g_has_proc         = false;
  channels[0].waiter = NULL;
  channels[0].state  = ATA_STATE_PENDING;
  ata_status         = 0x40; /* READY, no ERR, no BSY */
  /* wait_irq polls alt_status; with no BSY it returns 0 */
  i64 r = wait_irq(&channels[0]);
  assert_int_equal(r, 0);
}

/* wait_irq: no proc, ERR bit set -> returns -EIO */
static void wait_irq_no_proc_error(void **state)
{
  (void)state;
  g_has_proc         = false;
  channels[0].waiter = NULL;
  channels[0].state  = ATA_STATE_PENDING;
  ata_status         = 0x40 | 0x01; /* READY | ERR */
  i64 r              = wait_irq(&channels[0]);
  assert_int_equal(r, -EIO);
  ata_status = 0x40;
}

/* wait_irq: no proc, BSY always set -> ETIMEDOUT */
static void wait_irq_no_proc_timeout(void **state)
{
  (void)state;
  g_has_proc         = false;
  channels[0].waiter = NULL;
  channels[0].state  = ATA_STATE_PENDING;
  ata_status         = 0x40 | 0x80; /* READY | BSY - never clears */
  i64 r              = wait_irq(&channels[0]);
  assert_int_equal(r, -ETIMEDOUT);
  ata_status = 0x40;
}

/* ata_irq: with dma_ok=true -> reads BMI_STATUS */
static void ata_irq_with_dma_ok(void **state)
{
  (void)state;
  channels[0].dma_ok = true;
  channels[0].bmi    = 0x10; /* fake BMI base */
  channels[0].state  = ATA_STATE_PENDING;
  channels[0].waiter = NULL;
  ata_irq(0);
  assert_int_equal(channels[0].state, ATA_STATE_IDLE);
  channels[0].dma_ok = false;
}

/* ata_irq_primary / ata_irq_secondary: call through stubs */
static void ata_irq_primary_calls_channel0(void **state)
{
  (void)state;
  channels[0].state  = ATA_STATE_PENDING;
  channels[0].waiter = NULL;
  ata_irq_primary(14);
  assert_int_equal(channels[0].state, ATA_STATE_IDLE);
}

static void ata_irq_secondary_calls_channel1(void **state)
{
  (void)state;
  channels[1].state  = ATA_STATE_PENDING;
  channels[1].waiter = NULL;
  ata_irq_secondary(15);
  assert_int_equal(channels[1].state, ATA_STATE_IDLE);
}

/* pio_write: LBA48 path (lba >= LBA28_LIMIT) */
static void pio_write_lba48_path(void **state)
{
  (void)state;
  /* Drive 0 has lba48=true from init. Use LBA >= LBA28_LIMIT */
  drives[0].lba48   = true;
  drives[0].sectors = (u64)LBA28_LIMIT + 100;
  u8 buf[512]       = {0};
  /* ata_write dispatches to pio_write; LBA28_LIMIT = 0x10000000 */
  i64 r = ata_write(0, LBA28_LIMIT + 1, 1, buf);
  /* Should succeed (outb sets DRQ, wait_irq polls and returns 0) */
  assert_int_equal(r, 0);
  drives[0].sectors = 1000; /* restore */
}

/* The drive supports DMA but its channel does not */
static void ata_read_falls_back_to_pio(void **state)
{
  (void)state;
  g_has_proc    = true;
  drives[0].dma = true;
  u8 buf[512]   = {0};
  assert_int_equal(ata_read(0, 0, 1, buf), 0);
  drives[0].dma = false;
}

static void cache_partial_block_zeroes_tail(void **state)
{
  (void)state;
  drives[0].sectors = 995; /* the block at 992 has 3 sectors left */
  memset(g_ata_cache[0].data, 0xFF, CACHE_BLOCK_BYTES);
  u8 buf[512];
  assert_int_equal(ata_read(0, 992, 1, buf), 0);

  const ata_cache_entry_t *e = cache_lookup(0, 992);
  assert_non_null(e);
  for(u32 i = 3 * 512; i < CACHE_BLOCK_BYTES; i++)
    assert_int_equal(e->data[i], 0);
  drives[0].sectors = 1000;
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup(test_ata_init, setup),
      cmocka_unit_test_setup(test_ata_read, setup),
      cmocka_unit_test_setup(test_stream_read, setup),
      cmocka_unit_test_setup(test_ata_write, setup),
      /* trim_string */
      cmocka_unit_test(trim_string_trailing_spaces),
      cmocka_unit_test(trim_string_all_spaces),
      cmocka_unit_test(trim_string_no_trailing),
      cmocka_unit_test(trim_string_null_bytes),
      /* ata_read error paths */
      cmocka_unit_test_setup(ata_read_bad_drive_einval, setup),
      cmocka_unit_test_setup(ata_read_null_buf_einval, setup),
      cmocka_unit_test_setup(ata_read_zero_count_einval, setup),
      cmocka_unit_test_setup(ata_read_lba_beyond_sectors_einval, setup),
      cmocka_unit_test_setup(ata_read_drive_not_present_enodev, setup),
      /* ata_write error paths */
      cmocka_unit_test_setup(ata_write_bad_drive_einval, setup),
      cmocka_unit_test_setup(ata_write_null_buf_einval, setup),
      cmocka_unit_test_setup(ata_write_zero_count_einval, setup),
      cmocka_unit_test_setup(ata_write_lba_beyond_sectors_einval, setup),
      cmocka_unit_test_setup(ata_write_drive_not_present_enodev, setup),
      cmocka_unit_test_setup(ata_get_drive_secondary_null, setup),
      /* cache */
      cmocka_unit_test_setup(cache_init_once_idempotent, setup),
      cmocka_unit_test_setup(cache_lookup_miss, setup),
      cmocka_unit_test_setup(cache_lookup_hit, setup),
      cmocka_unit_test_setup(cache_alloc_prefers_free_slot, setup),
      cmocka_unit_test_setup(cache_alloc_evicts_lru_when_full, setup),
      cmocka_unit_test_setup(cache_invalidate_range_invalidates_overlap, setup),
      cmocka_unit_test_setup(
          cache_invalidate_range_skips_different_drive, setup
      ),
      cmocka_unit_test_setup(
          cache_invalidate_range_skips_non_overlapping, setup
      ),
      /* ata_irq */
      cmocka_unit_test_setup(ata_irq_clears_state, setup),
      cmocka_unit_test_setup(ata_irq_out_of_range_noop, setup),
      cmocka_unit_test_setup(ata_irq_wakes_waiter, setup),
      /* cache integration */
      cmocka_unit_test_setup(ata_read_cache_hit_on_second_read, setup),
      cmocka_unit_test_setup(ata_write_invalidates_cache, setup),
      /* wait_irq + proc paths */
      cmocka_unit_test_setup(wait_irq_with_proc_completes, setup),
      cmocka_unit_test_setup(ata_write_with_proc, setup),
      /* LBA48 path */
      cmocka_unit_test_setup(ata_read_lba48_path, setup),
      cmocka_unit_test_setup(ata_write_pio_drq_fail, setup),
      cmocka_unit_test_setup(channel_released_after_read, setup),
      cmocka_unit_test_setup(ata_read_partial_block_at_eof, setup),
      /* DMA / ata_init_dma paths */
      cmocka_unit_test_setup(ata_init_dma_bar4_zero_disabled, setup),
      cmocka_unit_test_setup(ata_init_dma_success, setup),
      cmocka_unit_test_setup(dma_transfer_success_read, setup),
      cmocka_unit_test_setup(dma_transfer_too_many_sectors, setup),
      cmocka_unit_test_setup(dma_transfer_no_bounce_enomem, setup),
      cmocka_unit_test_setup(ata_read_write_with_dma, setup),
      /* wait_irq with proc deadline paths */
      cmocka_unit_test_setup(wait_irq_with_proc_deadline_timeout, setup),
      cmocka_unit_test_setup(ata_identify_atapi_detected, setup),
      cmocka_unit_test_setup(wait_irq_no_proc_ready, setup),
      cmocka_unit_test_setup(wait_irq_no_proc_error, setup),
      cmocka_unit_test_setup(wait_irq_no_proc_timeout, setup),
      cmocka_unit_test_setup(ata_irq_with_dma_ok, setup),
      cmocka_unit_test_setup(ata_irq_primary_calls_channel0, setup),
      cmocka_unit_test_setup(ata_irq_secondary_calls_channel1, setup),
      cmocka_unit_test_setup(pio_write_lba48_path, setup),
      cmocka_unit_test_setup(ata_read_falls_back_to_pio, setup),
      cmocka_unit_test_setup(cache_partial_block_zeroes_tail, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}

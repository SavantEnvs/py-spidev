/*
 * fake_spi.c — a loopback SPI device for spidev_module.c (no real /dev/spidevX.Y exists in the
 * container). Linked with -Wl,--wrap=ioctl,--wrap=open,--wrap=open64, so only the module's own libc calls are
 * redirected (libpython is a shared library and keeps the real ones):
 *   open("/dev/spidev*")   -> /dev/zero (writes succeed, reads return zeros)
 *   SPI_IOC_{RD,WR}_*      -> stored in static state, so setters' write-then-read-back checks pass
 *   SPI_IOC_MESSAGE(n)     -> each transfer copies tx_buf into rx_buf (zero-fills rx with no tx),
 *                             like a MOSI->MISO loopback; a 0-size (overflowed) request is -EINVAL,
 *                             as in the kernel.
 * This mocks the environment (syscalls), it does not replace any project code.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>
#include "fake_spi.h"

int __real_ioctl(int fd, unsigned long req, ...);
int __real_open(const char *path, int flags, ...);
int __real_open64(const char *path, int flags, ...);

static uint32_t fake_mode;
static uint8_t fake_bits;
static uint32_t fake_speed;

void fake_spi_reset(void) {
  fake_mode = 0;
  fake_bits = 8;
  fake_speed = FAKE_SPI_DEFAULT_SPEED;
}

static const char *redirect(const char *path) {
  return (path && strncmp(path, "/dev/spidev", 11) == 0) ? "/dev/zero" : path;
}

static mode_t open_mode(int flags, va_list ap) {
  return (flags & (O_CREAT | O_TMPFILE)) ? va_arg(ap, mode_t) : 0;
}

/* Python.h sets _FILE_OFFSET_BITS=64, so the module's open() may resolve to open64(). */
int __wrap_open(const char *path, int flags, ...) {
  va_list ap;
  va_start(ap, flags);
  mode_t m = open_mode(flags, ap);
  va_end(ap);
  return __real_open(redirect(path), flags, m);
}

int __wrap_open64(const char *path, int flags, ...) {
  va_list ap;
  va_start(ap, flags);
  mode_t m = open_mode(flags, ap);
  va_end(ap);
  return __real_open64(redirect(path), flags, m);
}

int __wrap_ioctl(int fd, unsigned long req, ...) {
  va_list ap;
  va_start(ap, req);
  void *arg = va_arg(ap, void *);
  va_end(ap);
  if (_IOC_TYPE(req) != SPI_IOC_MAGIC)
    return __real_ioctl(fd, req, arg);
  if (fd < 0) {
    errno = EBADF;
    return -1;
  }
  switch (req) {
  case SPI_IOC_RD_MODE32: *(uint32_t *)arg = fake_mode; return 0;
  case SPI_IOC_WR_MODE32: fake_mode = *(uint32_t *)arg; return 0;
  case SPI_IOC_RD_MODE: *(uint8_t *)arg = (uint8_t)fake_mode; return 0;
  case SPI_IOC_WR_MODE: fake_mode = (fake_mode & ~0xffu) | *(uint8_t *)arg; return 0;
  case SPI_IOC_RD_BITS_PER_WORD: *(uint8_t *)arg = fake_bits; return 0;
  case SPI_IOC_WR_BITS_PER_WORD: fake_bits = *(uint8_t *)arg; return 0;
  case SPI_IOC_RD_MAX_SPEED_HZ: *(uint32_t *)arg = fake_speed; return 0;
  case SPI_IOC_WR_MAX_SPEED_HZ: fake_speed = *(uint32_t *)arg; return 0;
  default: break;
  }
  if (_IOC_NR(req) == 0 && _IOC_DIR(req) == _IOC_WRITE) {
    size_t size = _IOC_SIZE(req);
    if (size == 0 || size % sizeof(struct spi_ioc_transfer)) {
      errno = EINVAL;
      return -1;
    }
    size_t n = size / sizeof(struct spi_ioc_transfer);
    struct spi_ioc_transfer *x = arg;
    int total = 0;
    for (size_t i = 0; i < n; i++) {
      uint8_t *tx = (uint8_t *)(uintptr_t)x[i].tx_buf;
      uint8_t *rx = (uint8_t *)(uintptr_t)x[i].rx_buf;
      if (rx && tx)
        memmove(rx, tx, x[i].len);
      else if (rx)
        memset(rx, 0, x[i].len);
      else if (tx && x[i].len) {
        volatile uint8_t sink = 0;
        for (uint32_t j = 0; j < x[i].len; j++) sink ^= tx[j];  /* the device reads every tx byte */
        (void)sink;
      }
      total += x[i].len;
    }
    return total;
  }
  errno = ENOTTY;
  return -1;
}

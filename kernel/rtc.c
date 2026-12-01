// Драйвер часов реального времени Goldfish RTC (QEMU virt).
// Регистры устройства отображены по адресу RTC0:
//   RTC_TIME_LOW  (+0): чтение защёлкивает текущее время в устройстве
//                       и возвращает младшие 32 бита (наносекунды с эпохи);
//   RTC_TIME_HIGH (+4): возвращает старшие 32 бита защёлкнутого времени.
// Чтение файла устройства ровно 8 байтов возвращает uint64 - число
// наносекунд с 1 января 1970. Запись запрещена.
#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "defs.h"

#define RTC_TIME_LOW  0x00
#define RTC_TIME_HIGH 0x04

// регистры устройства (32-битные, MMIO - обязательно volatile)
#define RtcReg(reg) (*(volatile uint32 *)(RTC0 + (reg)))

static struct spinlock rtclock;

void
rtcinit(void)
{
  initlock(&rtclock, "rtc");
  devsw[RTC].read = rtcread;
  devsw[RTC].write = rtcwrite;
}

// Считать 64-битное значение времени. Порядок строго: сначала LOW,
// затем HIGH; последовательности разных ядер сериализуются спинлоком.
// На случай переноса через границу 2^32 нс (~4.3 сек) LOW перечитывается:
// если новое LOW меньше прежнего, время "перекатилось" - повторяем всё.
uint64
rtcnow(void)
{
  uint32 lo1, hi, lo2;

  acquire(&rtclock);
  do {
    lo1 = RtcReg(RTC_TIME_LOW);
    hi = RtcReg(RTC_TIME_HIGH);
    lo2 = RtcReg(RTC_TIME_LOW);
  } while (lo2 < lo1);
  release(&rtclock);

  return ((uint64)hi << 32) | lo2;
}

int
rtcread(int minor, int user_dst, uint64 dst, int n)
{
  uint64 t;

  (void)minor;
  if (n != sizeof(t))
    return -1;
  t = rtcnow();
  if (either_copyout(user_dst, dst, &t, sizeof(t)) < 0)
    return -1;
  return sizeof(t);
}

int
rtcwrite(int minor, int user_src, uint64 src, int n)
{
  (void)minor;
  (void)user_src;
  (void)src;
  (void)n;
  return -1; // запись в часы не допускается
}

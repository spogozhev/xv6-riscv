// Драйвер псевдоустройств null / zero / nullstat.
// Один старший номер (PSEUDO), три младших:
//   M_NULL     (null)     - чтение всегда EOF, запись отбрасывается;
//   M_ZERO     (zero)     - чтение возвращает нулевые байты, запись - ошибка;
//   M_NULLSTAT (nullstat) - запись отбрасывается, но считает суммарное
//                           число байтов; чтение ровно 8 байтов возвращает
//                           счётчик (uint64), иное количество - ошибка.
#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "defs.h"

// счётчик записанных в nullstat байтов (защищён от конкуретного доступа)
static struct {
  struct spinlock lock;
  uint64 count;
} nullstat;

void
nullinit(void)
{
  initlock(&nullstat.lock, "nullstat");
  devsw[PSEUDO].read = pseudoread;
  devsw[PSEUDO].write = pseudowrite;
}

// null: EOF; zero: нулевые байты; nullstat: счётчик (ровно 8 байтов)
int
pseudoread(int minor, int user_dst, uint64 dst, int n)
{
  uint64 v;
  int tot, chunk;
  static char zeros[64]; // нули, драйвер их не изменяет

  switch (minor) {
  case M_NULL:
    return 0; // конец файла

  case M_ZERO:
    for (tot = 0; tot < n; tot += chunk) {
      chunk = n - tot;
      if (chunk > sizeof(zeros))
        chunk = sizeof(zeros);
      if (either_copyout(user_dst, dst + tot, zeros, chunk) < 0)
        return tot > 0 ? tot : -1;
    }
    return n;

  case M_NULLSTAT:
    if (n != sizeof(v))
      return -1;
    acquire(&nullstat.lock);
    v = nullstat.count;
    release(&nullstat.lock);
    if (either_copyout(user_dst, dst, &v, sizeof(v)) < 0)
      return -1;
    return sizeof(v);

  default:
    return -1;
  }
}

// null: успех без записи; zero: ошибка; nullstat: учёт количества байтов
int
pseudowrite(int minor, int user_src, uint64 src, int n)
{
  (void)user_src;
  (void)src;

  switch (minor) {
  case M_NULL:
    return n;

  case M_ZERO:
    return -1;

  case M_NULLSTAT:
    acquire(&nullstat.lock);
    nullstat.count += n;
    release(&nullstat.lock);
    return n;

  default:
    return -1;
  }
}

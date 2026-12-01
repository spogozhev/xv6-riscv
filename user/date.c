// date: показать показания часов RTC (файл устройства rtc,
// 8 байтов - число наносекунд с 1 января 1970) в виде
//   ДД.ММ.ГГГГ ЧЧ:ММ:СС.наносекунды
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/fcntl.h"

// печать v с ведущими нулями до w цифр
static void
pad(uint64 v, int w)
{
  char buf[20];
  int i = 0;

  do {
    buf[i++] = '0' + (v % 10);
    v /= 10;
  } while(v);
  while(i < w)
    buf[i++] = '0';
  while(i > 0)
    write(1, &buf[--i], 1);
}

int
main(int argc, char *argv[])
{
  union { char b[8]; uint64 raw; } u;
  long long ns;
  uint64 secs, frac, days, rem, y, m, d, hh, mm, ss;
  uint64 z, era, doe, yoe, doy, mp;
  int fd, r;

  (void)argc;
  (void)argv;

  if((fd = open("rtc", O_RDONLY)) < 0){
    fprintf(2, "date: cannot open rtc device\n");
    exit(1);
  }
  r = read(fd, u.b, sizeof(u.b));
  close(fd);
  if(r != sizeof(u.b)){
    fprintf(2, "date: read error (%d)\n", r);
    exit(1);
  }

  // RTC - знаковое число наносекунд с эпохи; до 1.1.1970 оно отрицательно
  ns = (long long)u.raw;
  if(ns < 0){
    printf("date: RTC time is before the Unix epoch (raw %lu)\n", u.raw);
    exit(1);
  }

  secs = ns / 1000000000;
  frac = ns % 1000000000;
  days = secs / 86400;
  rem = secs % 86400;
  hh = rem / 3600;
  mm = (rem % 3600) / 60;
  ss = rem % 60;

  // days -> календарная дата (алгоритм Howard Hinnant, civil_from_days)
  z = days + 719468;
  era = z / 146097;
  doe = z - era * 146097;                                  // [0, 146096]
  yoe = (doe - doe/1460 + doe/36524 - doe/146096) / 365;   // [0, 399]
  y = yoe + era * 400;
  doy = doe - (365*yoe + yoe/4 - yoe/100);                 // [0, 365]
  mp = (5*doy + 2)/153;                                    // [0, 11]
  d = doy - (153*mp+2)/5 + 1;                              // [1, 31]
  m = mp + (mp < 10 ? 3 : -9);                             // [1, 12]
  y += (m <= 2);

  pad(d, 2);
  write(1, ".", 1);
  pad(m, 2);
  write(1, ".", 1);
  pad(y, 4);
  write(1, " ", 1);
  pad(hh, 2);
  write(1, ":", 1);
  pad(mm, 2);
  write(1, ":", 1);
  pad(ss, 2);
  write(1, ".", 1);
  pad(frac, 9);
  write(1, "\n", 1);
  exit(0);
}

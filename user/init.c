// init: The initial user-level program

#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/spinlock.h"
#include "kernel/sleeplock.h"
#include "kernel/fs.h"
#include "kernel/file.h"
#include "user/user.h"
#include "kernel/fcntl.h"

char *argv[] = {"sh", 0};

// создать файл устройства, если он ещё не существует
// (повторный запуск без пересборки fs.img)
void
mkdevfile(char *name, int major, int minor)
{
  int fd = open(name, O_RDWR);
  if (fd < 0) {
    mknod(name, major, minor);
  } else {
    close(fd);
  }
}

int
main(void)
{
  int pid, wpid;

  if (open("console", O_RDWR) < 0) {
    mknod("console", CONSOLE, 0);
    open("console", O_RDWR);
  }
  dup(0); // stdout
  dup(0); // stderr

  // файлы псевдоустройств и RTC (создаются только при отсутствии)
  mkdevfile("null", PSEUDO, M_NULL);
  mkdevfile("zero", PSEUDO, M_ZERO);
  mkdevfile("nullstat", PSEUDO, M_NULLSTAT);
  mkdevfile("rtc", RTC, 0);

  for (;;) {
    printf("init: starting sh\n");
    pid = fork();
    if (pid < 0) {
      printf("init: fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      exec("sh", argv);
      printf("init: exec sh failed\n");
      exit(1);
    }

    for (;;) {
      // this call to wait() returns if the shell exits,
      // or if a parentless process exits.
      wpid = wait((int *)0);
      if (wpid == pid) {
        // the shell exited; restart it.
        break;
      } else if (wpid < 0) {
        printf("init: wait returned an error\n");
        exit(1);
      } else {
        // it was a parentless process; do nothing.
      }
    }
  }
}

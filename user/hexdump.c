// hexdump: вывести первые N байтов файла в виде hexdump.
//   $ hexdump 4 zero
//   00 00 00 00
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/fcntl.h"

#define MAXN 4096

static char digits[] = "0123456789abcdef";

int
main(int argc, char *argv[])
{
  char *buf;
  int n, fd, tot, r, i;

  if(argc != 3){
    fprintf(2, "usage: hexdump count file\n");
    exit(1);
  }
  n = atoi(argv[1]);
  if(n < 0 || n > MAXN){
    fprintf(2, "hexdump: count must be 0..%d\n", MAXN);
    exit(1);
  }

  // буфер в куче: страница стека xv6 слишком мала для buf[4096]
  if((buf = malloc(n)) == 0){
    fprintf(2, "hexdump: out of memory\n");
    exit(1);
  }

  if((fd = open(argv[2], O_RDONLY)) < 0){
    fprintf(2, "hexdump: cannot open %s\n", argv[2]);
    exit(1);
  }

  tot = 0;
  r = 0;
  while(tot < n && (r = read(fd, buf + tot, n - tot)) > 0)
    tot += r;
  close(fd);
  free(buf);
  if(tot < n && r < 0){
    printf("Read error\n");
    exit(1);
  }

  for(i = 0; i < tot; i++){
    char s[3];
    s[0] = digits[(uchar)buf[i] >> 4];
    s[1] = digits[buf[i] & 0xf];
    s[2] = i == tot - 1 ? '\n' : ' ';
    write(1, s, 3);
  }
  exit(0);
}

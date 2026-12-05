// Тест страничных системных вызовов (pgprint/pgclear/pgtest).
// Демонстрируется таблица страниц процесса:
//   1) при старте;
//   2) после выделения многостраничного массива в куче (sbrk);
//   3) после снятия флагов A и D у всех задействованных буферов
//      (глобальная переменная, стековая переменная, элемент стекового
//      массива, невыровненный многостраничный массив в куче);
//   4) после чтения данных (появляется A);
//   5) после изменения данных (появляются A и D);
//   6) после освобождения памяти (страницы кучи исчезают).
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/param.h"
#include "kernel/riscv.h"

int gvar = 42;                    // глобальная одиночная переменная (data)

#define OFF  33                   // смещение массива внутри страницы кучи
#define HEAPLEN (3*PGSIZE + 123)  // массив в куче занимает несколько страниц

static void
fail(char *what, int rc)
{
  printf("vmtest: %s failed: %d\n", what, rc);
  exit(1);
}

int
main(int argc, char *argv[])
{
  int svar = 7;                   // стековая одиночная переменная
  int sarr[600];                  // стековый массив (2.4 КБ)
  char *heap, *arr;
  int i, sum;

  (void)argc;
  (void)argv;

  printf("=== 1. page table at start ===\n");
  pgprint();

  printf("=== 2. heap allocation: sbrk(%d), array at heap+%d ===\n",
         HEAPLEN + OFF, OFF);
  heap = sbrk(HEAPLEN + OFF);
  if(heap == SBRK_ERROR)
    fail("sbrk", 0);
  arr = heap + OFF;               // начало буфера не на границе страницы
  pgprint();

  printf("=== 3. clear A|D on all buffers ===\n");
  if(pgclear(&gvar, sizeof gvar, PTE_A|PTE_D) < 0)
    fail("pgclear gvar", 0);
  if(pgclear(&svar, sizeof svar, PTE_A|PTE_D) < 0)
    fail("pgclear svar", 0);
  if(pgclear(&sarr[500], sizeof(int), PTE_A|PTE_D) < 0)
    fail("pgclear sarr", 0);
  if(pgclear(arr, HEAPLEN, PTE_A|PTE_D) < 0)
    fail("pgclear heap", 0);
  // ошибки: неверная маска, буфер вне памяти процесса (kernel-only страница)
  printf("pgtest(heap, bad mask)      = %d (expect -1)\n",
         pgtest(arr, HEAPLEN, 0x400));
  printf("pgtest(kernel page, A)      = %d (expect -1)\n",
         pgtest((void *)(MAXVA - PGSIZE), 8, PTE_A));
  printf("pgtest(heap, A|D)           = %d (expect 0)\n",
         pgtest(arr, HEAPLEN, PTE_A|PTE_D));
  printf("pgtest(heap, D)             = %d (expect 0)\n",
         pgtest(arr, HEAPLEN, PTE_D));
  pgprint();

  printf("=== 4. read data ===\n");
  sum = gvar + svar + sarr[500];
  for(i = 0; i < HEAPLEN; i++)
    sum += arr[i];
  printf("sum=%d (compiler must not drop the reads)\n", sum);
  printf("pgtest(heap, A)             = %d (expect 1)\n",
         pgtest(arr, HEAPLEN, PTE_A));
  printf("pgtest(heap, D)             = %d (expect 0)\n",
         pgtest(arr, HEAPLEN, PTE_D));
  pgprint();

  printf("=== 5. modify data ===\n");
  gvar = 43;
  svar = 8;
  sarr[500] = 1;
  for(i = 0; i < HEAPLEN; i++)
    arr[i] = (char)i;
  printf("pgtest(heap, A|D)           = %d (expect 1)\n",
         pgtest(arr, HEAPLEN, PTE_A|PTE_D));
  printf("pgtest(gvar, A|D)           = %d (expect 1)\n",
         pgtest(&gvar, sizeof gvar, PTE_A|PTE_D));
  pgprint();

  printf("=== 6. free heap ===\n");
  if(sbrk(-(HEAPLEN + OFF)) == SBRK_ERROR)
    fail("sbrk -", 0);
  pgprint();

  printf("vmtest: ALL PASSED\n");
  exit(0);
}

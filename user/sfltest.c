// Тест аллокатора (segregated free list, user/umalloc.c).
// Фаза 1: демо с включённым отладочным выводом (уровень 2: структура кучи
// И таблица страниц процесса после каждой операции) - видно выделение
// страниц системным вызовом sbrk, расщепление блоков, переиспользование,
// слияние и усечение кучи.
// Фаза 2: стресс на динамической структуре (односвязный список с блоками
// данных случайных размеров, включая большие >= PGSIZE): вставки/удаления
// в случайном порядке с проверкой содержимого; таблица страниц выводится
// в контрольных точках (начало / середина / конец); в конце куча обязана
// полностью вернуться к исходной границе.
// Фаза 3: те же операции стандартным аллокатором xv6 (K&R, kr_malloc)
// с таблицей страниц после каждой операции - контраст: K&R сразу
// забирает 16 страниц (64КБ) и никогда не возвращает их системе.
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define FAIL(msg) do { printf("sfltest: FAIL: %s\n", msg); exit(1); } while(0)

static uint rseed = 12345;

static uint
rnd(void)
{
  rseed = rseed*1664525u + 1013904223u;
  return rseed >> 8;
}

static void
fill(void *p, uint len, uint pat)
{
  uchar *c = p;
  uint i;
  for(i = 0; i < len; i++)
    c[i] = (uchar)(pat + i);
}

static void
check(void *p, uint len, uint pat, char *what)
{
  uchar *c = p;
  uint i;
  for(i = 0; i < len; i++){
    if(c[i] != (uchar)(pat + i)){
      printf("sfltest: corruption in %s at +%d: %d != %d\n",
             what, i, c[i], (pat + i) & 0xff);
      FAIL("data corrupted");
    }
  }
}

// ---------- фаза 1: демо SFL с отладочным выводом ----------
static void
demo(void)
{
  char *base, *a, *b, *c, *d, *e, *z;

  base = sbrk(0);
  printf("--- SFL demo: heap + page table after each op ---\n");
  mallocsetdebug(2);   // 1 = дамп кучи, 2 = + таблица страниц

  a = malloc(16);            // создать кучу (1 страница), расщепить
  b = malloc(50);            // из хвостового свободного блока
  c = malloc(1000);
  d = malloc(5000);          // большой блок: 2 страницы
  free(b);                   // дыра
  e = malloc(60);            // переиспользование
  z = malloc(0);             // минимальный блок
  free(a);                   // слияние соседних свободных блоков
  free(z);
  free(e);
  free(c);
  free(d);                   // большой блок у верха - усечение кучи

  mallocsetdebug(0);
  if(sbrk(0) != base)
    FAIL("demo: heap did not shrink back to base");
  printf("--- SFL demo done, brk back to base %p ---\n", base);
}

// ---------- фаза 2: стресс на связном списке ----------
struct node {
  struct node *next;
  uint id;
  uint len;
  char *data;
};

static void
stress(void)
{
  struct node *head, *n, *prev;
  char *base;
  uint alive, peak, total, ops;

  head = 0;
  alive = 0;
  peak = 0;
  total = 0;
  base = sbrk(0);
  printf("--- SFL stress: page table before ---\n");
  vmprint();

  for(ops = 0; ops < 300; ops++){
    if(rnd() % 3 == 2 && alive > 0){
      // удалить случайный узел, проверив его данные
      uint k = rnd() % alive;
      n = head;
      prev = 0;
      while(k--){
        prev = n;
        n = n->next;
      }
      check(n->data, n->len, n->id, "list node");
      if(prev)
        prev->next = n->next;
      else
        head = n->next;
      free(n->data);
      free(n);
      alive--;
    } else {
      // вставить узел с блоком данных случайного размера
      uint len;
      if(alive >= 80)
        continue;
      len = rnd() % 3000;
      if(rnd() % 7 == 0)
        len += 5000 + rnd() % 20000;   // большие блоки >= PGSIZE
      n = malloc(sizeof(struct node));
      if(n == 0)
        FAIL("malloc node");
      n->data = malloc(len ? len : 1);
      if(n->data == 0)
        FAIL("malloc data");
      n->id = ops;
      n->len = len;
      fill(n->data, len ? len : 1, ops);
      n->next = head;
      head = n;
      alive++;
      total += len;
      if(alive > peak)
        peak = alive;
    }
    if(ops == 150){
      printf("--- SFL stress: page table in the middle (%d ops, %d nodes alive) ---\n",
             ops + 1, alive);
      vmprint();
    }
  }
  // финальная проверка и освобождение всего
  while(head){
    n = head;
    head = n->next;
    check(n->data, n->len, n->id, "final list node");
    free(n->data);
    free(n);
  }

  if(sbrk(0) != base)
    FAIL("stress: heap did not shrink back to base");
  printf("--- SFL stress: page table after full free ---\n");
  vmprint();
  printf("sfltest: stress PASS: %d ops, %d nodes peak, %d bytes through malloc, brk back to %p\n",
         ops, peak, (int)total, base);
}

// ---------- фаза 3: стандартный аллокатор xv6 (K&R) ----------
static void
kr_demo(void)
{
  char *base, *a, *b, *c;

  base = sbrk(0);
  printf("--- K&R (stock xv6) allocator: page table after each op ---\n");
  a = kr_malloc(16);   // morecore: сразу +16 страниц (64КБ)
  vmprint();
  b = kr_malloc(50);   // страниц больше не требуется
  vmprint();
  c = kr_malloc(1000);
  vmprint();
  kr_free(a);
  kr_free(b);
  kr_free(c);
  vmprint();
  printf("--- K&R done: brk %p -> %p (память системе не возвращается) ---\n",
         base, sbrk(0));
}

int
main(int argc, char *argv[])
{
  (void)argc;
  (void)argv;

  printf("sfltest: initial page table\n");
  vmprint();
  demo();
  stress();
  kr_demo();
  printf("sfltest: ALL PASSED\n");
  exit(0);
}

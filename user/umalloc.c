// Выделитель памяти user-пространства на основе сегрегированных списков
// свободных блоков (Segregated Free List) - замена аллокатора K&R.
//
// Устройство блока (размеры кратны 8, MINBS - минимальный блок):
//   +--------+-----------------------------+--------+
//   | hdr 8B |        payload              | ftr 8B |
//   +--------+-----------------------------+--------+
// Заголовок (uint64): бит 0 - "занят", биты 3.. - размер блока,
// старшие биты (с 36-го) - запрошенный размер (для статистики утилизации).
// Концевик (boundary tag): размер | бит "занят" - нужен для слияния
// с предыдущим блоком при free (у занятых блоков концевик тоже есть).
// Свободный блок хранит в payload ссылки prev/next своего списка.
//
// Корзины (классы размеров блоков): [32,64) [64,128) [128,256) [256,512)
// [512,1024) [1024,2048) [2048,4096) и bin7 - "большие" блоки >= PGSIZE.
// Поиск - first fit от своего класса вверх; большие блоки ищутся только
// в bin7. У малых запросов куча расширяется страницами (PGSIZE), у больших -
// ближайшим большим числом страниц. Освобождение: слияние с соседями,
// затем, если свободный блок дошёл до верхней границы кучи, brk
// уменьшается на целое число страниц (sbrk(-N*PGSIZE)).
//
// malloc/free - не системные вызовы: память берётся системным вызовом
// sbrk, сдвигающим границу сегмента данных (возвращает старую границу
// или SBRK_ERROR).
//
// Отладка: mallocsetdebug(уровень) - бит 0 (1): дамп структуры кучи после
// каждой операции; бит 1 (2): дополнительно таблица страниц процесса
// (системный вызов vmprint) - видно, как sbrk отображает новые страницы.
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/param.h"
#include "kernel/riscv.h"   // PGSIZE

#define WSIZE     8            // размер заголовка/концевика
#define MINBS     (4*WSIZE)    // минимальный блок: hdr + 2 ссылки + ftr
#define NBINS     8            // число корзин (последняя - >= PGSIZE)
#define ALLOC_BIT 1UL
#define REQ_SHIFT 36           // запрошенный размер в старших битах заголовка
#define SIZE_MASK ((((uint64)1 << REQ_SHIFT) - 1) & ~7UL) // размер: биты 3..35
#define MAXCHUNK  0x40000000UL // 1GB: защита от переполнения int в sbrk

struct freenode {
  struct freenode *next;
  struct freenode *prev;
};

static struct freenode bins[NBINS]; // головные сентинелы списков
static int bins_ready;
static char *heap_lo;               // нижняя граница кучи
static char *heap_hi;               // верхняя граница кучи (текущий brk)
static uint64 bytes_req;            // суммарный запрошенный размер
static int mdebug;

#define HDR(bp)     (*(uint64 *)(bp))
#define BSIZE(bp)   (HDR(bp) & SIZE_MASK)
#define BALLOC(bp)  (HDR(bp) & ALLOC_BIT)
#define BREQ(bp)    (HDR(bp) >> REQ_SHIFT)
#define BFTR(bp)    (*(uint64 *)((bp) + BSIZE(bp) - WSIZE))
#define PAYLOAD(bp) ((void *)((bp) + WSIZE))

static void
bins_init(void)
{
  int i;
  if(bins_ready)
    return;
  for(i = 0; i < NBINS; i++)
    bins[i].next = bins[i].prev = &bins[i];
  bins_ready = 1;
}

// Класс блока по размеру: bin0=[32,64) ... bin6=[2048,4096), bin7=[4096,inf)
static int
class_of(uint64 sz)
{
  int i;
  for(i = 0; i < NBINS-1; i++)
    if(sz < (64UL << i))
      return i;
  return NBINS-1;
}

static void
insert_bin(char *bp)
{
  struct freenode *n = (struct freenode *)PAYLOAD(bp);
  struct freenode *b = &bins[class_of(BSIZE(bp))];
  n->prev = b;
  n->next = b->next;
  b->next->prev = n;
  b->next = n;
}

static void
unlink_bin(char *bp)
{
  struct freenode *n = (struct freenode *)PAYLOAD(bp);
  n->prev->next = n->next;
  n->next->prev = n->prev;
}

static void
setfree(char *bp, uint64 sz)
{
  HDR(bp) = sz;
  *(uint64 *)(bp + sz - WSIZE) = sz;
}

// Расширить кучу через sbrk на bytes (кратно PGSIZE).
// Возвращает начало нового участка или 0 при ошибке.
static char *
extend_heap(uint64 bytes)
{
  char *p, *lo;

  if(bytes > MAXCHUNK)
    return 0;
  p = sbrk((int)bytes);
  if(p == SBRK_ERROR)
    return 0;
  lo = p;
  if(heap_lo == 0){
    // выравниваем нижнюю границу кучи на 8
    lo = (char *)(((uint64)p + 7) & ~7UL);
    heap_lo = lo;
  }
  heap_hi = p + bytes;
  return lo;
}

// Найти свободный блок размера >= asize: first fit от своего класса
// вверх; большие запросы (>= PGSIZE) ищутся только в bin7.
static char *
find_block(uint64 asize)
{
  int i, i0, last;
  struct freenode *n;

  bins_init();
  i0 = class_of(asize);
  last = (asize >= PGSIZE) ? NBINS-1 : NBINS-2;
  for(i = i0; i <= last; i++){
    for(n = bins[i].next; n != &bins[i]; n = n->next){
      char *bp = (char *)n - WSIZE;
      if(BSIZE(bp) >= asize)
        return bp;
    }
  }
  return 0;
}

// Занять блок bp (уже вынут из корзины) под запрос asize,
// при возможности отщепив остаток в свободный блок.
static void
place(char *bp, uint64 asize, uint req)
{
  uint64 sz = BSIZE(bp);

  if(sz - asize >= MINBS){
    char *rp = bp + asize;
    setfree(rp, sz - asize);
    insert_bin(rp);
    sz = asize;
  }
  HDR(bp) = ((uint64)req << REQ_SHIFT) | sz | ALLOC_BIT;
  *(uint64 *)(bp + sz - WSIZE) = sz | ALLOC_BIT;
}

// Отладочный вывод структуры кучи: границы, список всех блоков,
// содержимое непустых корзин, утилизация (запрошено/выделено).
static void
heapdump(char *op)
{
  char *bp;
  struct freenode *n;
  int i, nb;
  uint64 total = heap_hi - heap_lo;

  printf("== heap after %s ==\n", op);
  if(heap_lo == 0){
    printf("  (heap empty)\n");
    return;
  }
  printf("  lo=%p hi=%p total=%d req=%d used=%d%%\n",
         heap_lo, heap_hi, (int)total, (int)bytes_req,
         total ? (int)(bytes_req*100/total) : 0);
  nb = 0;
  for(bp = heap_lo; bp < heap_hi; bp += BSIZE(bp)){
    uint64 sz = BSIZE(bp);
    printf("  %p size=%d %s", bp, (int)sz, BALLOC(bp) ? "alloc" : "FREE");
    if(BALLOC(bp))
      printf(" req=%d", (int)BREQ(bp));
    printf("\n");
    if(++nb > 200){
      printf("  ... (too many blocks)\n");
      break;
    }
    if(sz < MINBS || (sz & 7)){
      printf("  !! corrupted block header, stop walk\n");
      break;
    }
  }
  for(i = 0; i < NBINS; i++){
    if(bins[i].next == &bins[i])
      continue;
    printf("  bin%d:", i);
    for(n = bins[i].next; n != &bins[i]; n = n->next)
      printf(" %p(%d)", (char *)n - WSIZE, (int)BSIZE((char *)n - WSIZE));
    printf("\n");
  }
}

void
mallocsetdebug(int on)
{
  bins_init();
  mdebug = on;
  if(mdebug & 1)
    heapdump("debug enabled");
}

// brk мог быть сдвинут напрямую (мимо аллокатора): синхронизируем границы
// и корзины. Вызывается на каждом malloc; в норме sbrk(0) ничего не меняет.
static void
resync_brk(void)
{
  char *cur = sbrk(0);
  int i;
  struct freenode *n;

  if(cur == SBRK_ERROR || heap_lo == 0)
    return;
  if(cur < heap_lo){
    // вся куча исчезла (brk ушёл ниже её начала) - начинаем заново
    heap_lo = heap_hi = 0;
    for(i = 0; i < NBINS; i++)
      bins[i].next = bins[i].prev = &bins[i];
  } else if(cur < heap_hi){
    // кучу укоротили: выкидываем из корзин блоки, попавшие за границу
    heap_hi = cur;
    for(i = 0; i < NBINS; i++){
      for(n = bins[i].next; n != &bins[i]; ){
        struct freenode *next = n->next;
        char *bp = (char *)n - WSIZE;
        if(bp + BSIZE(bp) > cur)
          unlink_bin(bp);
        n = next;
      }
    }
  } else if(cur > heap_hi){
    // кучу удлинили: хвост превращаем в свободный блок
    uint64 delta = (uint64)(cur - heap_hi) & ~7UL;
    if(delta >= MINBS){
      setfree(heap_hi, delta);
      insert_bin(heap_hi);
      heap_hi += delta;
    } else {
      heap_hi = cur;
    }
  }
}

void *
malloc(uint nbytes)
{
  uint n = nbytes ? nbytes : 1;
  uint64 payload, asize, chunk;
  char *bp;

  bins_init();
  payload = ((uint64)n + 7) & ~7UL;
  if(payload < 2*WSIZE)
    payload = 2*WSIZE;       // в свободном блоке должны поместиться 2 ссылки
  asize = payload + 2*WSIZE;

  resync_brk();

  bp = find_block(asize);
  if(bp == 0){
    // малые запросы - страница, большие - ближайшее большее число страниц
    chunk = (asize >= PGSIZE) ?
      ((asize + PGSIZE - 1) & ~(uint64)(PGSIZE-1)) : PGSIZE;
    bp = extend_heap(chunk);
    if(bp == 0){
      if(mdebug)
        printf("malloc(%d): out of memory\n", n);
      return 0;
    }
    setfree(bp, heap_hi - bp);
  } else {
    unlink_bin(bp);
  }

  place(bp, asize, n);
  bytes_req += n;
  if(mdebug >= 1)
    heapdump("malloc");
  if(mdebug >= 2)
    vmprint();
  return PAYLOAD(bp);
}

void
free(void *ap)
{
  char *bp, *np;
  uint64 sz, psz;

  if(ap == 0)
    return;
  bp = (char *)ap - WSIZE;
  if(!BALLOC(bp)){
    if(mdebug)
      printf("free(%p): block is not allocated\n", ap);
    return;
  }

  bytes_req -= BREQ(bp);
  sz = BSIZE(bp);
  HDR(bp) = sz;                       // помечаем свободным
  *(uint64 *)(bp + sz - WSIZE) = sz;

  // слияние с предыдущим (его концевик лежит прямо перед нами)
  if(bp > heap_lo && !(*(uint64 *)(bp - WSIZE) & ALLOC_BIT)){
    psz = *(uint64 *)(bp - WSIZE) & SIZE_MASK;
    unlink_bin(bp - psz);
    bp -= psz;
    sz += psz;
  }
  // слияние со следующим
  np = bp + sz;
  if(np < heap_hi && !BALLOC(np)){
    unlink_bin(np);
    sz += BSIZE(np);
  }

  // свободный блок дошёл до верха кучи - сдвигаем brk вниз целыми страницами
  if(bp + sz == heap_hi){
    uint64 sh = sz & ~(uint64)(PGSIZE-1);
    uint64 rest = sz - sh;
    if(rest && rest < MINBS){
      if(sz >= 2*PGSIZE){
        sh -= PGSIZE;
        rest += PGSIZE;
      } else {
        sh = 0;                        // остаток не влезает в блок - не ужимаем
      }
    }
    if(sh && sbrk(-(int)sh) != SBRK_ERROR){
      heap_hi -= sh;
      sz = rest;
    }
  }

  if(sz){
    setfree(bp, sz);
    insert_bin(bp);
  }
  if(mdebug >= 1)
    heapdump("free");
  if(mdebug >= 2)
    vmprint();
}

// ---------- стандартный аллокатор xv6 (K&R) ----------
// Прежняя реализация malloc/free (K&R, The C Programming Language,
// 2nd ed. sec. 8.7) под именами kr_malloc/kr_free - оставлена для
// сравнения с SFL: расширяет кучу сразу большими порциями
// (4096*sizeof(kr_header) = 64КБ = 16 страниц) и никогда не
// возвращает память системе.

typedef long kr_align;

union kr_header {
  struct {
    union kr_header *ptr;
    uint size;
  } s;
  kr_align x;
};

typedef union kr_header kr_header_t;

static kr_header_t krbase;
static kr_header_t *krfreep;

void
kr_free(void *ap)
{
  kr_header_t *bp, *p;

  bp = (kr_header_t *)ap - 1;
  for (p = krfreep; !(bp > p && bp < p->s.ptr); p = p->s.ptr)
    if (p >= p->s.ptr && (bp > p || bp < p->s.ptr))
      break;
  if (bp + bp->s.size == p->s.ptr) {
    bp->s.size += p->s.ptr->s.size;
    bp->s.ptr = p->s.ptr->s.ptr;
  } else
    bp->s.ptr = p->s.ptr;
  if (p + p->s.size == bp) {
    p->s.size += bp->s.size;
    p->s.ptr = bp->s.ptr;
  } else
    p->s.ptr = bp;
  krfreep = p;
}

static kr_header_t *
kr_morecore(uint nu)
{
  char *p;
  kr_header_t *hp;

  if (nu < 4096)
    nu = 4096;
  p = sbrk(nu * sizeof(kr_header_t));
  if (p == SBRK_ERROR)
    return 0;
  hp = (kr_header_t *)p;
  hp->s.size = nu;
  kr_free((void *)(hp + 1));
  return krfreep;
}

void *
kr_malloc(uint nbytes)
{
  kr_header_t *p, *prevp;
  uint nunits;

  nunits = (nbytes + sizeof(kr_header_t) - 1) / sizeof(kr_header_t) + 1;
  if ((prevp = krfreep) == 0) {
    krbase.s.ptr = krfreep = prevp = &krbase;
    krbase.s.size = 0;
  }
  for (p = prevp->s.ptr;; prevp = p, p = p->s.ptr) {
    if (p->s.size >= nunits) {
      if (p->s.size == nunits)
        prevp->s.ptr = p->s.ptr;
      else {
        p->s.size -= nunits;
        p += p->s.size;
        p->s.size = nunits;
      }
      krfreep = prevp;
      return (void *)(p + 1);
    }
    if (p == krfreep)
      if ((p = kr_morecore(nunits)) == 0)
        return 0;
  }
}

// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.
#define SUPERPGSIZE 0x200000 // 2MB
// 向下/向上 2MB 对齐的宏
#define SUPERPGROUNDDOWN(a) (((a)) & ~(SUPERPGSIZE-1))
#define SUPERPGROUNDUP(a)  ((((a))+SUPERPGSIZE-1) & ~(SUPERPGSIZE-1))
#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;
  struct run *freelist;
} kmem;
// 【新增】2MB 大页专属篮子
struct {
  struct spinlock lock;
  struct run *freelist;
} super_kmem;
void
super_freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)SUPERPGROUNDUP((uint64)pa_start);
  for(; p + SUPERPGSIZE <= (char*)pa_end; p += SUPERPGSIZE)
    superfree(p);
}

//*********************************************************** */
void
kinit()
{
  initlock(&kmem.lock, "kmem");
  initlock(&super_kmem.lock, "super_kmem"); // 【新增】初始化大页锁

  // 定义大页区域的起始地址：从顶部往下退 16MB
  // 16MB = 16 * 1024 * 1024 bytes
  void *super_start = (void*)((uint64)PHYSTOP - 16 * 1024 * 1024);

  // 1. 把 end 到 super_start 的部分，切成 4KB 给普通篮子
  freerange(end, super_start);

  // 2. 把 super_start 到 PHYSTOP 的部分，切成 2MB 给大页篮子
  super_freerange(super_start, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree(p);
}
//belike 


// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  acquire(&kmem.lock);
  r->next = kmem.freelist;
  kmem.freelist = r;
  release(&kmem.lock);
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;

  acquire(&kmem.lock);
  r = kmem.freelist;
  if(r)
    kmem.freelist = r->next;
  release(&kmem.lock);

  if(r)
    memset((char*)r, 5, PGSIZE); // fill with junk
  return (void*)r;
}


void *
superalloc(void)
{
  struct run *r;

  acquire(&super_kmem.lock);     // 修
  r = super_kmem.freelist;       // 修
  if(r)
    super_kmem.freelist = r->next; //x
  release(&super_kmem.lock);     // x

  if(r)
    memset((char*)r, 5, SUPERPGSIZE); 
  return (void*)r;
}

void
superfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % SUPERPGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("superfree"); // 改个名字方便报错时认出来

  memset(pa, 1, SUPERPGSIZE);

  r = (struct run*)pa;

  acquire(&super_kmem.lock);     // 修
  r->next = super_kmem.freelist; // x
  super_kmem.freelist = r;       // x
  release(&super_kmem.lock);     // x
}
// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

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
} kmem[NCPU];

void
kinit()
{for(int i = 0; i < NCPU; ++i){
  initlock(&kmem[i].lock, "kmem");}
  freerange(end, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree(p);
}

// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)


// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void
kfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // 用垃圾数据填充，以捕获悬垂引用 (原有逻辑保留)
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  // --- 新增的 Per-CPU 释放逻辑 ---
  push_off(); // 关中断，防止在获取 cpuid 时进程被调度到其他核心
  int id = cpuid();

  acquire(&kmem[id].lock); // 只锁当前 CPU 的链表
  
  // 把内存块插入当前 CPU 的链表头部
  r->next = kmem[id].freelist;
  kmem[id].freelist = r;
  
  release(&kmem[id].lock);
  pop_off(); // 开中断
  // -----------------------------
}

void *
kalloc(void)
{
  struct run *r;

  push_off(); // 关中断
  int id = cpuid();

  // 1. 尝试从自己的链表获取内存
  acquire(&kmem[id].lock);
  r = kmem[id].freelist;
  if(r) {
    kmem[id].freelist = r->next;
  }
  release(&kmem[id].lock);

  // 2. 如果自己的链表是空的 (r == 0)，开启“偷窃”模式 (Stealing)
  if(!r) {
    // 遍历所有的 CPU (为了公平，最好从自己后面的那个 CPU 开始轮询)
    for(int i = 1; i < NCPU; ++i) {
      int steal_id = (id + i) % NCPU; // 计算要偷的 CPU 编号
      
      acquire(&kmem[steal_id].lock); // 锁住目标的抽屉
      
      r = kmem[steal_id].freelist;
      if(r) {
        // 偷到了！把目标抽屉里的第一块内存拿走
        kmem[steal_id].freelist = r->next;
        release(&kmem[steal_id].lock); // 拿完赶紧解锁
        break; // 偷到一块就足够了，跳出循环
      }
      
      release(&kmem[steal_id].lock); // 目标抽屉也是空的，解锁，去下一个抽屉看看
    }
  }

  pop_off(); // 无论是否偷到，最后都要开中断

  // 3. 如果 r 依然是 0，说明所有 CPU 的内存都耗尽了，返回 0
  if(r)
    memset((char*)r, 5, PGSIZE); // 填充垃圾数据 (原有逻辑保留)

  return (void*)r;
}

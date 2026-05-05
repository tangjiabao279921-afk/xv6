#include "param.h"
#include "types.h"
#include "memlayout.h"
#include "elf.h"
#include "riscv.h"
#include "defs.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#define SUPERPGSIZE 0x200000 // 2MB
// 向下/向上 2MB 对齐的宏
#define SUPERPGROUNDDOWN(a) (((a)) & ~(SUPERPGSIZE-1))
#define SUPERPGROUNDUP(a)  ((((a))+SUPERPGSIZE-1) & ~(SUPERPGSIZE-1))
/*
 * the kernel's page table.
 */
pagetable_t kernel_pagetable;

extern char etext[];  // kernel.ld sets this to end of kernel code.

extern char trampoline[]; // trampoline.S

// Make a direct-map page table for the kernel.
pagetable_t
kvmmake(void)
{
  pagetable_t kpgtbl;

  kpgtbl = (pagetable_t) kalloc();
  memset(kpgtbl, 0, PGSIZE);

  // uart registers
  kvmmap(kpgtbl, UART0, UART0, PGSIZE, PTE_R | PTE_W);

  // virtio mmio disk interface
  kvmmap(kpgtbl, VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);

#ifdef LAB_NET
  // PCI-E ECAM (configuration space), for pci.c
  kvmmap(kpgtbl, 0x30000000L, 0x30000000L, 0x10000000, PTE_R | PTE_W);

  // pci.c maps the e1000's registers here.
  kvmmap(kpgtbl, 0x40000000L, 0x40000000L, 0x20000, PTE_R | PTE_W);
#endif  

  // PLIC
  kvmmap(kpgtbl, PLIC, PLIC, 0x4000000, PTE_R | PTE_W);

  // map kernel text executable and read-only.
  kvmmap(kpgtbl, KERNBASE, KERNBASE, (uint64)etext-KERNBASE, PTE_R | PTE_X);

  // map kernel data and the physical RAM we'll make use of.
  kvmmap(kpgtbl, (uint64)etext, (uint64)etext, PHYSTOP-(uint64)etext, PTE_R | PTE_W);

  // map the trampoline for trap entry/exit to
  // the highest virtual address in the kernel.
  kvmmap(kpgtbl, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);

  // allocate and map a kernel stack for each process.
  proc_mapstacks(kpgtbl);
  
  return kpgtbl;
}

// Initialize the one kernel_pagetable
void
kvminit(void)
{
  kernel_pagetable = kvmmake();
}

// Switch h/w page table register to the kernel's page table,
// and enable paging.
void
kvminithart()
{
  // wait for any previous writes to the page table memory to finish.
  sfence_vma();

  w_satp(MAKE_SATP(kernel_pagetable));

  // flush stale entries from the TLB.
  sfence_vma();
}

// Return the address of the PTE in page table pagetable
// that corresponds to virtual address va.  If alloc!=0,
// create any required page-table pages.
//
// The risc-v Sv39 scheme has three levels of page-table
// pages. A page-table page contains 512 64-bit PTEs.
// A 64-bit virtual address is split into five fields:
//   39..63 -- must be zero.
//   30..38 -- 9 bits of level-2 index.
//   21..29 -- 9 bits of level-1 index.
//   12..20 -- 9 bits of level-0 index.
//    0..11 -- 12 bits of byte offset within the page.
pte_t *
walk(pagetable_t pagetable, uint64 va, int alloc)
{
  if(va >= MAXVA)
    panic("walk");

  for(int level = 2; level > 0; level--) {
    pte_t *pte = &pagetable[PX(level, va)];
    if(*pte & PTE_V) {
      pagetable = (pagetable_t)PTE2PA(*pte);
#ifdef LAB_PGTBL
      if(PTE_LEAF(*pte)) {
        return pte;
      }
#endif
    } else {
      if(!alloc || (pagetable = (pde_t*)kalloc()) == 0)
        return 0;
      memset(pagetable, 0, PGSIZE);
      *pte = PA2PTE(pagetable) | PTE_V;
    }
  }
  return &pagetable[PX(0, va)];
}

// Look up a virtual address, return the physical address,
// or 0 if not mapped.
// Can only be used to look up user pages.
uint64
walkaddr(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  uint64 pa;

  if(va >= MAXVA)
    return 0;

  pte = walk(pagetable, va, 0);
  if(pte == 0)
    return 0;
  if((*pte & PTE_V) == 0)
    return 0;
  if((*pte & PTE_U) == 0)
    return 0;
  pa = PTE2PA(*pte);
  return pa;
}


// add a mapping to the kernel page table.
// only used when booting.
// does not flush TLB or enable paging.
void
kvmmap(pagetable_t kpgtbl, uint64 va, uint64 pa, uint64 sz, int perm)
{
  if(mappages(kpgtbl, va, sz, pa, perm) != 0)
    panic("kvmmap");
}

// Create PTEs for virtual addresses starting at va that refer to
// physical addresses starting at pa.
// va and size MUST be page-aligned.
// Returns 0 on success, -1 if walk() couldn't
// allocate a needed page-table page.
int
mappages(pagetable_t pagetable, uint64 va, uint64 size, uint64 pa, int perm)
{
  uint64 a, last;
  pte_t *pte;

  if((va % PGSIZE) != 0)
    panic("mappages: va not aligned");

  if((size % PGSIZE) != 0)
    panic("mappages: size not aligned");

  if(size == 0)
    panic("mappages: size");
  
  a = va;
  last = va + size - PGSIZE;
  for(;;){
    if((pte = walk(pagetable, a, 1)) == 0)
      return -1;
    if(*pte & PTE_V)
      panic("mappages: remap");
    *pte = PA2PTE(pa) | perm | PTE_V;
    if(a == last)
      break;
    a += PGSIZE;
    pa += PGSIZE;
  }
  return 0;
}

// Remove npages of mappings starting from va. va must be
// page-aligned. The mappings must exist.
// Optionally free the physical memory.
void
uvmunmap(pagetable_t pagetable, uint64 va, uint64 npages, int do_free)
{
  uint64 a;
  pte_t *pte;

  if((va % PGSIZE) != 0)
    panic("uvmunmap: not aligned");

  // 注意：这里的 for 循环也去掉了 a += PGSIZE
  for(a = va; a < va + npages*PGSIZE; ){
    
    // ====== 【新增】亲自检查大页，保护原版 walk 函数 ======
    // 1. 找 L2 层大目录 (顶层)
    pte_t *pte_l2 = &pagetable[PX(2, a)];
    
    // 2. 如果 L2 目录存在，继续看 L1 层
    if((*pte_l2 & PTE_V) != 0){
      pagetable_t l1 = (pagetable_t)PTE2PA(*pte_l2);
      pte_t *pte_l1 = &l1[PX(1, a)];
      
      // 3. 【核心判定】L1 存在，且带有 R/W/X 权限吗？
      if((*pte_l1 & PTE_V) != 0 && (*pte_l1 & (PTE_R|PTE_W|PTE_X)) != 0){
        // 抓到了！这是一个大厂房！
        
        if(do_free){ // 如果要求释放物理内存
          uint64 pa = PTE2PA(*pte_l1);
          superfree((void*)pa); // 收回 2MB 大厂房
        }
        
        *pte_l1 = 0;      // 在账本上把这笔记录抹除
        a += SUPERPGSIZE; // 一口气往前跳过 2MB 的距离
        continue;         // 跳过后面的代码，直接进入下一次循环！
      }
    }
    // ====== 大页检查结束 ======

    // ====== 保留原版的 4KB 小隔间处理逻辑 ======
    // 如果不是大页，那就放心地交给 walk 去处理 4KB 的情况
    if((pte = walk(pagetable, a, 0)) == 0)
      panic("uvmunmap: walk");
    if((*pte & PTE_V) == 0)
      panic("uvmunmap: not mapped");
    if(PTE_FLAGS(*pte) == PTE_V)
      panic("uvmunmap: not a leaf");
    if(do_free){
      uint64 pa = PTE2PA(*pte);
      kfree((void*)pa);
    }
    *pte = 0;
    
    // 处理完一个 4KB，地址往前走 4KB
    a += PGSIZE;
  }
}

// create an empty user page table.
// returns 0 if out of memory.
pagetable_t
uvmcreate()
{
  pagetable_t pagetable;
  pagetable = (pagetable_t) kalloc();
  if(pagetable == 0)
    return 0;
  memset(pagetable, 0, PGSIZE);
  return pagetable;
}

// Load the user initcode into address 0 of pagetable,
// for the very first process.
// sz must be less than a page.
void
uvmfirst(pagetable_t pagetable, uchar *src, uint sz)
{
  char *mem;

  if(sz >= PGSIZE)
    panic("uvmfirst: more than a page");
  mem = kalloc();
  memset(mem, 0, PGSIZE);
  mappages(pagetable, 0, PGSIZE, (uint64)mem, PTE_W|PTE_R|PTE_X|PTE_U);
  memmove(mem, src, sz);
}


// Allocate PTEs and physical memory to grow process from oldsz to
// newsz, which need not be page aligned.  Returns new size or 0 on error.

// 【新增】专门用来映射 2MB 大页的函数
int
map_superpage(pagetable_t pagetable, uint64 va, uint64 pa, int perm)
{
  if(va >= MAXVA)
    panic("map_superpage");

  // 1. 找到顶层账本 (Level 2 页表项)
  pte_t *pte_l2 = &pagetable[PX(2, va)];

  // 2. 如果中间账本 (Level 1 页表) 还没建，先建一个普通的 4KB 页表
  if((*pte_l2 & PTE_V) == 0){
    pagetable_t l1 = (pagetable_t)kalloc();
    if(l1 == 0) return -1;
    memset(l1, 0, PGSIZE);
    *pte_l2 = PA2PTE(l1) | PTE_V;
  }

  // 3. 顺藤摸瓜找到 Level 1 页表的具体条目
  pagetable_t l1 = (pagetable_t)PTE2PA(*pte_l2);
  pte_t *pte_l1 = &l1[PX(1, va)];

  // 4. 防御性检查：确保这个位置之前是空的
  if(*pte_l1 & PTE_V)
    panic("map_superpage: remap");

  // 5. 把 2MB 物理地址写进 L1，盖上权限章(perm)，并加上有效章(PTE_V)
  // 因为带有读/写/执行权限，CPU 会把它当成大页的“叶子”节点
  *pte_l1 = PA2PTE(pa) | perm | PTE_V;

  return 0;
}

uint64
uvmalloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz , int x)
{
  char *mem;
  uint64 a;

  if(newsz < oldsz)
    return oldsz;

  oldsz = PGROUNDUP(oldsz);
  
  // 注意：这里的 for 循环把原版最后的 a += PGSIZE 删掉了！
  // 因为我们要在循环内部决定是跳过 4KB 还是跳过 2MB
  for(a = oldsz; a < newsz; ){ 

    // ====== 【新增】尝试使用大页分配 ======
    // 条件1: 当前虚拟地址 a 刚好是对齐到 2MB 的
    // 条件2: 还剩下的需要分配的空间 (newsz - a) 大于等于 2MB
    if((a % SUPERPGSIZE) == 0 && (newsz - a) >= SUPERPGSIZE) {
      mem = superalloc(); // 尝试申请一个大厂房
      if(mem != 0) {      // 如果申请成功了
        
        // 记录到 L1 账本上
        if(map_superpage(pagetable, a, (uint64)mem, PTE_W|PTE_R|PTE_X|PTE_U) != 0){
          superfree(mem);
          uvmdealloc(pagetable, a, oldsz);
          return 0;
        }
        
        // 成功！地址一口气往前推进 2MB
        a += SUPERPGSIZE; 
        continue; // 跳入下一次循环，不执行下面的 4KB 逻辑了
      }
    }
    // ====== 大页逻辑结束 ======
    // ====== 保留原版的普通 4KB 分配逻辑 ======
    mem = kalloc();
    if(mem == 0){
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    memset(mem, 0, PGSIZE);
    if(mappages(pagetable, a, PGSIZE, (uint64)mem, PTE_W|PTE_X|PTE_R|PTE_U) != 0){
      kfree(mem);
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    
    // 普通 4KB 分配成功，地址推进 4KB
    a += PGSIZE; 
  }
  return newsz;
}
// Deallocate user pages to bring the process size from oldsz to
// newsz.  oldsz and newsz need not be page-aligned, nor does newsz
// need to be less than oldsz.  oldsz can be larger than the actual
// process size.  Returns the new process size.
uint64
uvmdealloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz)
{
  if(newsz >= oldsz)
    return oldsz;

  if(PGROUNDUP(newsz) < PGROUNDUP(oldsz)){
    int npages = (PGROUNDUP(oldsz) - PGROUNDUP(newsz)) / PGSIZE;
    uvmunmap(pagetable, PGROUNDUP(newsz), npages, 1);
  }

  return newsz;
}

// Recursively free page-table pages.
// All leaf mappings must already have been removed.
void
freewalk(pagetable_t pagetable)
{
  // there are 2^9 = 512 PTEs in a page table.
  for(int i = 0; i < 512; i++){
    pte_t pte = pagetable[i];
    if((pte & PTE_V) && (pte & (PTE_R|PTE_W|PTE_X)) == 0){
      // this PTE points to a lower-level page table.
      uint64 child = PTE2PA(pte);
      freewalk((pagetable_t)child);
      pagetable[i] = 0;
    } else if(pte & PTE_V){
      panic("freewalk: leaf");
    }
  }
  kfree((void*)pagetable);
}

// Free user memory pages,
// then free page-table pages.
void
uvmfree(pagetable_t pagetable, uint64 sz)
{
  if(sz > 0)
    uvmunmap(pagetable, 0, PGROUNDUP(sz)/PGSIZE, 1);
  freewalk(pagetable);
}

// Given a parent process's page table, copy
// its memory into a child's page table.
// Copies both the page table and the
// physical memory.
// returns 0 on success, -1 on failure.
// frees any allocated pages on failure.
// 函数：父进程内存 → 子进程（搬家）
// old=老房子页表  new=新房子页表  sz=要搬的总大小
int
uvmcopy(pagetable_t old, pagetable_t new, uint64 sz)
{
  pte_t *pte;
  uint64 pa, i;
  uint flags;
  char *mem;
  int szinc;  // 新变量：步长（跳多远）

  // 核心循环：从0开始搬家，每次跳 szinc（步长）
  for(i = 0; i < sz; i += szinc){

    // ===================== 小块1：判断当前是不是大平层 =====================
    int is_superpage = 0;  // 默认不是大页
    pte_t *l2 = &old[PX(2, i)];  // 找老房子的L2总柜
    pte_t *l1 = 0;
    
    // 如果总柜是有效的（打开了）
    if(*l2 & PTE_V) {
      pagetable_t l1_pt = (pagetable_t)PTE2PA(*l2);
      l1 = &l1_pt[PX(1, i)];  // 找到L1子柜
      
      // 判断：L1子柜有效 + 有权限 → 是大平层！
      if((*l1 & PTE_V) && (*l1 & (PTE_R|PTE_W|PTE_X))) {
        is_superpage = 1;  // 标记：这是大页！
      }
    }

    // ===================== 小块2：是大平层 → 搬大页 =====================
    if(is_superpage){
      szinc = SUPERPGSIZE;  // 步长设为2MB（搬完大平层，跳2MB）
      pte = l1;             
      
      pa = PTE2PA(*pte);        // 老房子大平层的地址
      flags = PTE_FLAGS(*pte);  // 抄权限（房产证）

      // 给子进程申请新的大平层
      if((mem = superalloc()) == 0) 
        goto err;
      memmove(mem, (char*)pa, SUPERPGSIZE); // 把2MB数据一口气搬过去

      // 给新房子映射大平层
      if(mappages(new, i, SUPERPGSIZE, (uint64)mem, flags) != 0){
        superfree(mem); 
        goto err;
      }
    }

    // ===================== 小块3：不是大平层 → 搬小单间 =====================
    else {
      szinc = PGSIZE;  // 步长设为4KB（搬完小单间，跳4KB）
      
      // 找小单间的位置
      if((pte = walk(old, i, 0)) == 0)
        panic("uvmcopy: pte should exist");
      
      pa = PTE2PA(*pte);
      flags = PTE_FLAGS(*pte);
      
      // 申请新小单间 → 搬家 → 映射
      if((mem = kalloc()) == 0)
        goto err;
      memmove(mem, (char*)pa, PGSIZE);
      
      if(mappages(new, i, PGSIZE, (uint64)mem, flags) != 0){
        kfree(mem);
        goto err;
      }
    }
  }
  return 0; // 搬家成功！

// 搬家失败：把子进程的东西全扔掉
err:
  uvmunmap(new, 0, i / PGSIZE, 1); 
  return -1;
}

// mark a PTE invalid for user access.
// used by exec for the user stack guard page.
void
uvmclear(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  
  pte = walk(pagetable, va, 0);
  if(pte == 0)
    panic("uvmclear");
  *pte &= ~PTE_U;
}

// Copy from kernel to user.
// Copy len bytes from src to virtual address dstva in a given page table.
// Return 0 on success, -1 on error.
int
copyout(pagetable_t pagetable, uint64 dstva, char *src, uint64 len)
{
  uint64 n, va0, pa0;
  pte_t *pte;

  while(len > 0){
    va0 = PGROUNDDOWN(dstva);
    if (va0 >= MAXVA)
      return -1;
    if((pte = walk(pagetable, va0, 0)) == 0) {
      // printf("copyout: pte should exist 0x%x %d\n", dstva, len);
      return -1;
    }


    // forbid copyout over read-only user text pages.
    if((*pte & PTE_W) == 0)
      return -1;
    
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0)
      return -1;
    n = PGSIZE - (dstva - va0);
    if(n > len)
      n = len;
    memmove((void *)(pa0 + (dstva - va0)), src, n);

    len -= n;
    src += n;
    dstva = va0 + PGSIZE;
  }
  return 0;
}

// Copy from user to kernel.
// Copy len bytes to dst from virtual address srcva in a given page table.
// Return 0 on success, -1 on error.
int
copyin(pagetable_t pagetable, char *dst, uint64 srcva, uint64 len)
{
  uint64 n, va0, pa0;
  
  while(len > 0){
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0)
      return -1;
    n = PGSIZE - (srcva - va0);
    if(n > len)
      n = len;
    memmove(dst, (void *)(pa0 + (srcva - va0)), n);

    len -= n;
    dst += n;
    srcva = va0 + PGSIZE;
  }
  return 0;
}

// Copy a null-terminated string from user to kernel.
// Copy bytes to dst from virtual address srcva in a given page table,
// until a '\0', or max.
// Return 0 on success, -1 on error.
int
copyinstr(pagetable_t pagetable, char *dst, uint64 srcva, uint64 max)
{
  uint64 n, va0, pa0;
  int got_null = 0;

  while(got_null == 0 && max > 0){
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0)
      return -1;
    n = PGSIZE - (srcva - va0);
    if(n > max)
      n = max;

    char *p = (char *) (pa0 + (srcva - va0));
    while(n > 0){
      if(*p == '\0'){
        *dst = '\0';
        got_null = 1;
        break;
      } else {
        *dst = *p;
      }
      --n;
      --max;
      p++;
      dst++;
    }

    srcva = va0 + PGSIZE;
  }
  if(got_null){
    return 0;
  } else {
    return -1;
  }
}


#ifdef LAB_PGTBL
// 递归辅助函数
// level: 当前层级（2 是最顶层，0 是最底层）
// va_base: 上一层传递下来的虚拟地址基础值
void vmprint_walk(pagetable_t pagetable, int level, uint64 va_base)
{
  // 每一层都有 512 个 PTE
  for(int i = 0; i < 512; i++){
    pte_t pte = pagetable[i];
    
    // 如果这个 PTE 是有效的 (Valid bit is set)
    if(pte & PTE_V){
      
      // 1. 打印缩进：根据层级打印对应数量的 ".. "
      // 最高层 level=2 打印一个 ".. "，level=1 打印 ".. .. "，以此类推
      for(int j = 2; j >= level; j--){
        if(j < 2) printf(" "); // 为了格式完美匹配，每一对中间加个空格
        printf("..");
      }
      
      // 2. 计算当前走到这个抽屉对应的虚拟地址 (VA)
      // 在 RISC-V 中，每一层的索引(i)代表了虚拟地址中的 9 个比特位。
      // Level 2 代表左移 30 位，Level 1 左移 21 位，Level 0 左移 12 位。
      uint64 shift = 12 + level * 9; 
      uint64 current_va = va_base | ((uint64)i << shift);
      
      // 3. 提取物理地址 (PA)
      uint64 pa = PTE2PA(pte);
      
      // 4. 打印这行信息！提示要求用 %p 打印 16 进制
      // 格式：缩进后有一个空格，然后是 VA，冒号，PTE，PA
      printf(" %lx: pte %lx pa %lx\n", current_va, pte, pa);
      
      // 5. 如果它还没到底（即权限位全为 0），就递归进入下一层
      if((pte & (PTE_R | PTE_W | PTE_X)) == 0){
        // 注意：下一层的 level 减 1，并且把 current_va 传下去
        vmprint_walk((pagetable_t)pa, level - 1, current_va);
      }
    }
  }
}

// 这是供内核其他地方调用的主函数
void vmprint(pagetable_t pagetable)
{
  printf("page table %p\n", pagetable);
  // 从最高层 Level 2 开始扫描，初始的虚拟地址为 0
  vmprint_walk(pagetable, 2, 0); 
}
#endif



#ifdef LAB_PGTBL
pte_t*
pgpte(pagetable_t pagetable, uint64 va) {
  return walk(pagetable, va, 0);
}
#endif


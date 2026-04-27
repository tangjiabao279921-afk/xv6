// Buffer cache.
//
// The buffer cache is a linked list of buf structures holding
// cached copies of disk block contents.  Caching disk blocks
// in memory reduces the number of disk reads and also provides
// a synchronization point for disk blocks used by multiple processes.
//
// Interface:
// * To get a buffer for a particular disk block, call bread.
// * After changing buffer data, call bwrite to write it to disk.
// * When done with the buffer, call brelse.
// * Do not use the buffer after calling brelse.
// * Only one process at a time can use a buffer,
//     so do not keep them longer than necessary.


#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"
// 定义哈希桶的数量，13 是个好质数
#define NBUCKETS 13
// 定义哈希函数
#define HASH(blockno) ((blockno) % NBUCKETS)

struct {
  // 注意：我们把原来的单把大锁 bcache.lock 彻底删除了！
  struct spinlock locks[NBUCKETS]; // 每个桶一把锁
  struct buf buckets[NBUCKETS];    // 每个桶一个虚拟头节点（双向链表）
  struct buf buf[NBUF];            // 物理上依然是 30 个 buffer 结构体
} bcache;

void
binit(void)
{
  struct buf *b;

  // 1. 初始化 13 把桶锁和 13 个双向链表头
  for(int i = 0; i < NBUCKETS; i++) {
    // 锁的名字必须以 bcache 开头
    initlock(&bcache.locks[i], "bcache_bucket");
    bcache.buckets[i].prev = &bcache.buckets[i];
    bcache.buckets[i].next = &bcache.buckets[i];
  }

  // 2. 把 30 个 buffer 全部挂载到桶 0 的链表上
  for(b = bcache.buf; b < bcache.buf + NBUF; b++){
    b->next = bcache.buckets[0].next;
    b->prev = &bcache.buckets[0];
    initsleeplock(&b->lock, "buffer");
    bcache.buckets[0].next->prev = b;
    bcache.buckets[0].next = b;
  }
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b;
  int id = HASH(blockno); // 当前需要的块的目标桶号

  // ================= 阶段 1：在目标桶内正常寻找 =================
  acquire(&bcache.locks[id]);

  // 1.1 看看缓存里是不是已经有了 (Hit)
  for(b = bcache.buckets[id].next; b != &bcache.buckets[id]; b = b->next){
    if(b->dev == dev && b->blockno == blockno){
      b->refcnt++;
      release(&bcache.locks[id]);
      acquiresleep(&b->lock);
      return b;
    }
  }

  // 1.2 没命中 (Miss)，但在自己的桶里碰巧有空闲块 (refcnt == 0)
  // 从尾部 (prev) 开始找，因为尾部是最近最少使用的 (LRU)
  for(b = bcache.buckets[id].prev; b != &bcache.buckets[id]; b = b->prev){
    if(b->refcnt == 0) {
      b->dev = dev;
      b->blockno = blockno;
      b->valid = 0;
      b->refcnt = 1;
      release(&bcache.locks[id]);
      acquiresleep(&b->lock);
      return b;
    }
  }

  // ================= 阶段 2：被迫跨桶“偷窃” =================
  // 如果执行到这里，说明自己的桶里全被占用了，必须去别的桶偷。
  // 为了防止死锁，我们必须先释放自己的锁！
  release(&bcache.locks[id]);

  // 遍历寻找其他桶
  for(int i = 0; i < NBUCKETS; i++) {
    if(i == id) continue; // 自己的桶刚才找过了

    // 【核心死锁防御】：严格的加锁顺序 (Solution A)
    // 规定：永远先锁编号小的桶，再锁编号大的桶！
    int min_id = (id < i) ? id : i;
    int max_id = (id < i) ? i : id;
    
    acquire(&bcache.locks[min_id]);
    acquire(&bcache.locks[max_id]);

    // 【极其关键：双重检查 (Double Check)】
    // 因为我们刚才释放了 id 的锁，在重新拿到这两把锁的这段时间里，
    // 可能有别的 CPU 已经好心地把我们要找的块加载到 id 桶里了！
    // 如果不检查直接覆盖，会导致同一个块在内存里出现两个副本，系统必崩。
    int found_loaded = 0;
    for(b = bcache.buckets[id].next; b != &bcache.buckets[id]; b = b->next){
      if(b->dev == dev && b->blockno == blockno){
        b->refcnt++;
        found_loaded = 1;
        break; // 发现已经被别人加载进来了
      }
    }
    
    if (found_loaded) {
      // 运气真好，直接解锁返回别人搞好的块
      release(&bcache.locks[max_id]);
      release(&bcache.locks[min_id]);
      acquiresleep(&b->lock);
      return b;
    }

    // 确实没人帮我们加载，老老实实在桶 i 里面找个牺牲品偷走
    for(b = bcache.buckets[i].prev; b != &bcache.buckets[i]; b = b->prev){
      if(b->refcnt == 0) {
        // 找到了牺牲品！把它从桶 i 的链表里拔出来
        b->next->prev = b->prev;
        b->prev->next = b->next;

        // 插到我们自己 (桶 id) 的链表头
        b->next = bcache.buckets[id].next;
        b->prev = &bcache.buckets[id];
        bcache.buckets[id].next->prev = b;
        bcache.buckets[id].next = b;

        // 鸠占鹊巢，改写信息
        b->dev = dev;
        b->blockno = blockno;
        b->valid = 0;
        b->refcnt = 1;

        // 解锁，必须按相反顺序解锁（好习惯）
        release(&bcache.locks[max_id]);
        release(&bcache.locks[min_id]);
        acquiresleep(&b->lock);
        return b;
      }
    }

    // 桶 i 里也没有空闲块，解锁，去下一个桶看看
    release(&bcache.locks[max_id]);
    release(&bcache.locks[min_id]);
  }

  // 找遍了所有桶都没有一个空闲块，直接崩溃 (这是 xv6 原本的设计)
  panic("bget: no buffers");
}

// Return a locked buf with the contents of the indicated block.
struct buf*
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if(!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

// Write b's contents to disk.  Must be locked.
void
bwrite(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

// Release a locked buffer.
// Move to the head of the most-recently-used list.
void
brelse(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("brelse");

  int id = HASH(b->blockno); // 算出它属于哪个桶
  acquire(&bcache.locks[id]); // 获取桶锁

  b->refcnt--;
  if (b->refcnt == 0) {
    // 如果没人在用了，按照 LRU 策略，把它移到链表头 (MRU 端)
    // 这样链表尾部 (prev 方向) 永远是最久未使用的块
    b->next->prev = b->prev;
    b->prev->next = b->next;
    
    b->next = bcache.buckets[id].next;
    b->prev = &bcache.buckets[id];
    bcache.buckets[id].next->prev = b;
    bcache.buckets[id].next = b;
  }
  
  release(&bcache.locks[id]); // 释放桶锁
  releasesleep(&b->lock);
}

void
bpin(struct buf *b) {
  int id = HASH(b->blockno);
  acquire(&bcache.locks[id]);
  b->refcnt++;
  release(&bcache.locks[id]);
}

void
bunpin(struct buf *b) {
  int id = HASH(b->blockno);
  acquire(&bcache.locks[id]);
  b->refcnt--;
  release(&bcache.locks[id]);
}



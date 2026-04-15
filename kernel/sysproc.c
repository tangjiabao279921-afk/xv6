#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  exit(n);
  return 0;  // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return fork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return wait(p);
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int n;

  argint(0, &n);
  addr = myproc()->sz;
  if(growproc(n) < 0)
    return -1;
  return addr;
}

uint64
sys_sleep(void)
{
  int n;
  uint ticks0;
  backtrace();
  argint(0, &n);
  if(n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while(ticks - ticks0 < n){
    if(killed(myproc())){
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}
uint64
sys_sigalarm(void){
  int n;
  uint64 handler;
  argint(0,&n); 
  argaddr(1,&handler);
  struct proc * p=myproc();
  p->alarm_interval=n;
  p->alarm_handler=(void(*)())handler;
  p->ticks_passed=0;
  return 0;
  

}
uint64
sys_sigreturn(void)
{
  struct proc *p = myproc();
  
  // 【核心操作】：把备份的 trapframe 覆盖回去
  // 这样用户程序被打断时的所有寄存器 (包括 pc) 都恢复了
  *p->trapframe = *p->alarm_save_tf;
  
  p->alarm_running = 0; // 闹钟运行结束，解除标志
  
  // 注意：这里返回的其实是恢复后的 a0 寄存器的值
  // 因为在 C 语言中，函数的返回值是存放在 a0 里的
  return p->trapframe->a0; 
}
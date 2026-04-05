#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
int main(int argc, char *argv[]){
    //check first
    if (argc < 4 || strcmp(argv[2], "-") != 0) {
    fprintf(2, "用法: sandbox mask - command\n");
    exit(1);
  }
  //check done
//mask uesd,turn argv[1] to number
    int mask = atoi(argv[1]);
//use interpose (mask,path)
    interpose(mask, argv[2]);
//create fork()

    if (fork() == 0) {//enter the child process
    exec(argv[3], &argv[3]);//exec() substitute
    // 如果exec失败，报错
    fprintf(2, "执行命令失败\n");
    exit(1);//abnormal exet
  }
//omit parent branch
  wait(0);
  exit(0);
}
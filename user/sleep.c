#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
int main(int argc, char *argv[]) {
  // 1. 检查参数：必须传入1个数字参数
  if (argc != 2) {
    fprintf(2, "用法: sleep <秒数>\n");  // 2是标准错误输出
    exit(1);
  }

  // 2. 把字符串参数转为整数，调用sleep系统调用
  int n = atoi(argv[1]);
  sleep(n);

  // 3. 正常退出
  exit(0);
}
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/param.h"

#define BUF_SIZE 128

int main(int argc, char *argv[]) {
    char buf[BUF_SIZE];
    char *nargv[MAXARG];
    int i, j, n;
    int pid;
    char c;
    int buf_idx = 0;

    // 参数检查
    if (argc < 2) {
        fprintf(2, "usage: xargs command [args...]\n");
        exit(1);
    }

    // 复制基础命令
    for (i = 1; i < argc; i++) {
        nargv[i-1] = argv[i];
    }
    j = argc - 1;

    while ((n = read(0, &c, 1)) == 1) {
        if (c == '\n') {

            // 读到换行，结束一行
            buf[buf_idx] = '\0';
            buf_idx = 0;

            // 拼接参数
            nargv[j] = buf;
            nargv[j+1] = 0;

            // 创建子进程
            pid = fork();
            if (pid == 0) {
                
                exec(nargv[0], nargv);

                fprintf(2, "xargs: exec failed\n");
                exit(1);
            } else if (pid > 0) {
                wait(0);
            }


        } 
        
        else {
            // 普通字符，存入缓冲区
            if (buf_idx < BUF_SIZE - 1) {
                buf[buf_idx++] = c;
            }
        }


    }

    exit(0);
}
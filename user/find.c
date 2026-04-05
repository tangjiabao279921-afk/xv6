#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/fs.h"

void find(char *path, char *target)
{
  char buf[128];
  char *p;
  int fd;
  struct dirent de;
  struct stat st;

  if((fd = open(path, 0)) < 0) return;
  if(fstat(fd, &st) < 0) { close(fd); return; }
  if(st.type != T_DIR) { close(fd); return; }

  
  while(read(fd, &de, sizeof(de)) == sizeof(de)){
    if(de.inum == 0) continue;

    // 安全跳过 . 和 ..
    char tmp[DIRSIZ+1];
    memmove(tmp, de.name, DIRSIZ);
    tmp[DIRSIZ] = 0;
    if(strcmp(tmp, ".") == 0 || strcmp(tmp, "..") == 0) continue;

    // 正确拼接路径
    int len = strlen(path);
    memmove(buf, path, len);
    p = buf + len;
    *p++ = '/';
    memmove(p, de.name, DIRSIZ);
    p[DIRSIZ] = 0;

    if(stat(buf, &st) < 0) continue;

    // 提取干净文件名
    char name[DIRSIZ+1];
    char *s = buf + strlen(buf);
    while(s > buf && *s != '/') s--;
    s++;
    int i=0;
    while(s[i] && i<DIRSIZ) { name[i]=s[i]; i++; }
    name[i]=0;

    // 匹配输出
    if(strcmp(name, target) == 0)
      printf("%s\n", buf);

    // 仅目录递归
    if(st.type == T_DIR)
      find(buf, target);
  }

  close(fd);
}



int main(int argc, char *argv[])
{
  if(argc != 3){
    fprintf(2, "usage: find <path> <filename>\n");
    exit(1);
  }
  find(argv[1], argv[2]);
  exit(0);
}
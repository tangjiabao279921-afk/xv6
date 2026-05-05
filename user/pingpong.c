#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int main() {
    char byte;
    int parent_child[2]; // parent -> child
    int child_parent[2]; // child -> parent

    if(pipe(parent_child) < 0 || pipe(child_parent) < 0){
        printf("pipe failed\n");
        exit(1);
    }
    
    int child_pid = fork();
    if(child_pid < 0){
        printf("fork failed\n");
        exit(1);
    }
    
    if(child_pid == 0){ // child process
        close(parent_child[1]);
        close(child_parent[0]);
        
        read(parent_child[0], &byte, 1);
        printf("%d: received ping\n", getpid());

        write(child_parent[1], &byte, 1);
        close(parent_child[0]);
        close(child_parent[1]);
        exit(0);

    } else { // parent process
        close(parent_child[0]);
        close(child_parent[1]);
        byte = 0x01; 
        write(parent_child[1], &byte, 1);

        read(child_parent[0], &byte, 1);
        printf("%d: received pong\n", getpid());
        close(parent_child[1]);
        close(child_parent[0]);
        wait(0);
        exit(0);
    }
}
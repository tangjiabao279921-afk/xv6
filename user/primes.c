#include "kernel/types.h"
#include "user/user.h"

void primes(int pfd[2])
{
    close (pfd[1]);//frist read
    int prime;
    //******* */
    if(read(pfd[0],&prime,4)==0){
        //there is nothing
        close(pfd[0]);
        exit(0);
    }//****** */

    printf("prime %d\n", prime);

    int p2[2];
    pipe(p2);
    //start to pass on the pipe
    int child_id=fork();
    if(child_id==0){
        //child process
        close(pfd[0]);
        primes(p2);
    }
    else{
        //parent process
        int num;
        while(read(pfd[0],&num,4))
        {if(num%prime!=0){
            write(p2[1],&num,4);
        }}
        close(pfd[0]);
        close(p2[1]);
        wait(0); // 等待下一个筛子完成工作
        exit(0);
    }
}
int main(){
    int p[2];
    pipe(p);
    int pid;

    pid=fork();

    if(pid==0){
        close(p[1]);
        primes(p);
    }

    else {
        close(p[0]);
        for(int i=2;i<=280;i++){
            write(p[1],&i,4);
        }
        close (p[1]);
        wait(0);
        
    }
    exit(0);
}


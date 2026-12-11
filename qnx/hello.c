#include <stdio.h>
#include <unistd.h>

int main(void) {
    printf("SecondLook QNX hello world (pid=%d)\n", (int)getpid());
    return 0;
}

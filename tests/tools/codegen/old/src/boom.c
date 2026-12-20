/* A leaf that fails: LE puts the failure down to its caller. */
#include <stdio.h>

__attribute__((noinline)) int deref(volatile int *p) {
    return *p + 1;
}

__attribute__((noinline)) int middle(long a, const char *s) {
    int n = 0;
    for (const char *p = s; *p != '\0'; p++)
        n += *p == 'b' || *p == 'c';
    return deref((volatile int *)a) * 2 + n;
}

int main(int argc, char **argv) {
    printf("%d\n", middle(0x7000000000000000L + argc, argv[0]));
    return 0;
}

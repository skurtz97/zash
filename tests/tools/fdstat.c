/**
 * @file fdstat.c
 * @brief Print the type, permissions and link count of open descriptors.
 *
 * The security tests need to know what a descriptor the shell handed a
 * command really is: whether a here-document's temporary file is private
 * (mode 0600 whatever the umask) and already unlinked (no name another
 * user could open).  On Linux `ls -lL /dev/fd/0` would show the mode, but
 * on z/OS `/dev/fd/0` is a character special file of its own and says
 * nothing about descriptor 0, so the test asks fstat() directly.
 *
 *     fdstat fd...
 *
 * prints one line per descriptor, `fd N: -rw------- links=0`, or
 * `fd N: closed`.  Exit status 0, or 2 for a bad argument.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

/** @brief The `ls -l` type letter for a mode. */
static char type_letter(mode_t m) {
    if (S_ISREG(m))
        return '-';
    if (S_ISDIR(m))
        return 'd';
    if (S_ISFIFO(m))
        return 'p';
    if (S_ISCHR(m))
        return 'c';
    if (S_ISLNK(m))
        return 'l';
    if (S_ISSOCK(m))
        return 's';
    return '?';
}

int main(int argc, char **argv) {
    static const char letters[] = "rwxrwxrwx";
    for (int i = 1; i < argc; i++) {
        char *end = nullptr;
        errno = 0;
        long fd = strtol(argv[i], &end, 10);
        if (errno || end == argv[i] || *end || fd < 0 || fd > 65535) {
            fprintf(stderr, "fdstat: bad descriptor: %s\n", argv[i]);
            return 2;
        }
        struct stat st;
        if (fstat((int)fd, &st) < 0) {
            printf("fd %ld: closed\n", fd);
            continue;
        }
        char mode[11];
        mode[0] = type_letter(st.st_mode);
        for (int b = 0; b < 9; b++)
            mode[b + 1] = (st.st_mode & (mode_t)(0400 >> b)) ? letters[b] : '-';
        mode[10] = '\0';
        printf("fd %ld: %s links=%lu\n", fd, mode, (unsigned long)st.st_nlink);
    }
    return 0;
}

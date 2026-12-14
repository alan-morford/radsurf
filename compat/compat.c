/* glibc 2.5 compatibility shims for webOS 3.x (TouchPad) */
#define _GNU_SOURCE
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/types.h>

unsigned long getauxval(unsigned long type)
{
    unsigned long buf[2];
    int fd = open("/proc/self/auxv", O_RDONLY);
    if (fd < 0) { errno = ENOENT; return 0; }
    while (read(fd, buf, sizeof(buf)) == sizeof(buf)) {
        if (buf[0] == type) { close(fd); return buf[1]; }
        if (buf[0] == 0) break;
    }
    close(fd);
    errno = ENOENT;
    return 0;
}

char *secure_getenv(const char *name)
{
    if (getuid() != geteuid() || getgid() != getegid()) return NULL;
    return getenv(name);
}

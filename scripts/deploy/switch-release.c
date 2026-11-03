#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Atomically switch one relative symlink. Existing non-symlinks are sacred. */
int main(int argc, char **argv) {
    char target[256], current[512], tmp[512], release[512];
    struct stat st;
    const char *p;
    int fd;
    if (argc != 3 || !argv[2][0]) return 2;
    for (p = argv[2]; *p; ++p)
        if (!(isalnum((unsigned char)*p) || *p == '-' || *p == '_')) return 2;
    if (snprintf(target, sizeof target, "releases/%s", argv[2]) >= (int)sizeof target ||
        snprintf(current, sizeof current, "%s/current", argv[1]) >= (int)sizeof current ||
        snprintf(tmp, sizeof tmp, "%s/.current.%ld", argv[1], (long)getpid()) >= (int)sizeof tmp ||
        snprintf(release, sizeof release, "%s/%s", argv[1], target) >= (int)sizeof release) return 2;
    if (stat(release, &st) || !S_ISDIR(st.st_mode)) { perror("release"); return 1; }
    if (lstat(current, &st) == 0) {
        if (!S_ISLNK(st.st_mode)) { fprintf(stderr, "current exists and is not a symlink\n"); return 1; }
    } else if (errno != ENOENT) { perror("current"); return 1; }
    if (symlink(target, tmp)) { perror("symlink"); return 1; }
    if (rename(tmp, current)) { perror("rename"); unlink(tmp); return 1; }
    fd = open(argv[1], O_RDONLY);
    if (fd >= 0) { (void)fsync(fd); close(fd); }
    return 0;
}

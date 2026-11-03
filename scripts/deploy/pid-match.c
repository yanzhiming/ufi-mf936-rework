#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
int main(int argc, char **argv) {
    char proc[128], path[1024], prefix[512], suffix[128];
    const char *p; ssize_t n; size_t pl, sl, len;
    if (argc != 4 || !argv[2][0]) return 2;
    for (p=argv[2]; *p; ++p) if (!isdigit((unsigned char)*p)) return 2;
    if (strcmp(argv[3], "cores/ss-local") && strcmp(argv[3], "bin/ss-api")) return 2;
    if (snprintf(proc,sizeof proc,"/proc/%s/exe",argv[2]) >= (int)sizeof proc ||
        snprintf(prefix,sizeof prefix,"%s/releases/",argv[1]) >= (int)sizeof prefix ||
        snprintf(suffix,sizeof suffix,"/%s",argv[3]) >= (int)sizeof suffix) return 2;
    n=readlink(proc,path,sizeof path-1); if(n<0)return 1; path[n]=0;
    pl=strlen(prefix); sl=strlen(suffix); len=(size_t)n;
    return len>pl+sl && !strncmp(path,prefix,pl) && !strcmp(path+len-sl,suffix) ? 0 : 1;
}

#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
/* A bind to an ephemeral port checks that the requested local address exists. */
int main(int argc, char **argv) {
    struct sockaddr_in a;
    int fd, result;
    if (argc != 2) return 2;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    if (inet_pton(AF_INET, argv[1], &a.sin_addr) != 1) return 2;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 1;
    result = bind(fd, (struct sockaddr *)&a, sizeof a);
    close(fd);
    return result ? 1 : 0;
}

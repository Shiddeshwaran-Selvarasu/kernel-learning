#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <string.h>

#include "rmem_ioctl.h"

enum rmem_cmd {
    CMD_UNKNOWN = 0,
    DO_RESET,
    DO_GET_SIZE,
};

static enum rmem_cmd parse_cmd(const char *arg) {
    if (strcmp(arg, "reset") == 0)
        return DO_RESET;
    if (strcmp(arg, "get_size") == 0)
        return DO_GET_SIZE;
    return CMD_UNKNOWN;
}

static void print_usage(const char *prog) {
    fprintf(stderr, "Usage:\n"
                    "  %s reset [val]\n"
                    "  %s get_size\n",
                    prog, prog);
}

int main(int argc, char *argv[]) {
    int ret = 0;

    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    enum rmem_cmd cmd = parse_cmd(argv[1]);
    if (cmd == CMD_UNKNOWN) {
        fprintf(stderr, "Unknown command: %s\n", argv[1]);
        print_usage(argv[0]);
        return 1;
    }

    int fd = open("/dev/rmem", O_RDWR);
    if (fd < 0) {
        perror("failed to open /dev/rmem");
        return 1;
    }

    switch (cmd) {
        case DO_RESET:
            ret = ioctl(fd, CMD_RESET);
            if (ret < 0) {
                perror("ioctl CMD_RESET failed");
                goto out;
            }
            printf("Buffer reset successfully\n");
            break;

        case DO_GET_SIZE: {
            int size = 0;
            ret = ioctl(fd, CMD_GET_SIZE, &size);
            if (ret < 0) {
                perror("ioctl CMD_GET_SIZE failed");
                goto out;
            }
            printf("Got size: %d\n", size);
            break;
        }

        default:
            break;
    }

out:
    close(fd);
    return ret < 0 ? 1 : 0;
}

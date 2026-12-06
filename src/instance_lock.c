#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#include "instance_lock.h"

static int lock_fd = -1;

static int make_lock_path(char *path, size_t size)
{
    const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
    int written;

    if (runtime_dir && runtime_dir[0] == '/') {
        written = snprintf(path, size, "%s/hyprwarp.lock", runtime_dir);
    } else {
        written = snprintf(path, size, "/tmp/hyprwarp-%lu.lock",
                           (unsigned long)getuid());
    }

    return (written > 0 && (size_t)written < size) ? 0 : -1;
}

int instance_lock_acquire(void)
{
    char path[512];
    int fd;

    if (make_lock_path(path, sizeof(path)) < 0) {
        fprintf(stderr, "Error: instance lock path is too long\n");
        return -1;
    }

    /*
     * Keep the lock file in place. Removing it on exit would allow a
     * second process to lock a new inode while the first one is still
     * running, defeating the lock.
     */
    fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        fprintf(stderr, "Error: cannot open instance lock %s: %s\n",
                path, strerror(errno));
        return -1;
    }

    if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
        if (errno == EWOULDBLOCK || errno == EAGAIN) {
            fprintf(stderr, "Error: another hyprwarp instance is already running\n");
        } else {
            fprintf(stderr, "Error: cannot lock %s: %s\n", path, strerror(errno));
        }
        close(fd);
        return -1;
    }

    lock_fd = fd;
    return 0;
}

void instance_lock_release(void)
{
    if (lock_fd >= 0) {
        close(lock_fd);
        lock_fd = -1;
    }
}

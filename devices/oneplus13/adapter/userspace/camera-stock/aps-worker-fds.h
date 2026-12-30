// SPDX-License-Identifier: MIT
#pragma once
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <sys/stat.h>

static int check_cdsp_closed(void)
{
    const char *paths[] = {"/dev/fastrpc-cdsp", "/dev/fastrpc-cdsp-secure"};
    struct stat devices[2];
    for (unsigned i = 0; i < 2; ++i)
        if (stat(paths[i], &devices[i]) || !S_ISCHR(devices[i].st_mode)) return ENODEV;
    DIR *directory = opendir("/proc/self/fd");
    if (!directory) return errno;
    int rc = 0;
    struct dirent *entry;
    while ((entry = readdir(directory))) {
        char *end;
        long fd = strtol(entry->d_name, &end, 10);
        if (*end || fd < 0 || fd > 2147483647) continue;
        struct stat status;
        if (fstat((int)fd, &status)) {
            // An unrelated worker can close its descriptor during enumeration.
            if (errno != EBADF) { rc = errno; break; }
            continue;
        }
        if (S_ISCHR(status.st_mode) && (status.st_rdev == devices[0].st_rdev ||
                                       status.st_rdev == devices[1].st_rdev)) {
            rc = EBUSY;
            break;
        }
    }
    closedir(directory);
    return rc;
}

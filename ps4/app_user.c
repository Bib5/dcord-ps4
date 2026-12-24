// SPDX-License-Identifier: AGPL-3.0-or-later
#include "app_user.h"

#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "log.h"

#define APP_USER 1

int app_user_enter(const char *dir, const char *session)
{
    mkdir(dir, 0700); // first start
#ifdef __ORBIS__
    struct stat st;
    char path[320];
    if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        LOG("session: the folder is missing (%d)", errno);
        return -1;
    }
    if (st.st_uid != APP_USER) { // the file first: after the folder we can no longer reach it
        snprintf(path, sizeof path, "%s/%s", dir, session);
        if ((chown(path, APP_USER, -1) != 0 && errno != ENOENT) || chown(dir, APP_USER, -1) != 0) {
            LOG("session: cannot hand it to the app (%d)", errno);
            return -1;
        }
    }
    if (seteuid(APP_USER) != 0) {
        LOG("session: cannot go on as the app (%d)", errno);
        return -1;
    }
#else
    (void)session;
#endif
    return 0;
}

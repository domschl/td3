#include "core/td3_log.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void td3_log_vprint(const char *level, const char *mod, const char *fmt, va_list ap) {
    fprintf(stderr, "td3[%s] %s: ", (mod && mod[0]) ? mod : "core", level);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}

void td3_log_err(const char *mod, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    td3_log_vprint("ERROR", mod, fmt, ap);
    va_end(ap);
}

void td3_log_warn(const char *mod, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    td3_log_vprint("WARN", mod, fmt, ap);
    va_end(ap);
}

void td3_log_info(const char *mod, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    td3_log_vprint("INFO", mod, fmt, ap);
    va_end(ap);
}

void td3_log_errno(const char *mod, const char *op, const char *path) {
    int err = errno;
    if (path && path[0]) {
        fprintf(stderr, "td3[%s] ERROR: %s '%s': %s\n",
                (mod && mod[0]) ? mod : "core",
                (op && op[0]) ? op : "operation",
                path,
                strerror(err));
    } else {
        fprintf(stderr, "td3[%s] ERROR: %s: %s\n",
                (mod && mod[0]) ? mod : "core",
                (op && op[0]) ? op : "operation",
                strerror(err));
    }
}

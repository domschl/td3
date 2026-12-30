#include "doc/td3_exec.h"

#include "core/td3_log.h"
#include "core/td3_mem.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static bool eq_ci_n(const char *a, size_t alen, const char *b) {
    size_t blen = strlen(b);
    if (alen != blen) return false;
    for (size_t i = 0; i < alen; ++i) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    }
    return true;
}

bool td3_exec_parse_fence_info(const char *info, size_t info_len, td3_fence_exec_opts *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->format = TD3_EXEC_FMT_TEXT;
    if (!info || info_len == 0) return false;

    size_t pos = 0;
    bool first = true;
    while (pos < info_len) {
        while (pos < info_len && isspace((unsigned char)info[pos])) pos++;
        if (pos >= info_len) break;
        size_t s = pos;
        while (pos < info_len && !isspace((unsigned char)info[pos])) pos++;
        const char *tok = info + s;
        size_t tlen = pos - s;

        if (first) {
            first = false;
            size_t cp = tlen < sizeof(out->lang) - 1u ? tlen : sizeof(out->lang) - 1u;
            memcpy(out->lang, tok, cp);
            out->lang[cp] = '\0';
            continue;
        }
        if (eq_ci_n(tok, tlen, ":run")) {
            out->runnable = true;
        } else if (eq_ci_n(tok, tlen, ":autorun")) {
            out->runnable = true;
            out->autorun = true;
        } else if (eq_ci_n(tok, tlen, ":hide")) {
            out->force_hide = true;
        } else if (eq_ci_n(tok, tlen, ":show")) {
            out->force_show = true;
        } else if (eq_ci_n(tok, tlen, ":save")) {
            out->force_save = true;
        } else if (eq_ci_n(tok, tlen, ":volatile")) {
            out->force_volatile = true;
        } else if (tlen > 8u && strncmp(tok, ":format=", 8u) == 0) {
            const char *fv = tok + 8u;
            size_t fl = tlen - 8u;
            if (eq_ci_n(fv, fl, "markdown") || eq_ci_n(fv, fl, "md")) {
                out->format = TD3_EXEC_FMT_MARKDOWN;
            } else if (eq_ci_n(fv, fl, "latex") || eq_ci_n(fv, fl, "tex") || eq_ci_n(fv, fl, "math")) {
                out->format = TD3_EXEC_FMT_LATEX;
            } else {
                out->format = TD3_EXEC_FMT_TEXT;
            }
        }
    }
    return out->lang[0] != '\0';
}

bool td3_exec_should_autorun(
    const td3_config *cfg,
    bool corpus_allow_autorun,
    const td3_fence_exec_opts *opts
) {
    if (!cfg || !opts) return false;
    if (!cfg->exec_enabled) return false;
    if (strcmp(cfg->exec_auto_run, "on_open") != 0) return false;
    if (!corpus_allow_autorun) return false;
    return opts->autorun;
}

bool td3_exec_is_volatile(
    const td3_config *cfg,
    const td3_fence_exec_opts *opts
) {
    if (opts && opts->force_volatile) return true;
    if (opts && opts->force_save) return false;
    if (cfg && strcmp(cfg->exec_result_mode, "volatile") == 0) return true;
    return false;
}

static char *expand_exec_arg(
    const char *tmpl,
    const char *code,
    size_t code_len,
    const char *doc_path,
    const char *doc_dir
) {
    const char *dp = doc_path ? doc_path : "";
    const char *dd = doc_dir ? doc_dir : "";
    size_t dp_len = strlen(dp);
    size_t dd_len = strlen(dd);
    size_t tlen = strlen(tmpl);

    /* Expand ~ at start if applicable */
    char tilde_buf[1024];
    if (tmpl[0] == '~' && (tmpl[1] == '/' || tmpl[1] == '\0')) {
        if (td3_config_expand_tilde(tmpl, tilde_buf, sizeof(tilde_buf))) {
            tmpl = tilde_buf;
            tlen = strlen(tmpl);
        }
    }

    size_t cap = tlen + 64u;
    char *out = (char *)td3_alloc(cap);
    size_t w = 0;
    size_t i = 0;
    while (i < tlen) {
        const char *rep = NULL;
        size_t rlen = 0;
        size_t plen = 0;
        if (strncmp(tmpl + i, "{{code}}", 8u) == 0) {
            rep = code ? code : "";
            rlen = code_len;
            plen = 8u;
        } else if (strncmp(tmpl + i, "{{doc.path}}", 12u) == 0) {
            rep = dp;
            rlen = dp_len;
            plen = 12u;
        } else if (strncmp(tmpl + i, "{{doc.dir}}", 11u) == 0) {
            rep = dd;
            rlen = dd_len;
            plen = 11u;
        }
        if (rep) {
            if (w + rlen + 1u > cap) {
                cap = (w + rlen + 1u) * 2u;
                out = (char *)td3_realloc(out, cap);
            }
            if (rlen > 0) memcpy(out + w, rep, rlen);
            w += rlen;
            i += plen;
        } else {
            if (w + 2u > cap) {
                cap *= 2u;
                out = (char *)td3_realloc(out, cap);
            }
            out[w++] = tmpl[i++];
        }
    }
    out[w] = '\0';
    return out;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

bool td3_exec_run_block(
    const td3_exec_runner *runner,
    const char *code,
    size_t code_len,
    const char *doc_path,
    const char *doc_dir,
    uint32_t timeout_sec,
    size_t max_output_bytes,
    td3_exec_result *out
) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!runner || runner->argc == 0) return false;
    if (timeout_sec == 0) timeout_sec = 15u;
    if (max_output_bytes == 0) max_output_bytes = 262144u;

    char *argv_dyn[TD3_CONFIG_MAX_CMD_ARGS + 1u];
    memset(argv_dyn, 0, sizeof(argv_dyn));
    for (size_t i = 0; i < runner->argc; ++i) {
        argv_dyn[i] = expand_exec_arg(runner->argv[i], code, code_len, doc_path, doc_dir);
    }

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        td3_log_errno("exec", "pipe", NULL);
        for (size_t i = 0; i < runner->argc; ++i) td3_free(argv_dyn[i]);
        return false;
    }
    (void)fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(pipefd[1], F_SETFD, FD_CLOEXEC);

    pid_t pid = fork();
    if (pid < 0) {
        td3_log_errno("exec", "fork", NULL);
        close(pipefd[0]);
        close(pipefd[1]);
        for (size_t i = 0; i < runner->argc; ++i) td3_free(argv_dyn[i]);
        return false;
    }
    if (pid == 0) {
        (void)setsid();
        close(pipefd[0]);
        (void)dup2(pipefd[1], STDOUT_FILENO);
        (void)dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) {
            (void)dup2(dn, STDIN_FILENO);
            if (dn > STDERR_FILENO) close(dn);
        }
        if (doc_dir && doc_dir[0]) {
            if (chdir(doc_dir) != 0) _exit(126);
        }
        execvp(argv_dyn[0], argv_dyn);
        const char *msg = "td3_exec: failed to exec runner\n";
        ssize_t wr = write(STDERR_FILENO, msg, strlen(msg));
        (void)wr;
        _exit(127);
    }

    close(pipefd[1]);
    for (size_t i = 0; i < runner->argc; ++i) td3_free(argv_dyn[i]);

    int fl = fcntl(pipefd[0], F_GETFL, 0);
    if (fl >= 0) (void)fcntl(pipefd[0], F_SETFL, fl | O_NONBLOCK);

    size_t cap = 4096u;
    if (cap > max_output_bytes + 1u) cap = max_output_bytes + 1u;
    char *buf = (char *)td3_alloc(cap);
    size_t got = 0;
    uint64_t deadline = now_ms() + (uint64_t)timeout_sec * 1000u;
    bool eof = false;
    bool timed_out = false;

    while (!eof) {
        uint64_t t = now_ms();
        if (t >= deadline) {
            timed_out = true;
            (void)kill(-pid, SIGKILL);
            break;
        }
        int rem_ms = (int)(deadline - t);
        if (rem_ms > 200) rem_ms = 200;
        struct pollfd pfd = { .fd = pipefd[0], .events = POLLIN | POLLHUP, .revents = 0 };
        int pr = poll(&pfd, 1u, rem_ms);
        if (pr > 0) {
            for (;;) {
                char chunk[2048];
                ssize_t n = read(pipefd[0], chunk, sizeof(chunk));
                if (n > 0) {
                    size_t avail = max_output_bytes > got ? (max_output_bytes - got) : 0u;
                    size_t cp = (size_t)n < avail ? (size_t)n : avail;
                    if (cp > 0) {
                        if (got + cp + 1u > cap) {
                            size_t ncap = cap * 2u;
                            if (ncap < got + cp + 1u) ncap = got + cp + 1u;
                            if (ncap > max_output_bytes + 1u) ncap = max_output_bytes + 1u;
                            buf = (char *)td3_realloc(buf, ncap);
                            cap = ncap;
                        }
                        memcpy(buf + got, chunk, cp);
                        got += cp;
                    }
                } else if (n == 0) {
                    eof = true;
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    eof = true;
                    break;
                }
            }
        }
    }
    close(pipefd[0]);
    buf[got] = '\0';

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    out->output = buf;
    out->output_len = got;
    out->timed_out = timed_out;
    out->exit_code = timed_out ? -1 : (WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    out->ok = (!timed_out && out->exit_code == 0);
    return true;
}

void td3_exec_result_destroy(td3_exec_result *res) {
    if (!res) return;
    if (res->output) {
        td3_free(res->output);
        res->output = NULL;
    }
    res->output_len = 0;
}

char *td3_exec_splice_result(
    const char *src,
    size_t src_len,
    size_t fence_byte_end,
    td3_exec_format fmt,
    const char *output,
    size_t output_len,
    size_t *out_len
) {
    if (!src) src = "";
    if (!output) {
        output = "";
        output_len = 0;
    }
    if (fence_byte_end > src_len) fence_byte_end = src_len;

    /* Trim trailing newlines from raw output for clean wrapping */
    size_t olen = output_len;
    while (olen > 0 && (output[olen - 1u] == '\n' || output[olen - 1u] == '\r')) {
        olen--;
    }

    /* Check if an existing <!-- td3:result --> ... <!-- /td3:result --> block follows fence_byte_end */
    size_t scan = fence_byte_end;
    while (scan < src_len && (src[scan] == ' ' || src[scan] == '\t' || src[scan] == '\r' || src[scan] == '\n')) {
        scan++;
    }
    size_t replace_start = fence_byte_end;
    size_t replace_end = fence_byte_end;
    const size_t s_len = strlen(TD3_RESULT_START_SENTINEL);
    const size_t e_len = strlen(TD3_RESULT_END_SENTINEL);

    if (scan + s_len <= src_len && memcmp(src + scan, TD3_RESULT_START_SENTINEL, s_len) == 0) {
        const char *end_ptr = strstr(src + scan + s_len, TD3_RESULT_END_SENTINEL);
        if (end_ptr) {
            size_t epos = (size_t)(end_ptr - src) + e_len;
            if (epos < src_len && src[epos] == '\r') epos++;
            if (epos < src_len && src[epos] == '\n') epos++;
            replace_start = scan;
            replace_end = epos;
        }
    }

    /* Build formatted result block */
    size_t rcap = olen + 128u;
    char *blk = (char *)td3_alloc(rcap);
    size_t bw = 0;
    bool need_lead_nl = (replace_start > 0 && src[replace_start - 1u] != '\n');
    if (need_lead_nl) blk[bw++] = '\n';

    memcpy(blk + bw, TD3_RESULT_START_SENTINEL, s_len);
    bw += s_len;
    blk[bw++] = '\n';

    if (fmt == TD3_EXEC_FMT_TEXT) {
        const char *open_f = "```text\n";
        const char *close_f = "\n```\n";
        memcpy(blk + bw, open_f, strlen(open_f));
        bw += strlen(open_f);
        if (olen > 0) {
            memcpy(blk + bw, output, olen);
            bw += olen;
        }
        memcpy(blk + bw, close_f, strlen(close_f));
        bw += strlen(close_f);
    } else if (fmt == TD3_EXEC_FMT_LATEX) {
        const char *open_m = "$$\n";
        const char *close_m = "\n$$\n";
        memcpy(blk + bw, open_m, strlen(open_m));
        bw += strlen(open_m);
        if (olen > 0) {
            memcpy(blk + bw, output, olen);
            bw += olen;
        }
        memcpy(blk + bw, close_m, strlen(close_m));
        bw += strlen(close_m);
    } else {
        if (olen > 0) {
            memcpy(blk + bw, output, olen);
            bw += olen;
            blk[bw++] = '\n';
        }
    }

    memcpy(blk + bw, TD3_RESULT_END_SENTINEL, e_len);
    bw += e_len;
    blk[bw++] = '\n';

    size_t total = replace_start + bw + (src_len - replace_end);
    char *res = (char *)td3_alloc(total + 1u);
    if (replace_start > 0) memcpy(res, src, replace_start);
    memcpy(res + replace_start, blk, bw);
    if (src_len > replace_end) memcpy(res + replace_start + bw, src + replace_end, src_len - replace_end);
    res[total] = '\0';

    td3_free(blk);
    if (out_len) *out_len = total;
    return res;
}

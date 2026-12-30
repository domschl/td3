#ifndef TD3_LOG_H
#define TD3_LOG_H

#if defined(__GNUC__) || defined(__clang__)
#define TD3_PRINTF_LIKE(fmt_idx, first_arg) __attribute__((format(printf, fmt_idx, first_arg)))
#else
#define TD3_PRINTF_LIKE(fmt_idx, first_arg)
#endif

void td3_log_err(const char *mod, const char *fmt, ...) TD3_PRINTF_LIKE(2, 3);
void td3_log_warn(const char *mod, const char *fmt, ...) TD3_PRINTF_LIKE(2, 3);
void td3_log_info(const char *mod, const char *fmt, ...) TD3_PRINTF_LIKE(2, 3);
void td3_log_errno(const char *mod, const char *op, const char *path);

#endif /* TD3_LOG_H */

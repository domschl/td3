# td3 Hardening Plan

This plan covers defensive error checking, silent-failure elimination, durability, subprocess/thread safety, malformed-input bounds, and negative testing across the `td3` C11 codebase.

## Scope & Milestones

### H1 — Centralized Logging, `SIGPIPE` Immunity, Thread & Subprocess Safety
- Add `src/core/td3_log.h/.c` with `td3_log_err`, `td3_log_warn`, `td3_log_info`, and `td3_log_errno` (`td3[<mod>] <LEVEL>: ...` to `stderr`, GCC/Clang `format(printf, ...)` checking).
- Ignore `SIGPIPE` at startup (`signal(SIGPIPE, SIG_IGN)`) in `src/main.c` so broken pipes from runners/helpers cannot terminate `td3`.
- Check `pthread_create()` in `src/sem/td3_umap.c`; fall back to synchronous execution on the calling thread and only `pthread_join()` started threads.
- Set `FD_CLOEXEC` on pipes created in `src/doc/td3_exec.c` and `ext_cmd_worker_fn()` in `src/main.c`, log `pipe()`/`fork()` errors via `td3_log_errno`, and retry `read()`/`waitpid()` on `EINTR`.

### H2 — Atomic File I/O, `ferror()` Checks, `EXDEV` Fallback, & Clipboard Safety
- `src/core/td3_config.c`: PID-unique temp file, `ferror()`, `fflush()`, `fsync()` before `fclose()` + `rename()` in `write_config_toml_internal()`; log unexpected `errno` failures (ignoring `ENOENT` on first-run probes).
- `src/sem/td3_fileops.c`: PID-unique temp file + `fflush()` + `fsync()` in `td3_write_file_atomic()`; `rename_or_copy_file()` with `EXDEV` copy-then-unlink fallback for Trash and cross-root moves; reject ASCII control chars (`< 0x20`) in relative dirs and filenames.
- `src/sem/td3_cache.c`: PID-unique temp file + `fflush()` + `fsync()` + `td3_log_errno` in `td3_cache_save()`.
- `src/doc/td3_editor.c`: log `td3_log_errno` on save failures in `td3_editor_save_atomic()`; check `fwrite()` and `pclose()` status in `td3_editor_copy()`.

### H3 — Fallible Large Allocations & Vulkan Hardening
- Add `td3_try_alloc()` and `td3_try_calloc()` to `src/core/td3_mem.h/.c` (return `NULL` on overflow/OOM while preserving canary header and live accounting for `td3_free()`).
- `src/doc/td3_image.c`: enforce a 64M-pixel total budget, use `td3_try_alloc()` for pixel/row buffers, and log open/decode/OOM failures cleanly.
- `src/gfx/td3_vulkan.c`: check `vkBindImageMemory`, `vkAllocateCommandBuffers`, `vkBeginCommandBuffer`, `vkEndCommandBuffer`, `vkQueueSubmit`, `vkQueueWaitIdle`, `vkWaitForFences`, `vkResetFences`, and `vkResetCommandBuffer`; add optional `TD3_VK_VALIDATION=1` toggle for `VK_LAYER_KHRONOS_validation`.

### H4 — Cache Integrity & Parser Recursion Bounds
- `src/sem/td3_cache.c`: `fstat()` exact file-size validation and overflow-safe header bounds checks before allocating `recs`/`embs` (using `td3_try_alloc()`); reject caches containing `NaN`/`Inf` in `pos3d` or embeddings.
- `src/doc/td3_math_parse.c`: add `depth` counter capped at `TD3_MATH_MAX_DEPTH = 64u`.
- `src/doc/td3_parse.c`: guard recursive parsing with a depth limit if present.

### H5 — Compiler Hardening Flags & Negative Tests
- `CMakeLists.txt`: add `-Wstrict-prototypes` and `-Werror=return-type` to `TD3_WARNINGS`, plus Release flags `-D_FORTIFY_SOURCE=2` and `-fstack-protector-strong`.
- Add negative/fault-injection tests in `tests/test_mem.c`, `tests/test_sem.c`, `tests/test_parse.c`, and `tests/test_fileops.c`.

## Deferred (H6)
- Standalone libFuzzer harnesses for `td3_parse`, `td3_math_parse`, `td3_highlight`, `td3_config`, and `td3_cache`.
- Decomposing `src/main.c` (~5.5k LOC) into dedicated overlay, job-runner, and command-dispatch modules.

## Verification
```bash
cmake --build --preset debug-asan && ctest --preset debug-asan --output-on-failure && cmake --build build && ctest --test-dir build --output-on-failure
```
Acceptance: 0 compiler warnings and 100% tests passing in both `debug-asan` and `build/`.

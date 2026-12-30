# td3 — UX Step 3 Plan

## 1. Objective

Evolve `td3` from a single-corpus 3D Markdown viewer/editor (Phases 0–4 + UX Step 2) into a **computational, multi-corpus personal knowledge environment** — adding zero-dependency syntax highlighting, self-documenting Help and Settings views with in-app `config.toml` editing, stateless executable code blocks with portable embedded results (Org-Babel-lite), and multi-root corpus indexing with per-corpus chunking parameters — while preserving `td3`'s minimal-dependency C11 footprint, fast startup, and plain-Markdown portability.

---

## 2. Scope & Explicit Deferrals

### In Scope (UX Step 3)
- **M1:** Zero-dependency lexical syntax highlighting (`src/doc/td3_highlight.h/.c`) for ~10–12 languages in `TD3_BLK_CODE_FENCE`
- **M2:** Dynamic read-only `help.md` & `settings.md` overlays + in-app `config.toml` editor with TOML syntax highlighting and live reload on `Ctrl+S`
- **M3:** Stateless executable code blocks (Org-Babel-lite) via `[exec.runners]` (`python`, `maxima`, `bash`, etc.), explicit `Ctrl+Enter` / `[Run]` trigger, async execution with timeout/cancel, and portable `<!-- td3:result -->` ... `<!-- /td3:result -->` result embedding (text, Markdown/tables, LaTeX, PNG plots)
- **M4:** Multi-root corpus indexing (`[[corpora]]` in `config.toml` with per-corpus `max_chunk_chars` and optional `chunk_overlap`), multi-root `td3_file_tree`, and Command Palette / UI management for adding, toggling, and removing indexed paths

### Deferred to UX Step 4
- Tier-2 interactive NDJSON sidecar protocol (streaming `knrs` agent chat drawer, live `biograph` timeline feed, inline IndraTime/frontmatter diagnostics, 3D cloud node highlighting)
- Persistent stateful `:session` kernels across code blocks (Jupyter-style)
- `inotify`-based automatic reload for external file edits

---

## 3. Architecture & New Headless Modules

To keep `td3` minimal-dependency C11, avoid pulling in tree-sitter or embedded Python runtimes, and keep `src/main.c` manageable, all new domain logic lives in headless CTest-covered libraries tested under `debug-asan`:

| Module | Library | Responsibility |
| :--- | :--- | :--- |
| `src/doc/td3_highlight.h/.c` | `td3_doc` | Single-pass lexical scanner emitting `[start, end, token_kind]` spans for ~10–12 languages (zero regex/AST deps). |
| `src/doc/td3_exec.h/.c` | `td3_doc` | Code-fence attribute parser (`:run`, `:format=`), placeholder expansion, result-sentinel (`<!-- td3:result -->`) locator & atomic splicer. |
| `src/core/td3_config.h/.c` | `td3_core` | Extended with `[exec.runners]`, `exec_timeout_sec`, and `[[corpora]]` (plus backwards compatibility with `[corpus]`). |
| `src/sem/td3_corpus.h/.c` | `td3_sem` | Multi-root scanning (`corpus_id` per `td3_doc_entry`), per-corpus `max_chunk_chars` and optional mid-section `chunk_overlap`, multi-root `td3_file_tree`. |
| `src/sem/td3_cache.h/.c` | `td3_sem` | Cache key derived from ordered enabled corpus roots + chunking params (safe fallback/incremental match per root). |

### Reuse of Sibling Environments (`knrs`)
`td3` does **not** bundle Python, NumPy, SymPy, Matplotlib, or Maxima. Instead, `[exec.runners]` delegates execution to external interpreters already installed on the system (for example, `knrs`'s `uv` environment for scientific Python and Maxima CAS).

---

## 4. Milestones

### M1 — Pragmatic Lexical Syntax Highlighting
- **Design:** A small (~350–450 LOC) single-pass C11 lexical scanner rather than POSIX regex (better multiline comment/string handling and predictable O(N) performance) and without tree-sitter dependencies.
- **Languages (~10–12):** `c`/`cpp`/`h`, `python`/`py`, `rust`/`rs`, `bash`/`sh`/`zsh`, `toml`, `yaml`/`yml`, `json`, `sql`, `maxima`/`mac`, `javascript`/`js`/`typescript`/`ts`, `markdown`/`md` (fallback: plain monospace).
- **Token Classes (6 colors matching the dark card palette):**
  - `TD3_TOK_PLAIN`
  - `TD3_TOK_COMMENT` (line `//`, `#`, `--`, `/* ... */`)
  - `TD3_TOK_STRING` (`"..."`, `'...'`, triple-quoted `"""..."""` for Python, raw escapes)
  - `TD3_TOK_NUMBER` (integers, floats, hex `0x...`, binary `0b...`)
  - `TD3_TOK_KEYWORD` (language keyword table)
  - `TD3_TOK_TYPE` (builtins / common types / TOML section headers / JSON keys)
  - `TD3_TOK_PUNCT` (operators & delimiters)
- **Layout integration:** Inside `TD3_BLK_CODE_FENCE` in `src/doc/td3_layout.c`, run `td3_highlight_line()` (tracking multiline comment/string state across lines) and emit colored `TD3_BOX_GLYPH_RUN` segments per token run.
- **Tests:** `tests/test_highlight.c` covering C, Python, Bash, TOML, JSON, Maxima, multiline comments/strings, UTF-8 safety, and edge cases (unterminated string/comment).

### M2 — Dynamic `help.md`, `settings.md` & In-App `config.toml` Editor
- **Dynamic `help.md` overlay (`?` / Command Palette `Help: Keyboard Shortcuts & Guide`):**
  - Generated in memory via `td3_generate_help_markdown(const td3_cmd_registry *reg, const td3_config *cfg)`.
  - Documents navigation, editing, focus, search, file operations, font zoom, code-block execution, and every registered command (including user-defined `[[commands]]` so the guide never drifts out of sync).
  - Rendered in the existing scrollable 2D Markdown overlay panel.
- **Dynamic `settings.md` overlay (Command Palette `Settings: View Effective Configuration`):**
  - Generated in memory showing effective values as a crisp GFM table with source attribution (`default`, `config.toml`, or `CLI`), plus configured `[links.handlers]`, `[exec.runners]`, `[[corpora]]`, and `[[commands]]`.
- **In-app `config.toml` editor (avoiding fragile partial read-only editor buffers):**
  - Rather than adding per-region read-only span locking to `td3_editor.c`, provide a clean **`Settings: Edit config.toml`** command opening the self-documenting `~/.config/td3/config.toml` directly in the existing Live-Preview editor (with M1 TOML syntax highlighting inside code mode/fence).
  - On `Ctrl+S`: parse/validate TOML first (showing an error toast if malformed without losing the buffer), save atomically, and live-reload fonts, runners, link handlers, and `[[commands]]`.
- **Tests:** Extend `tests/test_config.c` (source attribution + `settings.md` / `help.md` generation returning valid GFM tables parsed cleanly by `td3_parse_document()`).

### M3 — Executable Code Blocks (Stateless, Org-Babel-Lite)
- **Configuration (`~/.config/td3/config.toml`):**
  ```toml
  [exec]
  enabled = true
  auto_run = "never"          # "never" (default) | "on_open" (runs :autorun blocks on doc open/focus)
  timeout_sec = 15
  max_output_bytes = 262144

  [exec.runners]
  python = ["uv", "run", "--project", "~/Source/gith/domschl/knrs", "python", "-c", "{{code}}"]
  maxima = ["maxima", "--very-quiet", "--batch-string={{code}}"]
  bash   = ["bash", "-euo", "pipefail", "-c", "{{code}}"]
  ```
- **Portable Markdown Syntax:**
  - Uses standard GFM fence info strings (already parsed into `blk->info`), e.g.:
    - ```` ```python :run ```` — captures stdout/stderr as a fenced text block
    - ```` ```python :run :format=markdown ```` — embeds raw Markdown (e.g., GFM tables, image links `![plot](...)`)
    - ```` ```maxima :run :format=latex ```` — wraps output in `$$...$$` for native vector math rendering
    - ```` ```python :run :autorun ```` — marks a block eligible for automatic execution on open/focus **only** when `auto_run = "on_open"` is enabled in `config.toml` (and allowed for the owning corpus)
  - Results are stored immediately below the closing fence between standard HTML comment sentinels so files remain completely portable across GitHub, Obsidian, Pandoc, and `knrs`:
    ```markdown
    ```python :run :format=latex
    import sympy as sp
    x = sp.Symbol('x')
    print(sp.latex(sp.integrate(sp.sin(x)**2, x)))
    ```
    <!-- td3:result -->
    $$\frac{x}{2} - \frac{\sin{\left(2 x \right)}}{4}$$
    <!-- /td3:result -->
    ```
- **Execution & Safety Rules:**
  - **Opt-in auto-run policy (`auto_run = "never"` by default):** By default, execution only starts on explicit user action (`Ctrl+Enter` when the cursor is inside a code fence, or clicking a subtle `[Run]` badge drawn on runnable fence headers). Setting `auto_run = "on_open"` in `config.toml` enables dynamic/live-generated pages by automatically running blocks explicitly marked `:autorun` when a document is opened/focused — while ordinary `:run` blocks remain manual.
  - Invoked asynchronously on a worker thread via `pipe()` + `fork()` + `execvp()` (no intermediate `/bin/sh -c` unless the user's runner itself invokes `bash`).
  - Enforces `timeout_sec` (killing the child process group on timeout) and supports cancelling an active run (`Esc` / toast indicator).
  - Replaces or inserts the `<!-- td3:result --> ... <!-- /td3:result -->` block atomically (as a single undoable edit when open in `td3_editor`, or atomic write + cache invalidation).
- **Tests:** `tests/test_exec.c` covering fence option parsing (`:run`, `:autorun`, `:format=text|markdown|latex`), `auto_run` policy gating (`"never"` vs `"on_open"` + per-corpus `allow_auto_run`), sentinel detection/replacement/insertion, placeholder expansion (`{{code}}`, `{{doc.dir}}`, `{{doc.path}}`), timeout termination, and non-zero exit capture.

### M4 — Multi-Root Corpora & Per-Corpus Chunking
- **Configuration (`~/.config/td3/config.toml`):**
  ```toml
  [[corpora]]
  name = "Wiki"
  dir = "~/Wiki"
  enabled = true
  max_chunk_chars = 1800
  chunk_overlap = 0
  allow_auto_run = true

  [[corpora]]
  name = "Books"
  dir = "~/MarkdownBooks"
  enabled = false
  max_chunk_chars = 3000
  chunk_overlap = 400
  allow_auto_run = false
  ```
  - Single-root `[corpus]` remains fully supported and maps seamlessly to a single implicit `[[corpora]]` entry if no `[[corpora]]` array is present.
- **Chunking (`chunk_overlap`):**
  - Applied **only on mid-section splits** inside `emit_chunk_range()` in `src/sem/td3_corpus.c` (clamped to `max_chunk_chars / 2`), keeping `#`/`##` heading boundary splits clean.
  - Default `chunk_overlap = 0` preserves existing `chunk_hash` values and avoids unnecessary re-embedding of short-note corpora like `~/Wiki`.
- **Multi-root corpus & tree model:**
  - Add `uint16_t corpus_id;` to `td3_doc_entry` and store an array of corpus root descriptors (`name`, `root_dir`, `max_chunk_chars`, `chunk_overlap`, `enabled`) on `td3_corpus`.
  - Use root-qualified relative paths internally for `rel_path_hash` uniqueness across roots (e.g., `"<name>/<rel_path>"` when `corpus_count > 1`).
  - Render each enabled corpus root as a collapsible top-level node in `td3_file_tree`.
  - File operations (New Note, Rename, Move, Delete) resolve disk paths against the document's owning `corpus_id` root rather than a single global `root_dir`.
- **Management UI (Command Palette):**
  - `Corpus: Add Indexed Path` (prompts for directory + optional name, writes to `config.toml`, rescans & incrementally embeds)
  - `Corpus: Toggle Enabled` (quick picker over configured `[[corpora]]`)
  - `Corpus: Remove Indexed Path` (removes from `config.toml`, confirms without deleting files on disk)
- **Tests:** Extend `tests/test_sem.c` and `tests/test_config.c` covering `[[corpora]]` parsing, `[corpus]` backwards compatibility, mid-section `chunk_overlap` (heading splits remain non-overlapping, UTF-8 boundary safe), and multi-root scan + `td3_file_tree` grouping.

---

## 5. Verification Strategy

- Every milestone adds headless CTest coverage and must pass cleanly under:
  ```sh
  cmake --build --preset debug-asan && ctest --preset debug-asan --output-on-failure
  ```
- Zero new compiler warnings under `-Wall -Wextra -Wpedantic -Wshadow -Wconversion` and zero ASan/UBSan/LSan issues or leaks (`td3_mem_live_allocs() == 0`).
- Manual interactive Wayland/Vulkan checklist:
  - Syntax highlighting across C, Python, Bash, TOML, JSON, and Maxima code fences (including multiline comments/strings)
  - Opening `help.md` (`?` / Palette) and `settings.md` overlays, and editing `config.toml` in-app with live reload on `Ctrl+S`
  - Running ```` ```python :run ```` (plain text), `:format=markdown` (table / plot PNG), and ```` ```maxima :run :format=latex ````; verifying `<!-- td3:result -->` replacement and timeout cancellation
  - Configuring two `[[corpora]]` roots (one with `chunk_overlap > 0`), toggling visibility in the sidebar, and verifying rename/move stay within each document's owning root.

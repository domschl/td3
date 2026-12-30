# td3 — UX Step 2 Plan

## 1. Objective

Elevate `td3` from a working 3D Markdown viewer/editor (Phases 0–4) into a daily-driver personal knowledge environment by adding persistent configuration, ergonomic typography and navigation, a Command Palette, wikilink authoring assistance, safe file management with automatic explicit-wikilink rewriting on rename, and a lightweight external-command hook layer that integrates cleanly with sibling tools (`knrs`, `biograph`) without duplicating their logic.

---

## 2. Scope & Explicit Deferrals

### In Scope
- **M1:** TOML config (`~/.config/td3/config.toml`) & auto-created default `template.md`
- **M2:** Implicit filename-as-H1 display & configurable/zoomable document font size
- **M3:** External link dispatch (`http`/`https`, `calibre://`, custom schemes) + hover preview
- **M4:** VSCode-like Command Palette (`Ctrl+Shift+P` / `F1`) + shared fuzzy matcher
- **M5:** Live-Preview `[[wikilink]]` auto-complete popup
- **M6:** File-pane operations: Rename (with `doc_idx`-based explicit-wikilink backlink index & automatic AST-based rewriting of explicit title-based `[[wikilinks]]`), Move (with YAML `context:` update), Delete (to XDG Trash with tombstones)
- **M7:** Tier-1 declarative external commands (`[[commands]]`) with Markdown output panel & doc reload

### Deferred to UX Step 3+
- Multi-root corpus indexing & UI for adding/editing/removing indexed doc-paths (including per-corpus chunking parameters such as configurable chunk overlap for long-form corpora)
- Tier-2 interactive NDJSON sidecar protocol (streaming `knrs` agent chat drawer, live `biograph` timeline, inline IndraTime/frontmatter diagnostics)
- `inotify`-based automatic reload for out-of-band external file edits

---

## 3. Architecture & Project Boundaries

To keep `td3` minimal-dependency C11 and avoid duplicating domain logic:

| Project | Ownership |
| :--- | :--- |
| **`td3` (C11)** | 2D/3D spatial navigation, Live-Preview editor, GFM+LaTeX layout, local file ops, generic UI host (Command Palette, Markdown overlay panel, toasts). |
| **`knrs` (Python)** | Agentic research REPL/tools, frontmatter & wikilink healing (`check-wiki`), IndraTime table validation/querying, Calibre sync & summarization. |
| **`biograph` (Python)** | Life-logging database, sensors, REST API & `bio` CLI. |

`td3` does **not** embed Python. Integration happens through external process execution:
- **Tier 1 (this phase):** Declarative `[[commands]]` in `config.toml` invoked via `fork`/`execvp` (no shell injection), with placeholder expansion and optional Markdown panel output or document reload.
- **Tier 2 (future):** Persistent NDJSON-over-stdio sidecar protocol for interactive streaming UIs and 3D cloud annotations.

### New Headless Modules (Tested via CTest + `debug-asan`)
To keep `src/main.c` manageable, core logic is placed in headless libraries:
- `src/core/td3_config.h/.c` — Minimal TOML subset parser, config struct, default creation (`~/.config/td3/`), CLI override merging.
- `src/core/td3_cmd.h/.c` — Command registry, fuzzy scorer (shared by palette & wikilink autocomplete), `when`-context filtering.
- `src/sem/td3_fileops.h/.c` — Explicit-wikilink rewriting, atomic YAML frontmatter `context:` rewriting, XDG Trash move, rename/move/tombstone-delete corpus synchronization.

---

## 4. Milestones

### M1 — Configuration & Default Template (`~/.config/td3/`)
- **Config file:** `~/.config/td3/config.toml` (overridable via `--config <path>`).
- **Schema:**
  ```toml
  [corpus]
  dir = "~/Wiki"
  max_chunk_chars = 1800

  [embed]
  url = "http://localhost:8180"
  model = "EmbeddingGemma-2_Q8"
  mock = false

  [document]
  template = "~/.config/td3/template.md"
  filename_is_h1 = true
  font_size = 22
  font_serif = "serif"
  font_mono = "monospace"

  [links]
  open_external = true

  [links.handlers]
  calibre = "calibre"
  ```
- **Precedence:** Built-in defaults < `config.toml` < CLI flags.
- **Default template creation:** On startup (or first `Ctrl+N`), if `~/.config/td3/template.md` does not exist, create `~/.config/td3/` and write a clean default template:
  - With `filename_is_h1 = true`: YAML frontmatter (`context`, `creation_date`, `uuid`) + blank body (no `# {{title}}`).
  - Update fallback in `td3_render_doc_template()` accordingly.
- **Tests:** `tests/test_config.c` covering TOML parsing, `~` expansion, missing/malformed files, CLI overrides, and default template generation.

### M2 — Implicit Filename H1 & Configurable Font Size
- **Implicit H1 (`filename_is_h1`):**
  - Pass `doc_title` and `filename_is_h1` into `td3_layout_document_live()` / `td3_layout_document_ex()`.
  - Render a synthetic H1 block (`has_source = false`) above the document body unless the first Markdown block is already an H1 whose plain text matches `doc_title` (case-insensitive).
  - In edit mode, cursor/hit-testing skips the synthetic header cleanly.
- **Font size:**
  - Add `td3_font_set_init_ex(set, sys, atlas_size, base_px, serif_family, mono_family)` in `src/text/td3_font.c` deriving heading (`1.45x`), mono (`0.91x`), and script/math-script (`0.68x`) from `base_px` (clamped `12..48`).
  - Add runtime zoom (`Ctrl++`, `Ctrl+-`, `Ctrl+0`) that rebuilds the font set, marks the Vulkan atlas dirty, and invalidates `cloud_doc_cache`.
- **Tests:** Layout tests in `tests/test_layout.c` verifying synthetic H1 insertion, duplicate-H1 suppression, and scaled font metrics.

### M3 — External Link Dispatch
- Extend `td3_box` in `src/doc/td3_layout.h` with `td3_link_kind` (`TD3_LINK_NONE`, `TD3_LINK_WIKILINK`, `TD3_LINK_EXTERNAL`) so `TD3_INL_LINK` and `TD3_INL_WIKILINK` are unambiguously distinguished.
- Visual distinction: subtle accent color difference for external links + status-bar hover preview showing the target URL (or resolved wikilink path).
- On click of `TD3_LINK_EXTERNAL`:
  - Extract URI scheme (`http`, `https`, `calibre`, `mailto`, etc.).
  - Look up `[links.handlers]` override; otherwise fall back to `xdg-open`.
  - Launch via `fork()` + `setsid()` + `execvp()` (no shell), redirecting stdio to `/dev/null` and reaping children cleanly.

### M4 — Command Palette (`Ctrl+Shift+P` / `F1`)
- Headless `td3_cmd_registry` + fuzzy matcher (`src/core/td3_cmd.c`) supporting `category`, `title`, `shortcut`, `when` bitmask (`ALWAYS`, `CLOUD_MODE`, `HAS_FOCUSED_DOC`, `EDIT_MODE`, `SIDEBAR_OPEN`).
- 2D centered top-overlay HUD panel rendered via existing 2D quad/HUD-text paths, supporting full UTF-8 / Compose / IME input, `Up`/`Down`, `Enter`, `Esc`.
- Initial built-in commands:
  - Note/Folder: New Note, New Folder, Rename Note, Move Note, Delete Note, Reload Current Note
  - View: Increase/Decrease/Reset Font Size, Toggle Sidebar, Toggle Region Captions, Global UMAP Re-layout
  - System: Reload Config, Open Config Externally

### M5 — Live-Preview `[[Wikilink]]` Auto-Complete
- While editing (`edit_mode`), detect an open `[[` before the cursor on the current line (no intervening `]]` or `\n`).
- Query corpus titles using the shared fuzzy scorer from M4 (top ~8 matches), displaying `Title` + muted `rel_dir` for disambiguation.
- Render a compact popup anchored at `(edit.out_cursor_x, edit.out_cursor_y + edit.out_cursor_h)` (projected to screen coords in 3D Locked mode, or direct 2D coords).
- Keys while popup is active: `Up`/`Down` navigate, `Tab`/`Enter` complete `Title]]` (reusing trailing `]]` if already present), `Esc` dismisses popup without exiting edit mode.
- **Tests:** Unit tests in `tests/test_editor.c` / `tests/test_cmd.c` for trigger detection, prefix extraction, ranking, and completion splice.

### M6 — File-Pane Operations (Rename, Move, Delete)
- **Explicit-wikilink backlink index (`td3_corpus`):**
  - Maintain a reverse-reference index mapping each `doc_idx` to a deduplicated list of referring `doc_idx` entries.
  - Built during `td3_corpus_scan()` after `uuid_map` / `title_map` are populated, and updated incrementally on doc add, save (`td3_corpus_refresh_doc()`), rename, and delete.
  - Enables O(backlinks) link rewriting on Rename and O(1) backlink count warnings on Delete.
- **Triggers:** Command Palette + sidebar shortcuts (`F2` rename, `m` move with fuzzy folder picker, `Delete` delete).
- **Rename:**
  - Validate filename (no path separators, ensure `.md`, check collision).
  - `rename()` on disk.
  - Look up all referring documents via the backlink index (O(backlinks), no full corpus scan).
  - For each referring document, parse raw source with `td3_parse_document()` **without** calling `td3_corpus_apply_autolinks()` so auto-detected links, fenced code blocks, inline code, math, and YAML frontmatter are never touched.
  - Rewrite only explicit `TD3_INL_WIKILINK` nodes whose target resolves to the renamed `doc_idx`:
    - `[[Old Title]]` → `[[New Title]]`
    - `[[Old Title#Section]]` → `[[New Title#Section]]` (preserve `#fragment`)
    - `[[Old Title|Alias]]` → `[[New Title|Alias]]` (preserve `|label`)
    - `[[<uuid>]]` / `[[<uuid>|Label]]` → **leave untouched** (UUID links remain valid across renames)
  - Write each modified referring file atomically (temp file + `rename()`), refresh its `content_hash` / `mtime`, and invalidate its `cloud_doc_cache` slot; if a referring document is currently open in the editor buffer, update the buffer in place as well.
  - Update `td3_doc_entry` (`path`, `rel_path`, `rel_path_hash`, `title`), rebuild `title_map` & `td3_file_tree`, invalidate `cloud_doc_cache`, and persist cache.
  - Show a summary toast (e.g., `Renamed note; updated 7 wikilinks in 4 notes`).
- **Move:**
  - Fuzzy folder picker (existing dirs + corpus root).
  - `rename()` on disk → rewrite YAML frontmatter `context:` field atomically (`td3_frontmatter_update_context()`) if frontmatter is present → update `td3_doc_entry` (`path`, `rel_path`, `rel_path_hash`, `context`, `content_hash`, `mtime`) → rebuild `td3_file_tree` → persist cache.
- **Delete:**
  - Confirmation modal displaying filename and O(1) backlink count from the backlink index.
  - Move file to XDG Trash (`$XDG_DATA_HOME/Trash/files` + `.trashinfo` metadata) so deletes are recoverable.
  - Mark `td3_doc_entry.deleted = true` (tombstone): skip in rendering, picking, search, tree building, and `td3_cache_save()` — avoiding hazardous index-shifting across caches and history stacks.
- **Tests:** `tests/test_fileops.c` covering:
  - Explicit-wikilink rewriting (`[[Old]]` → `[[New]]`, `#section` preservation, `|alias` preservation, `[[<uuid>]]` preservation, code-block / inline-code / math immunity, and auto-link exclusion)
  - Backlink index construction & incremental updates
  - Frontmatter `context:` update (preserving unknown YAML fields and body bytes)
  - Rename/move/tombstone-delete corpus invariants and XDG Trash metadata formatting

### M7 — Tier-1 Declarative External Commands
- Support `[[commands]]` entries in `~/.config/td3/config.toml` (and optional `<corpus_root>/.td3/commands.toml`):
  ```toml
  [[commands]]
  id = "knrs.check_file"
  title = "knrs: Check Current Note"
  exec = ["uv", "run", "--project", "~/Source/gith/domschl/knrs", "knrs", "check-wiki", "--file", "{{doc.path}}"]
  output = "panel"      # "none" | "toast" | "panel" | "reload_doc"
  ```
- Commands register directly into `td3_cmd_registry` (appearing in Command Palette).
- Run asynchronously on a worker thread (non-blocking 60 FPS render loop) capturing stdout/stderr.
- `output = "panel"` renders captured Markdown stdout inside a scrollable 2D overlay using `td3`'s own GFM+LaTeX layout engine.
- `output = "reload_doc"` reloads the active document from disk, invalidates layout cache, and triggers background re-embedding if content changed.

---

## 5. Verification Strategy

- Every milestone adds headless CTest coverage and must pass cleanly under:
  ```sh
  cmake --build --preset debug-asan && ctest --preset debug-asan --output-on-failure
  ```
- Manual interactive Wayland/Vulkan checklist on a copy of `~/Wiki` (and `--mock-embed` smoke runs):
  - First-run creation of `~/.config/td3/template.md` and reading of `config.toml`
  - Implicit H1 on both new notes (no `# Title`) and legacy notes (duplicate suppressed)
  - Font zoom `Ctrl++` / `Ctrl+-` / `Ctrl+0` without blurry text or atlas overflow
  - Clicking `https://` and `calibre://` links
  - Command Palette (`Ctrl+Shift+P`), `[[` autocomplete, Rename (verifying referring explicit wikilinks are rewritten while UUID links, code blocks, and autolinks remain untouched), Move (verifying `context:` in YAML), Delete (verifying file appears in Trash and vanishes from cloud/tree)
  - Running one sample `[[commands]]` entry (e.g. `knrs` or `biograph`) and viewing its Markdown output panel.

# td3

A minimal-dependency C11 native Linux **Wayland + Vulkan** viewer, Live-Preview editor, and interactive **3D embedding-space document cloud** for GitHub Flavored Markdown + LaTeX math. See [plan/vision.md](plan/vision.md) for the full design and roadmap.

## Status

- **Phase 0 (Done):** Native Wayland + Vulkan shell, HiDPI fractional scaling, FreeType / HarfBuzz / fontconfig glyph atlas, allocator/arena guards, CTest suite.
- **Phase 1 (Done):** Custom GFM + LaTeX parser (no HTML rendering), unified `VBOX` / `HBOX` / `GRID` box-model layout, vector-drawn scalable math symbols, 2D/3D single-document viewer.
- **Phase 2 (Done):** Read-only corpus indexer, `llama-server` embeddings client (with `--mock-embed` offline mode), binary cache in `~/.cache/td3/`, UMAP 3D cloud, hierarchical c-TF-IDF 3D region captions, starfield corridor flight, concave Focus Dome + Locked 3D reader, wikilinks & auto-links, local PNG/JPEG images, multi-script serif typography, hybrid lexical + semantic search, HiDPI folder/file tree sidebar, and 6-DoF fly camera.
- **Phase 3 (Done):** In-3D line-level Live-Preview Markdown editor (UTF-8, undo/redo, selection, Wayland clipboard, XKB Compose + `text-input-v3` IME, click-to-cursor, atomic `Ctrl+S` save) and new note (`Ctrl+N`) / folder (`Ctrl+Shift+N`) creation with optional frontmatter template.
- **Phase 4 (Done):** Differential (incremental) UMAP placement on startup and live background re-embedding on `Ctrl+S` save with smooth 3D glide, Focus Dome neighbor updates, and cache/sidebar/wikilink refresh.
- **UX Step 2 (Done):** TOML config (`~/.config/td3/config.toml`) with first-run default creation and auto-created `template.md`, implicit filename-as-H1 display, configurable/zoomable font size, external link dispatch with hover preview, Command Palette (`Ctrl+Shift+P` / `F1`), `[[wikilink]]` auto-complete, Rename (with automatic AST-based rewriting of explicit title wikilinks), Move (with YAML `context:` update), Delete to XDG Trash, and Tier-1 declarative external `[[commands]]`. See [plan/ux_step_2.md](plan/ux_step_2.md).
- **UX Step 3 (Done):** Zero-dependency lexical syntax highlighting for fenced code blocks, dynamic `help.md` (`?`) and `settings.md` overlays plus in-app syntax-highlighted `config.toml` editor, stateless executable code blocks (`Ctrl+Enter` / `[Run]` badge, built-in `python`/`bash`/`maxima` runners, opt-in `:autorun`, `:save` vs. `:volatile` results, `code_header` & `code_visibility` modes), and multi-root `[[corpora]]` with per-corpus `chunk_overlap` and `allow_auto_run`. See [plan/ux_step_3.md](plan/ux_step_3.md).
- **Hardening & Polish (Done):** Centralized `td3_log` error reporting, `SIGPIPE` immunity, `FD_CLOEXEC` & `EINTR`-safe subprocesses, checked `pthread_create()`, `fflush()`/`fsync()` atomic I/O with `EXDEV` Trash/move fallback, `td3_try_alloc()` + 64M-pixel image budget, Vulkan OOM fallback & unchecked-call checks (`TD3_VK_VALIDATION=1`), cache `fstat()`/`isfinite()` validation, parser recursion bounds, Release `-D_FORTIFY_SOURCE=2 -fstack-protector-strong`, negative tests, auto-incremented version/build number (`--version`), severity-styled floating toast notifications, configurable `auto_save` with `Save / Discard / Cancel` modal, and persistent visited-document history (`~/.local/share/td3/history.tsv`, `Ctrl+H` History Picker, `Alt+[`/`Alt+]` / `Ctrl+O`/`Ctrl+I` Back/Forward). See [plan/hardening.md](plan/hardening.md).
- **Phase 5 / UX Step 4 (Planned):** Tier-2 interactive NDJSON sidecar protocol, optional in-process embedding backend (`llama.cpp`/`ggml`), multi-document 3D workspaces, standalone fuzz harnesses, and `src/main.c` modularization.

## Dependencies

- C11 compiler, CMake >= 3.24, Ninja, `pkg-config`
- `wayland-client`, `wayland-protocols`, `wayland-scanner`, `xkbcommon`
- Vulkan (`vulkan`) and `glslc`
- `freetype2`, `harfbuzz`, `fontconfig`
- `libpng`, `libjpeg`
- Optional: local `llama-server` (default `http://localhost:8180`) for real embeddings
- Optional: `wl-copy` / `wl-paste` for system clipboard integration (falls back to internal clipboard)

## Build & Test

```sh
cmake --preset debug-asan
cmake --build --preset debug-asan
ctest --preset debug-asan
```

Other presets defined in `CMakePresets.json`: `debug` and `release`.

## Usage

Single document (or built-in showcase when no file is given):

```sh
./build/debug-asan/td3 [file.md]
```

3D semantic document cloud:

```sh
./build/debug-asan/td3 [--version | -V] [--config ~/.config/td3/config.toml] --dir ~/Wiki [--template ~/.config/td3/template.md] [--max-docs N] [--mock-embed] [--relayout] [--host H] [--port P] [--model M]
```

### Configuration (`~/.config/td3/config.toml`)

On first start without an existing config file (and when `--config` is not explicitly passed), `td3` creates `~/.config/td3/config.toml` seeded with any durable CLI options (`--dir`, `--host`/`--port`, `--model`, `--template`) and shows a brief status-bar notice. Ephemeral flags (`--mock-embed`, `--max-docs`, `--relayout`) are not persisted. CLI flags always override config values.

Supported sections:

- `[corpus]` — `dir`, `max_chunk_chars`
- `[[corpora]]` — optional multi-root corpora (`name`, `dir`, `enabled`, `max_chunk_chars`, `chunk_overlap`, `allow_auto_run`); overrides `[corpus]` when configured
- `[embed]` — `url` (or `host`/`port`), `model`, `mock`
- `[document]` — `template`, `filename_is_h1`, `auto_save` (`true` by default; `false` prompts Save/Discard/Cancel), `font_size` (`12..48`), `font_serif`, `font_mono`, `code_header`, `code_visibility` (`"all" | "hide_autorun" | "results_only"`)
- `[exec]` & `[exec.runners]` — `enabled`, `auto_run` (`"never" | "on_open"`), `result_mode` (`"save" | "volatile"`), `timeout_sec`, `max_output_bytes`, and built-in runners (`python`, `bash`, `maxima`). Code-fence flags: `:run`, `:autorun`, `:save`, `:volatile`, `:hide`, `:show`, `:format=text|markdown|table`
- `[links]` & `[links.handlers]` — `open_external`, per-scheme overrides (e.g., `calibre = "calibre"`)
- `[[commands]]` — Tier-1 external commands (`id`, `title`, `exec`, `output = "none" | "toast" | "panel" | "reload_doc"`) with `{{doc.path}}`, `{{doc.rel_path}}`, `{{doc.title}}`, `{{doc.uuid}}`, and `{{corpus.root}}` placeholders. Corpus-local commands can also live in `<corpus_root>/.td3/commands.toml`.

### New-Note Template

When creating a new note (`Ctrl+N`), `td3` loads `~/.config/td3/template.md` (auto-created on first run if missing; without `# {{title}}` when `filename_is_h1 = true`) and expands:

- `{{rel-path}}` — folder path relative to the corpus root
- `{{timestamp}}` — local ISO-8601 timestamp (`YYYY-MM-DDTHH:MM:SS+HH:MM`)
- `{{uuid}}` — generated RFC 4122 UUID v4
- `{{title}}` — note filename without `.md`

If no template file exists, `td3` falls back to an empty body when `filename_is_h1 = true`, or `# <title>` otherwise.

## Controls

### 3D Navigation

Camera control keys use physical keycodes (layout-independent across QWERTY/QWERTZ/AZERTY).

| Input | Action |
| :--- | :--- |
| `WASD` + `R` / `F` | Move camera (`Shift` to boost) |
| `Q` / `E` | Turn camera left / right (yaw) |
| `Z` / `C` | Roll camera left / right |
| `X` | Level horizon |
| Mouse drag | Look (`Alt`+drag to orbit selected node) |
| Middle / right drag | Pan |
| Scroll | Zoom (or scroll document in Locked mode) |
| `L` | Toggle 3D region captions |
| `Ctrl++` / `Ctrl+-` / `Ctrl+0` | Increase / decrease / reset document font size |
| `Ctrl+Shift+P` / `F1` | Open Command Palette (built-in & external `[[commands]]`) |
| `?` | Open dynamic Help & Shortcuts overlay (includes version/build number) |
| `Ctrl+Enter` / click `[Run]` | Execute fenced code block (`:run` / configured runner) |
| `Esc` | Exit edit / close panel or palette / clear search / unlock / exit Focus / pull back / quit |

### Focus, Reading & Search

| Input | Action |
| :--- | :--- |
| `Space` | Toggle Focus Dome mode (centers main doc with neighbor sphere) |
| `Alt` + `WASD` / Arrows | Select document on the concave Focus sphere |
| `Enter` | Center selected doc / lock onto center doc for 3D scrolling |
| Double-click | Focus and lock onto document for 3D reading |
| `PageUp` / `PageDown` (or `W` / `S`) | Scroll locked 3D document |
| Click `[[wikilink]]` | Jump to linked document (clicking elsewhere clears active search filter) |
| Click external link | Open `http(s)://`, `calibre://`, etc. via `[links.handlers]` or `xdg-open` |
| `Ctrl+H` | Open persistent visited-document History Picker (fuzzy-filter, `Enter` to jump) |
| `Alt+[` / `Alt+]` (`Ctrl+O` / `Ctrl+I`) | Navigate Back / Forward in visit history (`Backspace` also goes back) |
| `Backspace` | Return to previous document (visit history) |
| `/` | Search corpus & filter open file tree (supports Compose/IME; `Enter` for semantic search, `Esc` to clear) |
| `Tab` | Toggle folder/file tree sidebar (cloud mode) or 2D/3D view (single-file) |
| Arrows (sidebar open) | Navigate tree (`Up`/`Down` move, `Right` expand/open, `Left` collapse/parent, `Enter` toggle/focus) |

### Editing & Creation

| Input | Action |
| :--- | :--- |
| `i` or click text (Locked mode) | Enter line-level Live-Preview edit mode at cursor |
| `Arrows` / `Home` / `End` | Move cursor (`Shift` to extend selection) |
| `Ctrl+S` | Save atomically, refresh title/wikilinks, and re-embed & glide in background |
| `Ctrl+Z` / `Ctrl+Y` (`Ctrl+Shift+Z`) | Undo / redo |
| `Ctrl+A` / `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Select all / copy / cut / paste |
| `Ctrl+N` | Create new Markdown note (from template) in active folder and open in edit mode |
| `Ctrl+Shift+N` | Create new folder in active sidebar directory |
| `[[` (in edit mode) | Open `[[wikilink]]` auto-complete popup (`Up`/`Down`, `Tab`/`Enter` insert, `Esc` dismiss) |
| `F2` (or Palette) | Rename current note (auto-rewrites explicit title wikilinks in referring notes) |
| Move (Palette) | Move current note to another folder and update YAML frontmatter `context:` |
| `Delete` (or Palette) | Move current note to XDG Trash (with backlink count confirmation) |
| `Esc` | Exit edit mode (keeping unsaved changes until `Ctrl+S` or doc switch) |

## License

MIT — see [LICENSE](LICENSE).

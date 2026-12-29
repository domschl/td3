# td3

A minimal-dependency C11 native Linux **Wayland + Vulkan** viewer for GitHub Flavored Markdown + LaTeX math and an interactive **3D embedding-space document cloud**. See [plan/vision.md](plan/vision.md) for the full design and roadmap.

## Status

- **Phase 0 (Done):** Native Wayland + Vulkan shell, FreeType / HarfBuzz / fontconfig glyph atlas, allocator/arena guards, CTest suite.
- **Phase 1 (Done):** Custom GFM + LaTeX parser (no HTML rendering), unified `VBOX` / `HBOX` / `GRID` box-model layout, 2D/3D single-document viewer.
- **Phase 2 (Done):** Read-only corpus indexer, `llama-server` embeddings client (with `--mock-embed` offline mode), binary cache in `~/.cache/td3/`, UMAP 3D cloud, concave Focus Dome + Locked 3D reader, wikilink jumping, local PNG/JPEG images, multi-script serif typography, semantic/title search, and 6-DoF fly camera.
- **Phase 3a (Done):** In-3D line-level Live-Preview Markdown editor (caret, selection, undo/redo, Wayland IME preedit, clipboard, click-to-cursor, and atomic `Ctrl+S` save).
- **Phase 3b (Done):** New document (`Ctrl+N`) and folder (`Ctrl+Shift+N`) creation with optional frontmatter template (`~/.config/td3/template.md` or `--template <path>`), immediate incremental embedding + differential UMAP placement, and live tree refresh.
- **Phase 3c (Planned):** Background incremental re-embedding & cloud update on save.

## Dependencies

- C11 compiler, CMake >= 3.24, Ninja, `pkg-config`
- `wayland-client`, `wayland-protocols`, `wayland-scanner`, `xkbcommon`
- Vulkan (`vulkan`) and `glslc`
- `freetype2`, `harfbuzz`, `fontconfig`
- `libpng`, `libjpeg`
- Optional: local `llama-server` (default `http://localhost:8180`) for real embeddings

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
./build/debug-asan/td3 --dir ~/Wiki [--template ~/.config/td3/template.md] [--max-docs N] [--mock-embed] [--relayout] [--host H] [--port P] [--model M]
```

## Controls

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
| `PageUp` / `PageDown` (or `W` / `S`) | Scroll locked 3D document |
| `/` | Search corpus & filter open file tree (supports Compose/IME; `Enter` for semantic search, `Esc` to clear) |
| `Space` | Toggle Focus Dome mode (centers main doc with neighbor sphere) |
| `Alt` + `WASD` / Arrows | Select document on the concave Focus sphere |
| `Enter` | Center selected doc / lock onto center doc for 3D scrolling |
| `i` or click text (Locked mode) | Enter Live-Preview edit mode at cursor (`Ctrl+S` save, `Ctrl+Z`/`Y` undo/redo, `Ctrl+C`/`X`/`V` clipboard, `Esc` exit edit) |
| `Ctrl+N` / `Ctrl+Shift+N` | Create new Markdown note (from template) / new folder in active sidebar directory |
| Double-click | Focus and lock onto document for 3D reading |
| Click `[[wikilink]]` | Jump to linked document |
| `Backspace` | Return to previous document (wikilink history) |
| `Tab` | Toggle folder/file tree sidebar (cloud mode) or 2D/3D view (single-file) |
| Arrows (sidebar open) | Navigate tree (`Up`/`Down` move, `Right` expand/open, `Left` collapse/parent, `Enter` toggle/focus) |
| `L` | Toggle 3D region captions |
| `Esc` | Unlock / exit Focus / pull back / quit |

## License

MIT — see [LICENSE](LICENSE).

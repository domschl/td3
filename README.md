# td3

A minimal-dependency C11 native Linux **Wayland + Vulkan** viewer for GitHub Flavored Markdown + LaTeX math and an interactive **3D embedding-space document cloud**. See [plan/vision.md](plan/vision.md) for the full design and roadmap.

## Status

- **Phase 0 (Done):** Native Wayland + Vulkan shell, FreeType / HarfBuzz / fontconfig glyph atlas, allocator/arena guards, CTest suite.
- **Phase 1 (Done):** Custom GFM + LaTeX parser (no HTML rendering), unified `VBOX` / `HBOX` / `GRID` box-model layout, 2D/3D single-document viewer.
- **Phase 2 (Done):** Read-only corpus indexer, `llama-server` embeddings client (with `--mock-embed` offline mode), binary cache in `~/.cache/td3/`, UMAP 3D cloud, split-pane reader, semantic/title search, and 6-DoF fly camera.
- **Phase 3 (Planned):** Obsidian-style Live-Preview editor with incremental re-embedding and local layout relaxation.

## Dependencies

- C11 compiler, CMake >= 3.24, Ninja, `pkg-config`
- `wayland-client`, `wayland-protocols`, `wayland-scanner`, `xkbcommon`
- Vulkan (`vulkan`) and `glslc`
- `freetype2`, `harfbuzz`, `fontconfig`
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
./build/debug-asan/td3 --dir ~/Wiki [--max-docs N] [--mock-embed] [--relayout] [--host H] [--port P] [--model M]
```

## Controls

| Input | Action |
| :--- | :--- |
| `WASD` + `Space` / `Ctrl` | Move camera (`Shift` to boost) |
| `Q` / `E` | Roll camera |
| `H` | Level horizon |
| Mouse drag | Look (`Alt`+drag to orbit selected node) |
| Middle / right drag | Pan |
| Scroll | Zoom (or scroll the left reader pane) |
| `/` | Search corpus (press `Enter` for semantic search) |
| `Enter` | Fly to selected node |
| `Tab` | Toggle split-pane reader (cloud mode) or 2D/3D view |
| `Esc` | Pull back / exit search / quit |

## License

MIT — see [LICENSE](LICENSE).

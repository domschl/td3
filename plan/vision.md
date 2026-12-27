# td3 — Project Vision

## 1. Executive Summary

**td3** is a minimal-dependency C (C11/C17) application targeting native **Linux Wayland** and **Vulkan** that unifies two workflows in a single GPU-accelerated environment:

1. An **Obsidian-style Live-Preview Markdown + LaTeX equation editor** (pragmatic GitHub Flavored Markdown with no HTML, plus a curated subset of LaTeX math and `~/Wiki` frontmatter/wikilinks).
2. An interactive **3D embedding-space document cloud** targeting the `~/Wiki` corpus (~12,000 documents) and scaling comfortably to **1,000–20,000+ documents (multi-chunk nodes)**, where users can navigate, zoom, search, pick, and edit documents directly in 3D space.

Editing a document asynchronously recomputes embeddings for modified chunks and smoothly updates their positions and neighboring nodes in the 3D cloud, turning the corpus into a responsive spatial map of ideas.

---

## 2. Core Goals & Explicit Non-Goals

### Goals
- **Language & footprint:** C11/C17 core with minimal, well-scoped dependencies.
- **Platform:** Native Linux Wayland (`libwayland-client`, `wayland-protocols`, `libxkbcommon`) and Vulkan 1.2/1.3 (`VK_KHR_wayland_surface`).
- **Document format:** Pragmatic GitHub Flavored Markdown (GFM) subset with **no HTML rendering**, curated inline (`$...$`) and display (`$$...$$`) LaTeX math equations, plus `~/Wiki` YAML frontmatter and document-level `[[wikilinks]]`.
- **Corpus safety:** `~/Wiki` (~12,000 documents) is opened **strictly read-only** until Phase 3 editing/save is tested; all cache files live under `~/.cache/td3/`.
- **Editing model:** Obsidian-style **Live Preview** — documents render formatted inline everywhere except the active token/line under the cursor, where raw Markdown or LaTeX syntax is revealed for direct editing.
- **Scale & interactivity:** Smooth 60+ FPS navigation, zoom, semantic/lexical search, spatial picking, and editing across **1,000–20,000+ documents** (with multi-chunk points for long documents).
- **Live semantic feedback:** Editing a document triggers debounced background re-embedding of changed chunks and smoothly animates the affected nodes and their local neighborhood in 3D space without destabilizing the global layout.
- **Memory safety & testing from Phase 0:** CMake + Ninja + CTest build system with `debug-asan` (`-fsanitize=address,undefined`, LeakSanitizer), custom allocator/arena guards (leak, bounds, use-after-reset checks), and headless core libraries cleanly separated from the Wayland/Vulkan shell.

### Non-Goals
- HTML, CSS, or JavaScript rendering (raw HTML is disabled and displayed as escaped literal text).
- 100% CommonMark/GFM spec conformance on pathological edge cases.
- Cross-platform support (no X11, Windows, or macOS targets).
- Full TeX macro engine (`\def`, TikZ, arbitrary LaTeX packages, full document typesetting).
- Multimedia, PDF, or browser embeds.
- Real-time multi-user collaboration or cloud sync.
- Dedicated UI handling for YAML `tags` (stored as metadata only).
- In-process LLM/embedding inference in initial phases (the embedding backend stays behind a clean C interface so an in-process runtime can be evaluated later).

---

## 3. Feasibility Assessment & Technical Risks

The project is feasible in minimal-dependency C. Most risk concentrates in the **text/math layout and Live-Preview editor** rather than Wayland, Vulkan, or embedding math at this scale.

| Subsystem | Complexity | Primary Risks | Concrete Mitigations |
| :--- | :--- | :--- | :--- |
| **Wayland + Vulkan shell** | Medium | High boilerplate for swapchain, fractional scaling, clipboard, and IME (`zwp-text-input-v3`). | Build a minimal, isolated `platform_wayland` + `gfx_vulkan` layer once in Phase 0; validate HiDPI and input early. |
| **GPU text & math rendering** | High | Blurry text when zooming in 3D; missing math glyphs; unified layout edge cases across prose and equations. | Use FreeType + HarfBuzz with a math font (e.g., STIX Two Math / Latin Modern Math) feeding an MSDF or multi-resolution GPU glyph atlas; build a single, testable TeX-inspired `VBOX` / `HBOX` / `GRID` + glue layout engine shared by both prose and math. |
| **Live-Preview editor** | High | Hit-testing across styled runs and equations, wrapping, selection, undo/redo, and cursor stability while revealing syntax. | Pair a piece-table or gap-buffer backing store with a custom incremental C GFM+LaTeX parser emitting exact source byte spans for delimiters and content; tag every laid-out box with `[start, end)` so Obsidian-style Live Preview reveals raw syntax cleanly at the active token/line. |
| **3D embedding projection & live updates** | Medium | Global layout rotation/jumping on edits; UI stalls during re-embedding or similarity scans. | Decouple async embedding I/O from the render loop; use **UMAP** for the initial global layout (cached to binary file, ~1–2 s in C or faster on Vulkan compute) and apply **localized UMAP out-of-sample & neighbor relaxation** on live edits for only changed chunks and their top-K neighbors. |

### Quantitative Insight: Multi-Chunk Scale (12,000–20,000+ Documents)
Because long documents split into multiple section/chunk nodes, **12,000–20,000 documents** typically expand to **~20,000–50,000 chunk nodes**. With **768-dimensional** embeddings:
- **fp32:** `50,000 × 768 × 4 bytes ≈ 153.6 MB`
- **fp16:** `50,000 × 768 × 2 bytes ≈ 76.8 MB`

This fits comfortably in system RAM and GPU VRAM. Exact cosine-similarity scans over the entire node set can run in milliseconds using CPU SIMD or a Vulkan compute shader, eliminating the need for complex approximate nearest-neighbor (ANN) indexes in the initial phases.

---

## 4. Architecture & Technology Stack

```mermaid
flowchart LR
    Platform["Platform (Wayland + xkbcommon)"] --> Renderer["Renderer (Vulkan + MSDF/Glyph Atlas)"]
    DocEngine["Document Engine (Custom GFM+LaTeX Parser + VBOX/HBOX/GRID + Live-Preview Editor)"] --> Renderer
    DocEngine <--> Semantic["Semantic Engine (embed_provider_t + Cache + 3D Projection & Local Spring Solver)"]
    Semantic --> Provider["Local llama-server (EmbeddingGemma2)"]
    Semantic --> Renderer
```

### Dependency Stack

| Layer | Technology / Libraries | Notes |
| :--- | :--- | :--- |
| **Build & Test** | **CMake + Ninja + CTest**, `debug-asan` (`-fsanitize=address,undefined`, LeakSanitizer) | Custom C allocator/arena leak, bounds, and use-after-reset guards. Headless core libraries (parser, layout, cache, UMAP, client) are separated from the Wayland/Vulkan shell so sanitizer suites run cleanly without Vulkan ICD false positives. |
| **Windowing & Input** | `libwayland-client`, `wayland-protocols` (`xdg-shell`, `xdg-decoration`, `wp-fractional-scale-v1`, `wp-viewporter`, `zwp-text-input-v3`), `libxkbcommon` | Native Wayland with HiDPI fractional scaling, clipboard, and IME support. |
| **Graphics & Compute** | Vulkan 1.2/1.3 (`VK_KHR_wayland_surface`), GLSL → SPIR-V | Instanced rendering for 3D clouds, MSDF/glyph quads, and Vulkan compute shaders for culling, layout, and k-NN similarity. |
| **Typography & Math** | **System fonts via `fontconfig`**, `freetype2`, `harfbuzz` | Enables multi-language fallback and user-configurable default fonts (including system math fonts) feeding a GPU MSDF / multi-resolution glyph atlas. |
| **Markdown & Layout** | Custom C GFM+LaTeX parser & `VBOX`/`HBOX`/`GRID` engine | Zero external Markdown dependency. Pragmatic GFM subset (no HTML, no pathological edge cases), YAML frontmatter & wikilinks, incremental per-block parsing with exact source byte spans, and first-class `$...$` / `$$...$$` math tokenization. |
| **Embeddings** | Local `llama-server` at `http://localhost:8180` serving **`EmbeddingGemma-2_Q8`** | Accessed via minimal POSIX sockets and a tiny JSON parser (e.g., `jsmn` or `yyjson`) behind a pluggable `embed_provider_t` C interface (endpoint/model/precision configurable; in-process `llama.cpp`/`ggml` can be added later). |
| **Persistence / Cache** | Versioned, `mmap`-friendly **binary cache** in `~/.cache/td3/` | Never writes into `~/Wiki`. Stores document/chunk metadata, content hashes, embedding vectors, and UMAP 3D coordinates for instant cold starts. |

---

## 5. Markdown (GFM) & LaTeX Math Subset

### GitHub Flavored Markdown (Pragmatic Subset, No HTML)
Supported block and inline elements (excluding pathological CommonMark edge cases; 100% spec conformance is not an objective):
- Headings (`#`–`######`)
- Emphasis, strong emphasis, strikethrough (`~~...~~`)
- Ordered/unordered lists and task lists (`- [ ]`, `- [x]`)
- Tables (including column alignment)
- Fenced code blocks (with monospace layout and optional syntax highlighting later)
- Blockquotes
- Inline links (and autolinks)
- Thematic breaks (`---`)
- **Raw HTML is explicitly disabled** and rendered as escaped literal text.

### Wiki Extensions (`~/Wiki` Compatibility)
- **YAML frontmatter (`--- ... ---`):** Present on all `~/Wiki` documents, containing `uuid`, `creation_date`, `context` (relative path), and optional `tags` (stored as metadata only; no special UI handling required). New documents created in Phase 3 automatically generate this frontmatter.
- **Document-level Wikilinks (`[[...]]`):** Resolved against the corpus index via `uuid` and document titles. Clicking or activating a wikilink navigates directly to the target document in 3D space.

### Curated LaTeX Math Subset
Delimited by `$...$` (inline) and `$$...$$` (display):
- Superscripts and subscripts (`^`, `_`)
- Fractions (`\frac{a}{b}`) and roots (`\sqrt{x}`, `\sqrt[n]{x}`)
- Big operators with limits (`\sum`, `\int`, `\prod`, `\lim`)
- Stretchy delimiters (`\left` / `\right`)
- Greek letters and standard math operators/relations
- Accents (`\hat`, `\vec`, `\bar`)
- Basic environments (`matrix`, `pmatrix`, `bmatrix`, `aligned`, `cases`)

### Unified Layout Model (`VBOX` / `HBOX` / `GRID` + Glue)
Rather than maintaining separate layout engines for Markdown and LaTeX, td3 uses a single TeX-inspired box-and-glue hierarchy across the entire document:
- **Box primitives:** `VBOX` stacks blocks, wrapped lines, and vertical math structures (`\frac` numerator/rule/denominator); `HBOX` lays out inline runs, scripts (`x_i^2`), and roots (`\sqrt{x}`); `GRID` uses 2-pass column sizing to handle both **GFM tables** and LaTeX **`matrix` / `pmatrix` / `bmatrix` / `aligned` / `cases`**.
- **Baseline metrics `(width, height, depth)`:** Every box tracks ascent (`height`) above and descent (`depth`) below its baseline so mixed font sizes, inline fractions, and sub/superscripts align accurately.
- **Inline flow & line breaking:** Paragraphs start as flat streams of inline atoms (HarfBuzz-shaped runs, breakable glue/spaces, and unbreakable atomic boxes such as inline equations) packed by a greedy line-breaker into a `VBOX` of `HBOX` lines for a given `max_width`.
- **Unified rendering & hit-testing:** Every laid-out box retains its geometry and source byte range `[start, end)`, enabling a single path for Vulkan quad/rule emission, cursor hit-testing, and selection across prose and equations in both 2D and 3D.
- **Arena allocation:** Dirty blocks rebuild their box subtrees inside a bump/arena allocator to avoid per-node `malloc`/`free` churn and keep memory cache-friendly.

---

## 6. 3D Embedding Space, LOD & Live Edit Dynamics

### Document & Multi-Chunk Node Model
Documents longer than `EmbeddingGemma-2`'s context window are split into **section/chunk nodes**, each embedded independently and plotted as its own point in 3D space (`doc_id`, `chunk_index`, `[byte_start, byte_end]`, `embedding`, `pos3d`).
- Selecting any chunk node focuses its parent document scrolled directly to that chunk's section.
- Optional subtle intra-document spine links can connect sibling chunks belonging to the same document.
- Per-chunk content hashing ensures that editing a long document only re-embeds the modified chunk(s).

### 3-Tier Level of Detail (12,000–20,000+ Documents / ~20k–50k Chunk Nodes)
1. **Far (Cloud Overview):** Instanced points/sprites colored by cluster or search score, with optional subtle density cues.
2. **Mid (Neighborhood Inspection):** Instanced title/preview cards with dynamic neighbor edges shown on hover or selection.
3. **Near / Focused (Reading & Editing):** Full crisp rendered Markdown + LaTeX document plane that smoothly transitions into active Live-Preview editing.

### UMAP Projection & Incremental Update Loop
Naive full re-runs of UMAP on every keystroke or edit would shift unrelated clusters and cause the cloud to jump unpredictably. Instead, td3 uses:

1. **Initial global projection (UMAP):** Full UMAP (k-NN graph + fuzzy simplicial set + SGD with negative sampling) produces crisp, well-separated topic clusters in 3D (~1–2 s in C for ~12k docs, or faster on Vulkan compute). Results are persisted in the binary cache in `~/.cache/td3/`, and an explicit command allows on-demand global re-layout.
2. **Debounced async re-embedding:** When a document changes and the user pauses typing, only modified chunks are hashed and sent asynchronously to `embed_provider_t` (`http://localhost:8180`, `EmbeddingGemma-2_Q8`).
3. **Exact similarity update:** Updated chunk vectors replace their rows in the embedding matrix; exact cosine similarities against the corpus are recomputed rapidly via SIMD or Vulkan compute.
4. **Localized UMAP relaxation:** Instead of re-running global UMAP, td3 optimizes each modified chunk against its updated k-NN using UMAP's attractive/repulsive forces, allowing only the edited node(s) and their immediate neighbors to gently relax while keeping the rest of the cloud anchored.
5. **Animated feedback:** Positions interpolate smoothly over several frames, accompanied by subtle visual edge diffing (gained/lost/strengthened neighbor links).

### Navigation & Search
- 3D orbit, fly, and zoom camera with smooth inertia and picking (raycast or GPU ID buffer).
- **Semantic search:** Embeds the query via EmbeddingGemma2 and highlights/focuses nearest documents in 3D space.
- **Lexical search:** Fast substring/token filtering across titles and body text.
- **Smooth focus transitions:** Selecting a document glides the camera into reading/editing distance and cleanly unfocuses back to the cloud.

---

## 7. Phased Development Roadmap

- **Phase 0 — Platform, Build/Test & Text Foundation**
  CMake + Ninja + CTest scaffold with `debug-asan` (ASan/UBSan/LSan), custom allocator/arena safety guards, and headless core library separation from the Wayland/Vulkan shell; native Wayland window + Vulkan swapchain, HiDPI fractional scaling, `xkbcommon` input, system fonts via `fontconfig` + FreeType/HarfBuzz MSDF/glyph atlas, 3D camera, 60+ FPS baseline rendering.
- **Phase 1 — Read-Only GFM + LaTeX Renderer**
  Custom incremental C GFM+LaTeX parser (pragmatic subset, no HTML, exact source byte spans, first-class math tokenization, YAML frontmatter, document-level `[[wikilinks]]`), unified `VBOX` / `HBOX` / `GRID` + glue layout engine with `(width, height, depth)` baselines and arena allocation, crisp document rendering both flat (2D) and on 3D planes.
- **Phase 2 — 3D Embedding Cloud (`~/Wiki`, Read-Only)**
  Read-only `~/Wiki` ingestion (~12k docs), multi-chunk section splitting, `llama-server` (`http://localhost:8180`, `EmbeddingGemma-2_Q8`) client via `embed_provider_t`, versioned binary cache in `~/.cache/td3/`, UMAP 3D projection, 3-tier instanced LOD rendering, spatial picking, wikilink resolution, and semantic + lexical search.
- **Phase 3 — Live-Preview Editor**
  Piece-table or gap-buffer text store, incremental re-parse, cursor/selection/editing with active-line/token syntax reveal, undo/redo, Wayland clipboard and IME (`zwp-text-input-v3`), new-document creation generating YAML frontmatter (`uuid`, `creation_date`, `context`), and controlled write-enable for `~/Wiki`.
- **Phase 4 — Live Semantic Feedback Loop**
  Chunk-level debounced background re-embedding on edit, fast exact k-NN recomputation, localized UMAP relaxation, smooth 3D drift and neighbor highlight/edge-diff animations.
- **Phase 5 — Future Extensions (Out of Initial Scope)**
  Optional in-process embedding backend (`llama.cpp`/`ggml`), multi-document 3D workspace layouts, clustering/tagging overlays.

---

## 8. Finalized Baseline Decisions

| Decision | Choice |
| :--- | :--- |
| **Build System** | CMake + Ninja |
| **Testing & Memory Safety** | CTest + `debug-asan` (ASan/UBSan/LSan) + custom allocator/arena guards (headless core separated from Vulkan) |
| **Corpus** | `~/Wiki` (~12,000 docs), read-only until Phase 3 |
| **Cache** | Versioned `mmap`-friendly binary file in `~/.cache/td3/` (never writes into `~/Wiki`) |
| **Markdown & Layout** | Custom C pragmatic GFM+LaTeX parser (no HTML, no pathological edge cases) + unified `VBOX` / `HBOX` / `GRID` engine |
| **Wiki Extensions** | YAML frontmatter (`uuid`, `creation_date`, `context`, `tags` metadata) + document-level `[[wikilinks]]` |
| **Embeddings** | Local `llama-server` at `http://localhost:8180` serving `EmbeddingGemma-2_Q8`, multi-chunk points for long docs |
| **Projection** | UMAP for initial global 3D layout + localized UMAP relaxation on live edits |
| **Fonts** | System fonts via `fontconfig` (multi-language fallback, user-configurable defaults) |

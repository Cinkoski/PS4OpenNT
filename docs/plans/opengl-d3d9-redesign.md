# Plan: OpenGL and D3D9 driver redesign

The draw record, submission, synchronization, and flip are planned in the GPU
driver foundations work, including how OpenGL moves from private buffer objects
and escapes to WDDM allocations and `Render`. Stages that need that interface
are marked "after submission".

Sizes are rough estimates in changed lines. Nothing here has been checked on PS4
hardware.

| Stage | Scope | Depends on | Validation | Size |
| --- | --- | --- | --- | --- |
| 1. Honest limits and errors | Make `RGBA16` and `RGB10_A2` real or unsupported. Check reported UBO, texture unit, and uniform limits against what the hardware path binds. | Nothing | Host tests | 300-500 |
| 2. Remove the heuristic shader fallback | Report link and draw failures instead of guessing attributes from the source. Add counters and a log one release before deleting the matcher and the EX2 token path. | Nothing | Host tests, then WineD3D on hardware | +200, then -1500 |
| 3. Polygon offset and two-sided stencil | Track `GL_POLYGON_OFFSET_*` and submit depth bias and back-face stencil. The escape handler accepts only the base command version. | State tracking now; submission after submission work or a KMD change | Host test, then hardware | 250 |
| 4. GPU buffer objects | A BO per buffer with dirty ranges, orphaning, and per-BO fences. Bind vertex, index, and uniform buffers directly. | CPU model now; BOs after submission | Host tests, then hardware | 900-1200 |
| 5. Typed vertex fetch and instancing | Fetch attributes in their own format, use instance counts and divisors, and pass real indices. | Stage 4 | GCN semantic VM, then hardware | 800-1000 |
| 6. Texture storage | One BO per texture with a layout for all levels and layers, then float mips, arrays, 3D, cubes, integer formats, and BC1-5. Native mips need a KMD change or `Render` for formats other than BGRA8. | Layout and codecs now | Host tests, then hardware | 1500-2000 |
| 7. Float completion | The programmable textured blit for scaled and converting copies is implemented but not checked on PS4. Float MRT remains. | MRT needs the KMD change below | Host tests, then hardware | 200 |
| 8. GLSL backend on `dxbc_gcn` | Keep the parser and linker, emit SM4/5 tokens, and move `dxbc_gcn` into a shared library. Coordinate the move with D3D11 and FL11 work. | Nothing | Compare both backends in the semantic VM | 2500-3500 |
| 9. Converge draw paths | Route fixed function, immediate mode, and blits through one path and delete the others. | Stages 2, 4, 5, 7, and submission | Host tests, then hardware | net negative |

Order: stage 1, the counters of stage 2, stage 8, and the layout part of
stage 6. After the submission work: stages 4, 5, 3, the rest of
6, and 9. Do not add geometry shaders or transform feedback before stage 8.

## KMD work needed for float MRT

- `Ps4HwMrtTargetSpan` in `ps4_hw.c` must accept float formats and size targets
  by bytes per pixel. It still accepts only BGRA8 and BGRX8 targets.
- The MRT draw operation needs an FP16 export mask for each target. The escape
  always uses 32-bit exports, which GFX7 cannot blend correctly in FP16 targets.
- A capability bit must tell `ps4ogl` that both changes are present.

## Native D3D9 driver

LiberNT runs D3D9 through WineD3D and `ps4ogl`, so `ps4d3d9` is loaded only by a
native D3D9 WDDM runtime. Keep it and accept only correctness fixes and changes
the submission work requires. Revisit it once the shared shader library exists:
translate SM1-3 to SM4 over `dxbc_gcn` and reuse the texture layout code.

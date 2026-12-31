# PS4: Native OpenGL/WGL in LiberNT

Scope: PS4-owned `dll/opengl/ps4ogl`, its WGL registration, and host tests.
The PS4 path uses LiberNT WDDM 3.2 (UMD ceiling `0x6003`, DDI `0x11007`)
and native rendering through `ps4kmt`. It does not depend on `mesa` as an
ICD backend; Mesa remains only a separate software adapter for
other devices.

## Version-reporting gate status

The ICD reports at most OpenGL 1.1 as the base profile. Programmable features and
extensions remain available for qualification, but
`wglCreateContextAttribsARB` does not create 2.x/3.x contexts until the full
FFP contract, geometry shaders, transform feedback, and queries are complete.
This blocks reporting base 2.0–3.3 even when a GL/WGL name is
returned by `DrvGetProcAddress`. Geometry and stream output exist in the P43D
ABI used by D3D11, but they are not yet compiled or submitted from GLSL
through ps4ogl.

## Status derived from code

Paths in the tables are relative to [`drivers/gpu/ps4ogl`](../../drivers/gpu/ps4ogl).
The presence of an implementation means that there is a path to verify, not that
all of its operations work on hardware.

| Scope | Evidence and limitation |
| --- | --- |
| **OpenGL 1.x / fixed-function** | `ps4ogl.c` has its own table of 336 ICD entries, native state, matrices, colors/textures, arrays, and `Begin/End`. Triangle drawing reaches GFX7 through P43D or through a driver-owned CPU rasterizer; no `_mesa_*` fallback exists. Display lists, lighting/fog, and bitmaps still require a separate result test and the missing implementations. |
| **OpenGL 2.0–2.1** | In `ps4ogl_gl3.c`, `Ps4Gl3_glCompileShader` parses the source, and `Ps4Gl3_glLinkProgram` compiles a VS/FS pair to GCN. Uniform, array, texture, FBO, and draw state is owned by ps4ogl. WineD3D is a WGL client, not a renderer. GL statuses, the log, uniforms, textures, and the resulting image require hardware-only validation independently of the `GlslGcnLinkProgram` test. |
| **OpenGL 3.0–3.1** | `ps4ogl_fbo.c` and `ps4ogl_gl3.c` contain entries for FBO/MRT, VAO, range mapping, UBO, and transform feedback. The driver rejects transform-feedback capture requests because it does not support writing the results. The 3.0 and 3.1 increments must be separated and legacy behavior, including the `ARB_compatibility` conditions for 3.1, must be checked instead of applying 3.2 profile rules to them. |
| **OpenGL 3.2–3.3 core** | The code has its own core table, VAO/VBO/EBO, PBO/UBO, FBO, and GLSL VS/FS. The 3.2/3.3 context is blocked because GLSL geometry and transform feedback do not execute through the backend. Exporting the procedure alone does not raise the context version. |
| **OpenGL 3.2–3.3 compatibility** | The compatibility model does not create a Mesa context. Built-in attributes and uniforms are read from `PS4OGL_NATIVE_STATE`; the continuing lack of geometry/transform feedback still blocks acceptance of the 3.x profile. |

| Area | Evidence and limitation |
| --- | --- |
| **GLSL → GCN** | `glsl_gcn_parse.c` handles preprocessing and parsing, while `glsl_gcn_codegen.c` links and emits VS/PS together with reflection of inputs, varyings, uniforms, samplers, and blocks. The compiler explicitly rejects texture sampling in VS because of the ABI descriptor table. `Ps4OglSubmitGl3ProgDraw` in `ps4ogl.c` assembles descriptors, constants, and draw state; correct ISA bytes do not verify that data. |
| **VBO / VAO** | In `ps4ogl_gl3.c`, the buffer-name table belongs to the share group, but VAOs, attributes, and buffer bindings are not shared. Deleting a name does not release memory that remains bound in another context or an inactive VAO. The full set of integer/normalized formats and the boundaries of sizes and ranges still need to be tested. |
| **PBO / UBO** | `Ps4OglGl3GetPboPtr`/`ReadPbo`/`WritePbo` connect the buffer table to `TexSubImage`, `GetTexImage`, and `ReadPixels` in the FBO. `Ps4Gl3_glBindBufferRange` checks the reported 256 B alignment and a nonzero size for the bound UBO. It still limits a read against the current buffer length only at draw time; the original 3.3 specification and the later `ARB_uniform_buffer_object` revision differ on the error raised when binding a range beyond the end of the buffer. `glsl_gcn.h` has three hardware UBO slots; the GL binding-point limit is not the same limit. The per-stage and combined block limits, the fragment texture units, and the uniform component limits report what the compiler binds, which is below the OpenGL 3.3 minimum for blocks and texture units. |
| **FBO / RBO** | `Ps4OglFboCheckFramebufferStatus` checks, among other things, the existence and formats of attachments. On PS4, clear, programmable drawing, readback, and blitting of a single level-0 color layer, as well as copying from an attached layer at another level, have been confirmed. This is not rendering to an entire layered image. `Ps4Fbo_glRenderbufferStorageMultisample` accepts only `samples=0` because there is no real MSAA storage. Sample compatibility, MRT, and resolve still require separate trials. |
| **Textures and samplers** | `ps4ogl_fbo.c` handles definition, transfers, and RGB(A) mipmap generation for 2D, 3D, and 2D arrays. GLSL reflection selects the correct texture and GPU descriptor, but only the selected base level reaches hardware. `Ps4Fbo_glTexStorage*` still uses only level 0, and the `CompressedTex*` paths skip the data or are empty. Remaining work includes, among other things, sampling the mipmap chain, mipmap generation for the remaining targets, full filtering of 3D and cube textures, sRGB, and integer formats. Float color images (`R16F` to `RGBA32F` and `R11F_G11F_B10F`) have real float storage for a single level and one color target; float MRT reports `GL_FRAMEBUFFER_UNSUPPORTED`. `glBlitFramebuffer` and `glCopyTex*` move matching float layouts by sDMA. Scaling, flips, copies inside one buffer object, and conversion between float formats or to and from BGRA8 draw a textured quad through `GFX3D_PROG_DRAW`; without that path they raise `GL_INVALID_OPERATION`. Float storage and these copies have not been checked on PS4. |
| **Sync / queries** | A fence records submitted GFX and sDMA operations; its handle is available in shared contexts. `glWaitSync` waits on the client side instead of queuing a dependency on the GPU side. `GL_PRIMITIVES_GENERATED` counts primitives before rasterization in core. `GL_SAMPLES_PASSED` reports 32 bits in core only with a miniport exposing `PS4GPU_CAP_GFX3D_OCCLUSION`, and zero without it. `GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN` still reports zero. Verification of actual `ZPASS_DONE` results on the ICD path is waiting for boot with a matching miniport. |
| **Caps / extensions** | `Ps4OglNativeGetString` reports the actually accepted context version and extension list. `glGetStringi` uses the same logical list in `ps4ogl.c`. VS geometry/texture limits and extensions dependent on unmet stages are zeroed or not reported; a non-null procedure address alone does not raise a capability. |

### WGL — separate contract

- `ps4ogl.spec` exports `Drv*`; `DrvGetProcAddress` returns WGL extensions,
  followed by GL entries from the GL3 and FBO tables. Classic `wgl*` calls are
  handled by [`opengl32/wgl.c`](https://github.com/LiberNT/libernt/blob/8620efc247d0258023e4676688656b8bda894d17/dll/opengl/opengl32/wgl.c) with the ICD table
  obtained from `DrvSetContext`.
- `Ps4OglWglCreateContextAttribsARB` passes the version/profile to
  `DrvCreateContext` through TLS and ignores the flags/layer-plane values.
  `Ps4OglWglMakeContextCurrentARB` calls `wglMakeCurrent` for the draw DC and
  remembers the read DC; the getter alone does not prove that the correct drawable is being read.
  The pbuffer is based on a compatible DC and DIB.
- [`WGL_EXT_swap_control`](https://registry.khronos.org/OpenGL/extensions/EXT/WGL_EXT_swap_control.txt)
  allows a positive interval to be clamped to the implementation maximum.
  The interval belongs to the window, defaults to `1`, and is shared by its
  contexts. Positive requests are clamped to `1`; negative values
  and the absence of a current window are rejected. `WGL_EXT_swap_control_tear` is not reported.
  Direct presentation and the DWM callback read the interval from the target window.
  An A/B trial on PS4 confirmed the default `1` and separate
  window state. Timing `SwapBuffers` calls showed no blocking for
  the full refresh period and does not measure the spacing between displayed frames.
  `opengl32` passes `SyncType` on the system shared-surface
  path, but the preferred DWM GPU-texture path does not use that value.
  Presentation pacing control has therefore not been confirmed in all modes.
  On December 18, 2026, a physical OpenGL 1.1 trial passed 36/36 samples for the main
  window and 54/54 GL/GDI samples in ten consecutive runs. The test
  synchronizes the final `SwapBuffers` through `glFinish()` before reading the screen
  through GDI; the result confirms rendering and publication, not full swap-control pacing.
  After classifying a transient DMA-admission shutdown as `DEVICE_BUSY`,
  the same ten GL/GDI runs completed without a TDR, DMA fault,
  or `STATUS_DEVICE_NOT_READY` return; damage passed 39/39, blur completed without error,
  and a subsequent warm boot preserved empty queues and `faults=0 tdrs=0`. After activating
  the final KMD/UMD pair (`a45e9059…`), the result was reproduced once more: 10/10
  mixed runs at 54/54, three VBlank trials at 120/120, and two warm-boot returns. The system
  PE32 process passed primary 36/36 and three consecutive mixed runs at 54/54. This
  qualifies GL 1.1 and DWM publication for 9923, not GL 2.x/3.x.

### Integration boundaries

- **WineD3D is a client, not the ICD backend.** `adapter_gl.c` and `context_gl.c`
  in [`dll/directx/wine/wined3d`](https://github.com/LiberNT/libernt/tree/8620efc247d0258023e4676688656b8bda894d17/dll/directx/wine/wined3d) create
  a context through WGL and probe versions, extensions, and addresses. ps4ogl has
  paths tailored to its helper shaders, FFP, and blits. A correct image on
  such a path does not replace a general GL test, and a correct test shader does
  not prove compatibility with WineD3D.
- **WDDM 3.2/KMD.** `Ps4OglCreateSharedState` opens the adapter through `ps4kmt`.
  BOs, GFX/sDMA fences, blit, and present go through this interface. For example,
  [`Ps4KmtGfx3dProgDraw`](../../drivers/gpu/ps4kmt/ps4kmt.c) fills
  the P43D header and submits the request through an escape; this is not proof that every draw
  goes through the WDDM scheduler. The shared
  [`ps4_wddm_3d.h`](../../sdk/include/ps4/ps4_wddm_3d.h)
  remains unchanged.
- **WoW64.** [`dll/opengl/CMakeLists.txt`](https://github.com/LiberNT/libernt/blob/8620efc247d0258023e4676688656b8bda894d17/dll/opengl/CMakeLists.txt)
  builds ps4ogl for `amd64` and for a dedicated i386 child build with the
  `WOW64_I386_PS4_OPENGL` flag. `KMTQAITYPE_UMOPENGLINFO`
  in [`d3dkmt.c`](../../drivers/gpu/ps4dxgkrnl/d3dkmt.c) selects the
  `OpenGLDriverName` or `OpenGLDriverNameWow` entry according to the client's bitness.
  [`ps4gpu.inf`](../../drivers/gpu/ps4gpu/ps4gpu.inf) points to
  `ps4ogl.dll` for both bitnesses. The build layer verifies that the i386 binary
  is built by the child, is PE `i386`, and lands in SysWOW64. A probe on the console
  of the module actually loaded is still required; the build does not
  replace an OpenGL loader test.

## Increments and acceptance criteria

Each subsequent increment consists of one contract, a case that first exposes
the problem and then passes, and a positive and negative result. Where the
backend may be a stub, the host test must check arguments, state, data,
cleanup, and error handling rather than attributing hardware results to the stubs.

Indexed UBO state reads in `glGetInteger64i_v` no longer narrow the offset
or size to 32 bits and do not overwrite the output for an invalid
index. `glGetIntegeri_v` clamps the result to the type's range in accordance with
[OpenGL 3.3 Core, §6.1.1–6.1.2](https://registry.khronos.org/OpenGL/specs/gl/glspec33.core.pdf).
The `ps4ogl.bind_ubo_range` test checks correct reads, unchanged output
on error, and synthetic values above 32 bits without allocating such
buffers. The binding rules and available-memory limit have not changed.

| Increment | Acceptance criterion |
| --- | --- |
| **0. Unsigned GLSL literals — complete** | Identical PS code for the same values written in octal/decimal/hexadecimal; parser rejection of `08u`. |
| **1. GL 1.x / FFP** | Separate cases for `Begin/End`, arrays/lists, matrices, lighting/fog, textures, and depth/blend state. Compare the result of the Mesa path and hardware path for the same scene, including the GPU → CPU → GPU transition and the expected `glGetError`. |
| **2. GL 2.x / GLSL** | A GLSL 1.10/1.20 suite with valid and invalid source, a varying interface with matching and mismatching types, and several helper shaders. Check reflection, statuses/logs, and draw parameters; do not count a substitution with FFP/blitter as GLSL success. |
| **3. GL 3.0/3.1: buffers, FBOs, and textures** | Separate increments for VAO/VBO/EBO, PBO `PACK`/`UNPACK`, UBO `std140`, and FBO. On the host, check ranges at the buffer boundary, alignment, byte-by-byte stride/skip, binding after deletion, and failed transfers without partial writes. For images, separate draw/read, check incomplete-FBO statuses, color/depth/stencil, mips, layers, MRT, and blit/resolve. Track transform feedback and the remaining 3.0/3.1 requirements as separate gaps until they pass tests. |
| **4. GL 3.2/3.3: profiles and drawing** | Separate core and compatibility tests for 3.2 and 3.3: errors for legacy operations and a missing VAO in core, alternating FFP/GLSL in compatibility, and separate reference images for instancing, integer attributes, geometry shaders, and samplers. Do not consider a profile complete if even one required path is missing. |
| **5. Sync and queries** | With call recording, check waiting for the correct fence, flags, timeout, error result, ordering, and deletion; ultimately, check actual GPU ordering on the backend and different results for full occlusion and visible samples. Lack of a backend contract blocks hardware acceptance. |
| **6. WGL independently of GL version** | Tests of pixel formats, invalid attributes and `GetLastError`, contexts and TLS on two threads, shared objects without state leakage, different draw/read DCs, the pbuffer lifecycle, and the swap interval. For present, measure actual pacing, not the value returned by the getter. Compare WGL behavior with Windows 11 on the corresponding profile. |
| **7. Reporting and integration** | A matrix of required functions, errors, ranges, and effects for each version/profile, with WGL tracked separately. Compare strings, indexed enumeration, and limits with what the ICD executes; repeat the WineD3D probe and separate amd64 from WoW64. Make the decision to change the declaration only on that basis. |

As part of GL 3.0, `glMapBufferRange` rejects a zero length, unrecognized
flags, and invalid access combinations in accordance with
[OpenGL 3.3 Core, §2.9](https://registry.khronos.org/OpenGL/specs/gl/glspec33.core.pdf).
`glFlushMappedBufferRange` requires an active map with `GL_MAP_FLUSH_EXPLICIT_BIT`
and validates the range relative to the beginning of the map, not the entire buffer. The host regression
`ps4ogl.map_buffer_range` also checks that a failed attempt does not change the map
and that a correct write can be read after remapping. This is not a measurement
of GPU synchronization.

`glCopyBufferSubData` rejects a mapped source or destination and overlapping
ranges in the same buffer. The same host test compares data after rejected
copies and after a correct copy between adjacent ranges and
between different buffers.

`glIsVertexArray` distinguishes a name from `glGenVertexArrays` from an object after
its first binding. `glBindVertexArray` rejects foreign or deleted names
without changing the binding, in accordance with the OpenGL 3.3 VAO contract. The
`ps4ogl.vertex_array` test checks the lifecycle of two names and unbinding after
deletion of the active VAO. WineD3D generates names before binding them;
execution of the entire WineD3D path remains unverified.

The next preprocessor increment handles `&`, `^`, and `|` in `#if` and `#elif`,
while preserving the precedence of comparison and logical operators. The host test
`preprocessor_bitwise` selects a branch based on a mask and checks
the uniform name visible in reflection (FAIL → PASS). The entire compiler regression
passed under ASan/UBSan: 20/20.

### Verified OpenGL 3.2 increment

- `glGetBufferParameteri64v` returns the size and mapping range without
  narrowing to 32 bits. Programmable indexed drawing decomposes
  primitives before adding `basevertex`; fixed-function mode remains
  outside the scope. See [OpenGL 3.2 Core, §2.8 and §6.1](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- `GL_DEPTH_CLAMP` disables clipping against the near and far planes.
  On PS4, with `glDepthRange(0.25, 0.75)`, the `GL_LESS` test rejected a fragment
  at depth 0.76 and accepted a fragment at depth 0.74. `glReadPixels` obtains
  depth from the hardware Z32 surface rather than from Mesa's software buffer:
  the default-framebuffer measurement changed from 1.0 to the expected 0.75.
  Tile boundaries, `GL_PACK_*` settings, PBOs, and independent
  draw/read FBO bindings were checked. A reversed depth range requires a separate
  test with the new `ps4gpu.sys`.
- `glReadPixels` reads hardware S8 stencil from a separate plane.
  It supports `GL_STENCIL_INDEX` and both packed `GL_DEPTH_STENCIL` types
  in the core default framebuffer and supported single-sample FBOs.
  On PS4, drawing with color and depth writes disabled
  wrote `0xCE` to stencil while leaving `0x54` outside the geometry.
  A scissor crossing tile boundaries, `GL_PACK_*` settings,
  both format byte layouts, and PBO errors were checked. Packed readback from a named FBO requires
  a shared depth/stencil image. MSAA and general mixing of CPU/GPU writes
  remain outside this increment. Partial stencil clear masks
  are verified separately in `MaskedStencil`. See [OpenGL 3.2 Core, §4.3.1](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- `glClientWaitSync` distinguishes a timeout from a backend error. The host regression
  `ps4ogl.sync_point` verifies that GFX and sDMA use a shared
  time budget and that a completed GFX fence alone does not mean sDMA is ready.
  `glWaitSync` has a temporary CPU-side wait limited to
  one second. It does not yet satisfy the immediate-return contract
  in [ARB_sync, §5.2.1](https://registry.khronos.org/OpenGL/extensions/ARB/ARB_sync.txt).
- Core rejects, among other things, `glBegin`/`glEnd`, display lists, unified
  `glGetString(GL_EXTENSIONS)`, drawing without a VAO, and indices from
  client memory. `glGetStringi` still works. The GL 1.1 table of commands retained in core
  was derived from the [Khronos OpenGL Registry](https://github.com/KhronosGroup/OpenGL-Registry/blob/main/xml/gl.xml);
  see also [OpenGL 3.2 Core, §2.8–2.10 and Appendix E.2](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
  Instanced drawing checks a negative instance count and, for zero,
  validates the call without submitting geometry.
- `glMultiDrawArrays` and `glMultiDrawElements` execute separate ranges
  through the existing draw path; they skip empty ranges, and the indexed variant
  interprets each address as a separate offset into the bound EBO.
  All multi-draw variants reject negative counts before submitting
  the first draw. `glMultiDrawElementsBaseVertex` applies a separate
  `basevertex` to each range; an empty call still validates the index type
  and VAO. Both `glDrawRangeElements` variants reject `end < start`.
- Shared contexts have independent VAOs, current attribute values,
  buffer bindings, and active-program selection. A deleted VBO/EBO continues
  to render if it remains bound in an inactive VAO or another context.
  A deleted program remains usable until it is detached or the last context
  using it closes. The host checks also covered reuse of a buffer name and
  resizing and reordering of the program table while a program is active.
  See [OpenGL 3.2 Core, §2.11 and Appendix D](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- Geometry-shader compilation reports lack of support instead of returning success,
  after which the linker used to skip that stage. The same VS/FS pair can still be linked
  after the geometry shader is detached.
- `glTexImage3D`, `glTexSubImage3D`, and `glGetTexImage` operate on all
  slices of level 0 of `GL_TEXTURE_3D` and `GL_TEXTURE_2D_ARRAY` textures.
  The trials compare bytes in adjacent slices, XYZ offsets, strides, skipped
  pixels, rows, and images, byte swapping, and PBO boundaries.
  A rejected redefinition with an invalid PBO preserves the previous image.
- A fragment shader reads the correct 3D or array-texture descriptor,
  even when the same unit has a 2D texture bound separately. Checks covered
  `texture`, `textureSize`, `texelFetch`, `textureLod` at level 0,
  `textureGrad`, the layer range, and an R-wrap change made by a sampler.
  For arrays, coordinate `0.5` selects layer 1, including with linear
  filtering in XY. Linear interpolation along Z for 3D has not been confirmed.
- `glFramebufferTextureLayer` addresses a single level-0 color slice.
  Comparing the entire texture after drawing, the color mask, clearing with
  scissor, and blitting (1:1, scaled, and flipped) confirmed that
  the operations do not alter the remaining pixels. After attaching the entire image
  through `glFramebufferTexture`, `glCheckFramebufferStatus` returns
  `GL_FRAMEBUFFER_UNSUPPORTED`; the driver does not treat it as the first layer.
  See [OpenGL 3.2 Core, Chapters 3 and 4](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- `glCopyTexSubImage3D` copies from the current read FBO to the specified level
  and XYZ slice, independently of the draw-FBO binding and PBO settings.
  Reading two different rows of the default framebuffer in
  OpenGL order and no write on an invalid layer or `GL_NONE` were confirmed.
- Definition, update, readback, and layer attachment support
  levels other than zero for `GL_TEXTURE_3D` and `GL_TEXTURE_2D_ARRAY`. `glGenerateMipmap`
  reduces RGB(A) from `GL_TEXTURE_BASE_LEVEL` to the natural end of the chain
  or `GL_TEXTURE_MAX_LEVEL`. For 3D, it also reduces Z; in an array
  texture, it filters layers separately. Exact mipmap bytes were compared for
  even and odd dimensions, as were behavior of out-of-range levels
  and writes between mips. `textureSize` and `texelFetch` at LOD 0 operate on
  the selected base level. The P43D ABI was not changed: hardware still does not
  select between levels or filter between them. See
  [OpenGL 3.2 Core, §3.8](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- FBO names and bindings, read and write selectors, and PixelStore are
  context-local. Textures, renderbuffers, and samplers remain
  shareable. Deleting a name detaches the object from bindings and currently
  bound FBOs only in the calling context. References in other
  contexts retain the same object, including after the name table grows.
  The probe compares exact pixels from attachments and textures and layer
  selection through the active sampler (`GL_REPEAT` or `GL_CLAMP_TO_EDGE`).
  All 32 reported units can now be addressed. The probe tries
  unit 31 and confirms rejection of index 32 without changing bindings.
  This is still below the minimum of 48 for 3.2; it also does not increase the compiler's limit of eight
  samplers per fragment shader or enable VS sampling.
  See [OpenGL 3.2 Core, §4.4 and Appendix D](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf)
  and [ARB_sampler_objects](https://registry.khronos.org/OpenGL/extensions/ARB/ARB_sampler_objects.txt).
  The trials switch contexts on one thread; they do not prove the safety of
  concurrently modifying the same image.
- `GL_PRIMITIVES_GENERATED` counts primitives from
  accepted calls on the CPU side before rasterization in core. Instances,
  multi-draw, primitive restart, incomplete geometry, a rejected draw to
  an incomplete FBO, and query lifecycles in contexts sharing
  other objects were checked. This is not a measurement of GPU samples.
- Without a geometry shader, the four adjacency modes skip adjacency
  vertices in accordance with [OpenGL 3.2 Core, §2.6](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
  Both triangle modes produced images identical to their ordinary counterparts.
  The indexed restart test preserved `basevertex` and
  `gl_VertexID` values in both segments. Both line modes produced correct counters,
  but no pixels, just like ordinary lines. The candidate `ps4gpu.sys`
  sets a width of one pixel in `PA_SU_LINE_CNTL` based on
  [AMD GFX 7.2 registers](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/amd/include/asic_reg/gca/gfx_7_2_d.h)
  and 12.4 fixed-point encoding in [RadeonSI](https://gitlab.freedesktop.org/mesa/mesa/-/blob/main/src/gallium/drivers/radeonsi/si_state.c).
  The cause has not yet been confirmed on hardware with this miniport.
- `GL_RASTERIZER_DISCARD` writes no color, depth, or stencil
  during programmable drawing and `Clear`/`ClearBuffer*` commands.
  The generated-primitives counter still works, and an incomplete FBO
  still raises an error. Drawing again after disabling the state was confirmed.
  See [OpenGL 3.2 Core, §3.1 and §4.4.4](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- `GL_SAMPLES_PASSED` uses the existing `ZPASS_DONE` packets in the ICD/miniport
  pair. The private draw command supplies a separate BO handle and
  a checked result offset. The ICD reads pairs of RB counters only after the
  GFX fence, sums the differences, and rejects incomplete snapshots. A long measurement
  rotates the BO every 256 draws. The probe requires, among other things, 64 visible samples without
  color writes, zero on depth rejection or discard, and a result of
  `257 × 64` after BO rotation. On the running miniport, detection of
  the feature's absence was confirmed, not a hardware measurement.
- In core, `glBeginConditionalRender`/`glEndConditionalRender` use
  the `GL_SAMPLES_PASSED` result in accordance with §2.15. When the predicate is zero,
  draws and `Clear`/`ClearBuffer*` write no result, and a draw does not increment
  the primitive counter. Pixel readback and FBO validation still work.
  `NO_WAIT` modes may execute commands unconditionally if the fence is not
  ready; region modes use the result for the entire image.
  Empty-query behavior, API errors, and continued rendering after the end of the range were confirmed. A nonzero
  predicate from a GPU measurement has not yet been verified.
- `glProvokingVertex` stores the selection separately for each context
  and rejects an invalid mode without changing state. In the new ICD pair,
  it passes the `LAST` selection to `PA_SU_SC_MODE_CNTL.PROVOKING_VTX_LAST`
  in a core draw; existing D3D commands without this flag remain
  unchanged. A flat-shaded fan is expanded so that the first mode
  selects the perimeter vertex rather than the center, without changing triangle
  winding order. This is a path negotiated with the miniport; on
  the previous one, isolation and validation were confirmed, not improved pixels.
- `glTexBuffer` retains a reference to the shared buffer object,
  not just its name. Overwriting or reallocating the buffer is
  visible at the next draw without attaching it again.
  `samplerBuffer`, `isamplerBuffer`, and `usamplerBuffer` read
  typed GFX7 elements through `texelFetch`; `textureSize` returns their
  count, capped at 65536. Data for draw time enters the
  existing upload ring with a fence. R, RG,
  and RGBA formats from OpenGL 3.2 Table 3.15 were confirmed, including exact values and default
  channels for integer and floating-point types.
- The vertex shader uses the existing resource table of the draw
  command even when the fragment shader reads other descriptors. On PS4,
  position and color fetches from buffer textures,
  sampling of 2D and 3D images, and reads of 2D-array texture layers were checked.
  Ordinary `texture` and `textureOffset` use the base LOD in the vertex
  shader, without screen-space derivatives. The command layout
  and miniport descriptor format were not changed.
- In core, `glLinkProgram` does not replace a rejected program with a legacy heuristic:
  `GL_LINK_STATUS` is false, and the log contains GCN diagnostics.
  A failed relink preserves the active code and uniform values
  until the program is detached. A repeated `glUseProgram` requires
  successful linking. Missing `main`, preservation of pixels after
  relinking, and a return to drawing after fixing the source were confirmed. See
  [OpenGL 3.2 Core, §2.11](https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf).
- The compiler allocates filtering descriptors independently of
  SRV slots and shares that allocation between VS and FS. `textureSize` and
  `texelFetch` do not consume such a descriptor. A fifth independent filtering
  sampler exceeds the current path's capability and causes
  a link error in core instead of using another sampler's filtering or wrapping.
  The miniport ABI was not changed: the pipeline still has eight SRVs and four
  filtering descriptors per draw command.

On PS4 Slim, the local `VolumeMips` candidate passed 213/213 checks and six
`glmark2 --validate` scenes in legacy mode. In subsequent A/B trials, the result improved
from 139/153 to 153/153 for 3D and 2D-array transfers, from 153/161 to 161/161
for descriptor selection, from 164/167 to 167/167 for GLSL edge cases,
from 171/185 to 185/185 for a single FBO layer, and from 185/187 to 187/187
for scaled blitting. Layer copy: 187/193 → 193/193; separate levels,
generation, and edge cases: 195/213 → 213/213.
FBO, PixelStore, and renderbuffer isolation: 217/223 → 223/223
(`FramebufferObjects`); texture units and their bindings: 227/231 →
231/231 (`TextureBindings`); sampler bindings and parameters: 235/241 →
241/241 (`SamplerBindings`). `CombinedTextureUnits` passed 264/264
checks and six legacy scenes; the previous build rejected unit 31, so
the probe skipped dependent sampling trials using that unit.
`PrimitiveQueries`: 268/282 → 282/282. `Adjacency`: 283/288 → 286/288;
two line-image cases do not pass. After adding the `gl_VertexID` trial,
the same binary test produced 291/296 for `Adjacency` and 294/296 for
`RasterizerDiscard`; the three differences concern discard state, its effect on
buffers, and the `ClearBufferfi` error. With the older miniport running:
`OcclusionPair` 295/297, `ConditionalRender` 308/310; two line images still
do not pass. The same probe, extended with flat
shading, produced 312/320 for `ConditionalRender` and 315/320 for
`ProvokingVertex`. The three remaining flat-shading errors concern
a triangle strip in both modes and a fan in `LAST` mode. Forcing occlusion adds
one missing-feature error (314/320).
The buffer-texture increment improved the result from 321/407 to 402/407
(`TextureBuffer`), including all 30 formats, metadata, and exact
RGBA. The vertex shader with buffer textures: 404/410 → 405/410
(`VertexTextureBuffer`). Image textures in the vertex shader:
406/417 → 412/417 (`VertexSampling`). The new image comparison
covers base LOD, texel offset, `textureLod` for 3D,
`textureSize` and `texelFetch` for 2D arrays, and overriding the wrap
mode through a sampler object. Five failed cases
remained unchanged (two line images and three flat-shading cases). The same
extended probe produced 418/429 for `VertexSampling`, 422/429 for
`LinkDiagnostics`, and 424/429 for `SamplerDescriptors`. The last two
corrected trials compare exact pixels while swapping
`REPEAT` and `CLAMP_TO_EDGE` modes between VS and FS (SRV slots 0 and 4).
This ICD passed six `glmark2 --validate` scenes in legacy mode.
The ICD, `ps4-gl32-sampler-descriptor-probe.exe` probe, and manifest
were verified at `C:\PS4-Tests\ShaderCheck\GL32-Increment1\SamplerDescriptors`;
the trials work with the older miniport running, without a restart.

`FragmentLocations` adds `glBindFragDataLocation` and `glGetFragDataLocation`.
The linker reserves ranges of active arrays and explicitly located outputs before
automatic assignment. A collision reports a link error without changing
the program already bound to the context. Assignment changes take effect only after
successful linking. On PS4, the same probe produced 427/445 for `SamplerDescriptors`
and 440/445 for `FragmentLocations`; the two line images
and three flat-shading trials remained failed. Logical output 0 writes exact blue
RGBA `(0,0,255,255)` to `GL_COLOR_ATTACHMENT1` without changing attachment 0.
The transport in the running miniport configures only MRT0, so the ICD emits no exports
to the remaining hardware slots: without that restriction, readback returned
magenta `(255,0,255,255)`. This is not hardware MRT support.
The ICD, probe, and manifest were verified at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FragmentLocations`; all
six legacy scenes also passed.

`IndexedColorMasks` moves the `glColorMaski` masks into the context and restores
the common mask for all slots after `glColorMask`. `glClear` and
`glClearBufferfv` select a mask by draw-buffer number, not
attachment number. With attachment assignments swapped, readback on PS4
confirmed separate R and G channels and preservation of masked channels.
A context sharing objects retained its own masks. The result of the same probe
was 443/456 → 451/456; the five known rasterization errors remained unchanged.
The package with its manifest is at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\IndexedColorMasks`.

`IndexedBlendEnable` stores the `glEnablei(GL_BLEND, ...)` state separately
for each draw buffer and context. Ordinary `glEnable/glDisable`
updates every slot. On PS4, pixel readback confirmed that
enabling blending in slot 1 does not alter drawing in slot 0.
The same probe produced 459/473 → 468/473; the five known rasterization
errors remained. The package and manifest are at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\IndexedBlendEnable`.

`SparseMrt` adds a separate programmable draw command for eight
slots, used only after that capability is detected in the miniport. It does not change
the WDDM command ABI or the existing MRT0 path. The compiler packs
GCN exports without gaps but retains the logical positions in the CB mask. The miniport
checks the format and range of each buffer, accounts for the indexed color
mask and blend enable, and assigns the same fence to all
used buffers. `glDrawBuffers` rejects a duplicate target without changing
the mapping and selects `GL_NONE` after `n = 0`.

On the host, nine `ps4ogl.*` regressions and 23 GLSL → GCN trials passed.
On PS4 with the existing miniport, the new ICD passed six legacy scenes.
The extended probe produced 478/490 → 481/490. Three
`glDrawBuffers` trials improved; four writes to hardware
slots 2/7 and five earlier rasterization trials remained. **This does not confirm MRT
on hardware.** The AMD64 pair, probe, and manifest are at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\SparseMrt`. Boot a copy of
LiberNT with this `ps4gpu.sys` from separate media with driver restoration available.
From the package directory, run `ps4-gl32-mrt-probe.exe --require-mrt`.
One call should write exact colors to attachments through slots
0, 2, and 7. The probe also checks masks, blending, detachment of slot 0,
and fragment rejection by the depth test.

`Mip2D` adds independent RGB(A) images for `GL_TEXTURE_2D` levels, including
PBO transfers, `glCopyTexImage2D` and `glCopyTexSubImage2D`, FBO attachments,
and generation from `GL_TEXTURE_BASE_LEVEL` to `GL_TEXTURE_MAX_LEVEL`
or a 1 × 1 image. The probe on the same miniport produced 470/489 for
`SparseMrt` and 484/489 for `Mip2D`, with no new failed trials.
It passed exact pixel readback after generation, PBO transfer, copying,
and drawing to a nonzero level, as well as `texelFetch` from the selected base
level. The five failed trials still concern adjacency lines and the provoking-vertex
convention. All six legacy `glmark2 --validate` scenes passed.
`ps4ogl.dll`, `ps4-gl32-mip2d-probe.exe`, and the manifest are at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\Mip2D`; they do not require replacing
the miniport. This is not yet multi-level sampling: the current descriptor
exposes one image regardless of the number of stored levels.

`NativeMip2D` is a candidate implementation of native multi-level
RGB(A) 2D sampling in the core profile. Only after negotiating the capability with the miniport does the ICD
pack the chain from the selected base level into one buffer, repack it after
an image change, and wait for GPU use of the previous copy to finish.
Before setting `LAST_LEVEL`, `POW2_PAD`, and the tiling index, the miniport
checks dimensions, pitch, alignment, and the available buffer range. The
`LINEAR_ALIGNED` layout follows the CIK rules in [Mesa AddrLib 1] and the fields
in the [GFX7.2 header]. Ordinary WDDM
command descriptors and the legacy path were not changed.

The AMD64 pair was built, and ten host `ps4ogl.*` regressions passed.
On PS4 with the existing miniport, the trial forcing native mipmaps
and texture completeness passed 501/514: both shaders linked,
but without the new miniport eight pixel comparisons dependent on
the native chain failed, alongside five known rasterization errors.
**This does not confirm operation of the new layout on the GPU.** The pair, probe,
and manifest were verified after reading from
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\NativeMip2D`. After booting the
matching `ps4gpu.sys` from recoverable media, run
`ps4-gl32-native-mip2d-probe.exe --require-native-mips` in that directory. The probe checks
dynamic LOD in VS and FS, trilinear filtering, derivatives, chain
boundaries, and image updates after a CPU write and FBO clear.

`TextureCompleteness2D` directs `sampler2D` in the core profile to the explicit
`GL_TEXTURE_2D` binding instead of using the untyped selection
retained for legacy mode. It uses opaque black when the base
image is missing or empty, or when the effective filter requires mipmaps
with missing or inconsistent levels. This behavior follows
[OpenGL 3.2 core] (§2.11.4, §3.8.12, and §3.9.2); a sampler object can
change completeness according to [ARB_sampler_objects]. Incompleteness
detection requires neither a native chain nor a new miniport.
On PS4, the `--check-2d-completeness` probe passed **488/502 → 497/502**,
including exact pixels from VS and FS. The five earlier
rasterization errors remained unchanged. The app-local package with its manifest is at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\TextureCompleteness2D`.

`TextureRectangle` selects the separate `GL_TEXTURE_RECTANGLE` binding in
the core profile and supports pixel coordinates in the vertex shader as well.
A new object starts with filter `GL_LINEAR` and `GL_CLAMP_TO_EDGE`.
Rejecting an invalid filter, wrap mode, or base level does not
change the previous state. An incompatible sampler or missing image yields
a black pixel with alpha 1, not the image bound to `GL_TEXTURE_2D`.
The same probe with `--check-2d-completeness --check-rectangle` produced
497/508 before the change and 510/515 after it; previously, failure to link
prevented seven pixel comparisons. All 13 new trials
passed, and the five known rasterization results did not change.
All six legacy `glmark2 --validate` scenes passed. The package, probe, and
manifest are at `C:\PS4-Tests\ShaderCheck\GL32-Increment1\TextureRectangle`.

`Texture1D` adds a separate binding and `sampler1D` reflection in the core profile,
scalar coordinates in VS and FS, and 1D RGB(A) images.
Mipmap levels can be defined, updated, generated, and read.
The selected level serves as a sampling source and as an FBO target, including
when copying an image. A missing complete image yields a black pixel with
alpha 1. Native filtering of an entire 1D chain is not supported.
On PS4 with the existing miniport, the same probe with
`--check-2d-completeness --check-rectangle --check-1d` produced **512/533 →
528/533**. All 18 1D trials passed, including a GPU color write to
a nonzero FBO level; five earlier rasterization errors
remained. All six legacy `glmark2 --validate` scenes passed.
The DLL, probe, and manifest verified after readback are at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\Texture1D`.

`Texture1DArray` adds the separate `GL_TEXTURE_1D_ARRAY` binding and
`sampler1DArray` in VS and FS. The RGB(A) image has one row per
layer; mipmap generation reduces width but preserves the number of
layers. `glCopyTexSubImage2D` maps successive FBO rows to layers,
and `glFramebufferTextureLayer` allows reading, clearing, and rendering
to a single layer. The path uses the existing 1D-array descriptor
in the miniport; sampling still covers only the selected base level.
On PS4, the same probe with `--check-2d-completeness --check-rectangle
--check-1d --check-array1d` produced **529/542 → 551/556**. Before the change,
link failure limited the number of trials; after it, all
23 1D-array trials and six legacy `glmark2 --validate` scenes passed, while five
earlier rasterization errors remained. The DLL, probe, and manifest
verified after readback are at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\Texture1DArray`.

`TextureCube` adds separate RGB(A) images for the six cube-map faces
at each level. It supports mipmap generation, a selected
FBO face, and copying to it. `samplerCube` attempts to read the selected
base level through the existing GFX7 descriptor. In VS and FS, explicit
gradients account for projection onto a face; a missing required face
or level produces opaque black.
On PS4, the same probe with `--check-cube` and the previous switches
produced **551/568 → 581/586**; previously, the VS shader did not link, and after
the change 30 cube-map trials and six legacy scenes passed.
Five earlier rasterization errors remain. The DLL, probe,
and manifest are at `C:\PS4-Tests\ShaderCheck\GL32-Increment1\TextureCube`.
This version does not cover filtering the entire cube mipmap chain or
toggling seamless mode.

`TextureCubeSeamless` honors `GL_TEXTURE_CUBE_MAP_SEAMLESS` without
relinking the program. With the mode disabled, the filter wraps
coordinates within the selected face; when enabled, it also samples
the neighboring face. On PS4, four `--check-seams` trials checked
the exact edge color in VS and FS and a return to the previous
mode. The aggregate result improved from **583/590 to 585/590**; five
earlier rasterization errors remained. All six legacy scenes passed.
The DLL, probe, and manifest verified after readback are at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\TextureCubeSeamless`.
Native filtering of the entire cube mipmap chain remains unsupported.

`LayeredFramebuffer` supports attaching a complete RGB(A) color level
through `glFramebufferTexture` for 1D/2D arrays, 3D textures, and
cube maps. `glClear` and `glClearBuffer*` clear all layers
while honoring scissor and the color mask. Drawing without a geometry shader,
readback, and color blitting use layer zero. A missing image or face
produces an incomplete attachment; mixing layered attachments with
single-layer attachments or with different layered color targets yields
`GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS`.
On PS4, the probe with `--check-layered` and the earlier switches
improved from **585/621 to 616/621**; all 31 new trials and six
legacy scenes passed, while five earlier rasterization errors
remained. The DLL, probe, and manifest verified after readback are at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\LayeredFramebuffer`.
Layered depth/stencil attachments and selecting a layer through a geometry
shader are unsupported.

`SamplerOverloads` validates the type and argument count of GLSL sampling
calls before allocating GCN registers. Invalid calls, including
`textureProj` for arrays and `texelFetch` with a floating-point position,
end linking with a diagnostic instead of generating an invalid
read. On PS4, the `--check-overloads` probe together with the previous trials
improved from **622/639 to 634/639**. 12 rejection cases
and five pixel comparisons for valid calls passed; five
earlier rasterization errors remained. All six legacy scenes passed.
The `sampler2DShadow` comparison code now preserves explicit gradients and bias;
instruction encoding was confirmed with LLVM, and depth readback on PS4
was verified later in `FloatDepthTextures`. The package with its manifest is at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\SamplerOverloads`.

`FloatDepthTextures` adds `GL_TEXTURE_2D` images in the
`GL_DEPTH_COMPONENT32F` format to the core profile. `GL_DEPTH_COMPONENT`/`GL_FLOAT`
transfers and FBO readback use the same 8×8 Liverpool Z tiling layout.
A level other than zero can be attached and the selected level sampled through an ordinary sampler or `sampler2DShadow`.
On PS4, the same probe with `--check-depth-textures` improved from
**637/655 to 650/655**: checks included depth comparisons with gradients
and bias, clearing part of an FBO, and PBO transfers with byte swapping.
The texture level and FBO attachment report type `GL_FLOAT`.
Five earlier rasterization errors remained. All six legacy
`glmark2 --validate` scenes passed. The DLL, probe, and manifest verified
after readback are at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FloatDepthTextures`.
Depth-mipmap generation and chain filtering, other transfer formats,
and layered depth attachments are not covered by this increment. `CopyTex*`
copying was verified in `CopyDepthTextures`.

`Srgb2D` supports `GL_SRGB8` and `GL_SRGB8_ALPHA8` in 2D textures in
the core profile. Liverpool decodes RGB before filtering, independently of
`GL_FRAMEBUFFER_SRGB`; alpha remains linear. Mipmap generation
averages linear RGB, re-encodes it, and allows sampling the selected
level. A custom FBO with a single sRGB target encodes drawing and
clearing results and linearizes the destination color during blending when
`GL_FRAMEBUFFER_SRGB` is enabled.
On PS4, the same probe with `--check-srgb` improved from **654/671 to 666/671**.
All 16 sRGB trials and six legacy `glmark2 --validate` scenes passed;
five earlier rasterization errors remained. The DLL, probe, and manifest
verified after readback are at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\Srgb2D`.
This increment does not cover hardware filtering of an sRGB chain or MRT
with an sRGB target. The default window was checked in `DefaultFramebufferSrgb`.
Conversion during `glBlitFramebuffer` is not required by
[OpenGL 3.2 core] (§4.3.2).

`DepthStencilBlit` supports single-sample `glBlitFramebuffer`
in the core profile. It copies selected Liverpool Z and S8 planes, including between
a custom FBO and the default framebuffer. It preserves the uncopied plane,
honors scissor and source bounds, and supports `GL_NEAREST` scaling
and flipping. It rejects `GL_LINEAR` and incompatible depth or stencil formats.
On PS4, the same probe with `--check-depth-blit` improved from **667/681 to 676/681**:
checks included ordinary and flipped copies, exact readback of `GL_DEPTH_COMPONENT32F`
at a nonzero level, and drawing with a copied-depth and copied-stencil test.
Five earlier rasterization errors remained; all six legacy
`glmark2 --validate` scenes passed. The package verified after readback is at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DepthStencilBlit`.
Multisample depth and stencil blit and resolve remain outside this increment.

`CopyDepthTextures` adds `CopyTexImage2D` and `CopyTexSubImage2D` for
`GL_DEPTH_COMPONENT32F` in the core profile, including at a nonzero level.
Both operations obtain depth from `GL_READ_FRAMEBUFFER` independently of
the color buffer, scissor, and unpack state. A failed redefinition preserves
the previous image. On PS4, the same probe with `--check-copy-depth` improved
from **677/689 to 684/689**, including a copy crossing Z tiles,
a texture subregion, and default-framebuffer row order.
Five earlier rasterization errors remained. All six legacy
`glmark2 --validate` scenes passed. The package verified after readback is at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\CopyDepthTextures`.

`DefaultFramebufferSrgb` also uses sRGB in the core context's
default framebuffer. Attachment encoding matches the capability reported by
WGL; `GL_FRAMEBUFFER_SRGB` controls RGB conversion during drawing, blending,
and clearing. On PS4, the `--check-default-srgb` A/B result improved from
**685/696 to 691/696**, with no new errors. With conversion enabled,
blending produced `(137,137,137,191)` instead of `(64,64,64,191)`, while disabling
conversion preserved raw RGBA. All six legacy scenes passed.
The package verified after readback is at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DefaultFramebufferSrgb`.
Pixel readback confirms the window-buffer contents, not the monitor path over HDMI.

`DepthScalars` extends D32F `glTexImage2D`, `glTexSubImage2D`, and `glGetTexImage`
with `GL_HALF_FLOAT` and scalar integer types. Upload normalizes
integers and clamps depth to `[0, 1]`; readback preserves
subnormal half values, accounts for byte swapping, and does not overwrite
PBO padding. On PS4 with `--check-depth-scalars`, all five new
trials changed from FAIL to PASS; the aggregate was **691/701 → 696/701**.
The other five rasterization errors were unchanged. All six legacy scenes
passed. The package verified after readback is at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DepthScalars`.

`CompiledSource` separates the text returned by `glGetShaderSource` from
the version used by the linker. `glShaderSource` alone does not change the code
of a single stage or a stage assembled from multiple objects. After
`glCompileShader`, linking uses the new version; a failed compilation
blocks a new link but does not alter an already installed program.
The PS4 trial with `--check-compiled-source` improved the result **701/708 → 703/708**:
after editing only, the fragment still drew green; after compiling, it drew
blue; clearing the editable source of the vertex stage did not
break linking until it was compiled again. All six legacy scenes passed.
The package is at `C:\PS4-Tests\ShaderCheck\GL32-Increment1\CompiledSource`.

`FlatTriangles` preserves `gl_VertexID` when converting a fan without flat
inputs into an indexed triangle list. The probe checks a pixel inside
each of the two triangles: for `glDrawArrays` with `first = 2` and for
`glDrawElements` with reordered indices and a position attribute. On
the running miniport, both trials changed from FAIL to PASS
(**719/741 → 721/741**, with the other 20 failures unchanged). All
six legacy scenes also passed. The flat-fan path on the old miniport
was left unchanged.

On the old miniport, two cyclic shifts of a triangle-list's indices
did not change the color of the selected pixels: `(16,16)` was red and `(48,48)`
yellow. The code set `FLAT_SHADE` for PS inputs but cleared the global
`SPI_INTERP_CONTROL_0.FLAT_SHADE_ENA`. The new `ps4gpu.sys` sets that gate
for programmable PS; the PM4 stream test distinguishes this write from the old one
and checks that it is cleared for the replacement shader. Flat lists, strips,
and fans still require pixel readback after booting with this miniport.

`CompileSyntax` uses the GLSL parser during `glCompileShader` in the core profile.
Syntax errors and active `#error` directives set `GL_COMPILE_STATUS` to `GL_FALSE`
and enter the shader log without invoking the linker. A valid helper
object without `main()` still compiles; inactive preprocessor
branches are skipped. On PS4 with `--check-compile-syntax`, all three
new trials rejecting invalid source changed from FAIL to PASS
(**722/745 → 725/745**; remaining failures unchanged). All
six legacy scenes also passed. The ICD, probe, and manifest checked through SFTP are at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\CompileSyntax`; the package does not
include a miniport.

`ColorPack` validates the full `glReadPixels` range before writing to a PBO.
A too-small, mapped, or misaligned buffer causes
`GL_INVALID_OPERATION` without a partial write. A correct read preserves
bytes skipped by `PACK_SKIP_*` and the gap between rows; for RGB565,
`GL_PACK_SWAP_BYTES` reverses the bytes of the entire element. The PS4
`--check-color-pack` trial also checks default-framebuffer row order.
The result improved from **727/752 to 732/752**, with no new
failures. All six legacy scenes passed. The ICD and probe package verified
after readback is at `C:\PS4-Tests\ShaderCheck\GL32-Increment1\ColorPack`.

`ColorScalars` extends readback from BGRA8-based color buffers:
`BYTE`, `SHORT`, `UNSIGNED_SHORT`, `INT`, and `UNSIGNED_INT` use
the conversions in Table 4.9 of [OpenGL 3.2 core], while `GREEN` and `BLUE` write
only the selected channel. The `--check-color-scalars` trial compares exact
bytes in client memory and the PBO, including byte swapping separately in each
channel. On PS4 with the existing miniport, the result improved from **732/760
to 740/760**, with no new failures; all six legacy scenes passed.
The verified ICD and probe package is at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\ColorScalars`.

`PackedColor` packs BGRA8 readbacks into RGB332 and RGB10_A2 (also
`_REV`), as well as R11F_G11F_B10F and RGB9_E5. RGB332 writes one byte per
pixel; in the core profile, readback through an FBO or PBO rejects invalid
packed-format/type pairs from Table 3.5 of [OpenGL 3.2 core].
`--check-packed-color` compares result words, adjacent bytes,
and PBO row gaps. On PS4 with the existing miniport,
all 11 new trials changed from FAIL to PASS (**740/771 →
751/771**), and the list of remaining errors did not change. All six legacy scenes
passed. The verified
ICD and probe package is `C:\PS4-Tests\ShaderCheck\GL32-Increment1\PackedColor`.
These readbacks do not increase the source surface's precision; they do not replace
native 10-bit or floating-point surfaces.

`DefaultColor` applies the same converter in the core profile to client-memory
readback from the window back buffer. It synchronizes the buffer before
conversion and preserves OpenGL row order and `PACK_*` parameters.
An invalid type, integer format for a normalized buffer, or
`READ_BUFFER=NONE` ends in an error without a write. On PS4 with the existing
miniport, `--check-default-color-read` improved the result from **751/776
to 756/776**, with no other changes; all six legacy scenes passed.
The package verified through SFTP is at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DefaultColor`. Reading the
front buffer after swapping is added by `FrontColor`, described below.

`AttachmentChannels` uses the FBO attachment's logical format during
readback: a missing green or blue channel returns zero, and a missing
alpha returns one, regardless of the bytes in the BGRA8 surface.
`--check-attachment-channels` checks `R8`, `RG8`, `RGB8`, and an
`R8` texture after uploading RGBA data. The PS4 result improved from **756/780 to 760/780**;
the other failures were unchanged, and all six legacy scenes passed.
The ICD and probe package is `C:\PS4-Tests\ShaderCheck\GL32-Increment1\AttachmentChannels`.
The change affects FBO readback; it does not change writes or texture sampling.

`TexImagePack` applies the checked `PACK_*` range in the
`glGetTexImage` path for the 2D base level. It swaps bytes within
elements, preserves PBO row gaps, and rejects a too-small,
mapped, or misaligned PBO before writing. Failed synchronization
or surface readback returns an error instead of stale data.
On PS4, `--check-level0-texture-pack` improved the result from **760/785
to 765/785**; it did not change the remaining errors, and all six legacy scenes passed.
The package checked after readback through SFTP is at
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\TexImagePack`.

`TexImageUnpack` validates the full `UNPACK_*` range before changing the base
2D texture and applies `UNPACK_SWAP_BYTES` within elements. It rejects
a too-small, mapped, or misaligned PBO without changing the texture.
`--check-level0-texture-unpack` improved the result from **765/790 to 770/790**
on the same miniport; the remaining failures were unchanged, and all six
legacy scenes passed. The package checked through SFTP is
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\TexImageUnpack`.

`TexImageChannels` applies the base texture's declared channels
to `glGetTexImage` as well: missing RGB components return zero and
missing alpha returns one. Before writing, it rejects, among other things, an incompatible
format/packed-type pair and integer readback from a
normalized texture. `--check-level0-texture-channels` produces
**774/794 instead of 770/794** on PS4, with the 20 older failures unchanged.
The ICD and probe package is `C:\PS4-Tests\ShaderCheck\GL32-Increment1\TexImageChannels`.
This does not change the format used by the GPU sampling unit.

`UploadScalars` normalizes `BYTE`, `SHORT`, `UNSIGNED_SHORT`, `INT`,
and `UNSIGNED_INT` when uploading colors to BGRA8 instead of storing
black texels. Signed and unsigned type conversions follow Sections
2.1 and 3.7.2 of [OpenGL 3.2 core]. The `--check-scalar-texture-upload`
probe checks exact bytes, including PBO byte-order swapping and BGR
channels. PS4 result: **779/799 instead of 774/799**, the same 20 earlier
failures, and no regression in six legacy scenes. The package verified through
SFTP is `C:\PS4-Tests\ShaderCheck\GL32-Increment1\UploadScalars`.

`FrontColor` retains a separate front image for `glReadPixels` after
`SwapBuffers` in a double-buffered core context. The hardware
path copies the image through sDMA to an available BO while leaving the back
buffer unchanged in accordance with `PFD_SWAP_COPY`, without a full readback to RAM.
The GDI path retains a copy of pixels already available in CPU memory.
`--check-default-front-color` verifies preservation of the back image,
separate front readback to memory and PBO, alpha, and row order.
On PS4, the result improved from **781/804 to 784/804**; the same 20 earlier
failures remained, and six legacy scenes had no regression. Package:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FrontColor`. The change does not
cover drawing to `GL_FRONT`. Copying to textures is added by
`FrontCopy`, described below.

`FrontCopy` uses the retained image in `glCopyTex*` as well.
Copying to a texture does not depend on `PIXEL_UNPACK_BUFFER`; it preserves
alpha and row position and does not change adjacent pixels or
layers. `--check-default-front-copy` confirmed **787/807 instead of
784/807** on PS4, with the 20 older failures unchanged. Package:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FrontCopy`.

`FrontBlit` supports the front buffer as the color-copy source in
`glBlitFramebuffer`. The GPU image is copied without CPU readback, while an image
from GDI presentation enters an intermediate buffer with alpha and
row orientation preserved. `GL_LEFT` selects the same image as `GL_FRONT_LEFT`,
no longer returning the old Mesa error in the core profile.
`--check-default-front-blit` produced **791/811 instead of 787/811** on PS4:
copying to the back buffer, clipping when scaling to an FBO, and
scaling and flipping the GDI image with `GL_NEAREST` and `GL_LINEAR`.
The same 20 failures remained. Package:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FrontBlit`.

`FrontDraw` directs `GL_FRONT` and `GL_FRONT_LEFT` in a double-buffered
core context to a separate GPU target. The first write
preserves the previous front-buffer contents, including after GDI
presentation. `glFlush` can present the modified front even after the target is switched
back to `GL_BACK`; `SwapBuffers` still copies back to front.
`--check-default-front-draw` produced **797/817 instead of 791/817** on PS4.
Clear, channel mask, scissor, GLSL drawing,
copying, and independence of both images were checked. The result concerns buffer contents,
not measurement of the HDMI signal. Package:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\FrontDraw`.
It does not cover simultaneous drawing to front and back through
`GL_FRONT_AND_BACK` or sharing the front image among
contexts of the same window.

`ColorNone` writes no color when the default draw buffer is
`GL_NONE`. `glClear` and shader drawing preserve RGBA but
still modify depth and stencil. `glBlitFramebuffer` skips
color copying when the default source or destination is `GL_NONE`.
`--check-default-color-none` produced **801/821 instead of 797/821** on PS4,
with the same 20 older failures. Package:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\ColorNone`.

`ColorSelectors` validates the `glReadBuffer`, `glDrawBuffer`, and
`glDrawBuffers` selectors before changing state, including errors in later
array positions. It distinguishes invalid tokens from nonexistent buffers.
`glReadBuffer(GL_FRONT_AND_BACK)` reads the front-left buffer in accordance
with OpenGL 3.2. `--check-color-selectors` produced **807/827 instead of 801/827**
on PS4, with the 20 older failures unchanged. Package:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\ColorSelectors`.

`DualClear` clears both color buffers of the default framebuffer for
`GL_FRONT_AND_BACK` and `GL_LEFT`, preserving the mask and scissor separately for each
image. On PS4, `--check-default-dual-clear` raised the result from **807/829 to
809/829** without changing the other errors. Package:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DualClear`.

`DualBlit` copies color to both buffers, writing the source buffer last
when it is also a destination. `--check-default-dual-blit` checked overlapping
rectangles with axis reversal for `GL_FRONT` and `GL_BACK` sources: **811/831
instead of 809/831**. Package: `C:\PS4-Tests\ShaderCheck\GL32-Increment1\DualBlit`.

`DualDraw` repeats a programmable draw for the second buffer, using a copy of
input depth and stencil if the first draw writes them. Only
the first draw updates the shared buffer and counts occlusion samples (on
miniports supporting queries). `--check-default-dual-draw` produced
**814/835 instead of 812/835** on PS4. Both buffers passed the depth and
stencil trials, and blending produced the same results as two separate draws. A separate
trial still shows incorrect channels when blending asymmetric RGB in
a single buffer, also on the previous ICD. Package:
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\DualDraw`.

In the next core version, `glBlendFunc` and `glBlendFuncSeparate` update
the shared RGB and alpha state. Invalid arguments change neither a
factor nor the blend equation. `glBlendColor` clamps components to `[0, 1]`, and
`GL_BLEND_COLOR` queries return all four values. The host trial
checks state updates and component readback;
the console trials `--check-blend-state` and `--check-blend-channels` are waiting
for LiberNT to be restarted. The RGB blending correction has not been confirmed
on the GPU.

The `ConstantAlpha` candidate separates `GL_CONSTANT_ALPHA` and
`GL_CONSTANT_COLOR` in the draw command. The old miniport can reproduce only the
RGB constant alpha itself by using its value in all three components of
the constant; combining both constant types in RGB requires a new miniport.
The host trial confirmed the CIK register and transport compatibility with
the old miniport. The `--check-constant-alpha` (old SYS) and
`--require-constant-alpha` (matching new SYS) trials have not been run
on PS4. The candidate remained local; it does not replace the verified `DualDraw`.

For the asymmetric blend trial, the compiler exported
the four expected values `(0.25, 0.5, 0.75, 0.5)` in RGBA order through `mrt0`.
The CIK code matched LLVM MC byte for byte. This does not confirm how the
color block interprets the export: OpenGL sends unpacked `32_ABGR`,
whereas Direct3D selects packed `FP16_ABGR` for blending with
the same RGBA8 UNORM/sRGB formats. Comparing both modes on PS4
with the same blend state and the same input pixels is still
needed to determine the cause.

The GLSL compiler can now generate both variants for a single
floating-point MRT0. The FP16 variant packs the RG and BA pairs, does not change
depth export, and rejects integer color output.
The host test assembled both variants independently through LLVM MC.
The archival diagnostic package `ps4-gl32-packed-blend-ab` contains the ICD,
probe, and SHA-256 checksums. After restarting PS4 on the old SYS, the same
ICD/probe pair produced 491/499 (`32_ABGR`) and 494/499 (`FP16_ABGR`).
Exactly three blending errors disappeared: on `GL_BACK`, `GL_FRONT`,
and an RGBA8 FBO. With `SRC_ALPHA`/`ONE_MINUS_SRC_ALPHA`, both tested pixels
on each target had the expected RGBA `(40, 88, 144, 176)`; source-only
and destination-only cases passed in both modes. Five earlier
rasterization errors remained. The constant-alpha trial on the old SYS
with `FP16_ABGR` produced `(16, 32, 48, 32)` on all three targets.
The result applies to RGBA8 UNORM and a single RTV, not sRGB or MRT.

The production ICD stores both variants in one BO and selects
`FP16_ABGR` when blending is enabled on a supported RGBA8 UNORM/sRGB target
with a single MRT0 export. Without blending, it retains `32_ABGR`.
The `ps4-gl32-auto-blend` package on the old SYS passed 537/542 in the
blending, constant-alpha, sRGB, drawing-to-both-buffers, and
`glClearBuffer*` validation trial. In the strict run it passed 841/861; earlier
rasterization errors and occlusion, mip, and MRT gaps remained.
Blending with multiple simultaneous exports still uses the old
path and requires separate verification with a matching SYS.

The `CombinedPair` package combines this ICD with the current test miniport
(lines, flat shading, occlusion, 2D mips, MRT, and constant alpha).
The files and SHA-256 checksums are at `C:\PS4-Tests\ShaderCheck\GL32-Increment1\CombinedPair`.
The read copy matches the manifest. On the old
SYS, `run-gl32-strict.cmd` reproduces 841/861 with the same list of 20 failures.
`run-gl32-strict.cmd paired` also enables the simultaneous use of
constant alpha and constant color. Run it only after confirming a
boot with the test SYS from separate media; the package is not installed.

`EntryPoints`: GLSL compilation rejects `main` with an invalid
return type or parameters, and linking rejects two definitions from separate
shader objects in the same stage. The `void main(void);` prototype does not
count as a definition, and a helper shader may still omit `main`.
On PS4, the same `--check-shader-entry-points` probe improved from 495/503
to 498/503; exactly three new compilation/linking errors disappeared.

`ShaderReturns`: the compiler rejects `return` with a value in a
`void` function and `return;` in a value-returning function, including in helper-function
code and inside a condition. On PS4, the
`--check-shader-return-values` probe improved from 499/506 to 501/506; valid
`return` statements produce the same compilation result as before.

`DefaultDrawSlots`: the default framebuffer retains the full
`glDrawBuffers` list, including `GL_NONE` between active positions.
`glClearBuffer*` selects the specified position, `glClear` applies separate color
masks to the front and back images, and blitting writes all selected
images, overwriting the source image last. In A/B testing on PS4,
four 2D errors disappeared (504/513 → 508/513); the strict 853/873 trial retained
the list of 20 earlier failures. Routing shader outputs from multiple
default-framebuffer positions is not yet implemented.

`NamedBlitSlots`: `glBlitFramebuffer` copies color to all
active destination-FBO positions, including beyond `GL_NONE`. Pending
clears and fences are tracked separately for each surface.
A/B testing on PS4 removed both new errors (519/526 → 521/526); the strict
856/876 trial retained the same 20 earlier failures.

`BlitExtent`: with multiple color targets of different sizes, a blit
clips writes to their common area without changing coordinate mapping.
A/B testing on PS4 confirmed pixel preservation outside that
area on the larger target. Strict trial: 858/878, the same 20 failures.

`MixedBlitFinal`: when copying color, depth, and stencil in one blit,
all copied components use a common source and destination area
without changing scale. On PS4, both previously incorrect pixel readbacks
and color-only copying in the absence of destination depth and stencil passed.
Strict trial: 867/887, the same 20 failures.

`SingleBlitClip`: a scaled blit to a single target clips pixels outside
the source image instead of stretching its edge. A/B trials on PS4
covered `GL_LINEAR` and reversed `GL_NEAREST`. Strict trial: 869/889,
the same 20 failures.

`BlitFormatChannels`: a blit fills missing alpha with one and missing
RGB with zero before filtering if the destination format requires those
channels. On PS4, `RGB8` → `RGBA8` copying and a scaled
`R8` → `RGBA8` blit passed. Strict trial: 876/898, with no new failures.

`DefaultMrt`: the ICD prepares one native call for separate
front/back outputs without blending or sRGB conversion. `GL_NONE`
positions do not renumber outputs, the mask belongs to the slot, and a fence is recorded
for both surfaces actually used. The
`--check-default-programmable-slots` trial still does not confirm colors on
the system miniport: both new color cases also fail on
the base version, while a single depth and stencil write passes.
Confirming the native path requires booting the current candidate.

`LoopJumps`: `glCompileShader` rejects `break` outside a loop or `switch`
and `continue` outside a loop, including in unused functions. On PS4, both
invalid cases received diagnostics, and legal nesting still
compiled. Strict trial: 861/881, the same 20 failures.

`DiscardStage`: compilation rejects active `discard` in a vertex
shader, including in an unused function. On PS4, `discard` in a fragment
shader and code disabled by the preprocessor remain accepted.
Strict trial: 864/884, the same 20 failures.

`SwitchLabels`: GLSL rejects duplicate `case` values and a second
`default` in the same `switch`. An unrecognized label expression
reports a compilation error instead of silently becoming `case 0`.
A PS4 A/B trial confirmed three rejection cases and a valid
nested `switch`. Strict trial: 880/902; the same 22
failures remained. Constant evaluation does not yet cover all of GLSL.

`ArrayConstructors`: the compiler requires a positive constant size
and the exact number of arguments, or derives the size from a nonempty list
in a `T[]` constructor. It no longer fills missing elements with zero
or truncates excess elements. A PS4 A/B trial confirmed four
rejections of invalid constructors and acceptance of valid ones.
Strict trial: 885/907; the list of 22 failures was unchanged.

`IntegerFolding`: the scalar-integer constant evaluator preserves
the `int`/`uint` type during division and shifts, folds bitwise operators,
and retains the low 32 bits of the result on overflow (GLSL 1.50,
§4.1.3 and §5.9). On PS4, an array size based on bits, both variants
of right shift, `uint` division, and `int` overflow passed. Strict
trial: 890/912, with no new failures.

`SwitchStructure`: in accordance with GLSL 1.50 §6.2, the parser rejects statements
before the first label and a final label with no statement. An empty
`switch` and consecutive labels terminated by an empty statement still
compile. Confirmed on PS4; strict trial: 893/915, with the list of 22
failures unchanged.

`SamplerValidation`: invalid filters, addressing modes, and comparisons
report `GL_INVALID_ENUM` without changing sampler state. `GL_CLAMP`
remains available only in the compatibility profile. A setter and getter for a nonexistent
name report `GL_INVALID_VALUE` (OpenGL 3.3, §3.8.2 and §6.1.5);
this does not alter `glBindSampler` behavior. Strict PS4 A/B trial:
891/923 → 901/923, with the same 22 earlier failures.

`BorderColorConversion`: `glTexParameteriv` and `glSamplerParameteriv`
normalize the four border-color components; reading with `*Parameteriv`
scales them back to the signed `GLint` range. On PS4,
state readback and pixels sampled outside the texture were checked, including after
the sampler overwrote the color. Strict A/B trial: 901/929 → 907/929,
with no new failures. This does not confirm a programmable hardware
color table or support for raw `*ParameterIiv/Iuiv` variants.

`RuntimeShifts`: GCN code selects the result type and type of right
shift according to the left operand (GLSL 1.50, §5.9). A pixel probe
on PS4 confirmed corrections for `int >> uint` and `ivec2 >>= uint` and
no regression for an unsigned left operand. Strict A/B trial: 910/934 → 912/934,
with the list of 22 older failures unchanged. The `RuntimeShifts`
package contains the probe, ICD, and `run-gl32-strict.cmd`; after booting `CombinedPair`,
copy the package to a separate directory and run the script with the `paired` argument.

`TernaryExec`: the `?:` operator masks execution of both branches separately.
Fragments execute only the selected branch, including when one branch
contains another `?:` operator. A PS4 pixel probe checked
the result value and assignment side effects on both sides of a triangle.
Strict A/B trial: 913/937 → 915/937, with no new failures.

`LoopTail`: after `continue`, the mask is resolved before the `for` step
and before the `do…while` condition, so nested `?:` masking
does not disable those fragments. A PS4 pixel probe checked
both loops with different execution paths on the two sides of a triangle. Strict
A/B trial: 916/940 → 918/940, with the list of 22 earlier failures unchanged.

`CopyOut`: the compiler writes `out` and `inout` to the location
resolved in the caller's scope before creating the function parameters.
The write index does not change when the called function modifies
the index variable. PS4 confirmed both name-shadowing cases
and an indexed write. Strict A/B trial: 919/944 → 922/944, with no new
failures.

`CallIndices`: in a user-function call, `out a[i++]` and
`inout a[i++]` evaluate the index once. The write uses the same index
as the argument read. A PS4 pixel probe checked the index value,
the modified element, and preservation of the adjacent element. Strict
A/B trial: 923/947 → 925/947, the same 22 earlier failures.

`BuiltinIndices`: the built-ins `modf` and `frexp` use the same
mechanism for an `out` argument. A PS4 probe checked
single incrementing, writing to the original element, and an independent
returned result. Strict A/B trial: 926/950 → 928/950, with no new
failures. The `frexp` trial does not imply GLSL 4.00 conformance.

`FunctionScope`: an expanded function sees the stage's global variables and
its own parameters and local variables, but not the caller's local variables.
Arguments and `out`/`inout` write targets are still resolved in the caller.
A PS4 probe verified pixels after reading and writing a global variable
shadowed in the caller and after a nested call.
Strict A/B trial: 929/954 → 932/954, with no new failures.

`InitializerScope`: a declared name enters scope after its
initializer is evaluated. A PS4 probe checked reading a variable from the outer
scope, visibility of an earlier name in the same declaration, and
preservation of the outer variable. The compiler test rejects
self-initialization without another visible declaration. Strict A/B trial:
933/957 → 935/957, the same 22 earlier failures.

`ControlFlowScope`: declarations from branches, loop bodies, and a `switch` block
do not leak into the outer scope or the `for` step. Labels
of the same `switch` still share a scope. The compiler test rejects
five out-of-scope references. Strict PS4 pixel A/B trial:
937/962 → 940/962, the same 22 earlier failures.

`ControlFlowTypes`: during linking, the conditions of `if`, `for`, `while`,
`do…while`, and `?:` must be scalar `bool`, and a `switch` selector
must be scalar `int` or `uint`. A PS4 probe checked three new
diagnostics and successful linking of a variant using `bool` and `uint`.
Strict A/B trial: 941/966 → 944/966, the same 22 earlier
failures.

`BlitSourceSelection`: when reading a named FBO with `GL_NONE`,
a blit skips color without an error, including with two destination buffers.
A zero mask no longer skips framebuffer-completeness validation.
A PS4 probe checked both destination-pixel results and the error
codes for complete and incomplete FBOs. Strict A/B trial:
946/970 → 948/970, the same 22 earlier failures.

`MipColorChannels`: reading a nonzero texture level in core
fills missing channels according to the texture format before
packing. A PS4 probe checked that after an FBO clear, an
`RGB8` readback returns opaque alpha while `RGBA8` preserves the stored
alpha. Strict A/B trial: 949/972 → 950/972, with no new failures.

`CopyTextureColorChannels`: color copies from a named FBO to a texture
apply the source format's logical channels at level 0 as well.
A PS4 probe checked `R8`, `RGB8`, and `RGBA8` copied to `RGBA8`
at levels 0 and 1: missing RGB components are zeroed, missing
alpha becomes opaque, and stored `RGBA8` alpha remains.
Strict A/B trial: 953/978 → 956/978, the same 22 earlier
failures.

`SampledRgbAlpha`: in the core profile, 2D linear `RGB`/`RGB8` textures
use an XRGB descriptor, which returns alpha 1 regardless of the
physical byte. A PS4 probe checked base level 1 cleared through
an FBO, separately in VS and FS, and alpha behavior in a control `RGBA8`.
Strict A/B trial: 959/983 → 961/983, with no new failures.

`RenderbufferStorageValidation`: until MSAA storage exists,
`GL_MAX_SAMPLES` returns 0, and a request for a positive or negative number of
samples does not replace the current allocation. A missing binding reports
`GL_INVALID_OPERATION`; when one dimension is zero, the other dimension remains
visible in a query. A PS4 probe also confirmed
pixel preservation after a rejected request. Strict A/B trial:
962/988 → 966/988, the same 22 earlier failures.
The lack of MSAA still prevents conformance with OpenGL 3.2.

`MsTextureValidation`: 2D MSAA and MSAA-array texture targets have separate
bindings and cannot replace ordinary texture storage. Allocation
of a real MSAA texture is rejected, proxy targets report zero
dimensions, and a sample-location query returns no fictitious
coordinates. Validation semantics: OpenGL 3.2 Core, Sections 3.3.1,
3.8.4, 3.8.14, and 6.1.3. Strict PS4 A/B trial: 967/1001 → 979/1001,
with no new failures and no `ps4gpu.sys` replacement. No
MSAA storage or sample resolution was added.

`SampleMask`: `glSampleMaski` stores one 32-bit word per
context (initially with all bits set). Indexed queries
read the state, and an invalid index reports `GL_INVALID_VALUE` without
changing the mask. Enabling the mask does not affect drawing without MSAA buffers
(OpenGL 3.2 Core, Sections 4.1.3 and 6.1). Strict PS4 A/B trial:
981/1007 → 985/1007, exactly the same 22 earlier failures.

`TfValidation`: the driver no longer reports support for transform-feedback
writes. Capture limits are zero, and starting or ending
inactive capture reports an error. A nonempty write request in
`GL_INTERLEAVED_ATTRIBS` mode causes a link error with a diagnostic;
clearing the list allows an ordinary program to link again. See
OpenGL 3.2 Core, Sections 2.11 and 2.16. Strict PS4 A/B trial:
988/1014 → 992/1014, with no new failures and no `ps4gpu.sys` replacement.

`SampleQuery`: `glGetInteger64v` and `glGetIntegerv` use the same
value source for sample limits and sample-buffer state.
Previously, the former reported `GL_MAX_SAMPLES=1` and the latter 0.
Strict PS4 A/B trial: 992/1015 → 993/1015, still the same 22
earlier failures.

`LayerAttachment`: `glFramebufferTexture` and `glFramebufferTextureLayer`
reject levels outside the target's limit, and an invalid layer index
does not replace the attached image. A layer within the driver's
limit but outside the image depth produces an incomplete FBO.
A buffer texture is not a valid attachment, while an undefined
MSAA array is a valid attachment with an incomplete image
(OpenGL 3.2 Core, Section 4.4.2). Strict PS4 A/B trial:
995/1020 → 998/1020, with no new failures.

`SpecAttachment`: in the core profile, calls to `glFramebufferTexture1D`,
`2D`, and `3D` check the FBO binding, target compatibility with the texture object,
and the level and layer ranges before changing the attachment. An invalid request
does not overwrite the image. Strict PS4 A/B trial: 999/1024 → 1002/1024,
with the same 22 earlier failures.

`RboAttachment`: an invalid target in an FBO query is no longer
interpreted as a draw binding. `glFramebufferRenderbuffer`
rejects an invalid target or a missing bound FBO; when detaching, it still
ignores `renderbuffertarget`. Strict PS4 A/B trial:
1003/1027 → 1005/1027, with no new failures.

`LvalueSwizzle`: nested swizzles compose the component mapping,
and a constant or dynamic index selects the correct component of the stored
value. Assignment to the same vector preserves the original
right-hand components and expression result. Repeated components on
the left side and constant out-of-range indices are rejected during
linking. Strict PS4 A/B trial: 1006/1032 → 1010/1032,
with no new failures.

`NestedLvalue`: writing a component into a dynamically selected vector
accounts for the outer index, component selector, and register stride.
The probe also checked preservation of both indices for an `inout` with
post-increment. Strict PS4 A/B trial: 1010/1035 → 1013/1035,
with the same 22 earlier failures.

`MatrixLvalue`: dynamically selecting a matrix column no longer replaces
the parent-array index. The write uses separate strides for structures
and columns, including with a third index selecting a component.
The probe checked adjacent fields and a write through `inout` with
`j++` executed once. Strict PS4 A/B trial: 1014/1038 → 1016/1038,
with no new failures.

`Subscript`: reads and writes of arrays, vectors, and matrices require
a scalar integer index. Indices known to be out of range at compile time
produce a diagnostic instead of reading the first element or
skipping the write. Strict PS4 A/B trial: 1017/1042 → 1020/1042,
with the same 22 earlier failures.

`AggregateLvalue`: writing to an array that is a field of a dynamically selected
structure preserves both indices and register strides. The probe checked
a vector and component write, single execution of `j++`, and
preservation of adjacent fields. Strict PS4 A/B trial:
1021/1045 → 1023/1045, with no new failures.

`SamplerIndex`: indexing a single sampler and references beyond
the declared array size are rejected before a GPU slot is selected.
The last valid element still links. Strict PS4 A/B trial:
1024/1048 → 1026/1048, with the same 22 earlier failures.

`MaskedStencil`: a partial write mask is applied after GPU operations on the
stencil-plane tiles finish, without overwriting depth
or bits outside the mask. Scissor in the default framebuffer,
reading updated bits through a subsequent GPU stencil test,
`glClearBufferfi` with depth writes disabled, and clearing two
separate attachments were checked. A full mask still uses hardware clear.
Strict PS4 A/B trial: 1026/1052 → 1030/1052, with no new failures.

`ClearValidation`: invalid `glClear` mask bits are rejected before
writing to the default or a named framebuffer. In the
depth/stencil path, the scissor range is clipped before GPU-command coordinate conversion.
Strict PS4 A/B trial: 1030/1056 → 1034/1056,
with no new failures.

`BackStencilState`: back-face queries return the state set
by `glStencil*Separate` in every scalar
`glGet*` variant. This confirms state readback, not a two-sided stencil test
during drawing. Strict PS4 A/B trial: 1034/1058 → 1036/1058,
with the same 22 earlier failures.

The optional `--check-two-sided-stencil` probe confirmed the absence of
two-sided drawing: both faces wrote `0x71` instead of `0x71`
and `0x31`. Attempting to set an existing protocol bit in the ICD changed nothing:
escape initialization overwrites the command version, and the miniport
allows that bit only on the D3D draw path. That change was not retained
in the ICD. Separate references and face masks also require backend support.

`DrawScissor`: computing rectangle endpoints in 64 bits prevents
drawing from being rejected when the sum of a coordinate and dimension exceeds
`INT_MAX`. A programmable-draw trial checked pixels on both
sides of the scissor. Strict PS4 A/B trial: 1036/1059 → 1037/1059,
with no new failures.

`FboAspects`: attachment completeness depends on the presence of the correct
format aspect. Stencil-only images do not satisfy a depth-attachment
requirement, depth-only images do not satisfy stencil, and
depth/stencil images are not color attachments. The probe also checked
return to a complete FBO after replacing images. Strict PS4 A/B trial:
1038/1063 → 1041/1063, with no new failures.

`FboAttachmentQuery`: queries distinguish a missing image, texture
and renderbuffer properties, and separate depth and stencil objects. An invalid
query does not change the output value. The default framebuffer does not
report color bits for depth or right-eye images.
Strict PS4 A/B trial: 1041/1068 → 1046/1068, with no new failures.

`FboSelectors`: in the core profile, a missing image selected by `DRAW_BUFFERi`
or `READ_BUFFER` produces the corresponding OpenGL 3.2 incompleteness
status. An FBO with depth and stencil only remains complete with both
selectors set to `GL_NONE`. Strict PS4 A/B trial:
1047/1071 → 1049/1071, with no new failures.

`ReturnTypes`: the code generator rejects a `return` type inconsistent with the declaration
of the used function instead of duplicating, truncating, or unconditionally converting
registers. Struct fields with the same shape do not make different types
interchangeable; a matching struct and the allowed `ivec2` → `vec2` promotion still
link. Strict PS4 A/B trial: 1050/1076 → 1054/1076, with no new
failures. This is link-time validation, not full type checking
of unused functions in `glCompileShader`.

`UserOverload`: GLSL function calls first select an exact
match and then an unambiguous match with an allowed promotion.
The conversion direction corresponds to `in` or `out`; `inout` requires compatibility
in both directions. PS4 A/B: 1056/1082 → 1060/1082. Pixel readback
confirmed selection of the exact overload and input and `out` conversion.
The other 22 failures did not change.

`CodegenWrap`: composing constant indices in the GCN generator
preserves the low 32 bits of the sum, difference, product, and negation without
signed overflow in C. UBSan reproduced the bug in the base
version; RGBA readback on PS4 confirmed correct signed and
unsigned indices after the change. Strict result: 1062/1084, the same 22 failures.

`FunctionDecls`: the parser detects repeated definitions and conflicting declarations
of the same signature, including in combined shader objects. It does not
reject matching prototypes or overloads with different parameter types.
Strict PS4 A/B: 1064/1091 → 1069/1091. A declaration and definition in two
separate objects still link; a second definition is rejected.

`LargeBlit`: in the core profile, a scaled color blit clips the geometry before
conversion to `float` and recalculates sampling coordinates relative to
the clipped edges. Points more than a billion pixels apart do not lose
a small source offset or axis reversal. On PS4: 1070/1094 →
1072/1094. Vertical blitting to the default
buffer with reversed row order was also confirmed. The sDMA and legacy paths were unchanged.

The isolated `LiberNT-PS4-CombinedPair.img` image contains the test
`ps4gpu.sys` and matching ICD alongside the probe at `C:\PS4-Tests\CombinedPair`.
For a trial, use separate media, disconnect the verified LiberNT medium
(the images have the same MBR identifier), and pin the SSH key in `known_hosts`
only for the test image. After booting, run
`C:\PS4-Tests\CombinedPair\run-gl32-strict.cmd paired`. Matching the files
in the image does not yet confirm boot or driver operation on PS4.

`glClearBuffer*` reports `GL_INVALID_ENUM` for a buffer not allowed in
a given variant and `GL_INVALID_VALUE` for an out-of-range index before
checking FBO completeness. The `iv` and `uiv` variants pass the correct
color index to the same path as `fv`. The host trial verifies
validation and index forwarding. On PS4, all seven additional
`--check-clear-buffer-errors` checks passed with the local ICD; the same
five earlier rasterization errors remained.

[Mesa AddrLib 1]: https://github.com/chaotic-cx/mesa-mirror/tree/mesa-24.3.4/src/amd/addrlib/src/r800
[GFX7.2 header]: https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/amd/include/asic_reg/gca/gfx_7_2_sh_mask.h
[OpenGL 3.2 core]: https://registry.khronos.org/OpenGL/specs/gl/glspec32.core.pdf
[ARB_sampler_objects]: https://registry.khronos.org/OpenGL/extensions/ARB/ARB_sampler_objects.txt

Earlier trials: 110/122 → 122/122 for VAOs and
buffers, 129/134 → 134/134 for programs, 135/137 → 137/137 for
geometry-shader diagnostics, 95/104 → 104/104 for base vertex and multi-draw,
and 72/87 → 87/87 for depth/stencil readback.
The A/B trial uses the same application and prints the path of the loaded DLL.
The `C:\PS4-Tests\ShaderCheck\GL32-Increment1\PairedBoot` package contains
the previously verified `CompiledSource` ICD, the aggregate probe, a miniport with `NativeMip2D`,
and an SHA-256 manifest verified after readback. The miniport also contains
the occlusion, vertex-selection, and MRT paths. On the existing miniport,
the trial below produced **719/737**; the 18 failures are a baseline
for checking those paths with the new driver. After manually booting LiberNT
from separate, recoverable media with this `ps4gpu.sys` and checking
the running driver's version, execute the following from the package directory:

```cmd
ps4-gl32-paired-probe.exe --require-occlusion --require-mrt --require-native-mips --check-compiled-source --check-2d-completeness --check-rectangle --check-1d --check-array1d --check-cube --check-seams --check-layered --check-overloads --check-depth-textures --check-default-srgb --check-depth-blit --check-copy-depth --check-depth-scalars
```

The separate `C:\PS4-Tests\ShaderCheck\GL32-Increment1\FlatTriangles` package
contains an ICD verified on the running miniport, the new `ps4gpu.sys`,
and `ps4-gl32-flat-triangles-probe.exe`. SHA-256 checksums for all files
were confirmed after readback through SFTP. After a controlled
boot with that pair, run the above command with the new probe name and the two
additional arguments: `--check-flat-lists --check-fan-vertex-id`.
The pre-boot baseline is **721/741**. The `PairedBoot` package
still contains the older pair and does not support those two trials.

The earlier `ProvokingVertex` pair remains available for separate
diagnostics. The results above predate replacement of the system driver.

## Status after the CombinedPair boot and plan

**2026-12-17, host integration.** `ps4ogl.dll` no longer contains the table,
`GLcontext` functions, or Mesa fallback. The same code was built for AMD64 and for
the WoW64 i386 child; neither image imports a Mesa DLL. In the INF and driver-key migration,
both `OpenGLDriverName*` values point to `ps4ogl.dll`. The
`ps4ogl.*` host tests check buffer and VAO state, blend, draw, sync, DWM, depth/stencil
packing, MRT, native mips, and the WoW64 source/gate contract.

This change does not qualify GL 2.x/3.x. The version is deliberately limited to 1.1 until
the geometry shader, transform feedback, and its queries are implemented. Hardware-only
gaps include render/present, DWM pacing, real sample storage/resolve,
sRGB RTV, P43D geometry/SO, and occlusion-query results on 9923 and 9924.

**2026-12-07, PS4 Slim.** After replacing the system `ps4gpu.sys` and
`ps4ogl.dll` and manually restarting, LiberNT launched the desktop. The strict
`paired` probe produced **866/868** with the installed ICD and **1099/1101** with the newer
app-local `LargeBlit` ICD (not installed system-wide). No trials were skipped.
The previously failed adjacency lines, vertex selection
for flat shading, hardware occlusion, native 2D mips, and sparse MRT passed.
This does not replace the full OpenGL 3.2 conformance suite.

**sRGB:** a draw with `GL_FRAMEBUFFER_SRGB` enabled wrote raw
RGBA `(64,128,16,96)` instead of `(137,188,71,96)`. A scissored
`ClearBufferfv` operation correctly encoded the color in its area; the other
failed trial read an unencoded pixel from an earlier draw
outside the scissor. This is not separate confirmation of a clear bug.

**Compute:** the startup 3D test passed. The miniport's arithmetic compute
trial reported an error on the MEC and in the fallback GFX path
(1023/1024 incorrect elements), even though both constant-write trials passed.
An independent D3D11 probe, `C:\PS4-Tests\ShaderCheck\ps4-compute-mad.exe`,
on the desktop produced 1024/1024 correct results without device removal.
It has not yet been determined why the startup trial fails.

**Reproduction and rollback:** through pinned SSH, run
`C:\PS4-Tests\CombinedPairLive-20261207\run-gl32-strict.cmd paired` or
`C:\PS4-Tests\ShaderCheck\GL32-Increment1\LargeBlit\run-gl32-strict.cmd paired`.
Logs and manifests are in `ps4-combined-live-20261207` in the session artifacts.
If there is a problem, restore both files offline from
`C:\PS4-Tests\CombinedPairLive-20261207\before`: `ps4gpu.sys` to
`Windows\System32\drivers` and `ps4ogl.dll` to `Windows\System32`.

1. **Fix sRGB on the default framebuffer.** Compare the RTV format and
   pixel-export format in the single-target and MRT paths. First
   test the correction with the app-local ICD on the active miniport.
   Criterion: correct RGBA with sRGB both enabled and disabled, an unchanged
   pixel outside the scissor, and no blending or sparse-MRT regression.
2. **Diagnose the startup compute trial.** Compare descriptors,
   inputs, and the write, submit, and read order between the
   startup trial and the working desktop trial. Confirm the result after a cold
   boot and again through D3D11; do not mask the test error.
3. **Close OpenGL gaps through separate increments.** Add hardware MSAA
   (storage, masks, and resolve), geometry shaders, transform feedback with
   queries, layered rendering with `gl_Layer`, and 3D and array mip
   chains. Separately verify context isolation, sampler types, resource
   limits, and GLSL semantics. The 1.1 gate must remain active until every
   mandatory GL 3.0–3.3 contract is fully implemented.
4. **Check the final image and presentation.** Measure colors over physical
   HDMI and the intervals between frames presented by DWM; framebuffer readback
   and `SwapBuffers` timing do not confirm those. Repeat the text trial
   in Chrome in a separate profile. Run FurMark only after obtaining
   a trusted copy; comparison with Windows 11 remains unperformed.

## Increment 0: evidence, changes, and result

GLSL 3.30, §4.1.3 (*Integers*), permits integer literals in bases
8, 10, and 16 with the `u`/`U` suffix for `uint`. In `lex_next`, a suffixed literal
without `0x` passed through `strtoull` with base 10: for example, `010u` produced
10 instead of 8. Interpreting by prefix and checking that all digits
were consumed also rejects invalid `08u`, without changing the hex or signed path.

Changed in this increment:

- `dll/opengl/ps4ogl/glsl_gcn_parse.c` — base and digit validation for `uint`.
- `dll/opengl/ps4ogl/test_glsl_gcn.c` — comparison of PS code for
  `00u, 010u, 017U, 0x10u` and `0u, 8u, 15u, 16u`; negative `08u` case.

Linux x86_64, GCC 11.4.0, LLVM MC 14.0.0 (`bonaire`):

| Stage | `test_glsl_gcn` |
| --- | --- |
| No new regression and no fix | 17 passed, 0 failed; exit code 0. |
| New regression, old parser | 16 passed, 2 failed; exit code 1. PS code for equivalent constants differed, and the shader containing `08u` was not rejected. |
| New regression, corrected parser | 18 passed, 0 failed; exit code 0. Identical PS code, `08u` rejected; prior ISA cases matched LLVM MC byte for byte. |

Reproduction command from the repository directory (path substitution only on
the compiler input because the existing harness has them hard-coded):

```sh
(
    export TMPDIR="$PWD" TMP="$PWD" TEMP="$PWD"
    trap 'rm -f -- ./.ps4ogl-test-glsl-gcn ./.ps4_glsl_gcn_verify.s ./.ps4_glsl_gcn_verify.o' EXIT
    sed 's@/tmp/ps4_glsl_gcn_verify@./.ps4_glsl_gcn_verify@g' dll/opengl/ps4ogl/test_glsl_gcn.c |
        cc -std=c99 -O2 -Idll/opengl/ps4ogl -x c - -x none \
            dll/opengl/ps4ogl/glsl_gcn_parse.c dll/opengl/ps4ogl/glsl_gcn_codegen.c \
            -lm -o .ps4ogl-test-glsl-gcn &&
        ./.ps4ogl-test-glsl-gcn
)
```

The result applies to the local GLSL compiler and the accepted ISA-encoding rules
(for selected programs), not to the behavior of public `glCompileShader`
and `glLinkProgram`. The host test does not load the Windows ICD, check WGL,
WoW64, or the WineD3D client, or execute code on Liverpool/Gladius.
It does not prove conformance of the surface/descriptor layout, cache and
GPU-memory behavior, pixel results, GFX/sDMA ordering, occlusion, presentation,
or VSync. No system build or Windows 11 test was performed; the system, image, and PS4 were not run.

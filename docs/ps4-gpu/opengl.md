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
| **PBO / UBO** | `Ps4OglGl3GetPboPtr`/`ReadPbo`/`WritePbo` connect the buffer table to `TexSubImage`, `GetTexImage`, and `ReadPixels` in the FBO. `Ps4Gl3_glBindBufferRange` checks the reported 256 B alignment and a nonzero size for the bound UBO. It still limits a read against the current buffer length only at draw time; the original 3.3 specification and the later `ARB_uniform_buffer_object` revision differ on the error raised when binding a range beyond the end of the buffer. `glsl_gcn.h` has three hardware UBO slots; the GL binding-point limit is not the same limit. |
| **FBO / RBO** | `Ps4OglFboCheckFramebufferStatus` checks, among other things, the existence and formats of attachments. On PS4, clear, programmable drawing, readback, and blitting of a single level-0 color layer, as well as copying from an attached layer at another level, have been confirmed. This is not rendering to an entire layered image. `Ps4Fbo_glRenderbufferStorageMultisample` accepts only `samples=0` because there is no real MSAA storage. Sample compatibility, MRT, and resolve still require separate trials. |
| **Textures and samplers** | `ps4ogl_fbo.c` handles definition, transfers, and RGB(A) mipmap generation for 2D, 3D, and 2D arrays. GLSL reflection selects the correct texture and GPU descriptor, but only the selected base level reaches hardware. `Ps4Fbo_glTexStorage*` still uses only level 0, and the `CompressedTex*` paths skip the data or are empty. Remaining work includes, among other things, sampling the mipmap chain, mipmap generation for the remaining targets, full filtering of 3D and cube textures, sRGB, and float/integer formats. |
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

The verified OpenGL 3.2 increments are in [the increment history](history/opengl-increments.md).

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

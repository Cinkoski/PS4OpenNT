#!/usr/bin/env python3
import re
import sys
from pathlib import Path


root = Path(sys.argv[1]).resolve()
ogl = root / "dll/opengl/ps4ogl"


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


cmake = read(ogl / "CMakeLists.txt")
assert "dll/opengl/mesa" not in cmake
assert re.search(r"target_link_libraries\s*\(ps4ogl(?:(?!\n\s*\)).)*", cmake, re.S) is None or (
    "mesa" not in re.search(r"target_link_libraries\s*\(ps4ogl.*?\)", cmake, re.S).group(0)
)

source = "\n".join(
    read(path)
    for path in ogl.iterdir()
    if path.suffix in {".c", ".h"}
)
for forbidden in (
    r"\bGLcontext\b",
    r"\bMesaContext\b",
    r"\b_mesa_[A-Za-z]",
    r'#include\s+[<"](?:.*[/\\])?context\.h[>"]',
    r"\bgl_create_context\b",
    r"\bgl_make_current\b",
):
    assert not re.search(forbidden, source), forbidden

main = read(ogl / "ps4ogl.c")
gl3 = read(ogl / "ps4ogl_gl3.c")
indexed = re.search(
    r"static const LPCSTR Ps4OglExtensionList\[\]\s*=\s*\{(.*?)\n\};",
    main,
    re.S,
)
legacy = re.search(
    r"static const CHAR Ps4OglExtensionsString\[\]\s*=(.*?);",
    main,
    re.S,
)
assert indexed and legacy
indexed_names = re.findall(r'"(GL_[A-Za-z0-9_]+)"', indexed.group(1))
legacy_names = re.findall(r"(GL_[A-Za-z0-9_]+)", legacy.group(1))
assert indexed_names == legacy_names
for unsupported in (
    "GL_EXT_framebuffer_multisample",
    "GL_ARB_occlusion_query",
    "GL_ARB_blend_func_extended",
):
    assert unsupported not in indexed_names
assert "Ps4OglQueueSyncPoint" in main
assert "Point->GfxFence > Context->PendingSyncPoint.GfxFence" in main
assert "Point->SdmaFence > Context->PendingSyncPoint.SdmaFence" in main
assert "Ps4OglQueueSyncPoint(&Point)" in gl3
assert "Ps4OglGl3CaptureClientArrayBuffer(Pointer" in main
assert "Ps4OglGl3ResolveClientArray" in gl3
assert "Ps4OglGl3ResolveElementArray" in gl3
assert "#define PS4OGL_SUPPORTED_MAJOR_VERSION  1" in main
assert "#define PS4OGL_SUPPORTED_MINOR_VERSION  1" in main
assert "Pending.Flags = 0;" in main
assert "State->Scissor.Width = (GLsizei)Width;" in read(ogl / "ps4ogl_native.c")
assert "State->Scissor.Height = (GLsizei)Height;" in read(ogl / "ps4ogl_native.c")
assert "State->Color.DitherEnabled = GL_TRUE;" in read(ogl / "ps4ogl_native.c")
assert "case GL_DITHER:" in main
assert "Context->Native.Color.DitherEnabled" in main

fbo = read(ogl / "ps4ogl_fbo.c")
assert "for (Level = 0; Level < levels; Level++)" in fbo
assert "Tex->Immutable = TRUE" in fbo
assert "Tex->Immutable && !Tex->DefiningImmutable" in fbo
assert "GL_TEXTURE_CUBE_MAP_POSITIVE_X + Face" in fbo
assert "glCompressedTexImage2D" in fbo and "GL_INVALID_ENUM" in fbo
assert "(void)data;" not in fbo

inf = read(root / "drivers/directx/ps4gpu/ps4gpu.inf")
platform = read(root / "drivers/directx/ps4gpu/platform_ps4gpu.c")
assert re.search(r"OpenGLDriverNameWow,\s*%REG_SZ%\s*,\s*ps4ogl\.dll", inf)
assert "OpenGLDriverNameWow" in platform
assert 'OpenGlDriverNameWow[] = L"ps4ogl.dll"' in platform
assert "mesa_gallium.dll" not in platform

opengl_cmake = read(root / "dll/opengl/CMakeLists.txt")
wow64 = read(root / "sdk/cmake/wow64.cmake")
assert "WOW64_I386_PS4_OPENGL" in opengl_cmake
assert "list(APPEND WOW64_I386_TARGETS ps4ogl)" in wow64
assert '_wow64_get_target_file(ps4ogl _file)' in wow64
assert "-DWOW64_I386_PS4_OPENGL:BOOL=${WOW64_I386_PS4_OPENGL}" in wow64
assert "-DREACTOS_USE_WDDM:BOOL=${REACTOS_USE_WDDM}" in wow64

print("native OpenGL/WGL integration contract: ok")

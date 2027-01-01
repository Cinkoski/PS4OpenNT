/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     OpenGL 3.3 Core/Compatibility VAO, VBO, GLSL shader/program,
 *              and vertex-extraction pipeline feeding PS4 GFX7 hardware.
 */

#define WIN32_LEAN_AND_MEAN
#define WIN32_NO_STATUS
#include <windows.h>
#include <winternl.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <limits.h>
#include "ps4ogl_gl3.h"
#include "ps4ogl_fbo.h"
#include "glsl_gcn.h"

#ifndef GL_SHADER_SOURCE_LENGTH
#define GL_SHADER_SOURCE_LENGTH             0x8B88
#endif
#ifndef GL_GEOMETRY_SHADER
#define GL_GEOMETRY_SHADER                  0x8DD9
#endif
#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT                       0x140B
#endif
#ifndef GL_COPY_READ_BUFFER
#define GL_COPY_READ_BUFFER                 0x8F36
#endif
#ifndef GL_COPY_WRITE_BUFFER
#define GL_COPY_WRITE_BUFFER                0x8F37
#endif
#ifndef GL_COPY_READ_BUFFER_BINDING
#define GL_COPY_READ_BUFFER_BINDING         0x8F36
#endif
#ifndef GL_COPY_WRITE_BUFFER_BINDING
#define GL_COPY_WRITE_BUFFER_BINDING        0x8F37
#endif
#ifndef GL_UNIFORM_BUFFER
#define GL_UNIFORM_BUFFER                   0x8A11
#endif
#ifndef GL_UNIFORM_BUFFER_BINDING
#define GL_UNIFORM_BUFFER_BINDING           0x8A28
#endif
#ifndef GL_UNIFORM_BUFFER_START
#define GL_UNIFORM_BUFFER_START             0x8A29
#endif
#ifndef GL_UNIFORM_BUFFER_SIZE
#define GL_UNIFORM_BUFFER_SIZE              0x8A2A
#endif
#ifndef GL_BUFFER_ACCESS
#define GL_BUFFER_ACCESS                    0x88BB
#endif
#ifndef GL_BUFFER_MAPPED
#define GL_BUFFER_MAPPED                    0x88BC
#endif
#ifndef GL_BUFFER_MAP_POINTER
#define GL_BUFFER_MAP_POINTER               0x88BD
#endif
#ifndef GL_BUFFER_ACCESS_FLAGS
#define GL_BUFFER_ACCESS_FLAGS              0x911F
#endif
#ifndef GL_BUFFER_MAP_LENGTH
#define GL_BUFFER_MAP_LENGTH                0x9120
#endif
#ifndef GL_BUFFER_MAP_OFFSET
#define GL_BUFFER_MAP_OFFSET                0x9121
#endif
#ifndef GL_PRIMITIVE_RESTART
#define GL_PRIMITIVE_RESTART               0x8F9D
#endif
#ifndef GL_PRIMITIVE_RESTART_INDEX
#define GL_PRIMITIVE_RESTART_INDEX         0x8F9E
#endif
#ifndef GL_READ_ONLY
#define GL_READ_ONLY                        0x88B8
#endif
#ifndef GL_WRITE_ONLY
#define GL_WRITE_ONLY                       0x88B9
#endif
#ifndef GL_READ_WRITE
#define GL_READ_WRITE                       0x88BA
#endif
#ifndef GL_MAP_READ_BIT
#define GL_MAP_READ_BIT                     0x0001
#endif
#ifndef GL_MAP_WRITE_BIT
#define GL_MAP_WRITE_BIT                    0x0002
#endif
#ifndef GL_MAP_INVALIDATE_RANGE_BIT
#define GL_MAP_INVALIDATE_RANGE_BIT         0x0004
#endif
#ifndef GL_MAP_INVALIDATE_BUFFER_BIT
#define GL_MAP_INVALIDATE_BUFFER_BIT        0x0008
#endif
#ifndef GL_MAP_FLUSH_EXPLICIT_BIT
#define GL_MAP_FLUSH_EXPLICIT_BIT           0x0010
#endif
#ifndef GL_MAP_UNSYNCHRONIZED_BIT
#define GL_MAP_UNSYNCHRONIZED_BIT           0x0020
#endif
#ifndef GL_OBJECT_TYPE_ARB
#define GL_OBJECT_TYPE_ARB                  0x8B4E
#endif
#ifndef GL_OBJECT_SUBTYPE_ARB
#define GL_OBJECT_SUBTYPE_ARB               0x8B4F
#endif
#ifndef GL_OBJECT_DELETE_STATUS_ARB
#define GL_OBJECT_DELETE_STATUS_ARB         0x8B80
#endif
#ifndef GL_OBJECT_COMPILE_STATUS_ARB
#define GL_OBJECT_COMPILE_STATUS_ARB        0x8B81
#endif
#ifndef GL_OBJECT_LINK_STATUS_ARB
#define GL_OBJECT_LINK_STATUS_ARB           0x8B82
#endif
#ifndef GL_OBJECT_VALIDATE_STATUS_ARB
#define GL_OBJECT_VALIDATE_STATUS_ARB       0x8B83
#endif
#ifndef GL_OBJECT_INFO_LOG_LENGTH_ARB
#define GL_OBJECT_INFO_LOG_LENGTH_ARB       0x8B84
#endif
#ifndef GL_OBJECT_ATTACHED_OBJECTS_ARB
#define GL_OBJECT_ATTACHED_OBJECTS_ARB      0x8B85
#endif
#ifndef GL_OBJECT_ACTIVE_UNIFORMS_ARB
#define GL_OBJECT_ACTIVE_UNIFORMS_ARB       0x8B86
#endif
#ifndef GL_OBJECT_ACTIVE_UNIFORM_MAX_LENGTH_ARB
#define GL_OBJECT_ACTIVE_UNIFORM_MAX_LENGTH_ARB 0x8B87
#endif
#ifndef GL_OBJECT_SHADER_SOURCE_LENGTH_ARB
#define GL_OBJECT_SHADER_SOURCE_LENGTH_ARB  0x8B88
#endif
#ifndef GL_SHADER_OBJECT_ARB
#define GL_SHADER_OBJECT_ARB                0x8B48
#endif
#ifndef GL_PROGRAM_OBJECT_ARB
#define GL_PROGRAM_OBJECT_ARB               0x8B40
#endif
#ifndef GL_INVALID_INDEX
#define GL_INVALID_INDEX                    0xFFFFFFFFu
#endif
#ifndef GL_UNIFORM_BLOCK_BINDING
#define GL_UNIFORM_BLOCK_BINDING            0x8A3F
#endif
#ifndef GL_UNIFORM_BLOCK_DATA_SIZE
#define GL_UNIFORM_BLOCK_DATA_SIZE          0x8A40
#endif
#ifndef GL_UNIFORM_BLOCK_NAME_LENGTH
#define GL_UNIFORM_BLOCK_NAME_LENGTH        0x8A41
#endif
#ifndef GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS
#define GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS    0x8A42
#endif
#ifndef GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES
#define GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES 0x8A43
#endif
#ifndef GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER
#define GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER 0x8A44
#endif
#ifndef GL_UNIFORM_BLOCK_REFERENCED_BY_GEOMETRY_SHADER
#define GL_UNIFORM_BLOCK_REFERENCED_BY_GEOMETRY_SHADER 0x8A45
#endif
#ifndef GL_UNIFORM_BLOCK_REFERENCED_BY_FRAGMENT_SHADER
#define GL_UNIFORM_BLOCK_REFERENCED_BY_FRAGMENT_SHADER 0x8A46
#endif
#ifndef GL_ACTIVE_UNIFORM_BLOCKS
#define GL_ACTIVE_UNIFORM_BLOCKS            0x8A36
#endif
#ifndef GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH
#define GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH 0x8A35
#endif
#ifndef GL_UNIFORM_TYPE
#define GL_UNIFORM_TYPE                     0x8A37
#endif
#ifndef GL_UNIFORM_SIZE
#define GL_UNIFORM_SIZE                     0x8A38
#endif
#ifndef GL_UNIFORM_NAME_LENGTH
#define GL_UNIFORM_NAME_LENGTH              0x8A39
#endif
#ifndef GL_UNIFORM_BLOCK_INDEX
#define GL_UNIFORM_BLOCK_INDEX              0x8A3A
#endif
#ifndef GL_UNIFORM_OFFSET
#define GL_UNIFORM_OFFSET                   0x8A3B
#endif
#ifndef GL_UNIFORM_ARRAY_STRIDE
#define GL_UNIFORM_ARRAY_STRIDE             0x8A3C
#endif
#ifndef GL_UNIFORM_MATRIX_STRIDE
#define GL_UNIFORM_MATRIX_STRIDE            0x8A3D
#endif
#ifndef GL_UNIFORM_IS_ROW_MAJOR
#define GL_UNIFORM_IS_ROW_MAJOR             0x8A3E
#endif
#ifndef GL_SYNC_GPU_COMMANDS_COMPLETE
#define GL_SYNC_GPU_COMMANDS_COMPLETE       0x9117
#endif
#ifndef GL_SYNC_STATUS
#define GL_SYNC_STATUS                      0x9114
#endif
#ifndef GL_SYNC_CONDITION
#define GL_SYNC_CONDITION                   0x9113
#endif
#ifndef GL_SYNC_FLAGS
#define GL_SYNC_FLAGS                       0x9115
#endif
#ifndef GL_OBJECT_TYPE
#define GL_OBJECT_TYPE                      0x9112
#endif
#ifndef GL_SYNC_FENCE
#define GL_SYNC_FENCE                       0x9116
#endif
#ifndef GL_UNSIGNALED
#define GL_UNSIGNALED                       0x9118
#endif
#ifndef GL_SIGNALED
#define GL_SIGNALED                         0x9119
#endif
#ifndef GL_ALREADY_SIGNALED
#define GL_ALREADY_SIGNALED                 0x911A
#endif
#ifndef GL_SYNC_FLUSH_COMMANDS_BIT
#define GL_SYNC_FLUSH_COMMANDS_BIT          0x00000001
#endif
#ifndef GL_SAMPLER_BINDING
#define GL_SAMPLER_BINDING                  0x8919
#endif
#ifndef GL_QUERY_COUNTER_BITS
#define GL_QUERY_COUNTER_BITS               0x8864
#endif
#ifndef GL_CURRENT_QUERY
#define GL_CURRENT_QUERY                    0x8865
#endif
#ifndef GL_QUERY_RESULT
#define GL_QUERY_RESULT                     0x8866
#endif
#ifndef GL_QUERY_RESULT_AVAILABLE
#define GL_QUERY_RESULT_AVAILABLE           0x8867
#endif
#ifndef GL_SAMPLES_PASSED
#define GL_SAMPLES_PASSED                   0x8914
#endif
#ifndef GL_PRIMITIVES_GENERATED
#define GL_PRIMITIVES_GENERATED             0x8C87
#endif
#ifndef GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN
#define GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN 0x8C88
#endif
#ifndef GL_FUNC_ADD
#define GL_FUNC_ADD                         0x8006
#endif
#ifndef GL_BLEND_EQUATION_RGB
#define GL_BLEND_EQUATION_RGB               0x8009
#endif
#ifndef GL_BLEND_EQUATION_ALPHA
#define GL_BLEND_EQUATION_ALPHA             0x883D
#endif
#ifndef GL_BLEND_DST_RGB
#define GL_BLEND_DST_RGB                    0x80C8
#endif
#ifndef GL_BLEND_SRC_RGB
#define GL_BLEND_SRC_RGB                    0x80C9
#endif
#ifndef GL_BLEND_DST_ALPHA
#define GL_BLEND_DST_ALPHA                  0x80CA
#endif
#ifndef GL_BLEND_SRC_ALPHA
#define GL_BLEND_SRC_ALPHA                  0x80CB
#endif
#ifndef GL_LAST_VERTEX_CONVENTION
#define GL_LAST_VERTEX_CONVENTION           0x8E4E
#endif
#ifndef GL_PROVOKING_VERTEX
#define GL_PROVOKING_VERTEX                 0x8E4F
#endif
#ifndef GL_CLAMP_READ_COLOR
#define GL_CLAMP_READ_COLOR                 0x891C
#endif
#ifndef GL_FIXED_ONLY
#define GL_FIXED_ONLY                       0x891D
#endif
#ifndef GL_FLOAT_VEC2
#define GL_FLOAT_VEC2                       0x8B50
#endif
#ifndef GL_FLOAT_VEC3
#define GL_FLOAT_VEC3                       0x8B51
#endif
#ifndef GL_FLOAT_VEC4
#define GL_FLOAT_VEC4                       0x8B52
#endif
#ifndef GL_FLOAT_MAT2
#define GL_FLOAT_MAT2                       0x8B5A
#endif
#ifndef GL_FLOAT_MAT3
#define GL_FLOAT_MAT3                       0x8B5B
#endif
#ifndef GL_FLOAT_MAT4
#define GL_FLOAT_MAT4                       0x8B5C
#endif
#ifndef GL_SAMPLER_2D
#define GL_SAMPLER_2D                       0x8B5E
#endif
#ifndef GL_MAX_3D_TEXTURE_SIZE
#define GL_MAX_3D_TEXTURE_SIZE              0x8073
#endif
#ifndef GL_MAX_CUBE_MAP_TEXTURE_SIZE
#define GL_MAX_CUBE_MAP_TEXTURE_SIZE        0x851C
#endif
#ifndef GL_MAX_ARRAY_TEXTURE_LAYERS
#define GL_MAX_ARRAY_TEXTURE_LAYERS         0x88FF
#endif
#ifndef GL_MAX_RECTANGLE_TEXTURE_SIZE
#define GL_MAX_RECTANGLE_TEXTURE_SIZE       0x84F8
#endif
#ifndef GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS
#define GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS   0x8B4C
#endif
#ifndef GL_MAX_GEOMETRY_TEXTURE_IMAGE_UNITS
#define GL_MAX_GEOMETRY_TEXTURE_IMAGE_UNITS 0x8C29
#endif
#ifndef GL_MAX_TEXTURE_UNITS
#define GL_MAX_TEXTURE_UNITS                0x84E2
#endif
#ifndef GL_MAX_TEXTURE_COORDS
#define GL_MAX_TEXTURE_COORDS               0x8871
#endif
#ifndef GL_MAX_VERTEX_UNIFORM_COMPONENTS
#define GL_MAX_VERTEX_UNIFORM_COMPONENTS    0x8B4A
#endif
#ifndef GL_MAX_FRAGMENT_UNIFORM_COMPONENTS
#define GL_MAX_FRAGMENT_UNIFORM_COMPONENTS  0x8B49
#endif
#ifndef GL_MAX_GEOMETRY_UNIFORM_COMPONENTS
#define GL_MAX_GEOMETRY_UNIFORM_COMPONENTS  0x8DDF
#endif
#ifndef GL_MAX_FRAGMENT_INPUT_COMPONENTS
#define GL_MAX_FRAGMENT_INPUT_COMPONENTS    0x9125
#endif
#ifndef GL_MAX_VERTEX_OUTPUT_COMPONENTS
#define GL_MAX_VERTEX_OUTPUT_COMPONENTS     0x9122
#endif
#ifndef GL_MAX_CLIP_DISTANCES
#define GL_MAX_CLIP_DISTANCES               0x0D32
#endif
#ifndef GL_MAX_UNIFORM_BUFFER_BINDINGS
#define GL_MAX_UNIFORM_BUFFER_BINDINGS      0x8A2F
#endif
#ifndef GL_MAX_UNIFORM_BLOCK_SIZE
#define GL_MAX_UNIFORM_BLOCK_SIZE           0x8A30
#endif
#ifndef GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT
#define GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT  0x8A34
#endif
#ifndef GL_MAX_VERTEX_UNIFORM_BLOCKS
#define GL_MAX_VERTEX_UNIFORM_BLOCKS        0x8A2B
#endif
#ifndef GL_MAX_GEOMETRY_UNIFORM_BLOCKS
#define GL_MAX_GEOMETRY_UNIFORM_BLOCKS      0x8A2C
#endif
#ifndef GL_MAX_FRAGMENT_UNIFORM_BLOCKS
#define GL_MAX_FRAGMENT_UNIFORM_BLOCKS      0x8A2D
#endif
#ifndef GL_MAX_COMBINED_UNIFORM_BLOCKS
#define GL_MAX_COMBINED_UNIFORM_BLOCKS      0x8A2E
#endif
#ifndef GL_MAX_ELEMENTS_VERTICES
#define GL_MAX_ELEMENTS_VERTICES            0x80E8
#endif
#ifndef GL_MAX_ELEMENTS_INDICES
#define GL_MAX_ELEMENTS_INDICES             0x80E9
#endif
#ifndef GL_MAX_TEXTURE_BUFFER_SIZE
#define GL_MAX_TEXTURE_BUFFER_SIZE          0x8C2B
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT   0x84FF
#endif
#ifndef GL_MAX_VERTEX_UNIFORM_VECTORS
#define GL_MAX_VERTEX_UNIFORM_VECTORS       0x8DFB
#endif
#ifndef GL_MAX_VARYING_VECTORS
#define GL_MAX_VARYING_VECTORS              0x8DFC
#endif
#ifndef GL_MAX_FRAGMENT_UNIFORM_VECTORS
#define GL_MAX_FRAGMENT_UNIFORM_VECTORS     0x8DFD
#endif
#ifndef GL_MAX_FRAMEBUFFER_WIDTH
#define GL_MAX_FRAMEBUFFER_WIDTH            0x9315
#endif
#ifndef GL_MAX_FRAMEBUFFER_HEIGHT
#define GL_MAX_FRAMEBUFFER_HEIGHT           0x9316
#endif
#ifndef GL_MIN_MAP_BUFFER_ALIGNMENT
#define GL_MIN_MAP_BUFFER_ALIGNMENT         0x90BC
#endif
#ifndef GL_TEXTURE_BUFFER_OFFSET_ALIGNMENT
#define GL_TEXTURE_BUFFER_OFFSET_ALIGNMENT  0x919F
#endif
#ifndef GL_MAX_TRANSFORM_FEEDBACK_SEPARATE_ATTRIBS
#define GL_MAX_TRANSFORM_FEEDBACK_SEPARATE_ATTRIBS 0x8C8B
#endif
#ifndef GL_MAX_TRANSFORM_FEEDBACK_INTERLEAVED_COMPONENTS
#define GL_MAX_TRANSFORM_FEEDBACK_INTERLEAVED_COMPONENTS 0x8C8A
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_DIVISOR
#define GL_VERTEX_ATTRIB_ARRAY_DIVISOR      0x88FE
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_INTEGER
#define GL_VERTEX_ATTRIB_ARRAY_INTEGER      0x88FD
#endif

#define PS4OGL_GL3_MAX_ATTRIBS       16
#define PS4OGL_GL3_MAX_UNIFORMS      128
#define PS4OGL_GL3_MAX_SHADER_INPUTS 32
#define PS4OGL_GL3_MAX_NAME          96
#define PS4OGL_GL3_MAX_INFO_LOG      256
#define PS4OGL_GL3_MAX_ATTACHED      16
#define PS4OGL_GL3_MAX_BOUND_ATTRIBS 64
#define PS4OGL_GL3_MAX_MAT4_UNIFORMS 3
#define PS4OGL_GL3_MAX_UBOS          16
#define PS4OGL_GL3_UBO_OFFSET_ALIGNMENT 256
#define PS4OGL_GL3_MAX_DRAW_BUFFERS  GLSL_GCN_MAX_FRAG_OUTPUTS
#define PS4OGL_GL3_SAMPLE_MASK_WORDS 1u

typedef struct _PS4OGL_GL3_BUFFER
{
    GLuint Id;
    LONG RefCount;
    BOOL BoundOnce;
    UCHAR *Data;
    SIZE_T Size;
    SIZE_T Capacity;
    GLenum Usage;
    GLboolean Mapped;
    GLenum MapAccess;
    GLbitfield MapFlags;
    SIZE_T MapOffset;
    SIZE_T MapLength;
} PS4OGL_GL3_BUFFER, *PPS4OGL_GL3_BUFFER;

typedef struct _PS4OGL_GL3_ATTRIB
{
    GLboolean Enabled;
    GLint Size;
    GLenum Type;
    GLboolean Normalized;
    GLboolean IsInteger;
    GLsizei Stride;
    const GLvoid *Pointer;
    PPS4OGL_GL3_BUFFER Buffer;
    GLuint Divisor;
} PS4OGL_GL3_ATTRIB, *PPS4OGL_GL3_ATTRIB;

typedef struct _PS4OGL_GL3_VAO
{
    GLuint Id;
    PPS4OGL_GL3_BUFFER ElementBuffer;
    GLboolean BoundOnce;
    PS4OGL_GL3_ATTRIB Attribs[PS4OGL_GL3_MAX_ATTRIBS];
} PS4OGL_GL3_VAO, *PPS4OGL_GL3_VAO;

typedef enum _PS4OGL_GL3_UNIFORM_KIND
{
    Ps4Gl3UniformFloat     = 1,
    Ps4Gl3UniformVec2      = 2,
    Ps4Gl3UniformVec3      = 3,
    Ps4Gl3UniformVec4      = 4,
    Ps4Gl3UniformMat4      = 5,
    Ps4Gl3UniformInt       = 6,
    Ps4Gl3UniformSampler2D = 7,
    Ps4Gl3UniformMat3      = 8,
    Ps4Gl3UniformMat2      = 9
} PS4OGL_GL3_UNIFORM_KIND;

typedef struct _PS4OGL_GL3_SHADER_INPUT
{
    CHAR Name[PS4OGL_GL3_MAX_NAME];
    INT ExplicitLocation;
    INT Components;
} PS4OGL_GL3_SHADER_INPUT;

typedef struct _PS4OGL_GL3_SHADER_UNIFORM
{
    CHAR Name[PS4OGL_GL3_MAX_NAME];
    PS4OGL_GL3_UNIFORM_KIND Kind;
} PS4OGL_GL3_SHADER_UNIFORM;

typedef struct _PS4OGL_GL3_SHADER
{
    GLuint Id;
    GLenum Type;
    GLboolean DeletePending;
    ULONG AttachCount;
    CHAR *Source;
    CHAR *CompiledSource; /* Aliases Source until the application replaces it. */
    SIZE_T SourceLength;
    CHAR InfoLog[PS4OGL_GL3_MAX_INFO_LOG];

    PS4OGL_GL3_SHADER_INPUT Inputs[PS4OGL_GL3_MAX_SHADER_INPUTS];
    ULONG InputCount;
    PS4OGL_GL3_SHADER_UNIFORM Uniforms[PS4OGL_GL3_MAX_UNIFORMS];
    ULONG UniformCount;
    CHAR UboNames[PS4OGL_GL3_MAX_UBOS][PS4OGL_GL3_MAX_NAME];
    ULONG UboCount;

    CHAR PosInputName[PS4OGL_GL3_MAX_NAME];
    CHAR ColorInputName[PS4OGL_GL3_MAX_NAME];
    CHAR TexCoordInputName[PS4OGL_GL3_MAX_NAME];
    CHAR MatrixUniforms[PS4OGL_GL3_MAX_MAT4_UNIFORMS][PS4OGL_GL3_MAX_NAME];
    ULONG MatrixUniformCount;
    CHAR FragOutName[PS4OGL_GL3_MAX_NAME];
    CHAR FragColorUniform[PS4OGL_GL3_MAX_NAME];
    CHAR SamplerUniformName[PS4OGL_GL3_MAX_NAME];
    BOOL HasFragConstColor;
    GLfloat FragConstColor[4];
    BOOL IsFfpTransformed;
    BOOL ForcePosWOne;
    BOOL HasPosFixup;
    BOOL SwapColorRB;
    BOOL HasSampler2D;
    BOOL FsUsesVertexColor;
    BOOL HasVaryingInput;
} PS4OGL_GL3_SHADER, *PPS4OGL_GL3_SHADER;

typedef struct _PS4OGL_GL3_BOUND_ATTRIB
{
    CHAR Name[PS4OGL_GL3_MAX_NAME];
    GLuint Location;
} PS4OGL_GL3_BOUND_ATTRIB;

typedef struct _PS4OGL_GL3_PROGRAM_ATTRIB
{
    CHAR Name[PS4OGL_GL3_MAX_NAME];
    GLint Location;
    INT Components;
} PS4OGL_GL3_PROGRAM_ATTRIB;

typedef struct _PS4OGL_GL3_PROGRAM_UNIFORM
{
    CHAR Name[PS4OGL_GL3_MAX_NAME];
    PS4OGL_GL3_UNIFORM_KIND Kind;
    GLenum GlType;
    GLuint ArraySize;
    INT GcnUniformIdx;
    GLfloat FloatVal[16];
    GLint IntVal[4];
} PS4OGL_GL3_PROGRAM_UNIFORM;

typedef struct _PS4OGL_GL3_PROGRAM_UBO
{
    CHAR Name[PS4OGL_GL3_MAX_NAME];
    GLuint Binding;
    ULONG ByteSize;
    ULONG CbSlot;
} PS4OGL_GL3_PROGRAM_UBO;

typedef struct _PS4OGL_GL3_PROGRAM
{
    GLuint Id;
    ULONG BindCount;
    GLboolean Linked;
    GLboolean Validated;
    GLboolean DeletePending;
    GLuint AttachedShaders[PS4OGL_GL3_MAX_ATTACHED];
    ULONG AttachedCount;
    CHAR InfoLog[PS4OGL_GL3_MAX_INFO_LOG];
    BOOL CaptureVaryingsRequested;

    PS4OGL_GL3_BOUND_ATTRIB ExplicitBindings[PS4OGL_GL3_MAX_BOUND_ATTRIBS];
    ULONG ExplicitBindingCount;
    GLSL_GCN_FRAG_BINDING *FragBindings;
    ULONG FragBindingCount;
    ULONG FragBindingCapacity;

    PS4OGL_GL3_PROGRAM_ATTRIB Attribs[PS4OGL_GL3_MAX_ATTRIBS];
    ULONG AttribCount;
    PS4OGL_GL3_PROGRAM_UNIFORM Uniforms[PS4OGL_GL3_MAX_UNIFORMS];
    ULONG UniformCount;
    PS4OGL_GL3_PROGRAM_UBO Ubos[PS4OGL_GL3_MAX_UBOS];
    ULONG UboCount;

    GLint PosLocation;
    GLint ColorLocation;
    GLint TexCoordLocation;
    GLint MatrixUniformIdx[PS4OGL_GL3_MAX_MAT4_UNIFORMS];
    ULONG MatrixUniformCount;
    GLint PosFixupUniformIdx;
    GLint SamplerUniformIdx;
    GLint ColorUniformIdx;
    BOOL HasFragConstColor;
    GLfloat FragConstColor[4];
    BOOL IsFfpTransformed;
    BOOL ForcePosWOne;
    BOOL SwapColorRB;
    BOOL IsTextured;
    BOOL TexturedOnly;

    BOOL GcnCompiled;
    GLSL_GCN_PROGRAM_OUT Gcn;
    ULONG ShaderBoHandle;
    ULONG PsCodeOffset;
    ULONG PsBlendCodeOffset;
    UCHAR *Cb0Shadow;
    GLint SamplerUnits[GLSL_GCN_MAX_SAMPLERS];
} PS4OGL_GL3_PROGRAM, *PPS4OGL_GL3_PROGRAM;

typedef struct _PS4OGL_GL3_UBO_BINDING
{
    PPS4OGL_GL3_BUFFER Buffer;
    GLintptr Offset;
    GLsizeiptr Size;
} PS4OGL_GL3_UBO_BINDING;

typedef enum _PS4OGL_GL3_BUFFER_SLOT
{
    Ps4Gl3ArrayBuffer,
    Ps4Gl3PackBuffer,
    Ps4Gl3UnpackBuffer,
    Ps4Gl3CopyReadBuffer,
    Ps4Gl3CopyWriteBuffer,
    Ps4Gl3UniformBuffer,
    Ps4Gl3TextureBuffer,
    Ps4Gl3BufferSlotCount
} PS4OGL_GL3_BUFFER_SLOT;

typedef struct _PS4OGL_GL3_SAMPLER
{
    GLuint Id;
    volatile LONG RefCount;
    PS4OGL_HW_SAMPLER_DESC Params;
    GLfloat MaxAnisotropy;
} PS4OGL_GL3_SAMPLER, *PPS4OGL_GL3_SAMPLER;

typedef struct _PS4OGL_GL3_QUERY
{
    GLuint Id;
    GLenum Target;
    GLuint Result;
    BOOL Active;
    BOOL NameDeleted;
    PPS4KMT_DEVICE OcclusionDevice;
    ULONG OcclusionBo;
    ULONG OcclusionDraws;
    ULONGLONG OcclusionFence;
    GLenum Error;
} PS4OGL_GL3_QUERY, *PPS4OGL_GL3_QUERY;

struct _PS4OGL_GL3_INPUT_STATE
{
    PPS4OGL_GL3_BUFFER Buffers[Ps4Gl3BufferSlotCount];
    PS4OGL_GL3_UBO_BINDING UboBindings[PS4OGL_GL3_MAX_UBOS];
    PPS4OGL_GL3_VAO Vaos;
    ULONG VaoCount;
    ULONG VaoCapacity;
    GLuint NextVaoId;
    PS4OGL_GL3_VAO DefaultVao;
    GLuint BoundVaoId;
    PPS4OGL_GL3_PROGRAM Program;
    PPS4OGL_GL3_SAMPLER BoundSamplers[PS4OGL_MAX_COMBINED_TEX_UNITS];
    PPS4OGL_GL3_QUERY Queries;
    ULONG QueryCount;
    ULONG QueryCapacity;
    GLuint NextQueryId;
    ULONG ActivePrimitiveQuerySlot;
    ULONG ActiveOcclusionQuerySlot;
    ULONG ConditionalQuerySlot;
    BOOL ConditionalRenderDiscard;
    GLenum ProvokingVertexMode;
    GLfloat GenericAttribs[PS4OGL_GL3_MAX_ATTRIBS][4];
    /* Per context: sharing contexts may draw on different threads. */
    PPS4GPU_VERTEX DrawScratch;
    ULONG DrawScratchCapacity;
    UCHAR *ProgVertexScratch;
    SIZE_T ProgVertexScratchCapacity;
    ULONG *ProgIndexScratch;
    ULONG ProgIndexScratchCapacity;
};

typedef struct _PS4OGL_GL3_SYNC_OBJ
{
    ULONG_PTR HandleId;
    PS4OGL_SYNC_POINT Point;
} PS4OGL_GL3_SYNC_OBJ, *PPS4OGL_GL3_SYNC_OBJ;

struct _PS4OGL_GL3_STATE
{
    PVOID KmtDevice;
    BOOL CoreProfile;

    SRWLOCK BufferLock;
    PPS4OGL_GL3_BUFFER *Buffers;
    ULONG BufferCount;
    ULONG BufferCapacity;
    GLuint NextBufferId;

    PPS4OGL_GL3_SHADER Shaders;
    ULONG ShaderCount;
    ULONG ShaderCapacity;
    SRWLOCK ProgramLock;
    PPS4OGL_GL3_PROGRAM *Programs;
    ULONG ProgramCount;
    ULONG ProgramCapacity;
    volatile LONG LastObjectId;

    SRWLOCK SamplerLock;
    PPS4OGL_GL3_SAMPLER *Samplers;
    ULONG SamplerCount;
    ULONG SamplerCapacity;
    GLuint NextSamplerId;

    SRWLOCK SyncLock;
    PPS4OGL_GL3_SYNC_OBJ Syncs;
    ULONG SyncCount;
    ULONG SyncCapacity;

    GLfloat BlendColor[4];
    GLenum BlendEquationRgb;
    GLenum BlendEquationAlpha;
    GLenum BlendSrcRgb;
    GLenum BlendDstRgb;
    GLenum BlendSrcAlpha;
    GLenum BlendDstAlpha;
    GLenum ClampReadColor;
    GLbitfield SampleMask;
};

static VOID
Ps4Gl3SetError(
    _In_opt_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Error,
    _In_ LPCSTR Where)
{
    if (State != NULL)
        Ps4OglNativeSetError(Ps4OglGetCurrentNativeState(), Error, Where);
}

static BOOL
Ps4Gl3InsideBeginEnd(
    _In_opt_ PPS4OGL_GL3_STATE State)
{
    PPS4OGL_NATIVE_STATE Native = State != NULL ? Ps4OglGetCurrentNativeState() : NULL;
    return Native != NULL && Native->InsideBeginEnd;
}

static VOID
Ps4Gl3CopyString(
    _Out_writes_z_(DestSize) CHAR *Dest,
    _In_ SIZE_T DestSize,
    _In_ LPCSTR Src)
{
    SIZE_T Len;

    if (DestSize == 0)
        return;
    if (Src == NULL)
    {
        Dest[0] = '\0';
        return;
    }
    Len = strlen(Src);
    if (Len >= DestSize)
        Len = DestSize - 1;
    CopyMemory(Dest, Src, Len);
    Dest[Len] = '\0';
}

static BOOL
Ps4Gl3StrContainsInsensitive(
    _In_ LPCSTR Haystack,
    _In_ LPCSTR Needle)
{
    SIZE_T NeedleLen;
    LPCSTR P;

    if (Haystack == NULL || Needle == NULL || Needle[0] == '\0')
        return FALSE;
    NeedleLen = strlen(Needle);
    for (P = Haystack; *P != '\0'; P++)
    {
        SIZE_T I;
        for (I = 0; I < NeedleLen; I++)
        {
            if (P[I] == '\0' ||
                tolower((unsigned char)P[I]) != tolower((unsigned char)Needle[I]))
            {
                break;
            }
        }
        if (I == NeedleLen)
            return TRUE;
    }
    return FALSE;
}

static BOOL
Ps4Gl3IsIdentChar(
    _In_ CHAR Ch)
{
    unsigned char C = (unsigned char)Ch;
    return isalnum(C) || C == '_';
}

static BOOL
Ps4Gl3ContainsIdentifier(
    _In_ LPCSTR Text,
    _In_ LPCSTR Ident)
{
    SIZE_T Len;
    LPCSTR P;

    if (Text == NULL || Ident == NULL || Ident[0] == '\0')
        return FALSE;
    Len = strlen(Ident);
    P = Text;
    while ((P = strstr(P, Ident)) != NULL)
    {
        BOOL LeftOk = (P == Text) || !Ps4Gl3IsIdentChar(P[-1]);
        BOOL RightOk = !Ps4Gl3IsIdentChar(P[Len]);
        if (LeftOk && RightOk)
            return TRUE;
        P += Len;
    }
    return FALSE;
}

static VOID
Ps4Gl3SetIdentityMat4(
    _Out_writes_(16) GLfloat *M)
{
    ZeroMemory(M, 16 * sizeof(GLfloat));
    M[0] = 1.0f;
    M[5] = 1.0f;
    M[10] = 1.0f;
    M[15] = 1.0f;
}

static VOID
Ps4Gl3MulMat4Vec4(
    _In_reads_(16) const GLfloat *M,
    _In_reads_(4) const GLfloat *V,
    _Out_writes_(4) GLfloat *Out)
{
    GLfloat X = M[0] * V[0] + M[4] * V[1] + M[8]  * V[2] + M[12] * V[3];
    GLfloat Y = M[1] * V[0] + M[5] * V[1] + M[9]  * V[2] + M[13] * V[3];
    GLfloat Z = M[2] * V[0] + M[6] * V[1] + M[10] * V[2] + M[14] * V[3];
    GLfloat W = M[3] * V[0] + M[7] * V[1] + M[11] * V[2] + M[15] * V[3];
    Out[0] = X;
    Out[1] = Y;
    Out[2] = Z;
    Out[3] = W;
}

static VOID
Ps4Gl3MulMat4Mat4(
    _In_reads_(16) const GLfloat *A,
    _In_reads_(16) const GLfloat *B,
    _Out_writes_(16) GLfloat *Out)
{
    INT Col, Row;
    for (Col = 0; Col < 4; Col++)
    {
        for (Row = 0; Row < 4; Row++)
        {
            Out[Col * 4 + Row] =
                A[0 * 4 + Row] * B[Col * 4 + 0] +
                A[1 * 4 + Row] * B[Col * 4 + 1] +
                A[2 * 4 + Row] * B[Col * 4 + 2] +
                A[3 * 4 + Row] * B[Col * 4 + 3];
        }
    }
}

static VOID
Ps4Gl3ReleaseBuffer(_In_opt_ PPS4OGL_GL3_BUFFER Buffer)
{
    if (Buffer != NULL && InterlockedDecrement(&Buffer->RefCount) == 0)
    {
        if (Buffer->Data != NULL)
            HeapFree(GetProcessHeap(), 0, Buffer->Data);
        HeapFree(GetProcessHeap(), 0, Buffer);
    }
}

static VOID
Ps4Gl3SetBufferBinding(PPS4OGL_GL3_BUFFER *Slot, PPS4OGL_GL3_BUFFER Buffer)
{
    if (*Slot == Buffer)
        return;
    if (Buffer != NULL)
        InterlockedIncrement(&Buffer->RefCount);
    Ps4Gl3ReleaseBuffer(*Slot);
    *Slot = Buffer;
}

static GLuint
Ps4Gl3BufferName(_In_opt_ const PS4OGL_GL3_BUFFER *Buffer)
{
    return Buffer != NULL ? Buffer->Id : 0;
}

static PPS4OGL_GL3_BUFFER
Ps4Gl3FindBufferLocked(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLuint Id)
{
    ULONG I;
    if (Id == 0)
        return NULL;
    for (I = 0; I < State->BufferCount; I++)
    {
        if (State->Buffers[I]->Id == Id)
            return State->Buffers[I];
    }
    return NULL;
}

BOOL
Ps4OglGl3AcquireTextureBuffer(GLuint Name, struct _PS4OGL_GL3_BUFFER **Out)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER Buffer;

    *Out = NULL;
    if (Name == 0u)
        return TRUE;
    if (!State)
        return FALSE;

    AcquireSRWLockShared(&State->BufferLock);
    Buffer = Ps4Gl3FindBufferLocked(State, Name);
    if (Buffer && Buffer->BoundOnce)
    {
        InterlockedIncrement(&Buffer->RefCount);
        *Out = Buffer;
    }
    ReleaseSRWLockShared(&State->BufferLock);
    return *Out != NULL;
}

VOID
Ps4OglGl3RetainTextureBuffer(struct _PS4OGL_GL3_BUFFER *Buffer)
{
    InterlockedIncrement(&Buffer->RefCount);
}

VOID
Ps4OglGl3ReleaseTextureBuffer(struct _PS4OGL_GL3_BUFFER *Buffer)
{
    Ps4Gl3ReleaseBuffer(Buffer);
}

BOOL
Ps4OglGl3CaptureClientArrayBuffer(
    _In_opt_ const GLvoid *Pointer,
    _Out_ struct _PS4OGL_GL3_BUFFER **Buffer,
    _Out_ SIZE_T *Offset)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_BUFFER ArrayBuffer;
    SIZE_T RawOffset = (SIZE_T)(UINT_PTR)Pointer;

    *Buffer = NULL;
    *Offset = 0u;
    if (Input == NULL || Input->Buffers[Ps4Gl3ArrayBuffer] == NULL)
        return TRUE;
    ArrayBuffer = Input->Buffers[Ps4Gl3ArrayBuffer];
    if (RawOffset > ArrayBuffer->Size)
        return FALSE;
    InterlockedIncrement(&ArrayBuffer->RefCount);
    *Buffer = ArrayBuffer;
    *Offset = RawOffset;
    return TRUE;
}

BOOL
Ps4OglGl3ResolveClientArray(
    _In_ const PS4OGL_NATIVE_CLIENT_ARRAY *Array,
    _In_ SIZE_T ComponentBytes,
    _Out_ const UCHAR **Base,
    _Out_ SIZE_T *MaxIndex)
{
    SIZE_T Offset, Stride;

    *Base = NULL;
    *MaxIndex = ~(SIZE_T)0;
    if (Array == NULL || ComponentBytes == 0u || Array->Size <= 0)
        return FALSE;
    Stride = Array->StrideB > 0
        ? (SIZE_T)Array->StrideB
        : ComponentBytes;
    if (Stride < ComponentBytes)
        return FALSE;

    if (Array->Buffer != NULL)
    {
        PPS4OGL_GL3_BUFFER Buffer = Array->Buffer;
        Offset = (SIZE_T)(UINT_PTR)Array->Pointer;
        if (Buffer->Mapped || Buffer->Data == NULL ||
            Offset > Buffer->Size || ComponentBytes > Buffer->Size - Offset)
        {
            return FALSE;
        }
        *Base = Buffer->Data + Offset;
        *MaxIndex = (Buffer->Size - Offset - ComponentBytes) / Stride;
        return TRUE;
    }
    if (Array->Pointer == NULL)
        return FALSE;
    *Base = (const UCHAR *)Array->Pointer;
    return TRUE;
}

static PPS4OGL_GL3_VAO Ps4Gl3CurrentVao(PPS4OGL_GL3_STATE State);

BOOL
Ps4OglGl3ResolveElementArray(
    _In_opt_ const GLvoid *Pointer,
    _In_ GLsizei Count,
    _In_ GLenum Type,
    _Out_ const UCHAR **Base,
    _Out_ SIZE_T *ByteCount)
{
    PPS4OGL_GL3_VAO Vao;
    PPS4OGL_GL3_BUFFER Buffer;
    SIZE_T ElementSize, Offset;

    *Base = NULL;
    *ByteCount = 0u;
    if (Count < 0)
        return FALSE;
    switch (Type)
    {
        case GL_UNSIGNED_BYTE: ElementSize = 1u; break;
        case GL_UNSIGNED_SHORT: ElementSize = 2u; break;
        case GL_UNSIGNED_INT: ElementSize = 4u; break;
        default: return FALSE;
    }
    if ((SIZE_T)Count > (SIZE_T)-1 / ElementSize)
        return FALSE;
    *ByteCount = (SIZE_T)Count * ElementSize;
    Vao = Ps4Gl3CurrentVao(Ps4OglGetCurrentGl3State());
    Buffer = Vao != NULL ? Vao->ElementBuffer : NULL;
    if (Buffer != NULL)
    {
        Offset = (SIZE_T)(UINT_PTR)Pointer;
        if (Buffer->Mapped || Buffer->Data == NULL ||
            Offset > Buffer->Size || *ByteCount > Buffer->Size - Offset)
        {
            return FALSE;
        }
        *Base = Buffer->Data + Offset;
        return TRUE;
    }
    if (Pointer == NULL && Count != 0)
        return FALSE;
    *Base = (const UCHAR *)Pointer;
    return TRUE;
}

const UCHAR *
Ps4OglGl3GetTextureBufferData(
    const struct _PS4OGL_GL3_BUFFER *Buffer, SIZE_T *Size, BOOL *Mapped, GLuint *Name)
{
    *Size = Buffer ? Buffer->Size : 0u;
    if (Mapped)
        *Mapped = Buffer && Buffer->Mapped;
    if (Name)
        *Name = Ps4Gl3BufferName(Buffer);
    return Buffer ? Buffer->Data : NULL;
}

static PPS4OGL_GL3_BUFFER
Ps4Gl3CreateBufferLocked(
    _Inout_ PPS4OGL_GL3_STATE State,
    _In_ GLuint Id)
{
    PPS4OGL_GL3_BUFFER Buf;

    if (State->BufferCount == State->BufferCapacity)
    {
        ULONG NewCap = State->BufferCapacity == 0 ? 32 : State->BufferCapacity * 2;
        PPS4OGL_GL3_BUFFER *NewArr;
        SIZE_T Bytes = (SIZE_T)NewCap * sizeof(*NewArr);
        if (NewCap <= State->BufferCapacity)
            return NULL;
        if (State->Buffers == NULL)
            NewArr = HeapAlloc(GetProcessHeap(), 0, Bytes);
        else
            NewArr = HeapReAlloc(GetProcessHeap(), 0, State->Buffers, Bytes);
        if (NewArr == NULL)
            return NULL;
        State->Buffers = NewArr;
        State->BufferCapacity = NewCap;
    }

    Buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Buf));
    if (Buf == NULL)
        return NULL;
    Buf->Id = Id;
    Buf->RefCount = 1; /* Name table reference; bindings can outlive it. */
    Buf->Usage = GL_STATIC_DRAW;
    State->Buffers[State->BufferCount++] = Buf;
    return Buf;
}

static BOOL
Ps4Gl3AcquireBufferForBinding(
    PPS4OGL_GL3_STATE State, GLuint Id, PPS4OGL_GL3_BUFFER *Out, LPCSTR Where)
{
    PPS4OGL_GL3_BUFFER Buffer;
    BOOL Core;
    *Out = NULL;
    if (Id == 0)
        return TRUE;

    Core = Ps4OglIsCurrentCoreProfile();
    AcquireSRWLockExclusive(&State->BufferLock);
    Buffer = Ps4Gl3FindBufferLocked(State, Id);
    if (Buffer == NULL && !Core)
        Buffer = Ps4Gl3CreateBufferLocked(State, Id);
    if (Buffer != NULL)
    {
        Buffer->BoundOnce = TRUE;
        InterlockedIncrement(&Buffer->RefCount);
    }
    ReleaseSRWLockExclusive(&State->BufferLock);
    if (Buffer == NULL)
    {
        Ps4Gl3SetError(State, Core ? GL_INVALID_OPERATION : GL_OUT_OF_MEMORY, Where);
        return FALSE;
    }
    *Out = Buffer;
    return TRUE;
}

static VOID
Ps4Gl3InitVaoDefaults(
    _Out_ PPS4OGL_GL3_VAO Vao,
    _In_ GLuint Id)
{
    ULONG I;
    ZeroMemory(Vao, sizeof(*Vao));
    Vao->Id = Id;
    for (I = 0; I < PS4OGL_GL3_MAX_ATTRIBS; I++)
    {
        Vao->Attribs[I].Enabled = GL_FALSE;
        Vao->Attribs[I].Size = 4;
        Vao->Attribs[I].Type = GL_FLOAT;
        Vao->Attribs[I].Normalized = GL_FALSE;
        Vao->Attribs[I].IsInteger = GL_FALSE;
        Vao->Attribs[I].Stride = 0;
        Vao->Attribs[I].Pointer = NULL;
        Vao->Attribs[I].Divisor = 0;
    }
}

static PPS4OGL_GL3_VAO
Ps4Gl3FindVao(
    _In_ PPS4OGL_GL3_INPUT_STATE Input,
    _In_ GLuint Id)
{
    ULONG I;
    if (Id == 0)
        return &Input->DefaultVao;
    for (I = 0; I < Input->VaoCount; I++)
    {
        if (Input->Vaos[I].Id == Id)
            return &Input->Vaos[I];
    }
    return NULL;
}

static VOID
Ps4Gl3UnbindVaoBuffers(PPS4OGL_GL3_VAO Vao, PPS4OGL_GL3_BUFFER Match)
{
    ULONG I;
    if (Vao == NULL)
        return;
    if (Match == NULL || Vao->ElementBuffer == Match)
        Ps4Gl3SetBufferBinding(&Vao->ElementBuffer, NULL);
    for (I = 0; I < PS4OGL_GL3_MAX_ATTRIBS; ++I)
    {
        if (Match == NULL || Vao->Attribs[I].Buffer == Match)
            Ps4Gl3SetBufferBinding(&Vao->Attribs[I].Buffer, NULL);
    }
}

static VOID
Ps4Gl3UnbindContextBuffers(PPS4OGL_GL3_INPUT_STATE Input, PPS4OGL_GL3_BUFFER Match)
{
    ULONG I;
    for (I = 0; I < Ps4Gl3BufferSlotCount; ++I)
    {
        if (Match == NULL || Input->Buffers[I] == Match)
            Ps4Gl3SetBufferBinding(&Input->Buffers[I], NULL);
    }
    for (I = 0; I < PS4OGL_GL3_MAX_UBOS; ++I)
    {
        PS4OGL_GL3_UBO_BINDING *Binding = &Input->UboBindings[I];
        if (Match == NULL || Binding->Buffer == Match)
        {
            Ps4Gl3SetBufferBinding(&Binding->Buffer, NULL);
            Binding->Offset = 0;
            Binding->Size = 0;
        }
    }
}

static PPS4OGL_GL3_VAO
Ps4Gl3CreateVaoWithId(
    _Inout_ PPS4OGL_GL3_INPUT_STATE Input,
    _In_ GLuint Id)
{
    PPS4OGL_GL3_VAO Existing;
    PPS4OGL_GL3_VAO Vao;

    if (Id == 0)
        return &Input->DefaultVao;
    Existing = Ps4Gl3FindVao(Input, Id);
    if (Existing != NULL)
        return Existing;

    if (Input->VaoCount == Input->VaoCapacity)
    {
        ULONG NewCap = Input->VaoCapacity == 0 ? 16 : Input->VaoCapacity * 2;
        PPS4OGL_GL3_VAO NewArr;
        SIZE_T Bytes = (SIZE_T)NewCap * sizeof(PS4OGL_GL3_VAO);
        if (Input->Vaos == NULL)
            NewArr = (PPS4OGL_GL3_VAO)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Bytes);
        else
            NewArr = (PPS4OGL_GL3_VAO)HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Input->Vaos, Bytes);
        if (NewArr == NULL)
            return NULL;
        Input->Vaos = NewArr;
        Input->VaoCapacity = NewCap;
    }

    Vao = &Input->Vaos[Input->VaoCount++];
    Ps4Gl3InitVaoDefaults(Vao, Id);
    return Vao;
}

static PPS4OGL_GL3_VAO
Ps4Gl3CurrentVao(
    _In_ PPS4OGL_GL3_STATE State)
{
    PPS4OGL_GL3_INPUT_STATE Input = State != NULL ? Ps4OglGetCurrentGl3InputState() : NULL;
    return Input != NULL ? Ps4Gl3FindVao(Input, Input->BoundVaoId) : NULL;
}

static BOOL
Ps4Gl3RequireVertexArray(PPS4OGL_GL3_STATE State, LPCSTR Where)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    if (Ps4OglIsCurrentCoreProfile() && (Input == NULL || Input->BoundVaoId == 0))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return FALSE;
    }
    return TRUE;
}

static PPS4OGL_GL3_SHADER
Ps4Gl3FindShader(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLuint Id)
{
    ULONG I;
    if (Id == 0)
        return NULL;
    for (I = 0; I < State->ShaderCount; I++)
    {
        if (State->Shaders[I].Id == Id)
            return &State->Shaders[I];
    }
    return NULL;
}

static PPS4OGL_GL3_PROGRAM
Ps4Gl3FindProgramLocked(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLuint Id)
{
    ULONG I;
    if (Id == 0)
        return NULL;
    for (I = 0; I < State->ProgramCount; I++)
    {
        if (State->Programs[I]->Id == Id)
            return State->Programs[I];
    }
    return NULL;
}

static PPS4OGL_GL3_PROGRAM
Ps4Gl3FindProgram(PPS4OGL_GL3_STATE State, GLuint Id)
{
    PPS4OGL_GL3_PROGRAM Program;

    AcquireSRWLockShared(&State->ProgramLock);
    Program = Ps4Gl3FindProgramLocked(State, Id);
    ReleaseSRWLockShared(&State->ProgramLock);
    return Program;
}

static PPS4OGL_GL3_PROGRAM
Ps4Gl3CurrentProgram(VOID)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    return Input != NULL ? Input->Program : NULL;
}

static VOID
Ps4Gl3DiscardCompiledShaderSource(_Inout_ PPS4OGL_GL3_SHADER Shader)
{
    if (Shader->CompiledSource != NULL && Shader->CompiledSource != Shader->Source)
        HeapFree(GetProcessHeap(), 0, Shader->CompiledSource);
    Shader->CompiledSource = NULL;
}

static VOID
Ps4Gl3FreeShaderSources(_Inout_ PPS4OGL_GL3_SHADER Shader)
{
    Ps4Gl3DiscardCompiledShaderSource(Shader);
    if (Shader->Source != NULL)
        HeapFree(GetProcessHeap(), 0, Shader->Source);
}

static VOID
Ps4Gl3FreeShaderEntry(
    _Inout_ PPS4OGL_GL3_STATE State,
    _In_ ULONG Index)
{
    Ps4Gl3FreeShaderSources(&State->Shaders[Index]);
    State->ShaderCount--;
    if (Index < State->ShaderCount)
        State->Shaders[Index] = State->Shaders[State->ShaderCount];
}

static VOID
Ps4Gl3MaybeReapShader(
    _Inout_ PPS4OGL_GL3_STATE State,
    _In_ GLuint ShaderId)
{
    ULONG I;
    for (I = 0; I < State->ShaderCount; I++)
    {
        if (State->Shaders[I].Id == ShaderId)
        {
            if (State->Shaders[I].DeletePending && State->Shaders[I].AttachCount == 0)
                Ps4Gl3FreeShaderEntry(State, I);
            return;
        }
    }
}

static VOID
Ps4Gl3DetachAllShadersFromProgram(
    _Inout_ PPS4OGL_GL3_STATE State,
    _Inout_ PPS4OGL_GL3_PROGRAM Program)
{
    ULONG I;
    for (I = 0; I < Program->AttachedCount; I++)
    {
        GLuint Sid = Program->AttachedShaders[I];
        PPS4OGL_GL3_SHADER Shader = Ps4Gl3FindShader(State, Sid);
        if (Shader != NULL && Shader->AttachCount > 0)
            Shader->AttachCount--;
        Ps4Gl3MaybeReapShader(State, Sid);
    }
    Program->AttachedCount = 0;
}

static VOID
Ps4Gl3ReleaseProgramGcn(
    _In_opt_ PPS4OGL_GL3_STATE State,
    _Inout_ PPS4OGL_GL3_PROGRAM Program)
{
    if (Program == NULL)
        return;

    if (Program->ShaderBoHandle != 0u)
    {
        Ps4OglDestroyShaderBo((State != NULL) ? State->KmtDevice : NULL, Program->ShaderBoHandle);
        Program->ShaderBoHandle = 0u;
        Program->PsCodeOffset = 0u;
        Program->PsBlendCodeOffset = 0u;
    }

    if (Program->Cb0Shadow != NULL)
    {
        HeapFree(GetProcessHeap(), 0, Program->Cb0Shadow);
        Program->Cb0Shadow = NULL;
    }

    if (Program->GcnCompiled)
    {
        GlslGcnFreeProgram(&Program->Gcn);
        ZeroMemory(&Program->Gcn, sizeof(Program->Gcn));
        Program->GcnCompiled = FALSE;
    }

    ZeroMemory(Program->SamplerUnits, sizeof(Program->SamplerUnits));
}

static VOID
Ps4Gl3FreeProgram(
    _Inout_ PPS4OGL_GL3_STATE State,
    _Inout_ PPS4OGL_GL3_PROGRAM Program)
{
    Ps4Gl3ReleaseProgramGcn(State, Program);
    if (Program->FragBindings != NULL)
        HeapFree(GetProcessHeap(), 0, Program->FragBindings);
    HeapFree(GetProcessHeap(), 0, Program);
}

static VOID
Ps4Gl3MaybeReapProgramLocked(
    _Inout_ PPS4OGL_GL3_STATE State,
    _Inout_ PPS4OGL_GL3_PROGRAM Program)
{
    ULONG I;
    if (Program->BindCount != 0 || !Program->DeletePending)
        return;
    for (I = 0; I < State->ProgramCount; I++)
    {
        if (State->Programs[I] == Program)
        {
            Ps4Gl3DetachAllShadersFromProgram(State, Program);
            State->ProgramCount--;
            if (I < State->ProgramCount)
                State->Programs[I] = State->Programs[State->ProgramCount];
            Ps4Gl3FreeProgram(State, Program);
            return;
        }
    }
}

static VOID
Ps4Gl3SetProgramBindingLocked(
    PPS4OGL_GL3_STATE State, PPS4OGL_GL3_INPUT_STATE Input, PPS4OGL_GL3_PROGRAM Program)
{
    PPS4OGL_GL3_PROGRAM Old = Input->Program;

    if (Old == Program)
        return;
    if (Program != NULL)
        ++Program->BindCount;
    Input->Program = Program;
    if (Old != NULL)
    {
        --Old->BindCount;
        Ps4Gl3MaybeReapProgramLocked(State, Old);
    }
}

static PPS4OGL_GL3_SAMPLER
Ps4Gl3FindSamplerLocked(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLuint Id)
{
    ULONG I;
    if (Id == 0)
        return NULL;
    for (I = 0; I < State->SamplerCount; I++)
    {
        if (State->Samplers[I]->Id == Id)
            return State->Samplers[I];
    }
    return NULL;
}

static PPS4OGL_GL3_SAMPLER
Ps4Gl3CreateSamplerLocked(
    _Inout_ PPS4OGL_GL3_STATE State,
    _In_ GLuint Id)
{
    PPS4OGL_GL3_SAMPLER S;

    if (State->SamplerCount == State->SamplerCapacity)
    {
        ULONG NewCap;
        PPS4OGL_GL3_SAMPLER *NewArr;
        SIZE_T Bytes;
        if (State->SamplerCapacity > ULONG_MAX / (2u * sizeof(*NewArr)))
            return NULL;
        NewCap = State->SamplerCapacity == 0 ? 16u : State->SamplerCapacity * 2u;
        Bytes = (SIZE_T)NewCap * sizeof(*NewArr);
        if (State->Samplers == NULL)
            NewArr = HeapAlloc(GetProcessHeap(), 0, Bytes);
        else
            NewArr = HeapReAlloc(GetProcessHeap(), 0, State->Samplers, Bytes);
        if (NewArr == NULL)
            return NULL;
        State->Samplers = NewArr;
        State->SamplerCapacity = NewCap;
    }

    S = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*S));
    if (S == NULL)
        return NULL;
    S->Id = Id;
    S->RefCount = 1;
    S->Params.MinFilter = GL_NEAREST_MIPMAP_LINEAR;
    S->Params.MagFilter = GL_LINEAR;
    S->Params.WrapS = GL_REPEAT;
    S->Params.WrapT = GL_REPEAT;
    S->Params.WrapR = GL_REPEAT;
    S->Params.CompareMode = GL_NONE;
    S->Params.CompareFunc = GL_LEQUAL;
    S->Params.MinLod = -1000.0f;
    S->Params.MaxLod = 1000.0f;
    S->MaxAnisotropy = 1.0f;
    State->Samplers[State->SamplerCount++] = S;
    return S;
}

static VOID
Ps4Gl3ReleaseSampler(_In_opt_ PPS4OGL_GL3_SAMPLER Sampler)
{
    if (Sampler != NULL && InterlockedDecrement(&Sampler->RefCount) == 0)
        HeapFree(GetProcessHeap(), 0, Sampler);
}

static PPS4OGL_GL3_QUERY
Ps4Gl3FindQuery(
    _In_ PPS4OGL_GL3_INPUT_STATE Input,
    _In_ GLuint Id)
{
    ULONG I;
    if (Id == 0)
        return NULL;
    for (I = 0; I < Input->QueryCount; I++)
    {
        if (Input->Queries[I].Id == Id && !Input->Queries[I].NameDeleted)
            return &Input->Queries[I];
    }
    return NULL;
}

static PPS4OGL_GL3_QUERY
Ps4Gl3ReserveQuery(
    _Inout_ PPS4OGL_GL3_INPUT_STATE Input,
    _In_ GLuint Id)
{
    PPS4OGL_GL3_QUERY Q;

    if (Input->QueryCount == Input->QueryCapacity)
    {
        ULONG NewCap;
        PPS4OGL_GL3_QUERY NewArr;
        SIZE_T Bytes;
        if (Input->QueryCapacity > ULONG_MAX / (2u * sizeof(*NewArr)))
            return NULL;
        NewCap = Input->QueryCapacity == 0 ? 16u : Input->QueryCapacity * 2u;
        Bytes = (SIZE_T)NewCap * sizeof(*NewArr);
        if (Input->Queries == NULL)
            NewArr = HeapAlloc(GetProcessHeap(), 0, Bytes);
        else
            NewArr = HeapReAlloc(GetProcessHeap(), 0, Input->Queries, Bytes);
        if (NewArr == NULL)
            return NULL;
        Input->Queries = NewArr;
        Input->QueryCapacity = NewCap;
    }

    Q = &Input->Queries[Input->QueryCount++];
    ZeroMemory(Q, sizeof(*Q));
    Q->Id = Id;
    return Q;
}

static PPS4OGL_GL3_QUERY
Ps4Gl3FindActiveQuery(PPS4OGL_GL3_INPUT_STATE Input, GLenum Target)
{
    ULONG I;
    for (I = 0u; I < Input->QueryCount; ++I)
    {
        PPS4OGL_GL3_QUERY Q = &Input->Queries[I];
        if (Q->Active && Q->Target == Target)
            return Q;
    }
    return NULL;
}

static VOID
Ps4Gl3ReleaseOcclusionBo(PPS4OGL_GL3_QUERY Query)
{
    if (Query->OcclusionBo != 0u &&
        Ps4KmtBoDestroy(Query->OcclusionDevice, Query->OcclusionBo) != STATUS_SUCCESS)
        OutputDebugStringA("ps4ogl: could not destroy occlusion result BO\n");
    Query->OcclusionBo = 0u;
    Query->OcclusionDevice = NULL;
    Query->OcclusionDraws = 0u;
    Query->OcclusionFence = 0ULL;
}

static ULONG
Ps4Gl3QuerySlot(PPS4OGL_GL3_INPUT_STATE Input, PPS4OGL_GL3_QUERY Query)
{
    return (ULONG)(Query - Input->Queries) + 1u;
}

static VOID
Ps4Gl3RemoveQuery(PPS4OGL_GL3_INPUT_STATE Input, PPS4OGL_GL3_QUERY Q)
{
    ULONG Index = (ULONG)(Q - Input->Queries);
    ULONG Last = --Input->QueryCount;

    Ps4Gl3ReleaseOcclusionBo(Q);
    if (Index != Last)
    {
        *Q = Input->Queries[Last];
        if (Input->ActivePrimitiveQuerySlot == Last + 1u)
            Input->ActivePrimitiveQuerySlot = Index + 1u;
        if (Input->ActiveOcclusionQuerySlot == Last + 1u)
            Input->ActiveOcclusionQuerySlot = Index + 1u;
        if (Input->ConditionalQuerySlot == Last + 1u)
            Input->ConditionalQuerySlot = Index + 1u;
    }
}

BOOL
Ps4OglGl3SkipConditionalDraw(_In_opt_ const PS4OGL_GL3_INPUT_STATE *Input)
{
    return Input != NULL && Input->ConditionalRenderDiscard;
}

BOOL
Ps4OglGl3OcclusionActive(_In_opt_ const PS4OGL_GL3_INPUT_STATE *Input)
{
    return Input != NULL && Input->ActiveOcclusionQuerySlot != 0u;
}

BOOL
Ps4OglGl3HasOcclusionWork(_In_opt_ const PS4OGL_GL3_INPUT_STATE *Input)
{
    ULONG I;

    if (Input == NULL)
        return FALSE;
    if (Input->ActiveOcclusionQuerySlot != 0u)
        return TRUE;
    for (I = 0u; I < Input->QueryCount; ++I)
    {
        if (Input->Queries[I].OcclusionBo != 0u)
            return TRUE;
    }
    return FALSE;
}

static PPS4OGL_GL3_QUERY
Ps4Gl3GetActiveOcclusionQuery(VOID)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();

    return Ps4OglGl3OcclusionActive(Input) ?
        &Input->Queries[Input->ActiveOcclusionQuerySlot - 1u] : NULL;
}

static PPS4OGL_GL3_SYNC_OBJ
Ps4Gl3FindSync(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLsync Sync)
{
    ULONG I;
    ULONG_PTR Handle = (ULONG_PTR)Sync;
    if (Handle == 0)
        return NULL;
    for (I = 0; I < State->SyncCount; I++)
    {
        if (State->Syncs[I].HandleId == Handle)
            return &State->Syncs[I];
    }
    return NULL;
}

static CHAR *
Ps4Gl3StripComments(
    _In_ LPCSTR Source)
{
    SIZE_T Len = strlen(Source);
    CHAR *Out = (CHAR *)HeapAlloc(GetProcessHeap(), 0, Len + 1);
    SIZE_T I = 0, O = 0;

    if (Out == NULL)
        return NULL;

    while (I < Len)
    {
        if (Source[I] == '/' && I + 1 < Len && Source[I + 1] == '/')
        {
            I += 2;
            while (I < Len && Source[I] != '\n')
                I++;
            Out[O++] = ' ';
        }
        else if (Source[I] == '/' && I + 1 < Len && Source[I + 1] == '*')
        {
            I += 2;
            while (I + 1 < Len && !(Source[I] == '*' && Source[I + 1] == '/'))
                I++;
            if (I + 1 < Len)
                I += 2;
            Out[O++] = ' ';
        }
        else
        {
            Out[O++] = Source[I++];
        }
    }
    Out[O] = '\0';
    return Out;
}

static LPCSTR
Ps4Gl3SkipSpace(
    _In_ LPCSTR P)
{
    while (*P != '\0' && isspace((unsigned char)*P))
        P++;
    return P;
}

static BOOL
Ps4Gl3ReadToken(
    _Inout_ LPCSTR *Cursor,
    _Out_writes_z_(BufSize) CHAR *Buf,
    _In_ SIZE_T BufSize)
{
    LPCSTR P = Ps4Gl3SkipSpace(*Cursor);
    SIZE_T Len = 0;

    if (*P == '\0')
    {
        *Cursor = P;
        Buf[0] = '\0';
        return FALSE;
    }

    if (Ps4Gl3IsIdentChar(*P))
    {
        while (Ps4Gl3IsIdentChar(*P))
        {
            if (Len + 1 < BufSize)
                Buf[Len++] = *P;
            P++;
        }
    }
    else
    {
        if (Len + 1 < BufSize)
            Buf[Len++] = *P;
        P++;
    }

    Buf[Len] = '\0';
    *Cursor = P;
    return TRUE;
}

static INT
Ps4Gl3TypeComponents(
    _In_ LPCSTR TypeName)
{
    if (strcmp(TypeName, "float") == 0 || strcmp(TypeName, "int") == 0 ||
        strcmp(TypeName, "uint") == 0 || strcmp(TypeName, "double") == 0)
        return 1;
    if (strcmp(TypeName, "vec2") == 0 || strcmp(TypeName, "ivec2") == 0 ||
        strcmp(TypeName, "uvec2") == 0 || strcmp(TypeName, "dvec2") == 0)
        return 2;
    if (strcmp(TypeName, "vec3") == 0 || strcmp(TypeName, "ivec3") == 0 ||
        strcmp(TypeName, "uvec3") == 0 || strcmp(TypeName, "dvec3") == 0)
        return 3;
    if (strcmp(TypeName, "vec4") == 0 || strcmp(TypeName, "ivec4") == 0 ||
        strcmp(TypeName, "uvec4") == 0 || strcmp(TypeName, "dvec4") == 0)
        return 4;
    return 0;
}

static BOOL
Ps4Gl3ParseUniformKind(
    _In_ LPCSTR TypeName,
    _Out_ PS4OGL_GL3_UNIFORM_KIND *OutKind)
{
    if (strcmp(TypeName, "mat4") == 0)
    {
        *OutKind = Ps4Gl3UniformMat4;
        return TRUE;
    }
    if (strcmp(TypeName, "mat3") == 0)
    {
        *OutKind = Ps4Gl3UniformMat3;
        return TRUE;
    }
    if (strcmp(TypeName, "mat2") == 0)
    {
        *OutKind = Ps4Gl3UniformMat2;
        return TRUE;
    }
    if (strcmp(TypeName, "vec4") == 0 || strcmp(TypeName, "dvec4") == 0)
    {
        *OutKind = Ps4Gl3UniformVec4;
        return TRUE;
    }
    if (strcmp(TypeName, "vec3") == 0 || strcmp(TypeName, "dvec3") == 0)
    {
        *OutKind = Ps4Gl3UniformVec3;
        return TRUE;
    }
    if (strcmp(TypeName, "vec2") == 0 || strcmp(TypeName, "dvec2") == 0)
    {
        *OutKind = Ps4Gl3UniformVec2;
        return TRUE;
    }
    if (strcmp(TypeName, "float") == 0 || strcmp(TypeName, "double") == 0)
    {
        *OutKind = Ps4Gl3UniformFloat;
        return TRUE;
    }
    if (strcmp(TypeName, "sampler2D") == 0 ||
        strcmp(TypeName, "sampler2DRect") == 0 ||
        strcmp(TypeName, "sampler2DShadow") == 0 ||
        strcmp(TypeName, "sampler2DArray") == 0 ||
        strcmp(TypeName, "isampler2D") == 0 ||
        strcmp(TypeName, "usampler2D") == 0)
    {
        *OutKind = Ps4Gl3UniformSampler2D;
        return TRUE;
    }
    if (strcmp(TypeName, "int") == 0 ||
        strcmp(TypeName, "uint") == 0 ||
        strcmp(TypeName, "bool") == 0 ||
        strcmp(TypeName, "ivec2") == 0 ||
        strcmp(TypeName, "ivec3") == 0 ||
        strcmp(TypeName, "ivec4") == 0 ||
        strcmp(TypeName, "uvec2") == 0 ||
        strcmp(TypeName, "uvec3") == 0 ||
        strcmp(TypeName, "uvec4") == 0 ||
        strcmp(TypeName, "bvec2") == 0 ||
        strcmp(TypeName, "bvec3") == 0 ||
        strcmp(TypeName, "bvec4") == 0 ||
        strncmp(TypeName, "sampler", 7) == 0 ||
        strncmp(TypeName, "isampler", 8) == 0 ||
        strncmp(TypeName, "usampler", 8) == 0)
    {
        *OutKind = Ps4Gl3UniformInt;
        return TRUE;
    }
    return FALSE;
}

static BOOL
Ps4Gl3IsPosAttrName(
    _In_ LPCSTR Name)
{
    if (Name == NULL || Name[0] == '\0')
        return FALSE;
    return Ps4Gl3StrContainsInsensitive(Name, "pos") ||
           strcmp(Name, "vs_in0") == 0 ||
           strcmp(Name, "shader_in_0") == 0;
}

static BOOL
Ps4Gl3IsColorAttrName(
    _In_ LPCSTR Name)
{
    if (Name == NULL || Name[0] == '\0')
        return FALSE;
    return Ps4Gl3StrContainsInsensitive(Name, "col") ||
           Ps4Gl3StrContainsInsensitive(Name, "clr") ||
           Ps4Gl3StrContainsInsensitive(Name, "diffuse");
}

static BOOL
Ps4Gl3IsTexCoordAttrName(
    _In_ LPCSTR Name)
{
    if (Name == NULL || Name[0] == '\0')
        return FALSE;
    return Ps4Gl3StrContainsInsensitive(Name, "texcoord") ||
           Ps4Gl3StrContainsInsensitive(Name, "tex_coord") ||
           Ps4Gl3StrContainsInsensitive(Name, "uv") ||
           strcmp(Name, "tc") == 0 ||
           strcmp(Name, "vTc") == 0 ||
           strcmp(Name, "aTc") == 0;
}

static BOOL
Ps4Gl3IsIgnoredColorUniformName(
    _In_ LPCSTR Name)
{
    if (Name == NULL || Name[0] == '\0')
        return TRUE;
    if (strcmp(Name, "pos_fixup") == 0 ||
        strcmp(Name, "specular_enable") == 0 ||
        strcmp(Name, "color_key") == 0 ||
        strcmp(Name, "ycorrection") == 0 ||
        strncmp(Name, "clip_plane", 10) == 0 ||
        strncmp(Name, "alpha_test", 10) == 0 ||
        strncmp(Name, "ffp_", 4) == 0 ||
        strncmp(Name, "tss_", 4) == 0 ||
        strncmp(Name, "vs_c", 4) == 0 ||
        strncmp(Name, "ps_c", 4) == 0 ||
        strncmp(Name, "fog_", 4) == 0 ||
        strncmp(Name, "bump_", 5) == 0)
    {
        return TRUE;
    }
    return FALSE;
}

static BOOL
Ps4Gl3IsStorageOrInterpQualifier(
    _In_ LPCSTR Tok)
{
    return strcmp(Tok, "highp") == 0 ||
           strcmp(Tok, "mediump") == 0 ||
           strcmp(Tok, "lowp") == 0 ||
           strcmp(Tok, "flat") == 0 ||
           strcmp(Tok, "smooth") == 0 ||
           strcmp(Tok, "noperspective") == 0 ||
           strcmp(Tok, "centroid") == 0 ||
           strcmp(Tok, "invariant") == 0;
}

static BOOL
Ps4Gl3FindAssignedInput(
    _In_ LPCSTR Clean,
    _In_ LPCSTR LhsIdent,
    _In_ const PS4OGL_GL3_SHADER *Shader,
    _Out_writes_z_(OutNameSize) CHAR *OutName,
    _In_ SIZE_T OutNameSize,
    _Out_opt_ BOOL *OutHasZyxwSwizzle)
{
    SIZE_T LhsLen = strlen(LhsIdent);
    LPCSTR P = Clean;

    if (OutHasZyxwSwizzle != NULL)
        *OutHasZyxwSwizzle = FALSE;

    while ((P = strstr(P, LhsIdent)) != NULL)
    {
        BOOL LeftOk = (P == Clean) || !Ps4Gl3IsIdentChar(P[-1]);
        BOOL RightOk = !Ps4Gl3IsIdentChar(P[LhsLen]);
        if (LeftOk && RightOk)
        {
            LPCSTR Cur = Ps4Gl3SkipSpace(P + LhsLen);
            if (*Cur == '[')
            {
                while (*Cur != '\0' && *Cur != ']')
                    Cur++;
                if (*Cur == ']')
                    Cur = Ps4Gl3SkipSpace(Cur + 1);
            }
            if (*Cur == '=' && Cur[1] != '=')
            {
                LPCSTR Rhs = Ps4Gl3SkipSpace(Cur + 1);
                LPCSTR Semi = strchr(Rhs, ';');
                ULONG I;
                if (Semi != NULL && Semi > Rhs)
                {
                    for (I = 0; I < Shader->InputCount; I++)
                    {
                        SIZE_T InLen = strlen(Shader->Inputs[I].Name);
                        LPCSTR Match = Rhs;
                        while (Match < Semi && (Match = strstr(Match, Shader->Inputs[I].Name)) != NULL && Match < Semi)
                        {
                            BOOL MLeft = (Match == Rhs) || !Ps4Gl3IsIdentChar(Match[-1]);
                            BOOL MRight = !Ps4Gl3IsIdentChar(Match[InLen]);
                            if (MLeft && MRight)
                            {
                                Ps4Gl3CopyString(OutName, OutNameSize, Shader->Inputs[I].Name);
                                if (OutHasZyxwSwizzle != NULL)
                                {
                                    LPCSTR After = Ps4Gl3SkipSpace(Match + InLen);
                                    if (*After == '.' &&
                                        (strncmp(After + 1, "zyxw", 4) == 0 ||
                                         strncmp(After + 1, "bgra", 4) == 0))
                                    {
                                        *OutHasZyxwSwizzle = TRUE;
                                    }
                                }
                                return TRUE;
                            }
                            Match += InLen;
                        }
                    }
                }
            }
        }
        P += LhsLen;
    }

    return FALSE;
}

static LPCSTR
Ps4Gl3FindGlPositionAssign(
    _In_ LPCSTR Clean)
{
    static const CHAR Needle[] = "gl_Position";
    SIZE_T Len = sizeof(Needle) - 1;
    LPCSTR P = Clean;

    while ((P = strstr(P, Needle)) != NULL)
    {
        BOOL LeftOk = (P == Clean) || !Ps4Gl3IsIdentChar(P[-1]);
        BOOL RightOk = !Ps4Gl3IsIdentChar(P[Len]);
        if (LeftOk && RightOk)
        {
            LPCSTR After = Ps4Gl3SkipSpace(P + Len);
            /* Match strictly 'gl_Position = ...' (ignore 'invariant gl_Position;', 'gl_Position.y =', 'gl_Position /='). */
            if (*After == '=' && After[1] != '=')
                return After;
        }
        P += Len;
    }
    return NULL;
}

static BOOL
Ps4Gl3HasTextureSampleCall(
    _In_ LPCSTR Clean)
{
    static const LPCSTR Funcs[] = {
        "texture",
        "texture2D",
        "textureProj",
        "textureLod",
        "textureGrad",
        "texture2DRect",
        "textureRect",
        "texelFetch"
    };
    ULONG I;

    for (I = 0; I < ARRAYSIZE(Funcs); I++)
    {
        SIZE_T Len = strlen(Funcs[I]);
        LPCSTR P = Clean;
        while ((P = strstr(P, Funcs[I])) != NULL)
        {
            BOOL LeftOk = (P == Clean) || !Ps4Gl3IsIdentChar(P[-1]);
            BOOL RightOk = !Ps4Gl3IsIdentChar(P[Len]);
            if (LeftOk && RightOk)
            {
                LPCSTR After = Ps4Gl3SkipSpace(P + Len);
                if (*After == '(')
                    return TRUE;
            }
            P += Len;
        }
    }
    return FALSE;
}

static BOOL
Ps4Gl3ParseConstVec4(
    _In_ LPCSTR Vec4Pos,
    _Out_writes_(4) GLfloat *OutColor)
{
    LPCSTR Cur;
    CHAR *EndPtr = NULL;
    GLfloat C[4];
    INT K;

    if (Vec4Pos == NULL || strncmp(Vec4Pos, "vec4", 4) != 0)
        return FALSE;

    Cur = Ps4Gl3SkipSpace(Vec4Pos + 4);
    if (*Cur != '(')
        return FALSE;
    Cur++;

    for (K = 0; K < 4; K++)
    {
        Cur = Ps4Gl3SkipSpace(Cur);
        C[K] = (GLfloat)strtod(Cur, &EndPtr);
        if (EndPtr == Cur)
            return FALSE;
        Cur = EndPtr;
        if (*Cur == 'f' || *Cur == 'F')
            Cur++;
        Cur = Ps4Gl3SkipSpace(Cur);
        if (K == 0 && *Cur == ')')
        {
            OutColor[0] = C[0];
            OutColor[1] = C[0];
            OutColor[2] = C[0];
            OutColor[3] = C[0];
            return TRUE;
        }
        if (K < 3)
        {
            if (*Cur != ',')
                return FALSE;
            Cur++;
        }
        else
        {
            if (*Cur != ')')
                return FALSE;
        }
    }

    OutColor[0] = C[0];
    OutColor[1] = C[1];
    OutColor[2] = C[2];
    OutColor[3] = C[3];
    return TRUE;
}

static BOOL
Ps4Gl3FindFragConstColor(
    _In_ LPCSTR Clean,
    _In_opt_ LPCSTR FragOutName,
    _Out_writes_(4) GLfloat *OutColor)
{
    LPCSTR LineStart;
    LPCSTR Scan;

    /* Pass 1: prefer vec4(...) on a fragment output assignment line. */
    LineStart = Clean;
    while (*LineStart != '\0')
    {
        LPCSTR LineEnd = strchr(LineStart, '\n');
        SIZE_T LineLen = (LineEnd != NULL) ? (SIZE_T)(LineEnd - LineStart) : strlen(LineStart);
        CHAR LineBuf[512];

        if (LineLen > 0)
        {
            SIZE_T CopyLen = (LineLen < sizeof(LineBuf) - 1) ? LineLen : (sizeof(LineBuf) - 1);
            BOOL IsFragOutLine = FALSE;
            LPCSTR Eq;

            CopyMemory(LineBuf, LineStart, CopyLen);
            LineBuf[CopyLen] = '\0';

            if (Ps4Gl3ContainsIdentifier(LineBuf, "gl_FragColor") ||
                Ps4Gl3StrContainsInsensitive(LineBuf, "FragColor") ||
                (FragOutName != NULL && FragOutName[0] != '\0' &&
                 Ps4Gl3ContainsIdentifier(LineBuf, FragOutName)))
            {
                IsFragOutLine = TRUE;
            }

            if (IsFragOutLine)
            {
                Eq = strchr(LineBuf, '=');
                while (Eq != NULL)
                {
                    if (Eq[1] != '=' && (Eq == LineBuf || (Eq[-1] != '!' && Eq[-1] != '<' && Eq[-1] != '>')))
                    {
                        LPCSTR Rhs = Ps4Gl3SkipSpace(Eq + 1);
                        if (Ps4Gl3ParseConstVec4(Rhs, OutColor))
                            return TRUE;
                        Rhs = strstr(Eq + 1, "vec4");
                        while (Rhs != NULL)
                        {
                            if ((Rhs == Eq + 1 || !Ps4Gl3IsIdentChar(Rhs[-1])) &&
                                Ps4Gl3ParseConstVec4(Rhs, OutColor))
                            {
                                return TRUE;
                            }
                            Rhs = strstr(Rhs + 4, "vec4");
                        }
                    }
                    Eq = strchr(Eq + 1, '=');
                }
            }
        }

        if (LineEnd == NULL)
            break;
        LineStart = LineEnd + 1;
    }

    /* Pass 2: prefer any assignment '= vec4(...)' before arbitrary literals. */
    Scan = Clean;
    while ((Scan = strchr(Scan, '=')) != NULL)
    {
        if (Scan[1] != '=' && (Scan == Clean || (Scan[-1] != '!' && Scan[-1] != '<' && Scan[-1] != '>')))
        {
            LPCSTR Rhs = Ps4Gl3SkipSpace(Scan + 1);
            if (Ps4Gl3ParseConstVec4(Rhs, OutColor))
                return TRUE;
        }
        Scan++;
    }

    /* Pass 3: fallback to any constant vec4(...) literal in the fragment shader. */
    Scan = Clean;
    while ((Scan = strstr(Scan, "vec4")) != NULL)
    {
        if ((Scan == Clean || !Ps4Gl3IsIdentChar(Scan[-1])) &&
            Ps4Gl3ParseConstVec4(Scan, OutColor))
        {
            return TRUE;
        }
        Scan += 4;
    }

    return FALSE;
}

static VOID
Ps4Gl3AnalyzeShaderSource(
    _Inout_ PPS4OGL_GL3_SHADER Shader,
    _In_ LPCSTR Clean)
{
    LPCSTR P = Clean;
    CHAR Tok[PS4OGL_GL3_MAX_NAME];
    INT PendingLocation = -1;
    INT BraceDepth = 0;
    ULONG M;

    Shader->InputCount = 0;
    Shader->UniformCount = 0;
    Shader->UboCount = 0;
    Shader->PosInputName[0] = '\0';
    Shader->ColorInputName[0] = '\0';
    Shader->TexCoordInputName[0] = '\0';
    for (M = 0; M < PS4OGL_GL3_MAX_MAT4_UNIFORMS; M++)
        Shader->MatrixUniforms[M][0] = '\0';
    Shader->MatrixUniformCount = 0;
    Shader->FragOutName[0] = '\0';
    Shader->FragColorUniform[0] = '\0';
    Shader->SamplerUniformName[0] = '\0';
    Shader->HasFragConstColor = FALSE;
    Shader->IsFfpTransformed = FALSE;
    Shader->ForcePosWOne = FALSE;
    Shader->HasPosFixup = FALSE;
    Shader->SwapColorRB = FALSE;
    Shader->HasSampler2D = FALSE;
    Shader->FsUsesVertexColor = FALSE;
    Shader->HasVaryingInput = FALSE;

    while (Ps4Gl3ReadToken(&P, Tok, sizeof(Tok)))
    {
        if (Tok[0] == '{')
        {
            BraceDepth++;
            PendingLocation = -1;
            continue;
        }
        if (Tok[0] == '}')
        {
            if (BraceDepth > 0)
                BraceDepth--;
            PendingLocation = -1;
            continue;
        }
        if (BraceDepth > 0)
            continue;

        if (Tok[0] == '#')
        {
            while (*P != '\0' && *P != '\n')
                P++;
            PendingLocation = -1;
            continue;
        }

        if (strcmp(Tok, "layout") == 0)
        {
            LPCSTR Save = P;
            CHAR Sub[PS4OGL_GL3_MAX_NAME];
            INT Paren = 0;
            PendingLocation = -1;
            if (Ps4Gl3ReadToken(&P, Sub, sizeof(Sub)) && Sub[0] == '(')
            {
                Paren = 1;
                while (Paren > 0 && Ps4Gl3ReadToken(&P, Sub, sizeof(Sub)))
                {
                    if (Sub[0] == '(')
                        Paren++;
                    else if (Sub[0] == ')')
                        Paren--;
                    else if (strcmp(Sub, "location") == 0)
                    {
                        CHAR Eq[8], Num[32];
                        if (Ps4Gl3ReadToken(&P, Eq, sizeof(Eq)) && Eq[0] == '=' &&
                            Ps4Gl3ReadToken(&P, Num, sizeof(Num)) && isdigit((unsigned char)Num[0]))
                        {
                            PendingLocation = atoi(Num);
                        }
                    }
                }
            }
            else
            {
                P = Save;
            }
            continue;
        }

        if (Shader->Type == GL_VERTEX_SHADER &&
            (strcmp(Tok, "in") == 0 || strcmp(Tok, "attribute") == 0))
        {
            CHAR TypeTok[PS4OGL_GL3_MAX_NAME];
            CHAR NameTok[PS4OGL_GL3_MAX_NAME];
            if (Ps4Gl3ReadToken(&P, TypeTok, sizeof(TypeTok)))
            {
                while (Ps4Gl3IsStorageOrInterpQualifier(TypeTok))
                {
                    if (!Ps4Gl3ReadToken(&P, TypeTok, sizeof(TypeTok)))
                    {
                        TypeTok[0] = '\0';
                        break;
                    }
                }
                if (TypeTok[0] != '\0' &&
                    Ps4Gl3ReadToken(&P, NameTok, sizeof(NameTok)) &&
                    Ps4Gl3IsIdentChar(NameTok[0]) &&
                    Shader->InputCount < PS4OGL_GL3_MAX_SHADER_INPUTS)
                {
                    INT Comps = Ps4Gl3TypeComponents(TypeTok);
                    if (Comps > 0)
                    {
                        PS4OGL_GL3_SHADER_INPUT *In = &Shader->Inputs[Shader->InputCount++];
                        Ps4Gl3CopyString(In->Name, sizeof(In->Name), NameTok);
                        In->ExplicitLocation = PendingLocation;
                        In->Components = Comps;
                    }
                }
            }
            PendingLocation = -1;
            continue;
        }

        if (Shader->Type == GL_FRAGMENT_SHADER &&
            (strcmp(Tok, "in") == 0 || strcmp(Tok, "varying") == 0))
        {
            CHAR TypeTok[PS4OGL_GL3_MAX_NAME];
            CHAR NameTok[PS4OGL_GL3_MAX_NAME];
            if (Ps4Gl3ReadToken(&P, TypeTok, sizeof(TypeTok)))
            {
                while (Ps4Gl3IsStorageOrInterpQualifier(TypeTok))
                {
                    if (!Ps4Gl3ReadToken(&P, TypeTok, sizeof(TypeTok)))
                    {
                        TypeTok[0] = '\0';
                        break;
                    }
                }
                if (TypeTok[0] != '\0' &&
                    Ps4Gl3ReadToken(&P, NameTok, sizeof(NameTok)) &&
                    Ps4Gl3IsIdentChar(NameTok[0]))
                {
                    Shader->HasVaryingInput = TRUE;
                    if (!Ps4Gl3IsTexCoordAttrName(NameTok))
                        Shader->FsUsesVertexColor = TRUE;
                }
            }
            PendingLocation = -1;
            continue;
        }

        if (Shader->Type == GL_FRAGMENT_SHADER &&
            strcmp(Tok, "out") == 0)
        {
            CHAR TypeTok[PS4OGL_GL3_MAX_NAME];
            CHAR NameTok[PS4OGL_GL3_MAX_NAME];
            if (Ps4Gl3ReadToken(&P, TypeTok, sizeof(TypeTok)))
            {
                while (Ps4Gl3IsStorageOrInterpQualifier(TypeTok))
                {
                    if (!Ps4Gl3ReadToken(&P, TypeTok, sizeof(TypeTok)))
                    {
                        TypeTok[0] = '\0';
                        break;
                    }
                }
                if (strcmp(TypeTok, "vec4") == 0 &&
                    Ps4Gl3ReadToken(&P, NameTok, sizeof(NameTok)) &&
                    Ps4Gl3IsIdentChar(NameTok[0]) &&
                    Shader->FragOutName[0] == '\0')
                {
                    Ps4Gl3CopyString(Shader->FragOutName, sizeof(Shader->FragOutName), NameTok);
                }
            }
            PendingLocation = -1;
            continue;
        }

        if (strcmp(Tok, "uniform") == 0)
        {
            CHAR TypeTok[PS4OGL_GL3_MAX_NAME];
            CHAR NameTok[PS4OGL_GL3_MAX_NAME];
            PS4OGL_GL3_UNIFORM_KIND Kind;
            if (Ps4Gl3ReadToken(&P, TypeTok, sizeof(TypeTok)))
            {
                while (Ps4Gl3IsStorageOrInterpQualifier(TypeTok))
                {
                    if (!Ps4Gl3ReadToken(&P, TypeTok, sizeof(TypeTok)))
                    {
                        TypeTok[0] = '\0';
                        break;
                    }
                }
                if (TypeTok[0] != '\0')
                {
                    if (Ps4Gl3ParseUniformKind(TypeTok, &Kind))
                    {
                        if (Ps4Gl3ReadToken(&P, NameTok, sizeof(NameTok)) &&
                            Ps4Gl3IsIdentChar(NameTok[0]) &&
                            Shader->UniformCount < PS4OGL_GL3_MAX_UNIFORMS)
                        {
                            PS4OGL_GL3_SHADER_UNIFORM *Uni = &Shader->Uniforms[Shader->UniformCount++];
                            Ps4Gl3CopyString(Uni->Name, sizeof(Uni->Name), NameTok);
                            Uni->Kind = Kind;
                        }
                    }
                    else
                    {
                        /* Check for UBO block: uniform BlockName { ... }; */
                        LPCSTR Peek = P;
                        CHAR NextTok[PS4OGL_GL3_MAX_NAME];
                        if (Ps4Gl3ReadToken(&Peek, NextTok, sizeof(NextTok)) && NextTok[0] == '{')
                        {
                            if (Ps4Gl3IsIdentChar(TypeTok[0]) && Shader->UboCount < PS4OGL_GL3_MAX_UBOS)
                            {
                                Ps4Gl3CopyString(Shader->UboNames[Shader->UboCount++],
                                                 PS4OGL_GL3_MAX_NAME,
                                                 TypeTok);
                            }
                            P = Peek;
                            BraceDepth++;
                        }
                    }
                }
            }
            PendingLocation = -1;
            continue;
        }

        if (Tok[0] == ';')
            PendingLocation = -1;
    }

    if (Shader->Type == GL_VERTEX_SHADER)
    {
        LPCSTR Eq;
        ULONG I;
        BOOL DiffuseSwizzle = FALSE;

        if (Ps4Gl3ContainsIdentifier(Clean, "pos_fixup"))
            Shader->HasPosFixup = TRUE;

        /* WineD3D FFP explicit attribute assignments (vs_inN -> ffp_attrib_*). */
        Ps4Gl3FindAssignedInput(Clean, "ffp_attrib_position", Shader,
                                Shader->PosInputName, sizeof(Shader->PosInputName), NULL);
        if (Ps4Gl3FindAssignedInput(Clean, "ffp_attrib_diffuse", Shader,
                                    Shader->ColorInputName, sizeof(Shader->ColorInputName),
                                    &DiffuseSwizzle))
        {
            Shader->SwapColorRB = DiffuseSwizzle;
        }
        if (!Ps4Gl3FindAssignedInput(Clean, "ffp_attrib_texcoord0", Shader,
                                     Shader->TexCoordInputName, sizeof(Shader->TexCoordInputName), NULL))
        {
            Ps4Gl3FindAssignedInput(Clean, "ffp_texcoord", Shader,
                                    Shader->TexCoordInputName, sizeof(Shader->TexCoordInputName), NULL);
        }

        /* WineD3D FFP transformed (XYZRHW) vs untransformed (modelview + projection). */
        if (Ps4Gl3ContainsIdentifier(Clean, "ffp_attrib_position") &&
            Ps4Gl3ContainsIdentifier(Clean, "ffp_projection_matrix"))
        {
            if (strstr(Clean, "gl_Position /=") != NULL ||
                strstr(Clean, "gl_Position/=") != NULL)
            {
                Shader->IsFfpTransformed = TRUE;
                Shader->ForcePosWOne = TRUE;
                Ps4Gl3CopyString(Shader->MatrixUniforms[0],
                                 sizeof(Shader->MatrixUniforms[0]),
                                 "ffp_projection_matrix");
                Shader->MatrixUniformCount = 1;
            }
            else if (Ps4Gl3ContainsIdentifier(Clean, "ffp_modelview_matrix"))
            {
                Shader->ForcePosWOne = TRUE;
                Ps4Gl3CopyString(Shader->MatrixUniforms[0],
                                 sizeof(Shader->MatrixUniforms[0]),
                                 "ffp_projection_matrix");
                Ps4Gl3CopyString(Shader->MatrixUniforms[1],
                                 sizeof(Shader->MatrixUniforms[1]),
                                 "ffp_modelview_matrix");
                Shader->MatrixUniformCount = 2;
            }
        }

        /* Parse explicit 'gl_Position = <expr>;' (skipping 'invariant gl_Position;'). */
        Eq = Ps4Gl3FindGlPositionAssign(Clean);
        if (Eq != NULL)
        {
            LPCSTR Semi = strchr(Eq, ';');
            if (Semi != NULL && Semi > Eq)
            {
                SIZE_T ExprLen = (SIZE_T)(Semi - (Eq + 1));
                CHAR *Expr = (CHAR *)HeapAlloc(GetProcessHeap(), 0, ExprLen + 1);
                if (Expr != NULL)
                {
                    LPCSTR MatPos[PS4OGL_GL3_MAX_MAT4_UNIFORMS];
                    CHAR MatNames[PS4OGL_GL3_MAX_MAT4_UNIFORMS][PS4OGL_GL3_MAX_NAME];
                    ULONG MatFoundCount = 0;

                    for (I = 0; I < PS4OGL_GL3_MAX_MAT4_UNIFORMS; I++)
                    {
                        MatPos[I] = NULL;
                        MatNames[I][0] = '\0';
                    }

                    CopyMemory(Expr, Eq + 1, ExprLen);
                    Expr[ExprLen] = '\0';

                    if (Shader->PosInputName[0] == '\0')
                    {
                        for (I = 0; I < Shader->InputCount; I++)
                        {
                            if (Ps4Gl3ContainsIdentifier(Expr, Shader->Inputs[I].Name))
                            {
                                Ps4Gl3CopyString(Shader->PosInputName,
                                                 sizeof(Shader->PosInputName),
                                                 Shader->Inputs[I].Name);
                                break;
                            }
                        }
                    }

                    if (Shader->MatrixUniformCount == 0)
                    {
                        for (I = 0; I < Shader->UniformCount; I++)
                        {
                            LPCSTR Found;
                            if (Shader->Uniforms[I].Kind != Ps4Gl3UniformMat4)
                                continue;
                            Found = strstr(Expr, Shader->Uniforms[I].Name);
                            while (Found != NULL)
                            {
                                SIZE_T ULen = strlen(Shader->Uniforms[I].Name);
                                BOOL LeftOk = (Found == Expr) || !Ps4Gl3IsIdentChar(Found[-1]);
                                BOOL RightOk = !Ps4Gl3IsIdentChar(Found[ULen]);
                                if (LeftOk && RightOk)
                                {
                                    ULONG Slot = 0;
                                    while (Slot < MatFoundCount && MatPos[Slot] < Found)
                                        Slot++;
                                    if (Slot < PS4OGL_GL3_MAX_MAT4_UNIFORMS)
                                    {
                                        ULONG ShiftEnd = (MatFoundCount < PS4OGL_GL3_MAX_MAT4_UNIFORMS)
                                            ? MatFoundCount
                                            : (PS4OGL_GL3_MAX_MAT4_UNIFORMS - 1u);
                                        ULONG S;
                                        for (S = ShiftEnd; S > Slot; S--)
                                        {
                                            MatPos[S] = MatPos[S - 1];
                                            Ps4Gl3CopyString(MatNames[S], sizeof(MatNames[S]), MatNames[S - 1]);
                                        }
                                        MatPos[Slot] = Found;
                                        Ps4Gl3CopyString(MatNames[Slot], sizeof(MatNames[Slot]), Shader->Uniforms[I].Name);
                                        if (MatFoundCount < PS4OGL_GL3_MAX_MAT4_UNIFORMS)
                                            MatFoundCount++;
                                    }
                                    break;
                                }
                                Found = strstr(Found + ULen, Shader->Uniforms[I].Name);
                            }
                        }

                        Shader->MatrixUniformCount = MatFoundCount;
                        for (I = 0; I < MatFoundCount; I++)
                        {
                            Ps4Gl3CopyString(Shader->MatrixUniforms[I],
                                             sizeof(Shader->MatrixUniforms[I]),
                                             MatNames[I]);
                        }
                    }

                    HeapFree(GetProcessHeap(), 0, Expr);
                }
            }
        }

        /* Fallback position input identification (e.g., SM4 register-indirected vs_in0 / shader_in_0). */
        if (Shader->PosInputName[0] == '\0')
        {
            for (I = 0; I < Shader->InputCount; I++)
            {
                if (Ps4Gl3StrContainsInsensitive(Shader->Inputs[I].Name, "pos"))
                {
                    Ps4Gl3CopyString(Shader->PosInputName, sizeof(Shader->PosInputName), Shader->Inputs[I].Name);
                    break;
                }
            }
        }
        if (Shader->PosInputName[0] == '\0')
        {
            for (I = 0; I < Shader->InputCount; I++)
            {
                if (strcmp(Shader->Inputs[I].Name, "vs_in0") == 0 ||
                    strcmp(Shader->Inputs[I].Name, "shader_in_0") == 0)
                {
                    Ps4Gl3CopyString(Shader->PosInputName, sizeof(Shader->PosInputName), Shader->Inputs[I].Name);
                    break;
                }
            }
        }

        /* Identify texcoord input attribute if not already matched via FFP. */
        if (Shader->TexCoordInputName[0] == '\0')
        {
            for (I = 0; I < Shader->InputCount; I++)
            {
                if (strcmp(Shader->Inputs[I].Name, Shader->PosInputName) == 0 ||
                    strcmp(Shader->Inputs[I].Name, Shader->ColorInputName) == 0)
                    continue;
                if (Ps4Gl3IsTexCoordAttrName(Shader->Inputs[I].Name))
                {
                    Ps4Gl3CopyString(Shader->TexCoordInputName,
                                     sizeof(Shader->TexCoordInputName),
                                     Shader->Inputs[I].Name);
                    break;
                }
            }
        }

        /* Identify color input attribute if not already matched via FFP. */
        if (Shader->ColorInputName[0] == '\0')
        {
            for (I = 0; I < Shader->InputCount; I++)
            {
                if (strcmp(Shader->Inputs[I].Name, Shader->PosInputName) == 0 ||
                    strcmp(Shader->Inputs[I].Name, Shader->TexCoordInputName) == 0)
                    continue;
                if (Ps4Gl3IsColorAttrName(Shader->Inputs[I].Name))
                {
                    Ps4Gl3CopyString(Shader->ColorInputName,
                                     sizeof(Shader->ColorInputName),
                                     Shader->Inputs[I].Name);
                    break;
                }
            }
        }
    }
    else if (Shader->Type == GL_FRAGMENT_SHADER)
    {
        ULONG I;
        GLfloat C[4];

        if (Ps4Gl3ContainsIdentifier(Clean, "gl_Color") ||
            Ps4Gl3ContainsIdentifier(Clean, "ffp_varying_diffuse"))
        {
            Shader->HasVaryingInput = TRUE;
            Shader->FsUsesVertexColor = TRUE;
        }

        if (Ps4Gl3HasTextureSampleCall(Clean))
        {
            for (I = 0; I < Shader->UniformCount; I++)
            {
                if (Shader->Uniforms[I].Kind == Ps4Gl3UniformSampler2D)
                {
                    Shader->HasSampler2D = TRUE;
                    Ps4Gl3CopyString(Shader->SamplerUniformName,
                                     sizeof(Shader->SamplerUniformName),
                                     Shader->Uniforms[I].Name);
                    break;
                }
            }
        }

        if (!Shader->FsUsesVertexColor && !Shader->HasSampler2D)
        {
            for (I = 0; I < Shader->UniformCount; I++)
            {
                if (Shader->Uniforms[I].Kind == Ps4Gl3UniformVec4 &&
                    !Ps4Gl3IsIgnoredColorUniformName(Shader->Uniforms[I].Name) &&
                    (Shader->FragColorUniform[0] == '\0' ||
                     Ps4Gl3IsColorAttrName(Shader->Uniforms[I].Name)))
                {
                    Ps4Gl3CopyString(Shader->FragColorUniform,
                                     sizeof(Shader->FragColorUniform),
                                     Shader->Uniforms[I].Name);
                }
            }

            if (Ps4Gl3FindFragConstColor(Clean, Shader->FragOutName, C))
            {
                Shader->HasFragConstColor = TRUE;
                Shader->FragConstColor[0] = C[0];
                Shader->FragConstColor[1] = C[1];
                Shader->FragConstColor[2] = C[2];
                Shader->FragConstColor[3] = C[3];
            }
        }
    }
}

static __inline GLfloat
Ps4Gl3HalfToFloat(
    _In_ USHORT H)
{
    UINT Sign = ((UINT)H & 0x8000u) << 16;
    UINT Exp  = ((UINT)H >> 10) & 0x1Fu;
    UINT Mant = (UINT)H & 0x03FFu;
    union { UINT U; GLfloat F; } U;

    if (Exp == 0)
    {
        if (Mant == 0)
        {
            U.U = Sign;
            return U.F;
        }
        /* Subnormal */
        Exp = 1;
        while ((Mant & 0x0400u) == 0)
        {
            Mant <<= 1;
            Exp--;
        }
        Mant &= 0x03FFu;
        U.U = Sign | ((Exp + 112u) << 23) | (Mant << 13);
        return U.F;
    }
    if (Exp == 31)
    {
        U.U = Sign | 0x7F800000u | (Mant << 13);
        return U.F;
    }
    U.U = Sign | ((Exp + 112u) << 23) | (Mant << 13);
    return U.F;
}

static GLfloat
Ps4Gl3ReadScalar(
    _In_ const UCHAR *Ptr,
    _In_ GLenum Type,
    _In_ GLboolean Normalized)
{
    switch (Type)
    {
        case GL_FLOAT:
            return *(const GLfloat *)Ptr;
        case GL_HALF_FLOAT:
            return Ps4Gl3HalfToFloat(*(const USHORT *)Ptr);
        case GL_DOUBLE:
            return (GLfloat)(*(const GLdouble *)Ptr);
        case GL_UNSIGNED_BYTE:
        {
            UCHAR V = *Ptr;
            return Normalized ? ((GLfloat)V * (1.0f / 255.0f)) : (GLfloat)V;
        }
        case GL_BYTE:
        {
            signed char V = *(const signed char *)Ptr;
            if (!Normalized)
                return (GLfloat)V;
            return (V == -128) ? -1.0f : ((GLfloat)V * (1.0f / 127.0f));
        }
        case GL_UNSIGNED_SHORT:
        {
            USHORT V = *(const USHORT *)Ptr;
            return Normalized ? ((GLfloat)V * (1.0f / 65535.0f)) : (GLfloat)V;
        }
        case GL_SHORT:
        {
            SHORT V = *(const SHORT *)Ptr;
            if (!Normalized)
                return (GLfloat)V;
            return (V == -32768) ? -1.0f : ((GLfloat)V * (1.0f / 32767.0f));
        }
        case GL_UNSIGNED_INT:
        {
            UINT V = *(const UINT *)Ptr;
            return Normalized ? (GLfloat)((double)V / 4294967295.0) : (GLfloat)V;
        }
        case GL_INT:
        {
            INT V = *(const INT *)Ptr;
            return Normalized ? (GLfloat)((double)V / 2147483647.0) : (GLfloat)V;
        }
        default:
            return 0.0f;
    }
}

static SIZE_T
Ps4Gl3TypeSize(
    _In_ GLenum Type)
{
    switch (Type)
    {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE:
            return 1;
        case GL_SHORT:
        case GL_UNSIGNED_SHORT:
        case GL_HALF_FLOAT:
            return 2;
        case GL_INT:
        case GL_UNSIGNED_INT:
        case GL_FLOAT:
            return 4;
        case GL_DOUBLE:
            return 8;
        default:
            return 0;
    }
}

typedef struct _PS4GL3_RESOLVED_ATTRIB
{
    BOOL IsArray;
    BOOL HasBounds;
    BOOL IsBgra;
    BOOL IsInteger;
    const UCHAR *Base;
    SIZE_T Stride;
    SIZE_T CompSize;
    SIZE_T MaxIndex; /* Inclusive max valid vertex index when HasBounds is TRUE */
    GLint Size;      /* Effective component count (1..4; 4 for GL_BGRA) */
    GLenum Type;
    GLboolean Normalized;
    GLuint Divisor;
    GLfloat DefaultVal[4];
    GLfloat ConstVal[4];
} PS4GL3_RESOLVED_ATTRIB, *PPS4GL3_RESOLVED_ATTRIB;

static BOOL
Ps4Gl3ResolveAttrib(
    _In_ const PS4OGL_GL3_VAO *Vao,
    _In_ GLint Location,
    _In_reads_(4) const GLfloat *DefaultVec,
    _Out_ PPS4GL3_RESOLVED_ATTRIB Out)
{
    const PS4OGL_GL3_ATTRIB *Attr;
    SIZE_T CompSize;
    SIZE_T ElemSize;
    SIZE_T Stride;
    GLint CompCount;
    BOOL IsBgra = FALSE;

    ZeroMemory(Out, sizeof(*Out));
    Out->DefaultVal[0] = DefaultVec[0];
    Out->DefaultVal[1] = DefaultVec[1];
    Out->DefaultVal[2] = DefaultVec[2];
    Out->DefaultVal[3] = DefaultVec[3];

    if (Location < 0 || Location >= PS4OGL_GL3_MAX_ATTRIBS)
        return FALSE;

    Attr = &Vao->Attribs[Location];
    if (!Attr->Enabled)
    {
        PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
        Out->IsArray = FALSE;
        CopyMemory(Out->ConstVal, Input->GenericAttribs[Location], sizeof(Out->ConstVal));
        return TRUE;
    }

    if (Attr->Size == GL_BGRA)
    {
        CompCount = 4;
        IsBgra = TRUE;
    }
    else if (Attr->Size >= 1 && Attr->Size <= 4)
    {
        CompCount = Attr->Size;
    }
    else
    {
        return FALSE;
    }

    CompSize = Ps4Gl3TypeSize(Attr->Type);
    if (CompSize == 0 || Attr->Stride < 0)
        return FALSE;

    ElemSize = (SIZE_T)CompCount * CompSize;
    Stride = (Attr->Stride > 0) ? (SIZE_T)Attr->Stride : ElemSize;

    if (Attr->Buffer != NULL)
    {
        const PS4OGL_GL3_BUFFER *Buf = Attr->Buffer;
        SIZE_T BaseOffset = (SIZE_T)(UINT_PTR)Attr->Pointer;
        if (Buf->Data == NULL)
            return FALSE;
        if (BaseOffset > Buf->Size || ElemSize > Buf->Size - BaseOffset)
            return FALSE;
        Out->Base = Buf->Data + BaseOffset;
        Out->HasBounds = TRUE;
        Out->MaxIndex = (Buf->Size - BaseOffset - ElemSize) / Stride;
    }
    else
    {
        if (Attr->Pointer == NULL)
            return FALSE;
        Out->Base = (const UCHAR *)Attr->Pointer;
        Out->HasBounds = FALSE;
        Out->MaxIndex = ~(SIZE_T)0;
    }

    Out->IsArray = TRUE;
    Out->IsBgra = IsBgra;
    Out->IsInteger = Attr->IsInteger ? TRUE : FALSE;
    Out->Stride = Stride;
    Out->CompSize = CompSize;
    Out->Size = CompCount;
    Out->Type = Attr->Type;
    Out->Normalized = Attr->Normalized;
    Out->Divisor = Attr->Divisor;
    return TRUE;
}

static __inline BOOL
Ps4Gl3ReadResolvedAttrib(
    _In_ const PS4GL3_RESOLVED_ATTRIB *Attr,
    _In_ ULONG VertexIndex,
    _In_ ULONG InstanceId,
    _Out_writes_(4) GLfloat *OutVec)
{
    const UCHAR *Src;
    ULONG EffectiveIdx;
    INT C;

    if (!Attr->IsArray)
    {
        OutVec[0] = Attr->ConstVal[0];
        OutVec[1] = Attr->ConstVal[1];
        OutVec[2] = Attr->ConstVal[2];
        OutVec[3] = Attr->ConstVal[3];
        return TRUE;
    }

    EffectiveIdx = (Attr->Divisor > 0) ? (InstanceId / Attr->Divisor) : VertexIndex;
    if (Attr->HasBounds && (SIZE_T)EffectiveIdx > Attr->MaxIndex)
        return FALSE;

    Src = Attr->Base + (SIZE_T)EffectiveIdx * Attr->Stride;
    if (Attr->IsBgra && Attr->Type == GL_UNSIGNED_BYTE)
    {
        if (Attr->Normalized)
        {
            OutVec[0] = (GLfloat)Src[2] * (1.0f / 255.0f);
            OutVec[1] = (GLfloat)Src[1] * (1.0f / 255.0f);
            OutVec[2] = (GLfloat)Src[0] * (1.0f / 255.0f);
            OutVec[3] = (GLfloat)Src[3] * (1.0f / 255.0f);
        }
        else
        {
            OutVec[0] = (GLfloat)Src[2];
            OutVec[1] = (GLfloat)Src[1];
            OutVec[2] = (GLfloat)Src[0];
            OutVec[3] = (GLfloat)Src[3];
        }
        return TRUE;
    }

    if (Attr->Type == GL_FLOAT)
    {
        const GLfloat *F = (const GLfloat *)Src;
        OutVec[0] = F[0];
        OutVec[1] = (Attr->Size >= 2) ? F[1] : Attr->DefaultVal[1];
        OutVec[2] = (Attr->Size >= 3) ? F[2] : Attr->DefaultVal[2];
        OutVec[3] = (Attr->Size >= 4) ? F[3] : Attr->DefaultVal[3];
        if (Attr->IsBgra)
        {
            GLfloat Tmp = OutVec[0];
            OutVec[0] = OutVec[2];
            OutVec[2] = Tmp;
        }
        return TRUE;
    }

    OutVec[0] = Attr->DefaultVal[0];
    OutVec[1] = Attr->DefaultVal[1];
    OutVec[2] = Attr->DefaultVal[2];
    OutVec[3] = Attr->DefaultVal[3];
    for (C = 0; C < Attr->Size; C++)
        OutVec[C] = Ps4Gl3ReadScalar(Src + (SIZE_T)C * Attr->CompSize, Attr->Type, Attr->Normalized);
    if (Attr->IsBgra)
    {
        GLfloat Tmp = OutVec[0];
        OutVec[0] = OutVec[2];
        OutVec[2] = Tmp;
    }
    return TRUE;
}

static __inline BOOL
Ps4Gl3BuildResolvedVertex(
    _In_ const PS4GL3_RESOLVED_ATTRIB *PosAttr,
    _In_ const PS4GL3_RESOLVED_ATTRIB *ColAttr,
    _In_opt_ const PS4GL3_RESOLVED_ATTRIB *TexAttr,
    _In_ const PS4OGL_GL3_PROGRAM *Program,
    _In_reads_(16) const GLfloat *Mvp,
    _In_ BOOL SkipCpuMvp,
    _In_ ULONG VertexIndex,
    _In_ ULONG InstanceId,
    _Out_ PPS4GPU_VERTEX OutVert)
{
    GLfloat Pos[4];
    GLfloat Clip[4];
    GLfloat Col[4];
    GLfloat Tex[4];

    if (!Ps4Gl3ReadResolvedAttrib(PosAttr, VertexIndex, InstanceId, Pos))
        return FALSE;

    if (Program->IsFfpTransformed)
    {
        GLfloat Rhw = Pos[3];
        if (Rhw == 0.0f || Rhw == 1.0f)
        {
            Pos[3] = 1.0f;
        }
        else
        {
            GLfloat InvRhw = 1.0f / Rhw;
            Pos[0] *= InvRhw;
            Pos[1] *= InvRhw;
            Pos[2] *= InvRhw;
            Pos[3] = InvRhw;
        }
    }
    else if (Program->ForcePosWOne)
    {
        Pos[3] = 1.0f;
    }

    if (SkipCpuMvp)
    {
        Clip[0] = Pos[0];
        Clip[1] = Pos[1];
        Clip[2] = Pos[2];
        Clip[3] = Pos[3];
    }
    else
    {
        Ps4Gl3MulMat4Vec4(Mvp, Pos, Clip);
    }

    if (!Ps4Gl3ReadResolvedAttrib(ColAttr, VertexIndex, InstanceId, Col))
    {
        Col[0] = ColAttr->DefaultVal[0];
        Col[1] = ColAttr->DefaultVal[1];
        Col[2] = ColAttr->DefaultVal[2];
        Col[3] = ColAttr->DefaultVal[3];
    }

    if (TexAttr != NULL)
    {
        if (!Ps4Gl3ReadResolvedAttrib(TexAttr, VertexIndex, InstanceId, Tex))
        {
            Tex[0] = 0.0f;
            Tex[1] = 0.0f;
        }
    }
    else
    {
        Tex[0] = 0.0f;
        Tex[1] = 0.0f;
    }

    OutVert->X = Clip[0];
    OutVert->Y = Clip[1];
    OutVert->Z = Clip[2];
    OutVert->W = Clip[3];
    OutVert->R = Col[0];
    OutVert->G = Col[1];
    OutVert->B = Col[2];
    OutVert->A = Col[3];
    OutVert->U = Tex[0];
    OutVert->V = Tex[1];
    OutVert->Pad0 = 0;
    OutVert->Pad1 = 0;
    return TRUE;
}

static __inline VOID
Ps4Gl3FillFastVert(
    _Out_ PPS4GPU_VERTEX Dst,
    _In_ const UCHAR *PosPtr,
    _In_ GLint PosSize,
    _In_ BOOL ForcePosWOne,
    _In_opt_ const UCHAR *ColPtr,
    _In_ GLint ColSize,
    _In_reads_(4) const GLfloat *ConstCol)
{
    const GLfloat *P = (const GLfloat *)PosPtr;
    Dst->X = P[0];
    Dst->Y = (PosSize >= 2) ? P[1] : 0.0f;
    Dst->Z = (PosSize >= 3) ? P[2] : 0.0f;
    Dst->W = (!ForcePosWOne && PosSize == 4) ? P[3] : 1.0f;
    if (ColPtr != NULL)
    {
        const GLfloat *C = (const GLfloat *)ColPtr;
        Dst->R = C[0];
        Dst->G = (ColSize >= 2) ? C[1] : 1.0f;
        Dst->B = (ColSize >= 3) ? C[2] : 1.0f;
        Dst->A = (ColSize == 4) ? C[3] : 1.0f;
    }
    else
    {
        Dst->R = ConstCol[0];
        Dst->G = ConstCol[1];
        Dst->B = ConstCol[2];
        Dst->A = ConstCol[3];
    }
    Dst->U = 0.0f;
    Dst->V = 0.0f;
    Dst->Pad0 = 0;
    Dst->Pad1 = 0;
}

static __inline BOOL
Ps4Gl3IsIdentityMat4(
    _In_reads_(16) const GLfloat *M)
{
    return (M[0]  == 1.0f && M[1]  == 0.0f && M[2]  == 0.0f && M[3]  == 0.0f &&
            M[4]  == 0.0f && M[5]  == 1.0f && M[6]  == 0.0f && M[7]  == 0.0f &&
            M[8]  == 0.0f && M[9]  == 0.0f && M[10] == 1.0f && M[11] == 0.0f &&
            M[12] == 0.0f && M[13] == 0.0f && M[14] == 0.0f && M[15] == 1.0f);
}

static VOID
Ps4Gl3ComputeProgramMvp(
    _In_ const PS4OGL_GL3_PROGRAM *Program,
    _Out_writes_(16) GLfloat *OutMvp,
    _Out_ BOOL *OutUseMvp)
{
    GLfloat Temp[16];
    ULONG I;
    BOOL HaveAny = FALSE;

    Ps4Gl3SetIdentityMat4(OutMvp);
    for (I = 0; I < Program->MatrixUniformCount && I < PS4OGL_GL3_MAX_MAT4_UNIFORMS; I++)
    {
        GLint Idx = Program->MatrixUniformIdx[I];
        if (Idx < 0 || (ULONG)Idx >= Program->UniformCount)
            continue;
        if (!HaveAny)
        {
            CopyMemory(OutMvp, Program->Uniforms[Idx].FloatVal, 16 * sizeof(GLfloat));
            HaveAny = TRUE;
        }
        else
        {
            Ps4Gl3MulMat4Mat4(OutMvp, Program->Uniforms[Idx].FloatVal, Temp);
            CopyMemory(OutMvp, Temp, 16 * sizeof(GLfloat));
        }
    }

    /* Apply WineD3D pos_fixup: y' = y * fy + w * fw, x' = x + w * fz. */
    if (Program->PosFixupUniformIdx >= 0 &&
        (ULONG)Program->PosFixupUniformIdx < Program->UniformCount)
    {
        const GLfloat *Pf = Program->Uniforms[Program->PosFixupUniformIdx].FloatVal;
        GLfloat Fy = Pf[1];
        GLfloat Fz = Pf[2];
        GLfloat Fw = Pf[3];
        if (Fy != 1.0f || Fz != 0.0f || Fw != 0.0f)
        {
            GLfloat PFixup[16];
            Ps4Gl3SetIdentityMat4(PFixup);
            PFixup[5]  = Fy; /* col1 row1 */
            PFixup[12] = Fz; /* col3 row0 */
            PFixup[13] = Fw; /* col3 row1 */
            if (!HaveAny)
            {
                CopyMemory(OutMvp, PFixup, sizeof(PFixup));
                HaveAny = TRUE;
            }
            else
            {
                Ps4Gl3MulMat4Mat4(PFixup, OutMvp, Temp);
                CopyMemory(OutMvp, Temp, sizeof(Temp));
            }
        }
    }

    if (HaveAny && Ps4Gl3IsIdentityMat4(OutMvp))
        HaveAny = FALSE;

    *OutUseMvp = HaveAny;
}

static PPS4GPU_VERTEX
Ps4Gl3EnsureDrawScratch(
    _In_ ULONG VertexCount)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    ULONG NewCap;
    PPS4GPU_VERTEX NewBuf;

    if (Input == NULL)
        return NULL;
    if (VertexCount <= Input->DrawScratchCapacity && Input->DrawScratch != NULL)
        return Input->DrawScratch;

    NewCap = (Input->DrawScratchCapacity == 0) ? 256u : Input->DrawScratchCapacity;
    while (NewCap < VertexCount)
    {
        if (NewCap > 0x40000000u)
        {
            NewCap = VertexCount;
            break;
        }
        NewCap *= 2u;
    }

    if (Input->DrawScratch == NULL)
        NewBuf = (PPS4GPU_VERTEX)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)NewCap * sizeof(PS4GPU_VERTEX));
    else
        NewBuf = (PPS4GPU_VERTEX)HeapReAlloc(GetProcessHeap(), 0, Input->DrawScratch, (SIZE_T)NewCap * sizeof(PS4GPU_VERTEX));
    if (NewBuf == NULL)
        return NULL;

    Input->DrawScratch = NewBuf;
    Input->DrawScratchCapacity = NewCap;
    return NewBuf;
}

static __inline BOOL
Ps4Gl3ReadDrawIndex(
    _In_ ULONG First,
    _In_opt_ const UCHAR *RawIndices,
    _In_ GLenum IndexType,
    _In_ ULONG Pos,
    _In_ GLint BaseVertex,
    _Out_ ULONG *OutIndex)
{
    ULONG RawIdx;
    LONGLONG FinalIdx;

    if (RawIndices == NULL)
    {
        RawIdx = First + Pos;
    }
    else if (IndexType == GL_UNSIGNED_BYTE)
    {
        RawIdx = (ULONG)RawIndices[Pos];
    }
    else if (IndexType == GL_UNSIGNED_SHORT)
    {
        USHORT Value;
        CopyMemory(&Value, RawIndices + (SIZE_T)Pos * sizeof(Value), sizeof(Value));
        RawIdx = Value;
    }
    else
    {
        UINT Value;
        CopyMemory(&Value, RawIndices + (SIZE_T)Pos * sizeof(Value), sizeof(Value));
        RawIdx = Value;
    }

    FinalIdx = (LONGLONG)RawIdx + (LONGLONG)BaseVertex;
    if (FinalIdx < 0)
        return FALSE;
    *OutIndex = (ULONG)FinalIdx;
    return TRUE;
}

static BOOL
Ps4Gl3SubmitDrawExOrFallback(
    _In_reads_(VertCount) const PS4GPU_VERTEX *Verts,
    _In_ ULONG VertCount,
    _In_opt_ const GLfloat *MvpMatrix,
    _In_ BOOL Textured,
    _In_ ULONG TexUnit,
    _In_ ULONG ExtraFlags,
    _In_ BOOL FboBound)
{
    if (Ps4OglSubmitGl3DrawEx(Verts, VertCount, MvpMatrix, Textured, TexUnit, ExtraFlags))
        return TRUE;

    /* On Default FB, fall back cleanly through Ps4OglBeginClipVerticesEx (SW/HW path)
     * instead of falling through to the compatibility draw path, which cannot consume GL3 VAOs/shaders. */
    if (!FboBound && !Textured && VertCount >= 3u &&
        !Ps4OglFboDrawsFrontColor(Ps4OglGetCurrentFboState()))
    {
        BOOL IsStrip = ((ExtraFlags & PS4GPU_DRAW_FLAG_TRIANGLE_STRIP) != 0u);
        ULONG TriVerts = IsStrip ? ((VertCount - 2u) * 3u) : (VertCount - (VertCount % 3u));
        BOOL GpuMvpActive = FALSE;
        PPS4GPU_VERTEX Dst;
        ULONG I;

        if (TriVerts < 3u)
            return TRUE;

        Dst = Ps4OglBeginClipVerticesEx(TriVerts, MvpMatrix, &GpuMvpActive);
        if (Dst == NULL)
            return FALSE;

        if (IsStrip)
        {
            ULONG OutIdx = 0;
            for (I = 0; I + 2u < VertCount; I++)
            {
                if ((I & 1u) == 0u)
                {
                    Dst[OutIdx + 0u] = Verts[I + 0u];
                    Dst[OutIdx + 1u] = Verts[I + 1u];
                    Dst[OutIdx + 2u] = Verts[I + 2u];
                }
                else
                {
                    Dst[OutIdx + 0u] = Verts[I + 1u];
                    Dst[OutIdx + 1u] = Verts[I + 0u];
                    Dst[OutIdx + 2u] = Verts[I + 2u];
                }
                OutIdx += 3u;
            }
        }
        else
        {
            CopyMemory(Dst, Verts, (SIZE_T)TriVerts * sizeof(PS4GPU_VERTEX));
        }

        if (MvpMatrix != NULL && !GpuMvpActive)
        {
            for (I = 0; I < TriVerts; I++)
            {
                GLfloat InPos[4] = { Dst[I].X, Dst[I].Y, Dst[I].Z, Dst[I].W };
                GLfloat OutPos[4];
                Ps4Gl3MulMat4Vec4(MvpMatrix, InPos, OutPos);
                Dst[I].X = OutPos[0];
                Dst[I].Y = OutPos[1];
                Dst[I].Z = OutPos[2];
                Dst[I].W = OutPos[3];
            }
        }

        return Ps4OglCommitClipVerticesEx(TriVerts);
    }

    return FALSE;
}

static BOOL
Ps4Gl3InvertMat4(
    _In_reads_(16) const GLfloat *M,
    _Out_writes_(16) GLfloat *Inv)
{
    double T[16];
    double Det;
    ULONG I;

    T[0] = (double)M[5]  * M[10] * M[15] - (double)M[5]  * M[11] * M[14] -
           (double)M[9]  * M[6]  * M[15] + (double)M[9]  * M[7]  * M[14] +
           (double)M[13] * M[6]  * M[11] - (double)M[13] * M[7]  * M[10];
    T[4] = -(double)M[4]  * M[10] * M[15] + (double)M[4]  * M[11] * M[14] +
            (double)M[8]  * M[6]  * M[15] - (double)M[8]  * M[7]  * M[14] -
            (double)M[12] * M[6]  * M[11] + (double)M[12] * M[7]  * M[10];
    T[8] = (double)M[4]  * M[9] * M[15] - (double)M[4]  * M[11] * M[13] -
           (double)M[8]  * M[5] * M[15] + (double)M[8]  * M[7]  * M[13] +
           (double)M[12] * M[5] * M[11] - (double)M[12] * M[7]  * M[9];
    T[12] = -(double)M[4]  * M[9] * M[14] + (double)M[4]  * M[10] * M[13] +
             (double)M[8]  * M[5] * M[14] - (double)M[8]  * M[6]  * M[13] -
             (double)M[12] * M[5] * M[10] + (double)M[12] * M[6]  * M[9];

    T[1] = -(double)M[1]  * M[10] * M[15] + (double)M[1]  * M[11] * M[14] +
            (double)M[9]  * M[2]  * M[15] - (double)M[9]  * M[3]  * M[14] -
            (double)M[13] * M[2]  * M[11] + (double)M[13] * M[3]  * M[10];
    T[5] = (double)M[0]  * M[10] * M[15] - (double)M[0]  * M[11] * M[14] -
           (double)M[8]  * M[2]  * M[15] + (double)M[8]  * M[3]  * M[14] +
           (double)M[12] * M[2]  * M[11] - (double)M[12] * M[3]  * M[10];
    T[9] = -(double)M[0]  * M[9] * M[15] + (double)M[0]  * M[11] * M[13] +
            (double)M[8]  * M[1] * M[15] - (double)M[8]  * M[3]  * M[13] -
            (double)M[12] * M[1] * M[11] + (double)M[12] * M[3]  * M[9];
    T[13] = (double)M[0]  * M[9] * M[14] - (double)M[0]  * M[10] * M[13] -
            (double)M[8]  * M[1] * M[14] + (double)M[8]  * M[2]  * M[13] +
            (double)M[12] * M[1] * M[10] - (double)M[12] * M[2]  * M[9];

    T[2] = (double)M[1]  * M[6] * M[15] - (double)M[1]  * M[7] * M[14] -
           (double)M[5]  * M[2] * M[15] + (double)M[5]  * M[3] * M[14] +
           (double)M[13] * M[2] * M[7]  - (double)M[13] * M[3] * M[6];
    T[6] = -(double)M[0]  * M[6] * M[15] + (double)M[0]  * M[7] * M[14] +
            (double)M[4]  * M[2] * M[15] - (double)M[4]  * M[3] * M[14] -
            (double)M[12] * M[2] * M[7]  + (double)M[12] * M[3] * M[6];
    T[10] = (double)M[0]  * M[5] * M[15] - (double)M[0]  * M[7] * M[13] -
            (double)M[4]  * M[1] * M[15] + (double)M[4]  * M[3] * M[13] +
            (double)M[12] * M[1] * M[7]  - (double)M[12] * M[3] * M[5];
    T[14] = -(double)M[0]  * M[5] * M[14] + (double)M[0]  * M[6] * M[13] +
             (double)M[4]  * M[1] * M[14] - (double)M[4]  * M[2] * M[13] -
             (double)M[12] * M[1] * M[6]  + (double)M[12] * M[2] * M[5];

    T[3] = -(double)M[1] * M[6] * M[11] + (double)M[1] * M[7] * M[10] +
            (double)M[5] * M[2] * M[11] - (double)M[5] * M[3] * M[10] -
            (double)M[9] * M[2] * M[7]  + (double)M[9] * M[3] * M[6];
    T[7] = (double)M[0] * M[6] * M[11] - (double)M[0] * M[7] * M[10] -
           (double)M[4] * M[2] * M[11] + (double)M[4] * M[3] * M[10] +
           (double)M[8] * M[2] * M[7]  - (double)M[8] * M[3] * M[6];
    T[11] = -(double)M[0] * M[5] * M[11] + (double)M[0] * M[7] * M[9] +
             (double)M[4] * M[1] * M[11] - (double)M[4] * M[3] * M[9] -
             (double)M[8] * M[1] * M[7]  + (double)M[8] * M[3] * M[5];
    T[15] = (double)M[0] * M[5] * M[10] - (double)M[0] * M[6] * M[9] -
            (double)M[4] * M[1] * M[10] + (double)M[4] * M[2] * M[9] +
            (double)M[8] * M[1] * M[6]  - (double)M[8] * M[2] * M[5];

    Det = (double)M[0] * T[0] + (double)M[1] * T[4] + (double)M[2] * T[8] + (double)M[3] * T[12];
    if (Det > -1e-12 && Det < 1e-12)
    {
        Ps4Gl3SetIdentityMat4(Inv);
        return FALSE;
    }

    Det = 1.0 / Det;
    for (I = 0; I < 16; I++)
        Inv[I] = (GLfloat)(T[I] * Det);
    return TRUE;
}

static VOID
Ps4Gl3FillBuiltinUniforms(
    _In_ PPS4OGL_GL3_STATE State,
    _Inout_ PPS4OGL_GL3_PROGRAM Program)
{
    PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
    GLfloat Identity[16];
    GLfloat Mvp[16];
    GLfloat MvInv[16];
    GLfloat ProjInv[16];
    BOOL HaveMvp = FALSE;
    BOOL HaveMvInv = FALSE;
    BOOL HaveProjInv = FALSE;
    ULONG I;

    if (!Program->GcnCompiled || Program->Cb0Shadow == NULL)
        return;

    Ps4Gl3SetIdentityMat4(Identity);

    for (I = 0; I < Program->Gcn.UniformCount; I++)
    {
        const GLSL_GCN_UNIFORM_DESC *G = &Program->Gcn.Uniforms[I];
        GLfloat *Dst;

        if (G->BuiltIn == GLSL_BUILTIN_NONE ||
            G->BuiltIn == GLSL_BUILTIN_FRAGCOORD_PARAMS ||
            G->CbOffset == 0xFFFFFFFFu)
        {
            continue;
        }

        Dst = (GLfloat *)(Program->Cb0Shadow + G->CbOffset);
        switch (G->BuiltIn)
        {
            case GLSL_BUILTIN_MVP_MATRIX:
                if (G->CbOffset + 64u <= Program->Gcn.Cb0Bytes)
                {
                    if (!HaveMvp)
                    {
                        if (Native != NULL)
                            Ps4Gl3MulMat4Mat4(Native->ProjectionMatrix, Native->ModelViewMatrix, Mvp);
                        else
                            CopyMemory(Mvp, Identity, sizeof(Mvp));
                        HaveMvp = TRUE;
                    }
                    CopyMemory(Dst, Mvp, 64u);
                }
                break;

            case GLSL_BUILTIN_MV_MATRIX:
                if (G->CbOffset + 64u <= Program->Gcn.Cb0Bytes)
                    CopyMemory(Dst, (Native != NULL) ? Native->ModelViewMatrix : Identity, 64u);
                break;

            case GLSL_BUILTIN_PROJ_MATRIX:
                if (G->CbOffset + 64u <= Program->Gcn.Cb0Bytes)
                    CopyMemory(Dst, (Native != NULL) ? Native->ProjectionMatrix : Identity, 64u);
                break;

            case GLSL_BUILTIN_MV_INV_MATRIX:
                if (G->CbOffset + 64u <= Program->Gcn.Cb0Bytes)
                {
                    if (!HaveMvInv)
                    {
                        if (Native != NULL)
                            Ps4Gl3InvertMat4(Native->ModelViewMatrix, MvInv);
                        else
                            CopyMemory(MvInv, Identity, sizeof(MvInv));
                        HaveMvInv = TRUE;
                    }
                    CopyMemory(Dst, MvInv, 64u);
                }
                break;

            case GLSL_BUILTIN_PROJ_INV_MATRIX:
                if (G->CbOffset + 64u <= Program->Gcn.Cb0Bytes)
                {
                    if (!HaveProjInv)
                    {
                        if (Native != NULL)
                            Ps4Gl3InvertMat4(Native->ProjectionMatrix, ProjInv);
                        else
                            CopyMemory(ProjInv, Identity, sizeof(ProjInv));
                        HaveProjInv = TRUE;
                    }
                    CopyMemory(Dst, ProjInv, 64u);
                }
                break;

            case GLSL_BUILTIN_NORMAL_MATRIX:
                if (G->CbOffset + 48u <= Program->Gcn.Cb0Bytes)
                {
                    ULONG Col, Row;
                    if (!HaveMvInv)
                    {
                        if (Native != NULL)
                            Ps4Gl3InvertMat4(Native->ModelViewMatrix, MvInv);
                        else
                            CopyMemory(MvInv, Identity, sizeof(MvInv));
                        HaveMvInv = TRUE;
                    }
                    for (Col = 0; Col < 3u; Col++)
                    {
                        for (Row = 0; Row < 3u; Row++)
                            Dst[Col * 4u + Row] = MvInv[Row * 4u + Col];
                        Dst[Col * 4u + 3u] = 0.0f;
                    }
                }
                break;

            case GLSL_BUILTIN_TEX_MATRIX_0:
                if (G->CbOffset + 64u <= Program->Gcn.Cb0Bytes)
                    CopyMemory(Dst, (Native != NULL) ? Native->TextureMatrix : Identity, 64u);
                break;

            case GLSL_BUILTIN_TEX_MATRIX_1:
            case GLSL_BUILTIN_TEX_MATRIX_2:
            case GLSL_BUILTIN_TEX_MATRIX_3:
            case GLSL_BUILTIN_TEX_MATRIX_4:
            case GLSL_BUILTIN_TEX_MATRIX_5:
            case GLSL_BUILTIN_TEX_MATRIX_6:
            case GLSL_BUILTIN_TEX_MATRIX_7:
                if (G->CbOffset + 64u <= Program->Gcn.Cb0Bytes)
                    CopyMemory(Dst, Identity, 64u);
                break;

            case GLSL_BUILTIN_DEPTH_RANGE:
                if (G->CbOffset + 16u <= Program->Gcn.Cb0Bytes)
                {
                    GLfloat NearV = (Native != NULL) ? (GLfloat)Native->Viewport.Near : 0.0f;
                    GLfloat FarV = (Native != NULL) ? (GLfloat)Native->Viewport.Far : 1.0f;
                    Dst[0] = NearV;
                    Dst[1] = FarV;
                    Dst[2] = FarV - NearV;
                    Dst[3] = 0.0f;
                }
                break;

            default:
                break;
        }
    }
}

static UCHAR *
Ps4Gl3EnsureProgVertexScratch(
    _In_ SIZE_T NeededBytes)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    UCHAR *NewBuf;
    SIZE_T NewCap;

    if (Input == NULL)
        return NULL;
    if (NeededBytes == 0)
        return Input->ProgVertexScratch;
    if (Input->ProgVertexScratchCapacity >= NeededBytes && Input->ProgVertexScratch != NULL)
        return Input->ProgVertexScratch;

    NewCap = (Input->ProgVertexScratchCapacity > 0) ? Input->ProgVertexScratchCapacity : 65536u;
    while (NewCap < NeededBytes)
    {
        if (NewCap > (((SIZE_T)1 << 30) >> 1))
        {
            NewCap = NeededBytes;
            break;
        }
        NewCap *= 2u;
    }

    if (Input->ProgVertexScratch == NULL)
        NewBuf = (UCHAR *)HeapAlloc(GetProcessHeap(), 0, NewCap);
    else
        NewBuf = (UCHAR *)HeapReAlloc(GetProcessHeap(), 0, Input->ProgVertexScratch, NewCap);
    if (NewBuf == NULL)
        return NULL;

    Input->ProgVertexScratch = NewBuf;
    Input->ProgVertexScratchCapacity = NewCap;
    return NewBuf;
}

static ULONG *
Ps4Gl3EnsureProgIndexScratch(
    _In_ ULONG NeededIndices)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    ULONG *NewBuf;
    ULONG NewCap;

    if (Input == NULL)
        return NULL;
    if (NeededIndices == 0)
        return Input->ProgIndexScratch;
    if (Input->ProgIndexScratchCapacity >= NeededIndices && Input->ProgIndexScratch != NULL)
        return Input->ProgIndexScratch;

    NewCap = (Input->ProgIndexScratchCapacity > 0) ? Input->ProgIndexScratchCapacity : 4096u;
    while (NewCap < NeededIndices)
    {
        if (NewCap > 0x10000000u)
        {
            NewCap = NeededIndices;
            break;
        }
        NewCap *= 2u;
    }

    if (Input->ProgIndexScratch == NULL)
        NewBuf = (ULONG *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)NewCap * sizeof(ULONG));
    else
        NewBuf = (ULONG *)HeapReAlloc(GetProcessHeap(), 0, Input->ProgIndexScratch, (SIZE_T)NewCap * sizeof(ULONG));
    if (NewBuf == NULL)
        return NULL;

    Input->ProgIndexScratch = NewBuf;
    Input->ProgIndexScratchCapacity = NewCap;
    return NewBuf;
}

static UINT
Ps4Gl3ReadScalarIntBits(
    _In_ const UCHAR *Ptr,
    _In_ GLenum Type)
{
    switch (Type)
    {
        case GL_BYTE:           return (UINT)(INT)(*(const signed char *)Ptr);
        case GL_UNSIGNED_BYTE:  return (UINT)(*Ptr);
        case GL_SHORT:          return (UINT)(INT)(*(const SHORT *)Ptr);
        case GL_UNSIGNED_SHORT: return (UINT)(*(const USHORT *)Ptr);
        case GL_INT:            return (UINT)(*(const INT *)Ptr);
        case GL_UNSIGNED_INT:   return *(const UINT *)Ptr;
        case GL_FLOAT:          return (UINT)(INT)(*(const GLfloat *)Ptr);
        default:                return 0u;
    }
}

static BOOL
Ps4Gl3ResolveProgAttrib(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ const PS4OGL_GL3_VAO *Vao,
    _In_ const GLSL_GCN_ATTRIB_DESC *Desc,
    _Out_ PPS4GL3_RESOLVED_ATTRIB Out)
{
    static const GLfloat DefZeroOne[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    static const GLfloat DefNormal[4]  = { 0.0f, 0.0f, 1.0f, 0.0f };
    static const GLfloat DefColor[4]   = { 1.0f, 1.0f, 1.0f, 1.0f };
    const GLfloat *DefVec = DefZeroOne;
    PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();

    if (Desc->BuiltIn == GLSL_ATTRIB_GL_NORMAL)
        DefVec = DefNormal;
    else if (Desc->BuiltIn == GLSL_ATTRIB_GL_COLOR)
        DefVec = DefColor;

    /* Prefer bound VAO attribute if enabled (works for both generic and aliased compat attribs). */
    if (Desc->Location >= 0 && Desc->Location < PS4OGL_GL3_MAX_ATTRIBS &&
        Vao->Attribs[Desc->Location].Enabled)
    {
        return Ps4Gl3ResolveAttrib(Vao, Desc->Location, DefVec, Out);
    }

    /* Compatibility built-ins backed by native GL 1.1 client/current state. */
    if (Desc->BuiltIn != GLSL_ATTRIB_GENERIC && Native != NULL)
    {
        ZeroMemory(Out, sizeof(*Out));
        CopyMemory(Out->DefaultVal, DefVec, sizeof(Out->DefaultVal));
        switch (Desc->BuiltIn)
        {
            case GLSL_ATTRIB_GL_VERTEX:
                if (Native->Array.Vertex.Enabled &&
                    Native->Array.Vertex.Size >= 2 && Native->Array.Vertex.Size <= 4)
                {
                    const UCHAR *Base;
                    SIZE_T MaxIndex;
                    SIZE_T ComponentBytes =
                        (SIZE_T)Native->Array.Vertex.Size *
                        Ps4Gl3TypeSize(Native->Array.Vertex.Type);
                    if (!Ps4OglGl3ResolveClientArray(
                            &Native->Array.Vertex, ComponentBytes, &Base, &MaxIndex))
                        return FALSE;
                    Out->IsArray = TRUE;
                    Out->Base = Base;
                    Out->Size = Native->Array.Vertex.Size;
                    Out->Type = Native->Array.Vertex.Type;
                    Out->CompSize = Ps4Gl3TypeSize(Out->Type);
                    Out->Stride = (Native->Array.Vertex.StrideB > 0)
                        ? (SIZE_T)Native->Array.Vertex.StrideB
                        : ((SIZE_T)Out->Size * Out->CompSize);
                    Out->Normalized = GL_FALSE;
                    Out->HasBounds = Native->Array.Vertex.Buffer != NULL;
                    Out->MaxIndex = MaxIndex;
                    return (Out->CompSize > 0);
                }
                break;

            case GLSL_ATTRIB_GL_NORMAL:
                if (Native->Array.Normal.Enabled)
                {
                    const UCHAR *Base;
                    SIZE_T MaxIndex;
                    if (!Ps4OglGl3ResolveClientArray(
                            &Native->Array.Normal,
                            3u * Ps4Gl3TypeSize(Native->Array.Normal.Type),
                            &Base, &MaxIndex))
                        return FALSE;
                    Out->IsArray = TRUE;
                    Out->Base = Base;
                    Out->Size = 3;
                    Out->Type = Native->Array.Normal.Type;
                    Out->CompSize = Ps4Gl3TypeSize(Out->Type);
                    Out->Stride = (Native->Array.Normal.StrideB > 0)
                        ? (SIZE_T)Native->Array.Normal.StrideB
                        : (3u * Out->CompSize);
                    Out->Normalized = (Out->Type != GL_FLOAT && Out->Type != GL_DOUBLE) ? GL_TRUE : GL_FALSE;
                    Out->HasBounds = Native->Array.Normal.Buffer != NULL;
                    Out->MaxIndex = MaxIndex;
                    return (Out->CompSize > 0);
                }
                Out->IsArray = FALSE;
                Out->ConstVal[0] = Native->Current.Normal[0];
                Out->ConstVal[1] = Native->Current.Normal[1];
                Out->ConstVal[2] = Native->Current.Normal[2];
                Out->ConstVal[3] = 0.0f;
                return TRUE;

            case GLSL_ATTRIB_GL_COLOR:
                if (Native->Array.Color.Enabled &&
                    (Native->Array.Color.Size == 3 || Native->Array.Color.Size == 4))
                {
                    const UCHAR *Base;
                    SIZE_T MaxIndex;
                    if (!Ps4OglGl3ResolveClientArray(
                            &Native->Array.Color,
                            (SIZE_T)Native->Array.Color.Size *
                                Ps4Gl3TypeSize(Native->Array.Color.Type),
                            &Base, &MaxIndex))
                        return FALSE;
                    Out->IsArray = TRUE;
                    Out->Base = Base;
                    Out->Size = Native->Array.Color.Size;
                    Out->Type = Native->Array.Color.Type;
                    Out->CompSize = Ps4Gl3TypeSize(Out->Type);
                    Out->Stride = (Native->Array.Color.StrideB > 0)
                        ? (SIZE_T)Native->Array.Color.StrideB
                        : ((SIZE_T)Out->Size * Out->CompSize);
                    Out->Normalized = (Out->Type != GL_FLOAT && Out->Type != GL_DOUBLE) ? GL_TRUE : GL_FALSE;
                    Out->HasBounds = Native->Array.Color.Buffer != NULL;
                    Out->MaxIndex = MaxIndex;
                    return (Out->CompSize > 0);
                }
                Out->IsArray = FALSE;
                Out->ConstVal[0] = (GLfloat)Native->Current.ByteColor[0] * (1.0f / 255.0f);
                Out->ConstVal[1] = (GLfloat)Native->Current.ByteColor[1] * (1.0f / 255.0f);
                Out->ConstVal[2] = (GLfloat)Native->Current.ByteColor[2] * (1.0f / 255.0f);
                Out->ConstVal[3] = (GLfloat)Native->Current.ByteColor[3] * (1.0f / 255.0f);
                return TRUE;

            case GLSL_ATTRIB_GL_TEXCOORD0:
                if (Native->Array.TexCoord.Enabled &&
                    Native->Array.TexCoord.Size >= 1 && Native->Array.TexCoord.Size <= 4)
                {
                    const UCHAR *Base;
                    SIZE_T MaxIndex;
                    if (!Ps4OglGl3ResolveClientArray(
                            &Native->Array.TexCoord,
                            (SIZE_T)Native->Array.TexCoord.Size *
                                Ps4Gl3TypeSize(Native->Array.TexCoord.Type),
                            &Base, &MaxIndex))
                        return FALSE;
                    Out->IsArray = TRUE;
                    Out->Base = Base;
                    Out->Size = Native->Array.TexCoord.Size;
                    Out->Type = Native->Array.TexCoord.Type;
                    Out->CompSize = Ps4Gl3TypeSize(Out->Type);
                    Out->Stride = (Native->Array.TexCoord.StrideB > 0)
                        ? (SIZE_T)Native->Array.TexCoord.StrideB
                        : ((SIZE_T)Out->Size * Out->CompSize);
                    Out->Normalized = GL_FALSE;
                    Out->HasBounds = Native->Array.TexCoord.Buffer != NULL;
                    Out->MaxIndex = MaxIndex;
                    return (Out->CompSize > 0);
                }
                Out->IsArray = FALSE;
                Out->ConstVal[0] = Native->Current.TexCoord[0];
                Out->ConstVal[1] = Native->Current.TexCoord[1];
                Out->ConstVal[2] = Native->Current.TexCoord[2];
                Out->ConstVal[3] = Native->Current.TexCoord[3];
                return TRUE;

            default:
                Out->IsArray = FALSE;
                CopyMemory(Out->ConstVal, DefVec, sizeof(Out->ConstVal));
                return TRUE;
        }
    }

    if (Desc->Location >= 0 && Desc->Location < PS4OGL_GL3_MAX_ATTRIBS)
        return Ps4Gl3ResolveAttrib(Vao, Desc->Location, DefVec, Out);

    ZeroMemory(Out, sizeof(*Out));
    CopyMemory(Out->DefaultVal, DefVec, sizeof(Out->DefaultVal));
    CopyMemory(Out->ConstVal, DefVec, sizeof(Out->ConstVal));
    return TRUE;
}

static __inline BOOL
Ps4Gl3PackAttribSlot(
    _In_ const PS4GL3_RESOLVED_ATTRIB *Attr,
    _In_ BOOL ShaderIsInt,
    _In_ ULONG VertexIndex,
    _In_ ULONG InstanceId,
    _Out_writes_bytes_(16) UCHAR *Dst16)
{
    if (ShaderIsInt || Attr->IsInteger)
    {
        UINT *OutI = (UINT *)Dst16;
        ULONG EffectiveIdx;
        const UCHAR *Src;
        INT C;

        if (!Attr->IsArray)
        {
            OutI[0] = (UINT)(INT)Attr->ConstVal[0];
            OutI[1] = (UINT)(INT)Attr->ConstVal[1];
            OutI[2] = (UINT)(INT)Attr->ConstVal[2];
            OutI[3] = (UINT)(INT)Attr->ConstVal[3];
            return TRUE;
        }

        EffectiveIdx = (Attr->Divisor > 0) ? (InstanceId / Attr->Divisor) : VertexIndex;
        if (Attr->HasBounds && (SIZE_T)EffectiveIdx > Attr->MaxIndex)
            return FALSE;
        Src = Attr->Base + (SIZE_T)EffectiveIdx * Attr->Stride;
        OutI[0] = 0u;
        OutI[1] = 0u;
        OutI[2] = 0u;
        OutI[3] = 1u;
        for (C = 0; C < Attr->Size && C < 4; C++)
            OutI[C] = Ps4Gl3ReadScalarIntBits(Src + (SIZE_T)C * Attr->CompSize, Attr->Type);
        return TRUE;
    }

    return Ps4Gl3ReadResolvedAttrib(Attr, VertexIndex, InstanceId, (GLfloat *)Dst16);
}

static const GLfloat *
Ps4Gl3GetU8ToF32Lut(VOID)
{
    static GLfloat Lut[256];
    static volatile LONG Ready = 0;

    if (Ready == 0)
    {
        ULONG I;
        for (I = 0u; I < 256u; I++)
            Lut[I] = (GLfloat)I * (1.0f / 255.0f);
        MemoryBarrier();
        Ready = 1;
    }
    return Lut;
}

static BOOL
Ps4Gl3PackProgVertex(
    _In_reads_(AttribCount) const PS4GL3_RESOLVED_ATTRIB *Attrs,
    _In_reads_(AttribCount) const GLSL_GCN_ATTRIB_DESC *Descs,
    _In_ ULONG AttribCount,
    _In_ ULONG Stride,
    _In_ ULONG VertexIndex,
    _In_ ULONG InstanceId,
    _Out_writes_bytes_(Stride) UCHAR *DstVert)
{
    ULONG A;

    for (A = 0; A < AttribCount; A++)
    {
        ULONG Off = Descs[A].SlotIndex * 16u;
        if (Off + 16u > Stride)
            continue;
        if (!Ps4Gl3PackAttribSlot(&Attrs[A], Descs[A].IsInt != 0u, VertexIndex, InstanceId, DstVert + Off))
            return FALSE;
    }
    return TRUE;
}

static BOOL
Ps4Gl3TrySubmitProgDraw(
    _Inout_ PPS4OGL_GL3_STATE State,
    _Inout_ PPS4OGL_GL3_PROGRAM Program,
    _In_ const PS4OGL_GL3_VAO *Vao,
    _In_ GLenum Mode,
    _In_ ULONG First,
    _In_ ULONG Count,
    _In_opt_ const UCHAR *OptionalIndices,
    _In_ GLenum IndexType,
    _In_ GLint BaseVertex,
    _In_ ULONG InstanceId)
{
    PS4GL3_RESOLVED_ATTRIB Resolved[GLSL_GCN_MAX_ATTRIBS];
    PS4OGL_PROG_DRAW_DESC Desc;
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    BOOL CoreProfile = Ps4OglIsCurrentCoreProfile();
    ULONG Topology = PS4_3D_TOPO_TRILIST;
    BOOL IsNativeTopo = TRUE;
    ULONG OutVertCount = 0;
    ULONG Stride;
    ULONG AttribCount;
    UCHAR *VbData = NULL;
    ULONG VbBytes = 0;
    const VOID *IbData = NULL;
    ULONG IbBytes = 0;
    BOOL IsIndexed = FALSE;
    ULONG DrawCount = 0;
    ULONG StartVertex = 0;
    ULONG I;

    if (!Program->GcnCompiled ||
        Program->Gcn.Vs.Code == NULL || Program->Gcn.Vs.CodeBytes == 0 ||
        Program->Gcn.Ps.Code == NULL || Program->Gcn.Ps.CodeBytes == 0)
    {
        return FALSE;
    }

    switch (Mode)
    {
        case GL_POINTS:
            if (Count < 1u)
                return FALSE;
            Topology = PS4_3D_TOPO_POINTLIST;
            OutVertCount = Count;
            break;

        case GL_LINES:
            if (Count < 2u)
                return FALSE;
            Topology = PS4_3D_TOPO_LINELIST;
            OutVertCount = Count & ~1u;
            break;

        case GL_LINE_STRIP:
            if (Count < 2u)
                return FALSE;
            Topology = PS4_3D_TOPO_LINESTRIP;
            OutVertCount = Count;
            break;

        case GL_LINE_LOOP:
            if (Count < 2u || Count >= 0xFFFFFFFFu)
                return FALSE;
            Topology = PS4_3D_TOPO_LINESTRIP;
            IsNativeTopo = FALSE;
            OutVertCount = Count + 1u;
            break;

        case GL_TRIANGLES:
            if (Count < 3u)
                return FALSE;
            Topology = PS4_3D_TOPO_TRILIST;
            OutVertCount = (Count / 3u) * 3u;
            break;

        case GL_TRIANGLE_STRIP:
            if (Count < 3u)
                return FALSE;
            Topology = PS4_3D_TOPO_TRISTRIP;
            OutVertCount = Count;
            break;

        case GL_TRIANGLE_FAN:
        case GL_POLYGON:
            if (Count < 3u || (Count - 2u) > (0xFFFFFFFFu / 3u))
                return FALSE;
            Topology = PS4_3D_TOPO_TRILIST;
            IsNativeTopo = FALSE;
            OutVertCount = (Count - 2u) * 3u;
            break;

        case GL_QUADS:
            if (Count < 4u || (Count / 4u) > (0xFFFFFFFFu / 6u))
                return FALSE;
            Topology = PS4_3D_TOPO_TRILIST;
            IsNativeTopo = FALSE;
            OutVertCount = (Count / 4u) * 6u;
            break;

        case GL_QUAD_STRIP:
            if (Count < 4u || ((Count - 2u) / 2u) > (0xFFFFFFFFu / 6u))
                return FALSE;
            Topology = PS4_3D_TOPO_TRILIST;
            IsNativeTopo = FALSE;
            OutVertCount = ((Count - 2u) / 2u) * 6u;
            break;

        default:
            return FALSE;
    }

    if (OutVertCount == 0u)
        return TRUE;

    /* Lazily upload compiled VS+PS machine code into one persistent GPU shader BO. */
    if (Program->ShaderBoHandle == 0u)
    {
        if (!Ps4OglCreateShaderBo(Program->Gcn.Vs.Code,
                                  Program->Gcn.Vs.CodeBytes,
                                  Program->Gcn.Ps.Code,
                                  Program->Gcn.Ps.CodeBytes,
                                  &Program->Gcn.PsBlend,
                                  &Program->ShaderBoHandle,
                                  &Program->PsCodeOffset,
                                  &Program->PsBlendCodeOffset))
        {
            return FALSE;
        }
    }

    AttribCount = Program->Gcn.AttribCount;
    if (AttribCount > GLSL_GCN_MAX_ATTRIBS)
        return FALSE;
    Stride = Program->Gcn.VertexStrideBytes;
    if (AttribCount > 0u && Stride < AttribCount * 16u)
        Stride = AttribCount * 16u;

    for (I = 0; I < AttribCount; I++)
    {
        if (!Ps4Gl3ResolveProgAttrib(State, Vao, &Program->Gcn.Attribs[I], &Resolved[I]))
            return FALSE;
    }

    /* Pack vertex data (and optional 32-bit index buffer when gl_VertexID requires exact indices). */
    if (Stride == 0u)
    {
        /* Procedural VS with zero vertex attributes (e.g. full-screen triangle via gl_VertexID). */
        if (OptionalIndices != NULL)
        {
            ULONG *IdxBuf = Ps4Gl3EnsureProgIndexScratch(OutVertCount);
            if (IdxBuf == NULL)
                return FALSE;
            if (IsNativeTopo)
            {
                for (I = 0; I < OutVertCount; I++)
                {
                    if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I, BaseVertex, &IdxBuf[I]))
                        return FALSE;
                }
            }
            else if (Mode == GL_LINE_LOOP)
            {
                for (I = 0; I < Count; I++)
                {
                    if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I, BaseVertex, &IdxBuf[I]))
                        return FALSE;
                }
                IdxBuf[Count] = IdxBuf[0];
            }
            else if (Mode == GL_TRIANGLE_FAN || Mode == GL_POLYGON)
            {
                ULONG I0;
                if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, 0, BaseVertex, &I0))
                    return FALSE;
                for (I = 0; I < Count - 2u; I++)
                {
                    IdxBuf[I * 3u + 0u] = I0;
                    if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I + 1u, BaseVertex, &IdxBuf[I * 3u + 1u]) ||
                        !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I + 2u, BaseVertex, &IdxBuf[I * 3u + 2u]))
                        return FALSE;
                }
            }
            else if (Mode == GL_QUADS)
            {
                ULONG Q, QCount = Count / 4u;
                for (Q = 0; Q < QCount; Q++)
                {
                    ULONG I0, I1, I2, I3;
                    if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 4u + 0u, BaseVertex, &I0) ||
                        !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 4u + 1u, BaseVertex, &I1) ||
                        !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 4u + 2u, BaseVertex, &I2) ||
                        !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 4u + 3u, BaseVertex, &I3))
                        return FALSE;
                    IdxBuf[Q * 6u + 0u] = I0;
                    IdxBuf[Q * 6u + 1u] = I1;
                    IdxBuf[Q * 6u + 2u] = I2;
                    IdxBuf[Q * 6u + 3u] = I0;
                    IdxBuf[Q * 6u + 4u] = I2;
                    IdxBuf[Q * 6u + 5u] = I3;
                }
            }
            else /* GL_QUAD_STRIP */
            {
                ULONG Q, QCount = (Count - 2u) / 2u;
                for (Q = 0; Q < QCount; Q++)
                {
                    ULONG I0, I1, I2, I3;
                    if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 2u + 0u, BaseVertex, &I0) ||
                        !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 2u + 1u, BaseVertex, &I1) ||
                        !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 2u + 2u, BaseVertex, &I2) ||
                        !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 2u + 3u, BaseVertex, &I3))
                        return FALSE;
                    IdxBuf[Q * 6u + 0u] = I0;
                    IdxBuf[Q * 6u + 1u] = I1;
                    IdxBuf[Q * 6u + 2u] = I3;
                    IdxBuf[Q * 6u + 3u] = I0;
                    IdxBuf[Q * 6u + 4u] = I3;
                    IdxBuf[Q * 6u + 5u] = I2;
                }
            }
            IsIndexed = TRUE;
            IbData = IdxBuf;
            IbBytes = OutVertCount * sizeof(ULONG);
            DrawCount = OutVertCount;
        }
        else
        {
            StartVertex = IsNativeTopo ? First : 0u;
            DrawCount = OutVertCount;
        }
    }
    else if (Program->Gcn.Vs.UsesVertexId && OptionalIndices != NULL && IsNativeTopo)
    {
        /* Preserve exact hardware gl_VertexID for indexed native-topology draws. */
        ULONG *IdxBuf = Ps4Gl3EnsureProgIndexScratch(OutVertCount);
        ULONG MaxIdx = 0u;
        ULONG VCount;
        if (IdxBuf == NULL)
            return FALSE;
        for (I = 0; I < OutVertCount; I++)
        {
            if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I, BaseVertex, &IdxBuf[I]))
                return FALSE;
            if (IdxBuf[I] > MaxIdx)
                MaxIdx = IdxBuf[I];
        }
        if (MaxIdx < 65536u && ((ULONGLONG)(MaxIdx + 1u) * (ULONGLONG)Stride) <= (16u * 1024u * 1024u))
        {
            VCount = MaxIdx + 1u;
            VbBytes = VCount * Stride;
            VbData = Ps4Gl3EnsureProgVertexScratch(VbBytes);
            if (VbData == NULL)
                return FALSE;
            ZeroMemory(VbData, VbBytes);
            for (I = 0; I < OutVertCount; I++)
            {
                ULONG VIdx = IdxBuf[I];
                if (!Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride,
                                          VIdx, InstanceId, VbData + (SIZE_T)VIdx * Stride))
                {
                    return FALSE;
                }
            }
            IsIndexed = TRUE;
            IbData = IdxBuf;
            IbBytes = OutVertCount * sizeof(ULONG);
            DrawCount = OutVertCount;
        }
    }

    /* Zero-repack direct-VBO fast path: tightly interleaved float4 attributes matching
     * the exact compiled GCN VB0 slot layout (e.g. GL3Test D3DTEST_CLIP_VERTEX). */
    if (Stride > 0u && VbData == NULL &&
        OptionalIndices == NULL && IsNativeTopo && BaseVertex == 0 &&
        AttribCount > 0u && Stride == AttribCount * 16u &&
        (!Program->Gcn.Vs.UsesVertexId || First == 0u) &&
        (ULONGLONG)OutVertCount * (ULONGLONG)Stride <= (32ULL * 1024ULL * 1024ULL))
    {
        const UCHAR *Base0 = NULL;
        ULONG SlotMask = 0u;
        BOOL DirectOk = TRUE;
        SIZE_T LastIdx = (SIZE_T)First + (SIZE_T)OutVertCount - 1u;

        for (I = 0u; I < AttribCount; I++)
        {
            ULONG Slot = Program->Gcn.Attribs[I].SlotIndex;
            if (Slot >= AttribCount ||
                Program->Gcn.Attribs[I].IsInt || Resolved[I].IsInteger ||
                !Resolved[I].IsArray || Resolved[I].Divisor != 0u ||
                Resolved[I].Type != GL_FLOAT || Resolved[I].Size != 4 ||
                Resolved[I].Normalized || Resolved[I].IsBgra ||
                Resolved[I].Stride != Stride ||
                (Resolved[I].HasBounds && LastIdx > Resolved[I].MaxIndex))
            {
                DirectOk = FALSE;
                break;
            }
            SlotMask |= (1u << Slot);
            if (Slot == 0u)
                Base0 = Resolved[I].Base;
        }
        if (DirectOk && Base0 != NULL && SlotMask == ((1u << AttribCount) - 1u))
        {
            for (I = 0u; I < AttribCount; I++)
            {
                if (Resolved[I].Base != Base0 + (SIZE_T)Program->Gcn.Attribs[I].SlotIndex * 16u)
                {
                    DirectOk = FALSE;
                    break;
                }
            }
        }
        else
        {
            DirectOk = FALSE;
        }

        if (DirectOk)
        {
            VbData = (UCHAR *)(Base0 + (SIZE_T)First * Stride);
            VbBytes = OutVertCount * Stride;
            DrawCount = OutVertCount;
        }
    }

    /* Fast inline 2-attribute packer (e.g. WineD3D D3D7-9 float3/4 pos + BGRA/RGBA ubyte4 diffuse,
     * or non-interleaved float pos + float color/uv) avoiding per-vertex generic pack dispatch. */
    if (Stride == 32u && VbData == NULL &&
        OptionalIndices == NULL && IsNativeTopo && BaseVertex == 0 &&
        AttribCount == 2u &&
        (!Program->Gcn.Vs.UsesVertexId || First == 0u) &&
        (ULONGLONG)OutVertCount * 32ULL <= (32ULL * 1024ULL * 1024ULL))
    {
        const PS4GL3_RESOLVED_ATTRIB *R0 = NULL;
        const PS4GL3_RESOLVED_ATTRIB *R1 = NULL;
        SIZE_T LastIdx = (SIZE_T)First + (SIZE_T)OutVertCount - 1u;

        if (Program->Gcn.Attribs[0].SlotIndex == 0u && Program->Gcn.Attribs[1].SlotIndex == 1u &&
            !Program->Gcn.Attribs[0].IsInt && !Program->Gcn.Attribs[1].IsInt)
        {
            R0 = &Resolved[0];
            R1 = &Resolved[1];
        }
        else if (Program->Gcn.Attribs[0].SlotIndex == 1u && Program->Gcn.Attribs[1].SlotIndex == 0u &&
                 !Program->Gcn.Attribs[0].IsInt && !Program->Gcn.Attribs[1].IsInt)
        {
            R0 = &Resolved[1];
            R1 = &Resolved[0];
        }

        if (R0 != NULL && R1 != NULL &&
            R0->IsArray && R0->Divisor == 0u && !R0->IsInteger &&
            R1->IsArray && R1->Divisor == 0u && !R1->IsInteger &&
            (!R0->HasBounds || LastIdx <= R0->MaxIndex) &&
            (!R1->HasBounds || LastIdx <= R1->MaxIndex) &&
            R0->Type == GL_FLOAT && (R0->Size == 3 || R0->Size == 4) && !R0->Normalized && !R0->IsBgra)
        {
            if (R1->Type == GL_UNSIGNED_BYTE && R1->Size == 4 && R1->Normalized)
            {
                const GLfloat *U8 = Ps4Gl3GetU8ToF32Lut();
                const UCHAR *P0 = R0->Base + (SIZE_T)First * R0->Stride;
                const UCHAR *P1 = R1->Base + (SIZE_T)First * R1->Stride;
                SIZE_T S0 = R0->Stride;
                SIZE_T S1 = R1->Stride;
                GLfloat Def0W = R0->DefaultVal[3];
                BOOL Pos4 = (R0->Size == 4);
                BOOL Bgra = (R1->IsBgra != 0);

                VbBytes = OutVertCount * 32u;
                VbData = Ps4Gl3EnsureProgVertexScratch(VbBytes);
                if (VbData == NULL)
                    return FALSE;
                {
                    GLfloat *Dst = (GLfloat *)VbData;
                    if (Pos4 && Bgra)
                    {
                        for (I = 0u; I < OutVertCount; I++, P0 += S0, P1 += S1, Dst += 8)
                        {
                            const GLfloat *P = (const GLfloat *)P0;
                            Dst[0] = P[0]; Dst[1] = P[1]; Dst[2] = P[2]; Dst[3] = P[3];
                            Dst[4] = U8[P1[2]]; Dst[5] = U8[P1[1]]; Dst[6] = U8[P1[0]]; Dst[7] = U8[P1[3]];
                        }
                    }
                    else if (Pos4)
                    {
                        for (I = 0u; I < OutVertCount; I++, P0 += S0, P1 += S1, Dst += 8)
                        {
                            const GLfloat *P = (const GLfloat *)P0;
                            Dst[0] = P[0]; Dst[1] = P[1]; Dst[2] = P[2]; Dst[3] = P[3];
                            Dst[4] = U8[P1[0]]; Dst[5] = U8[P1[1]]; Dst[6] = U8[P1[2]]; Dst[7] = U8[P1[3]];
                        }
                    }
                    else if (Bgra)
                    {
                        for (I = 0u; I < OutVertCount; I++, P0 += S0, P1 += S1, Dst += 8)
                        {
                            const GLfloat *P = (const GLfloat *)P0;
                            Dst[0] = P[0]; Dst[1] = P[1]; Dst[2] = P[2]; Dst[3] = Def0W;
                            Dst[4] = U8[P1[2]]; Dst[5] = U8[P1[1]]; Dst[6] = U8[P1[0]]; Dst[7] = U8[P1[3]];
                        }
                    }
                    else
                    {
                        for (I = 0u; I < OutVertCount; I++, P0 += S0, P1 += S1, Dst += 8)
                        {
                            const GLfloat *P = (const GLfloat *)P0;
                            Dst[0] = P[0]; Dst[1] = P[1]; Dst[2] = P[2]; Dst[3] = Def0W;
                            Dst[4] = U8[P1[0]]; Dst[5] = U8[P1[1]]; Dst[6] = U8[P1[2]]; Dst[7] = U8[P1[3]];
                        }
                    }
                }
                DrawCount = OutVertCount;
            }
            else if (R1->Type == GL_FLOAT && (R1->Size == 2 || R1->Size == 3 || R1->Size == 4) &&
                     !R1->Normalized && !R1->IsBgra)
            {
                const UCHAR *P0 = R0->Base + (SIZE_T)First * R0->Stride;
                const UCHAR *P1 = R1->Base + (SIZE_T)First * R1->Stride;
                SIZE_T S0 = R0->Stride;
                SIZE_T S1 = R1->Stride;
                GLfloat Def0W = R0->DefaultVal[3];
                GLfloat Def1Z = R1->DefaultVal[2];
                GLfloat Def1W = R1->DefaultVal[3];
                BOOL Pos4 = (R0->Size == 4);
                INT Sz1 = R1->Size;

                VbBytes = OutVertCount * 32u;
                VbData = Ps4Gl3EnsureProgVertexScratch(VbBytes);
                if (VbData == NULL)
                    return FALSE;
                {
                    GLfloat *Dst = (GLfloat *)VbData;
                    for (I = 0u; I < OutVertCount; I++, P0 += S0, P1 += S1, Dst += 8)
                    {
                        const GLfloat *P = (const GLfloat *)P0;
                        const GLfloat *Q = (const GLfloat *)P1;
                        Dst[0] = P[0];
                        Dst[1] = P[1];
                        Dst[2] = P[2];
                        Dst[3] = Pos4 ? P[3] : Def0W;
                        Dst[4] = Q[0];
                        Dst[5] = Q[1];
                        Dst[6] = (Sz1 >= 3) ? Q[2] : Def1Z;
                        Dst[7] = (Sz1 >= 4) ? Q[3] : Def1W;
                    }
                }
                DrawCount = OutVertCount;
            }
        }
    }

    /* Standard tightly-packed vertex expansion (all topologies, index types, and divisors). */
    if (Stride > 0u && VbData == NULL)
    {
        ULONG PackCount = OutVertCount;
        ULONG PackBaseOffset = 0u;

        /* If non-indexed native draw uses gl_VertexID with First > 0, keep exact index offset. */
        if (Program->Gcn.Vs.UsesVertexId && OptionalIndices == NULL && IsNativeTopo &&
            First > 0u && First <= 65536u &&
            ((ULONGLONG)(First + OutVertCount) * (ULONGLONG)Stride) <= (16u * 1024u * 1024u))
        {
            PackCount = First + OutVertCount;
            PackBaseOffset = First;
            StartVertex = First;
        }

        if ((ULONGLONG)PackCount * (ULONGLONG)Stride > (32u * 1024u * 1024u))
            return FALSE;

        VbBytes = PackCount * Stride;
        VbData = Ps4Gl3EnsureProgVertexScratch(VbBytes);
        if (VbData == NULL)
            return FALSE;
        if (PackBaseOffset > 0u)
            ZeroMemory(VbData, (SIZE_T)PackBaseOffset * Stride);

        if (IsNativeTopo)
        {
            for (I = 0; I < OutVertCount; I++)
            {
                ULONG Idx;
                if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I, BaseVertex, &Idx) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride,
                                          Idx, InstanceId, VbData + (SIZE_T)(PackBaseOffset + I) * Stride))
                {
                    return FALSE;
                }
            }
        }
        else if (Mode == GL_LINE_LOOP)
        {
            for (I = 0; I < Count; I++)
            {
                ULONG Idx;
                if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I, BaseVertex, &Idx) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride,
                                          Idx, InstanceId, VbData + (SIZE_T)I * Stride))
                {
                    return FALSE;
                }
            }
            CopyMemory(VbData + (SIZE_T)Count * Stride, VbData, Stride);
        }
        else if (Mode == GL_TRIANGLE_FAN || Mode == GL_POLYGON)
        {
            ULONG TriCount = Count - 2u;
            ULONG I0;
            UCHAR V0Buf[GLSL_GCN_MAX_ATTRIBS * 16u];

            if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, 0, BaseVertex, &I0) ||
                !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride,
                                      I0, InstanceId, V0Buf))
            {
                return FALSE;
            }
            for (I = 0; I < TriCount; I++)
            {
                ULONG I1, I2;
                UCHAR *TriDst = VbData + (SIZE_T)(I * 3u) * Stride;
                CopyMemory(TriDst, V0Buf, Stride);
                if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I + 1u, BaseVertex, &I1) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I + 2u, BaseVertex, &I2) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride,
                                          I1, InstanceId, TriDst + Stride) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride,
                                          I2, InstanceId, TriDst + 2u * Stride))
                {
                    return FALSE;
                }
            }
        }
        else if (Mode == GL_QUADS)
        {
            ULONG Q, QCount = Count / 4u;
            UCHAR V0Buf[GLSL_GCN_MAX_ATTRIBS * 16u];
            UCHAR V1Buf[GLSL_GCN_MAX_ATTRIBS * 16u];
            UCHAR V2Buf[GLSL_GCN_MAX_ATTRIBS * 16u];
            UCHAR V3Buf[GLSL_GCN_MAX_ATTRIBS * 16u];

            for (Q = 0; Q < QCount; Q++)
            {
                ULONG I0, I1, I2, I3;
                UCHAR *QDst = VbData + (SIZE_T)(Q * 6u) * Stride;
                if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 4u + 0u, BaseVertex, &I0) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 4u + 1u, BaseVertex, &I1) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 4u + 2u, BaseVertex, &I2) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 4u + 3u, BaseVertex, &I3) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride, I0, InstanceId, V0Buf) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride, I1, InstanceId, V1Buf) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride, I2, InstanceId, V2Buf) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride, I3, InstanceId, V3Buf))
                {
                    return FALSE;
                }
                CopyMemory(QDst + 0u * Stride, V0Buf, Stride);
                CopyMemory(QDst + 1u * Stride, V1Buf, Stride);
                CopyMemory(QDst + 2u * Stride, V2Buf, Stride);
                CopyMemory(QDst + 3u * Stride, V0Buf, Stride);
                CopyMemory(QDst + 4u * Stride, V2Buf, Stride);
                CopyMemory(QDst + 5u * Stride, V3Buf, Stride);
            }
        }
        else /* GL_QUAD_STRIP */
        {
            ULONG Q, QCount = (Count - 2u) / 2u;
            UCHAR V0Buf[GLSL_GCN_MAX_ATTRIBS * 16u];
            UCHAR V1Buf[GLSL_GCN_MAX_ATTRIBS * 16u];
            UCHAR V2Buf[GLSL_GCN_MAX_ATTRIBS * 16u];
            UCHAR V3Buf[GLSL_GCN_MAX_ATTRIBS * 16u];

            for (Q = 0; Q < QCount; Q++)
            {
                ULONG I0, I1, I2, I3;
                UCHAR *QDst = VbData + (SIZE_T)(Q * 6u) * Stride;
                if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 2u + 0u, BaseVertex, &I0) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 2u + 1u, BaseVertex, &I1) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 2u + 2u, BaseVertex, &I2) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Q * 2u + 3u, BaseVertex, &I3) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride, I0, InstanceId, V0Buf) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride, I1, InstanceId, V1Buf) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride, I2, InstanceId, V2Buf) ||
                    !Ps4Gl3PackProgVertex(Resolved, Program->Gcn.Attribs, AttribCount, Stride, I3, InstanceId, V3Buf))
                {
                    return FALSE;
                }
                CopyMemory(QDst + 0u * Stride, V0Buf, Stride);
                CopyMemory(QDst + 1u * Stride, V1Buf, Stride);
                CopyMemory(QDst + 2u * Stride, V3Buf, Stride);
                CopyMemory(QDst + 3u * Stride, V0Buf, Stride);
                CopyMemory(QDst + 4u * Stride, V3Buf, Stride);
                CopyMemory(QDst + 5u * Stride, V2Buf, Stride);
            }
        }
        DrawCount = OutVertCount;
    }

    /* Populate GL built-in matrices / depthRange into CB0 right before upload. */
    Ps4Gl3FillBuiltinUniforms(State, Program);

    ZeroMemory(&Desc, sizeof(Desc));
    Desc.TrackOcclusion = TRUE;
    Desc.ProvokingVertexLast = Input->ProvokingVertexMode == GL_LAST_VERTEX_CONVENTION;
    Desc.ShaderBoHandle = Program->ShaderBoHandle;
    Desc.VsCodeOffset = 0u;
    Desc.VsCodeBytes = Program->Gcn.Vs.CodeBytes;
    Desc.PsCodeOffset = Program->PsCodeOffset;
    Desc.PsCodeBytes = Program->Gcn.Ps.CodeBytes;
    Desc.VsPgmRsrc1 = Program->Gcn.Vs.PgmRsrc1;
    Desc.VsPgmRsrc2 = Program->Gcn.Vs.PgmRsrc2;
    Desc.PsPgmRsrc1 = Program->Gcn.Ps.PgmRsrc1;
    Desc.PsPgmRsrc2 = Program->Gcn.Ps.PgmRsrc2;
    Desc.PsInputEna = Program->Gcn.Ps.PsInputEna;
    Desc.ParamCount = Program->Gcn.Ps.ParamCount;
    for (I = 0; I < Desc.ParamCount && I < PS4_3D_MAX_INTERP_PARAMS; I++)
        Desc.PsInputCntl[I] = Program->Gcn.Ps.PsInputCntl[I];
    Desc.PsUsesKill = (Program->Gcn.Ps.UsesKill != 0u);
    Desc.PsUsesDepthOut = (Program->Gcn.Ps.UsesDepthOut != 0u);
    Desc.PsColorExportMask = Program->Gcn.Ps.ColorExportMask;
    Desc.PsBlend = &Program->Gcn.PsBlend;
    Desc.PsBlendCodeOffset = Program->PsBlendCodeOffset;
    Desc.VsUsesInstancing = (Program->Gcn.Vs.UsesInstanceId != 0u || InstanceId != 0u);

    Desc.Topology = Topology;
    Desc.VertexData = VbData;
    Desc.VertexBytes = VbBytes;
    Desc.VertexStride = Stride;
    Desc.VertexCount = IsIndexed ? 0u : DrawCount;
    Desc.StartVertex = StartVertex;
    Desc.IndexData = IsIndexed ? IbData : NULL;
    Desc.IndexCount = IsIndexed ? DrawCount : 0u;
    Desc.Index32Bit = TRUE;
    Desc.BaseVertex = 0;
    Desc.InstanceCount = 1u;
    Desc.StartInstance = InstanceId;

    Desc.Cb0Data = Program->Cb0Shadow;
    Desc.Cb0Bytes = Program->Gcn.Cb0Bytes;
    Desc.FragCoordParamsOffset = Program->Gcn.FragCoordParamsOffset;
    Desc.VsCbMask = Program->Gcn.Vs.UsedCbMask;
    Desc.PsCbMask = Program->Gcn.Ps.UsedCbMask;

    /* Bind UBOs mapped to CB1..CB3. */
    for (I = 0; I < Program->UboCount; I++)
    {
        ULONG Slot = Program->Ubos[I].CbSlot;
        GLuint Binding = Program->Ubos[I].Binding;
        if (Slot >= 1u && Slot <= 3u && Binding < PS4OGL_GL3_MAX_UBOS)
        {
            const PS4OGL_GL3_UBO_BINDING *Bind = &Input->UboBindings[Binding];
            const PS4OGL_GL3_BUFFER *Buf = Bind->Buffer;
            if (Buf != NULL && Buf->Data != NULL &&
                Bind->Offset >= 0 && (SIZE_T)Bind->Offset < Buf->Size)
            {
                SIZE_T Avail = Buf->Size - (SIZE_T)Bind->Offset;
                SIZE_T UseBytes = (Bind->Size > 0 && (SIZE_T)Bind->Size < Avail)
                    ? (SIZE_T)Bind->Size
                    : Avail;
                if (UseBytes > 65536u)
                    UseBytes = 65536u;
                Desc.UboData[Slot - 1u] = Buf->Data + (SIZE_T)Bind->Offset;
                Desc.UboBytes[Slot - 1u] = (ULONG)UseBytes;
            }
        }
    }

    /* The programmable draw table supplies SRVs to both shader stages. */
    Desc.DrawSrvMask = (Program->Gcn.Vs.UsedSrvMask | Program->Gcn.Ps.UsedSrvMask) &
                       ((1u << PS4_3D_MAX_PS_SRVS) - 1u);
    CopyMemory(Desc.DrawSamplerIndex, Program->Gcn.DrawSamplerIndex, sizeof(Desc.DrawSamplerIndex));
    for (I = 0; I < Program->Gcn.UniformCount; I++)
    {
        const GLSL_GCN_UNIFORM_DESC *Uniform = &Program->Gcn.Uniforms[I];
        GLenum Target;
        ULONG Slot, Element;

        if (Uniform->SamplerSlot < 0)
            continue;
        switch (Uniform->SamplerDim)
        {
            case GLSL_SAMPLER_1D:       Target = GL_TEXTURE_1D; break;
            case GLSL_SAMPLER_2D:
            case GLSL_SAMPLER_2D_RECT:
                if (!CoreProfile)
                    continue;
                Target = Uniform->SamplerDim == GLSL_SAMPLER_2D_RECT ? GL_TEXTURE_RECTANGLE : GL_TEXTURE_2D;
                break;
            case GLSL_SAMPLER_CUBE:
                if (!CoreProfile)
                    continue;
                Target = GL_TEXTURE_CUBE_MAP;
                break;
            case GLSL_SAMPLER_3D:       Target = GL_TEXTURE_3D; break;
            case GLSL_SAMPLER_1D_ARRAY: Target = GL_TEXTURE_1D_ARRAY; break;
            case GLSL_SAMPLER_2D_ARRAY: Target = GL_TEXTURE_2D_ARRAY; break;
            case GLSL_SAMPLER_BUFFER:
            case GLSL_SAMPLER_BUFFER_INT:
            case GLSL_SAMPLER_BUFFER_UINT: Target = GL_TEXTURE_BUFFER; break;
            default:                    continue;
        }
        Slot = (ULONG)Uniform->SamplerSlot;
        for (Element = 0; Element < Uniform->ArraySize && Slot < PS4_3D_MAX_PS_SRVS; Element++, Slot++)
            Desc.SamplerTarget[Slot] = Target;
    }
    for (I = 0; I < PS4_3D_MAX_PS_SRVS; I++)
    {
        GLint Unit;
        if ((Desc.DrawSrvMask & (1u << I)) == 0u)
            continue;
        Unit = Program->SamplerUnits[I];
        if (Unit < 0 || Unit >= PS4OGL_MAX_COMBINED_TEX_UNITS)
            Unit = 0;
        Desc.SamplerTexUnit[I] = (ULONG)Unit;
        if (Desc.SamplerTarget[I] != GL_TEXTURE_BUFFER && Input->BoundSamplers[Unit] != NULL)
        {
            AcquireSRWLockShared(&State->SamplerLock);
            Desc.HasSamplerOverride[I] = TRUE;
            Desc.SamplerOverride[I] = Input->BoundSamplers[Unit]->Params;
            ReleaseSRWLockShared(&State->SamplerLock);
        }
    }

    Desc.HasGl3Blend = TRUE;
    Desc.BlendEqRgb = State->BlendEquationRgb;
    Desc.BlendEqAlpha = State->BlendEquationAlpha;
    Desc.BlendSrcRgb = State->BlendSrcRgb;
    Desc.BlendDstRgb = State->BlendDstRgb;
    Desc.BlendSrcAlpha = State->BlendSrcAlpha;
    Desc.BlendDstAlpha = State->BlendDstAlpha;
    CopyMemory(Desc.BlendColor, State->BlendColor, sizeof(Desc.BlendColor));

    return Ps4OglSubmitGl3ProgDraw(&Desc);
}

static BOOL
Ps4Gl3SubmitIndexedDraw(
    _Inout_ PPS4OGL_GL3_STATE State,
    _Inout_ PPS4OGL_GL3_PROGRAM Program,
    _In_ const PS4OGL_GL3_VAO *Vao,
    _In_ GLenum Mode,
    _In_ ULONG First,
    _In_ ULONG Count,
    _In_opt_ const UCHAR *OptionalIndices,
    _In_ GLenum IndexType,
    _In_ GLint BaseVertex,
    _In_ ULONG InstanceId)
{
    static const GLfloat DefaultPos[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    static const GLfloat DefaultCol[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    static const GLfloat DefaultTex[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    PS4GL3_RESOLVED_ATTRIB PosAttr;
    PS4GL3_RESOLVED_ATTRIB ColAttr;
    PS4GL3_RESOLVED_ATTRIB TexAttr;
    const PS4GL3_RESOLVED_ATTRIB *TexAttrPtr = NULL;
    GLfloat Mvp[16];
    BOOL UseMvp = FALSE;
    BOOL GpuMvpActive = FALSE;
    BOOL SkipCpuMvp;
    BOOL Textured = Program->IsTextured;
    ULONG TexUnit = 0;
    PPS4OGL_FBO_STATE FboState;
    BOOL FboBound;
    BOOL UseDrawEx;
    BOOL DirectDrawEx = FALSE;
    PS4OGL_GL3_DRAW_EX_TOKEN DrawExToken;
    ULONG ExtraFlags = 0;
    ULONG NeededVerts = 0;
    PPS4GPU_VERTEX OutBuf;
    ULONG OutVerts = 0;
    ULONG I;

    /* Fast path: full programmable AMD GCN 1.1 hardware execution (all GLSL shaders + all primitives). */
    if (Program->GcnCompiled)
    {
        const LONGLONG Started = Ps4OglStatsDrawBegin();
        const BOOL Submitted =
            Ps4Gl3TrySubmitProgDraw(State, Program, Vao, Mode, First, Count,
                                    OptionalIndices, IndexType, BaseVertex, InstanceId);

        Ps4OglStatsDrawEnd(Started);
        if (Submitted)
            return TRUE;
    }

    {
        PPS4OGL_GL3_QUERY Occlusion = Ps4Gl3GetActiveOcclusionQuery();
        if (Occlusion != NULL && Occlusion->Error == GL_NO_ERROR)
        {
            Occlusion->Error = GL_INVALID_OPERATION;
            Ps4Gl3SetError(State, Occlusion->Error, "draw during occlusion query");
        }
    }

    FboState = Ps4OglGetCurrentFboState();
    if (Ps4OglFboDrawsFrontAndBack(FboState))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "draw to front and back");
        return TRUE;
    }

    if (Count < 3u || Program->PosLocation < 0)
        return FALSE;

    FboBound = (FboState != NULL && Ps4OglFboGetDrawBinding(FboState) != 0);

    if (Textured && Program->SamplerUniformIdx >= 0 &&
        (ULONG)Program->SamplerUniformIdx < Program->UniformCount)
    {
        GLint Unit = Program->Uniforms[Program->SamplerUniformIdx].IntVal[0];
        if (Unit >= 0 && Unit < PS4OGL_MAX_COMBINED_TEX_UNITS)
            TexUnit = (ULONG)Unit;
    }

    /* Native hardware EX2 handles FBOs, textures, triangle strips, and default-FB
     * scissor/viewport/colormask/blend states without falling back to CPU. */
    UseDrawEx = (Textured || FboBound || Mode == GL_TRIANGLE_STRIP ||
                 Ps4OglDefaultFbNeedsDrawEx());

    switch (Mode)
    {
        case GL_TRIANGLES:
        {
            ULONG TriCount = Count / 3u;
            if (TriCount == 0)
                return FALSE;
            NeededVerts = TriCount * 3u;
            break;
        }
        case GL_TRIANGLE_STRIP:
        {
            NeededVerts = Count;
            ExtraFlags = PS4GPU_DRAW_FLAG_TRIANGLE_STRIP;
            break;
        }
        case GL_TRIANGLE_FAN:
        {
            ULONG TriCount = Count - 2u;
            if (TriCount > (0xFFFFFFFFu / 3u))
                return FALSE;
            NeededVerts = TriCount * 3u;
            break;
        }
        case GL_QUADS:
        {
            ULONG QuadCount = Count / 4u;
            if (QuadCount == 0 || QuadCount > (0xFFFFFFFFu / 6u))
                return FALSE;
            NeededVerts = QuadCount * 6u;
            break;
        }
        default:
            return FALSE;
    }

    /* Resolve position, color, and texcoord attribute bindings + VBO pointers ONCE per draw. */
    if (!Ps4Gl3ResolveAttrib(Vao, Program->PosLocation, DefaultPos, &PosAttr))
        return FALSE;

    ZeroMemory(&ColAttr, sizeof(ColAttr));
    CopyMemory(ColAttr.DefaultVal, DefaultCol, sizeof(DefaultCol));
    if (Program->TexturedOnly)
    {
        ColAttr.IsArray = FALSE;
        CopyMemory(ColAttr.ConstVal, DefaultCol, sizeof(DefaultCol));
    }
    else if (Program->ColorLocation >= 0 &&
             Program->ColorLocation < PS4OGL_GL3_MAX_ATTRIBS &&
             Vao->Attribs[Program->ColorLocation].Enabled)
    {
        if (!Ps4Gl3ResolveAttrib(Vao, Program->ColorLocation, DefaultCol, &ColAttr))
        {
            ColAttr.IsArray = FALSE;
            CopyMemory(ColAttr.ConstVal, DefaultCol, sizeof(DefaultCol));
        }
    }
    else if (Program->ColorUniformIdx >= 0 &&
             (ULONG)Program->ColorUniformIdx < Program->UniformCount)
    {
        ColAttr.IsArray = FALSE;
        CopyMemory(ColAttr.ConstVal, Program->Uniforms[Program->ColorUniformIdx].FloatVal, sizeof(ColAttr.ConstVal));
    }
    else if (Program->HasFragConstColor)
    {
        ColAttr.IsArray = FALSE;
        CopyMemory(ColAttr.ConstVal, Program->FragConstColor, sizeof(ColAttr.ConstVal));
    }
    else if (Program->ColorLocation >= 0 && Program->ColorLocation < PS4OGL_GL3_MAX_ATTRIBS)
    {
        PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
        ColAttr.IsArray = FALSE;
        CopyMemory(ColAttr.ConstVal, Input->GenericAttribs[Program->ColorLocation], sizeof(ColAttr.ConstVal));
    }
    else
    {
        ColAttr.IsArray = FALSE;
        CopyMemory(ColAttr.ConstVal, DefaultCol, sizeof(DefaultCol));
    }

    if (Program->SwapColorRB && !Program->TexturedOnly)
    {
        if (ColAttr.IsArray)
        {
            ColAttr.IsBgra = !ColAttr.IsBgra;
        }
        else
        {
            GLfloat Tmp = ColAttr.ConstVal[0];
            ColAttr.ConstVal[0] = ColAttr.ConstVal[2];
            ColAttr.ConstVal[2] = Tmp;
        }
    }

    if (Textured && Program->TexCoordLocation >= 0)
    {
        if (Ps4Gl3ResolveAttrib(Vao, Program->TexCoordLocation, DefaultTex, &TexAttr))
            TexAttrPtr = &TexAttr;
    }

    Ps4Gl3ComputeProgramMvp(Program, Mvp, &UseMvp);

    /* Built-in GCN 1.1 WDDM D3DKMTRender fast paths when GLSL->GCN did not compile the
     * program (e.g. legacy WineD3D FFP D3D7-9 / DDraw blitter fallback). Avoids legacy
     * DRAW_BO_EX2 escapes and 48-byte PS4GPU_VERTEX expansion. */
    if (OptionalIndices == NULL &&
        BaseVertex == 0 &&
        PosAttr.IsArray &&
        PosAttr.Divisor == 0 &&
        PosAttr.Type == GL_FLOAT &&
        (Mode == GL_TRIANGLES || Mode == GL_TRIANGLE_STRIP))
    {
        SIZE_T LastIdx = (SIZE_T)First + (SIZE_T)NeededVerts - 1u;
        BOOL PosInBounds = (!PosAttr.HasBounds || LastIdx <= PosAttr.MaxIndex);
        BOOL ColOk = (!ColAttr.IsArray || (ColAttr.Divisor == 0 && (!ColAttr.HasBounds || LastIdx <= ColAttr.MaxIndex)));
        BOOL TexOk = (TexAttrPtr == NULL || !TexAttrPtr->IsArray ||
                      (TexAttrPtr->Divisor == 0 && (!TexAttrPtr->HasBounds || LastIdx <= TexAttrPtr->MaxIndex)));

        if (PosInBounds && ColOk && TexOk)
        {
            const UCHAR *PosBase = PosAttr.Base + (SIZE_T)First * PosAttr.Stride;
            ULONG BuiltinTopo = (Mode == GL_TRIANGLE_STRIP) ? PS4_3D_TOPO_TRISTRIP : PS4_3D_TOPO_TRILIST;
            PS4OGL_GL3_BLEND_DESC BlendDesc;

            BlendDesc.BlendEqRgb = State->BlendEquationRgb;
            BlendDesc.BlendEqAlpha = State->BlendEquationAlpha;
            BlendDesc.BlendSrcRgb = State->BlendSrcRgb;
            BlendDesc.BlendDstRgb = State->BlendDstRgb;
            BlendDesc.BlendSrcAlpha = State->BlendSrcAlpha;
            BlendDesc.BlendDstAlpha = State->BlendDstAlpha;
            CopyMemory(BlendDesc.BlendColor, State->BlendColor, sizeof(BlendDesc.BlendColor));

            /* WDDM Fast Path A: Untextured float4 pos + float4 RGBA color. */
            if (!Textured &&
                !Program->IsFfpTransformed &&
                !Program->ForcePosWOne &&
                PosAttr.Size == 4 &&
                ColAttr.IsArray &&
                ColAttr.Type == GL_FLOAT &&
                ColAttr.Size == 4 &&
                !ColAttr.IsBgra &&
                (ULONGLONG)NeededVerts * 32ULL <= (32ULL * 1024ULL * 1024ULL))
            {
                const UCHAR *ColBase = ColAttr.Base + (SIZE_T)First * ColAttr.Stride;
                if (PosAttr.Stride == 32u && ColAttr.Stride == 32u && ColBase == PosBase + 16u)
                {
                    if (Ps4OglSubmitBuiltinColorDraw(BuiltinTopo, UseMvp ? Mvp : NULL,
                                                     PosBase, NeededVerts, &BlendDesc))
                    {
                        return TRUE;
                    }
                }
                else
                {
                    UCHAR *Scratch = Ps4Gl3EnsureProgVertexScratch(NeededVerts * 32u);
                    if (Scratch != NULL)
                    {
                        const UCHAR *PosPtr = PosBase;
                        const UCHAR *ColPtr = ColBase;
                        GLfloat *Dst = (GLfloat *)Scratch;
                        for (I = 0u; I < NeededVerts; I++, PosPtr += PosAttr.Stride, ColPtr += ColAttr.Stride, Dst += 8)
                        {
                            const GLfloat *P = (const GLfloat *)PosPtr;
                            const GLfloat *C = (const GLfloat *)ColPtr;
                            Dst[0] = P[0]; Dst[1] = P[1]; Dst[2] = P[2]; Dst[3] = P[3];
                            Dst[4] = C[0]; Dst[5] = C[1]; Dst[6] = C[2]; Dst[7] = C[3];
                        }
                        if (Ps4OglSubmitBuiltinColorDraw(BuiltinTopo, UseMvp ? Mvp : NULL,
                                                         Scratch, NeededVerts, &BlendDesc))
                        {
                            return TRUE;
                        }
                    }
                }
            }

            /* WDDM Fast Path B: Untextured float3/4 pos + BGRA/RGBA ubyte4 diffuse (D3D7/8/9 FFP). */
            if (!Textured &&
                (PosAttr.Size == 3 || PosAttr.Size == 4) &&
                ColAttr.IsArray &&
                ColAttr.Type == GL_UNSIGNED_BYTE &&
                ColAttr.Size == 4 &&
                ColAttr.Normalized &&
                (ULONGLONG)NeededVerts * 32ULL <= (32ULL * 1024ULL * 1024ULL))
            {
                UCHAR *Scratch = Ps4Gl3EnsureProgVertexScratch(NeededVerts * 32u);
                if (Scratch != NULL)
                {
                    const GLfloat *U8 = Ps4Gl3GetU8ToF32Lut();
                    const UCHAR *PosPtr = PosBase;
                    const UCHAR *ColPtr = ColAttr.Base + (SIZE_T)First * ColAttr.Stride;
                    SIZE_T PosStride = PosAttr.Stride;
                    SIZE_T ColStride = ColAttr.Stride;
                    BOOL FfpXform = Program->IsFfpTransformed;
                    BOOL ForceW1 = Program->ForcePosWOne;
                    BOOL Pos4 = (PosAttr.Size == 4);
                    BOOL Bgra = (ColAttr.IsBgra != 0);
                    GLfloat *Dst = (GLfloat *)Scratch;

                    for (I = 0u; I < NeededVerts; I++, PosPtr += PosStride, ColPtr += ColStride, Dst += 8)
                    {
                        const GLfloat *P = (const GLfloat *)PosPtr;
                        GLfloat X = P[0];
                        GLfloat Y = P[1];
                        GLfloat Z = P[2];
                        GLfloat W = Pos4 ? P[3] : 1.0f;

                        if (FfpXform)
                        {
                            if (W == 0.0f || W == 1.0f)
                            {
                                W = 1.0f;
                            }
                            else
                            {
                                GLfloat InvW = 1.0f / W;
                                X *= InvW;
                                Y *= InvW;
                                Z *= InvW;
                                W = InvW;
                            }
                        }
                        else if (ForceW1)
                        {
                            W = 1.0f;
                        }

                        Dst[0] = X;
                        Dst[1] = Y;
                        Dst[2] = Z;
                        Dst[3] = W;
                        if (Bgra)
                        {
                            Dst[4] = U8[ColPtr[2]];
                            Dst[5] = U8[ColPtr[1]];
                            Dst[6] = U8[ColPtr[0]];
                            Dst[7] = U8[ColPtr[3]];
                        }
                        else
                        {
                            Dst[4] = U8[ColPtr[0]];
                            Dst[5] = U8[ColPtr[1]];
                            Dst[6] = U8[ColPtr[2]];
                            Dst[7] = U8[ColPtr[3]];
                        }
                    }

                    if (Ps4OglSubmitBuiltinColorDraw(BuiltinTopo, UseMvp ? Mvp : NULL,
                                                     Scratch, NeededVerts, &BlendDesc))
                    {
                        return TRUE;
                    }
                }
            }

            /* WDDM Fast Path C: Textured blitter (float2/3/4 pos + float2/3 texcoord, DDraw/blits). */
            if (Textured &&
                Program->TexturedOnly &&
                !Program->IsFfpTransformed &&
                TexAttrPtr != NULL &&
                TexAttrPtr->IsArray &&
                TexAttrPtr->Type == GL_FLOAT &&
                TexAttrPtr->Size >= 2 &&
                (ULONGLONG)NeededVerts * 48ULL <= (32ULL * 1024ULL * 1024ULL))
            {
                UCHAR *Scratch = Ps4Gl3EnsureProgVertexScratch(NeededVerts * 48u);
                if (Scratch != NULL)
                {
                    const UCHAR *PosPtr = PosBase;
                    const UCHAR *TexPtr = TexAttrPtr->Base + (SIZE_T)First * TexAttrPtr->Stride;
                    SIZE_T PosStride = PosAttr.Stride;
                    SIZE_T TexStride = TexAttrPtr->Stride;
                    GLfloat *Dst = (GLfloat *)Scratch;

                    for (I = 0u; I < NeededVerts; I++, PosPtr += PosStride, TexPtr += TexStride, Dst += 12)
                    {
                        const GLfloat *P = (const GLfloat *)PosPtr;
                        const GLfloat *T = (const GLfloat *)TexPtr;
                        Dst[0] = P[0];
                        Dst[1] = (PosAttr.Size >= 2) ? P[1] : 0.0f;
                        Dst[2] = (PosAttr.Size >= 3) ? P[2] : 0.0f;
                        Dst[3] = (!Program->ForcePosWOne && PosAttr.Size == 4) ? P[3] : 1.0f;
                        Dst[4] = 1.0f;
                        Dst[5] = 1.0f;
                        Dst[6] = 1.0f;
                        Dst[7] = 1.0f;
                        Dst[8] = T[0];
                        Dst[9] = T[1];
                        Dst[10] = 0.0f;
                        Dst[11] = 1.0f;
                    }

                    if (Ps4OglSubmitBuiltinTexDraw(BuiltinTopo, UseMvp ? Mvp : NULL,
                                                   TexUnit, Scratch, NeededVerts, &BlendDesc))
                    {
                        return TRUE;
                    }
                }
            }
        }
    }

    if (UseDrawEx)
    {
        ZeroMemory(&DrawExToken, sizeof(DrawExToken));
        OutBuf = Ps4OglBeginGl3DrawEx(NeededVerts, UseMvp ? Mvp : NULL,
                                      Textured, TexUnit, ExtraFlags, &DrawExToken);
        if (DrawExToken.NoOp)
            return TRUE;
        if (OutBuf != NULL)
        {
            DirectDrawEx = TRUE;
        }
        else
        {
            OutBuf = Ps4Gl3EnsureDrawScratch(NeededVerts);
            if (OutBuf == NULL)
                return FALSE;
        }
        SkipCpuMvp = TRUE;
    }
    else
    {
        OutBuf = Ps4OglBeginClipVerticesEx(NeededVerts, UseMvp ? Mvp : NULL, &GpuMvpActive);
        if (OutBuf == NULL)
            return FALSE;
        SkipCpuMvp = (!UseMvp || GpuMvpActive);
    }

    /* Fast-path non-indexed packing for GL_TRIANGLES and native GL_TRIANGLE_STRIP. */
    if (OptionalIndices == NULL &&
        BaseVertex == 0 &&
        SkipCpuMvp &&
        PosAttr.IsArray &&
        PosAttr.Divisor == 0 &&
        PosAttr.Type == GL_FLOAT &&
        (Mode == GL_TRIANGLES || Mode == GL_TRIANGLE_STRIP))
    {
        SIZE_T LastIdx = (SIZE_T)First + (SIZE_T)NeededVerts - 1u;
        BOOL PosInBounds = (!PosAttr.HasBounds || LastIdx <= PosAttr.MaxIndex);
        BOOL ColOk = (!ColAttr.IsArray || (ColAttr.Divisor == 0 && (!ColAttr.HasBounds || LastIdx <= ColAttr.MaxIndex)));
        BOOL TexOk = (TexAttrPtr == NULL || !TexAttrPtr->IsArray ||
                      (TexAttrPtr->Divisor == 0 && (!TexAttrPtr->HasBounds || LastIdx <= TexAttrPtr->MaxIndex)));

        if (PosInBounds && ColOk && TexOk)
        {
            const UCHAR *PosBase = PosAttr.Base + (SIZE_T)First * PosAttr.Stride;

            /* Fast Path A: Untextured tight float4 pos + float4 RGBA color (gltest, SM4 d3dtest10/11). */
            if (!Textured &&
                !Program->IsFfpTransformed &&
                !Program->ForcePosWOne &&
                PosAttr.Size == 4 &&
                ColAttr.IsArray &&
                ColAttr.Type == GL_FLOAT &&
                ColAttr.Size == 4 &&
                !ColAttr.IsBgra)
            {
                const UCHAR *PosPtr = PosBase;
                const UCHAR *ColPtr = ColAttr.Base + (SIZE_T)First * ColAttr.Stride;
                SIZE_T PosStride = PosAttr.Stride;
                SIZE_T ColStride = ColAttr.Stride;

                for (I = 0; I < NeededVerts; I++)
                {
                    const GLfloat *P = (const GLfloat *)PosPtr;
                    const GLfloat *C = (const GLfloat *)ColPtr;
                    PPS4GPU_VERTEX Dst = &OutBuf[I];
                    Dst->X = P[0];
                    Dst->Y = P[1];
                    Dst->Z = P[2];
                    Dst->W = P[3];
                    Dst->R = C[0];
                    Dst->G = C[1];
                    Dst->B = C[2];
                    Dst->A = C[3];
                    Dst->U = 0.0f;
                    Dst->V = 0.0f;
                    Dst->Pad0 = 0;
                    Dst->Pad1 = 0;
                    PosPtr += PosStride;
                    ColPtr += ColStride;
                }
                if (DirectDrawEx)
                    return Ps4OglCommitGl3DrawEx(&DrawExToken, NeededVerts);
                return UseDrawEx
                    ? Ps4Gl3SubmitDrawExOrFallback(OutBuf, NeededVerts, UseMvp ? Mvp : NULL, FALSE, 0, ExtraFlags, FboBound)
                    : Ps4OglCommitClipVerticesEx(NeededVerts);
            }

            /* Fast Path B: Untextured float3/4 pos + BGRA ubyte4 normalized diffuse (d3dtest7/8/9 FFP). */
            if (!Textured &&
                (PosAttr.Size == 3 || PosAttr.Size == 4) &&
                ColAttr.IsArray &&
                ColAttr.Type == GL_UNSIGNED_BYTE &&
                ColAttr.Size == 4 &&
                ColAttr.Normalized &&
                ColAttr.IsBgra)
            {
                const UCHAR *PosPtr = PosBase;
                const UCHAR *ColPtr = ColAttr.Base + (SIZE_T)First * ColAttr.Stride;
                SIZE_T PosStride = PosAttr.Stride;
                SIZE_T ColStride = ColAttr.Stride;
                BOOL FfpXform = Program->IsFfpTransformed;
                BOOL ForceW1 = Program->ForcePosWOne;

                for (I = 0; I < NeededVerts; I++)
                {
                    const GLfloat *P = (const GLfloat *)PosPtr;
                    PPS4GPU_VERTEX Dst = &OutBuf[I];
                    GLfloat X = P[0];
                    GLfloat Y = P[1];
                    GLfloat Z = P[2];
                    GLfloat W = (PosAttr.Size == 4) ? P[3] : 1.0f;

                    if (FfpXform)
                    {
                        if (W == 0.0f || W == 1.0f)
                        {
                            W = 1.0f;
                        }
                        else
                        {
                            GLfloat InvW = 1.0f / W;
                            X *= InvW;
                            Y *= InvW;
                            Z *= InvW;
                            W = InvW;
                        }
                    }
                    else if (ForceW1)
                    {
                        W = 1.0f;
                    }

                    Dst->X = X;
                    Dst->Y = Y;
                    Dst->Z = Z;
                    Dst->W = W;
                    Dst->R = (GLfloat)ColPtr[2] * (1.0f / 255.0f);
                    Dst->G = (GLfloat)ColPtr[1] * (1.0f / 255.0f);
                    Dst->B = (GLfloat)ColPtr[0] * (1.0f / 255.0f);
                    Dst->A = (GLfloat)ColPtr[3] * (1.0f / 255.0f);
                    Dst->U = 0.0f;
                    Dst->V = 0.0f;
                    Dst->Pad0 = 0;
                    Dst->Pad1 = 0;
                    PosPtr += PosStride;
                    ColPtr += ColStride;
                }
                if (DirectDrawEx)
                    return Ps4OglCommitGl3DrawEx(&DrawExToken, NeededVerts);
                return UseDrawEx
                    ? Ps4Gl3SubmitDrawExOrFallback(OutBuf, NeededVerts, UseMvp ? Mvp : NULL, FALSE, 0, ExtraFlags, FboBound)
                    : Ps4OglCommitClipVerticesEx(NeededVerts);
            }

            /* Fast Path C: Textured blitter (float2/3/4 pos + float2/3 texcoord, TexturedOnly). */
            if (Textured &&
                Program->TexturedOnly &&
                !Program->IsFfpTransformed &&
                TexAttrPtr != NULL &&
                TexAttrPtr->IsArray &&
                TexAttrPtr->Type == GL_FLOAT &&
                TexAttrPtr->Size >= 2)
            {
                const UCHAR *PosPtr = PosBase;
                const UCHAR *TexPtr = TexAttrPtr->Base + (SIZE_T)First * TexAttrPtr->Stride;
                SIZE_T PosStride = PosAttr.Stride;
                SIZE_T TexStride = TexAttrPtr->Stride;

                for (I = 0; I < NeededVerts; I++)
                {
                    const GLfloat *P = (const GLfloat *)PosPtr;
                    const GLfloat *T = (const GLfloat *)TexPtr;
                    PPS4GPU_VERTEX Dst = &OutBuf[I];
                    Dst->X = P[0];
                    Dst->Y = (PosAttr.Size >= 2) ? P[1] : 0.0f;
                    Dst->Z = (PosAttr.Size >= 3) ? P[2] : 0.0f;
                    Dst->W = (!Program->ForcePosWOne && PosAttr.Size == 4) ? P[3] : 1.0f;
                    Dst->R = 1.0f;
                    Dst->G = 1.0f;
                    Dst->B = 1.0f;
                    Dst->A = 1.0f;
                    Dst->U = T[0];
                    Dst->V = T[1];
                    Dst->Pad0 = 0;
                    Dst->Pad1 = 0;
                    PosPtr += PosStride;
                    TexPtr += TexStride;
                }
                if (DirectDrawEx)
                    return Ps4OglCommitGl3DrawEx(&DrawExToken, NeededVerts);
                return Ps4OglSubmitGl3DrawEx(OutBuf, NeededVerts, UseMvp ? Mvp : NULL, TRUE, TexUnit, ExtraFlags);
            }

            /* Fast Path D: Untextured float2/3/4 pos + float3/4/const color (draw_test_quad, etc.). */
            if (!Textured &&
                !Program->IsFfpTransformed &&
                (!ColAttr.IsArray || (ColAttr.Type == GL_FLOAT && !ColAttr.IsBgra)))
            {
                const UCHAR *PosPtr = PosBase;
                const UCHAR *ColPtr = ColAttr.IsArray ? (ColAttr.Base + (SIZE_T)First * ColAttr.Stride) : NULL;
                for (I = 0; I < NeededVerts; I++)
                {
                    Ps4Gl3FillFastVert(&OutBuf[I],
                                       PosPtr, PosAttr.Size, Program->ForcePosWOne,
                                       ColPtr, ColAttr.Size,
                                       ColAttr.ConstVal);
                    PosPtr += PosAttr.Stride;
                    if (ColPtr != NULL)
                        ColPtr += ColAttr.Stride;
                }
                if (DirectDrawEx)
                    return Ps4OglCommitGl3DrawEx(&DrawExToken, NeededVerts);
                return UseDrawEx
                    ? Ps4Gl3SubmitDrawExOrFallback(OutBuf, NeededVerts, UseMvp ? Mvp : NULL, FALSE, 0, ExtraFlags, FboBound)
                    : Ps4OglCommitClipVerticesEx(NeededVerts);
            }
        }
    }

    switch (Mode)
    {
        case GL_TRIANGLES:
        case GL_TRIANGLE_STRIP:
        {
            for (I = 0; I < NeededVerts; I++)
            {
                ULONG Idx;
                if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I, BaseVertex, &Idx) ||
                    !Ps4Gl3BuildResolvedVertex(&PosAttr, &ColAttr, TexAttrPtr, Program, Mvp, SkipCpuMvp,
                                               Idx, InstanceId, &OutBuf[I]))
                {
                    if (DirectDrawEx)
                        Ps4OglCommitGl3DrawEx(&DrawExToken, 0);
                    else if (!UseDrawEx)
                        Ps4OglCommitClipVerticesEx(0);
                    return FALSE;
                }
            }
            OutVerts = NeededVerts;
            break;
        }
        case GL_TRIANGLE_FAN:
        {
            ULONG TriCount = Count - 2u;
            ULONG BaseIdx;
            PS4GPU_VERTEX V0;
            if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, 0, BaseVertex, &BaseIdx) ||
                !Ps4Gl3BuildResolvedVertex(&PosAttr, &ColAttr, TexAttrPtr, Program, Mvp, SkipCpuMvp,
                                           BaseIdx, InstanceId, &V0))
            {
                if (DirectDrawEx)
                    Ps4OglCommitGl3DrawEx(&DrawExToken, 0);
                else if (!UseDrawEx)
                    Ps4OglCommitClipVerticesEx(0);
                return FALSE;
            }
            for (I = 0; I < TriCount; I++)
            {
                ULONG I1, I2;
                OutBuf[OutVerts + 0] = V0;
                if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I + 1u, BaseVertex, &I1) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, I + 2u, BaseVertex, &I2) ||
                    !Ps4Gl3BuildResolvedVertex(&PosAttr, &ColAttr, TexAttrPtr, Program, Mvp, SkipCpuMvp,
                                               I1, InstanceId, &OutBuf[OutVerts + 1]) ||
                    !Ps4Gl3BuildResolvedVertex(&PosAttr, &ColAttr, TexAttrPtr, Program, Mvp, SkipCpuMvp,
                                               I2, InstanceId, &OutBuf[OutVerts + 2]))
                {
                    if (DirectDrawEx)
                        Ps4OglCommitGl3DrawEx(&DrawExToken, 0);
                    else if (!UseDrawEx)
                        Ps4OglCommitClipVerticesEx(0);
                    return FALSE;
                }
                OutVerts += 3u;
            }
            break;
        }
        case GL_QUADS:
        {
            ULONG QuadCount = Count / 4u;
            for (I = 0; I < QuadCount; I++)
            {
                ULONG Base = I * 4u;
                ULONG I0, I1, I2, I3;
                PS4GPU_VERTEX V0, V1, V2, V3;
                if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Base + 0u, BaseVertex, &I0) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Base + 1u, BaseVertex, &I1) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Base + 2u, BaseVertex, &I2) ||
                    !Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Base + 3u, BaseVertex, &I3) ||
                    !Ps4Gl3BuildResolvedVertex(&PosAttr, &ColAttr, TexAttrPtr, Program, Mvp, SkipCpuMvp,
                                               I0, InstanceId, &V0) ||
                    !Ps4Gl3BuildResolvedVertex(&PosAttr, &ColAttr, TexAttrPtr, Program, Mvp, SkipCpuMvp,
                                               I1, InstanceId, &V1) ||
                    !Ps4Gl3BuildResolvedVertex(&PosAttr, &ColAttr, TexAttrPtr, Program, Mvp, SkipCpuMvp,
                                               I2, InstanceId, &V2) ||
                    !Ps4Gl3BuildResolvedVertex(&PosAttr, &ColAttr, TexAttrPtr, Program, Mvp, SkipCpuMvp,
                                               I3, InstanceId, &V3))
                {
                    if (DirectDrawEx)
                        Ps4OglCommitGl3DrawEx(&DrawExToken, 0);
                    else if (!UseDrawEx)
                        Ps4OglCommitClipVerticesEx(0);
                    return FALSE;
                }
                OutBuf[OutVerts + 0] = V0;
                OutBuf[OutVerts + 1] = V1;
                OutBuf[OutVerts + 2] = V2;
                OutBuf[OutVerts + 3] = V0;
                OutBuf[OutVerts + 4] = V2;
                OutBuf[OutVerts + 5] = V3;
                OutVerts += 6u;
            }
            break;
        }
        default:
            if (DirectDrawEx)
                Ps4OglCommitGl3DrawEx(&DrawExToken, 0);
            else if (!UseDrawEx)
                Ps4OglCommitClipVerticesEx(0);
            return FALSE;
    }

    if (DirectDrawEx)
        return Ps4OglCommitGl3DrawEx(&DrawExToken, OutVerts);
    if (UseDrawEx)
        return Ps4Gl3SubmitDrawExOrFallback(OutBuf, OutVerts, UseMvp ? Mvp : NULL, Textured, TexUnit, ExtraFlags, FboBound);
    return Ps4OglCommitClipVerticesEx(OutVerts);
}

VOID
Ps4OglGl3SetKmtDevice(
    _In_opt_ PPS4OGL_GL3_STATE State,
    _In_opt_ PVOID KmtDevice)
{
    if (State != NULL)
        State->KmtDevice = KmtDevice;
}

PPS4OGL_GL3_STATE
Ps4OglGl3CreateState(
    _In_ BOOL CoreProfile)
{
    PPS4OGL_GL3_STATE State;

    State = (PPS4OGL_GL3_STATE)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*State));
    if (State == NULL)
        return NULL;

    State->CoreProfile = CoreProfile;
    State->NextBufferId = 1;
    InitializeSRWLock(&State->BufferLock);
    InitializeSRWLock(&State->ProgramLock);
    InitializeSRWLock(&State->SamplerLock);
    State->NextSamplerId = 1;
    InitializeSRWLock(&State->SyncLock);
    State->BlendEquationRgb = GL_FUNC_ADD;
    State->BlendEquationAlpha = GL_FUNC_ADD;
    State->BlendSrcRgb = GL_ONE;
    State->BlendDstRgb = GL_ZERO;
    State->BlendSrcAlpha = GL_ONE;
    State->BlendDstAlpha = GL_ZERO;
    State->ClampReadColor = GL_FIXED_ONLY;
    State->SampleMask = ~0u;

    return State;
}

VOID
Ps4OglGl3DestroyState(
    _In_opt_ PPS4OGL_GL3_STATE State)
{
    ULONG I;

    if (State == NULL)
        return;

    for (I = 0; I < State->BufferCount; I++)
        Ps4Gl3ReleaseBuffer(State->Buffers[I]);
    if (State->Buffers != NULL)
        HeapFree(GetProcessHeap(), 0, State->Buffers);

    for (I = 0; I < State->ShaderCount; I++)
        Ps4Gl3FreeShaderSources(&State->Shaders[I]);
    if (State->Shaders != NULL)
        HeapFree(GetProcessHeap(), 0, State->Shaders);

    for (I = 0; I < State->ProgramCount; I++)
        Ps4Gl3FreeProgram(State, State->Programs[I]);
    if (State->Programs != NULL)
        HeapFree(GetProcessHeap(), 0, State->Programs);

    for (I = 0; I < State->SamplerCount; I++)
        Ps4Gl3ReleaseSampler(State->Samplers[I]);
    if (State->Samplers != NULL)
        HeapFree(GetProcessHeap(), 0, State->Samplers);

    if (State->Syncs != NULL)
        HeapFree(GetProcessHeap(), 0, State->Syncs);

    HeapFree(GetProcessHeap(), 0, State);
}

PPS4OGL_GL3_INPUT_STATE
Ps4OglGl3CreateInputState(VOID)
{
    PPS4OGL_GL3_INPUT_STATE Input;
    ULONG I;
    Input = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Input));
    if (Input == NULL)
        return NULL;
    Input->NextVaoId = 1;
    Input->NextQueryId = 1;
    Input->ProvokingVertexMode = GL_LAST_VERTEX_CONVENTION;
    Ps4Gl3InitVaoDefaults(&Input->DefaultVao, 0);
    for (I = 0; I < PS4OGL_GL3_MAX_ATTRIBS; ++I)
        Input->GenericAttribs[I][3] = 1.0f;
    return Input;
}

VOID
Ps4OglGl3DestroyInputState(
    _In_opt_ PPS4OGL_GL3_STATE State,
    _In_opt_ PPS4OGL_GL3_INPUT_STATE Input)
{
    ULONG I;
    if (Input == NULL)
        return;
    Ps4OglGl3UnbindProgram(State, Input);
    Ps4OglGl3UnbindSamplers(Input);
    Ps4Gl3UnbindContextBuffers(Input, NULL);
    Ps4Gl3UnbindVaoBuffers(&Input->DefaultVao, NULL);
    for (I = 0; I < Input->VaoCount; ++I)
        Ps4Gl3UnbindVaoBuffers(&Input->Vaos[I], NULL);
    if (Input->Vaos != NULL)
        HeapFree(GetProcessHeap(), 0, Input->Vaos);
    for (I = 0; I < Input->QueryCount; ++I)
        Ps4Gl3ReleaseOcclusionBo(&Input->Queries[I]);
    if (Input->Queries != NULL)
        HeapFree(GetProcessHeap(), 0, Input->Queries);
    if (Input->DrawScratch != NULL)
        HeapFree(GetProcessHeap(), 0, Input->DrawScratch);
    if (Input->ProgVertexScratch != NULL)
        HeapFree(GetProcessHeap(), 0, Input->ProgVertexScratch);
    if (Input->ProgIndexScratch != NULL)
        HeapFree(GetProcessHeap(), 0, Input->ProgIndexScratch);
    HeapFree(GetProcessHeap(), 0, Input);
}

VOID
Ps4OglGl3UnbindSamplers(_Inout_ PPS4OGL_GL3_INPUT_STATE Input)
{
    ULONG I;
    for (I = 0u; I < ARRAYSIZE(Input->BoundSamplers); ++I)
    {
        Ps4Gl3ReleaseSampler(Input->BoundSamplers[I]);
        Input->BoundSamplers[I] = NULL;
    }
}

VOID
Ps4OglGl3UnbindProgram(
    _In_opt_ PPS4OGL_GL3_STATE State,
    _In_opt_ PPS4OGL_GL3_INPUT_STATE Input)
{
    if (State == NULL || Input == NULL || Input->Program == NULL)
        return;
    AcquireSRWLockExclusive(&State->ProgramLock);
    Ps4Gl3SetProgramBindingLocked(State, Input, NULL);
    ReleaseSRWLockExclusive(&State->ProgramLock);
}

BOOL
Ps4OglGl3IsPboBound(
    _In_opt_ PPS4OGL_GL3_INPUT_STATE Input,
    _In_ BOOL IsUnpack)
{
    return Input != NULL && Input->Buffers[IsUnpack ? Ps4Gl3UnpackBuffer : Ps4Gl3PackBuffer] != NULL;
}

UCHAR *
Ps4OglGl3GetPboPtr(
    _In_opt_ PPS4OGL_GL3_INPUT_STATE Input,
    _In_ BOOL IsUnpack,
    _In_ SIZE_T Offset,
    _In_ SIZE_T Size)
{
    PPS4OGL_GL3_BUFFER Buf;

    if (Input == NULL)
        return NULL;
    Buf = Input->Buffers[IsUnpack ? Ps4Gl3UnpackBuffer : Ps4Gl3PackBuffer];
    if (Buf == NULL || Buf->Data == NULL || Buf->Mapped)
        return NULL;
    if (Offset > Buf->Size || Size > Buf->Size - Offset)
        return NULL;
    return Buf->Data + Offset;
}

static BOOL
Ps4Gl3ValidateCoreDraw(
    PPS4OGL_GL3_STATE State, GLenum Mode, GLsizei Count, BOOL Indexed, LPCSTR Where)
{
    PPS4OGL_GL3_VAO Vao;
    ULONG I;

    if (!Ps4OglIsCurrentCoreProfile())
        return TRUE;
    if (!(Mode <= GL_TRIANGLE_FAN ||
          (Mode >= GL_LINES_ADJACENCY && Mode <= GL_TRIANGLE_STRIP_ADJACENCY)))
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, Where);
        return FALSE;
    }
    if (!Ps4Gl3RequireVertexArray(State, Where))
        return FALSE;
    if (Count == 0)
        return TRUE;
    Vao = Ps4Gl3CurrentVao(State);
    if (Vao == NULL || (Indexed && Vao->ElementBuffer == NULL))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return FALSE;
    }
    for (I = 0; I < PS4OGL_GL3_MAX_ATTRIBS; ++I)
    {
        const PS4OGL_GL3_ATTRIB *Attrib = &Vao->Attribs[I];
        const PS4OGL_GL3_BUFFER *Buffer = Attrib->Buffer;
        if (!Attrib->Enabled)
            continue;
        if (Buffer == NULL || Buffer->Mapped)
        {
            Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
            return FALSE;
        }
    }
    return TRUE;
}

static ULONG Ps4Gl3MinimumPrimitiveVertices(GLenum Mode);

static BOOL
Ps4Gl3HasFlatInputs(const PS4OGL_GL3_PROGRAM *Program)
{
    ULONG I;
    for (I = 0u; I < Program->Gcn.Ps.ParamCount && I < PS4_3D_MAX_INTERP_PARAMS; ++I)
    {
        if ((Program->Gcn.Ps.PsInputCntl[I] & (1u << 10)) != 0u)
            return TRUE;
    }
    return FALSE;
}

static ULONG
Ps4Gl3TriangleFanVertex(ULONG Index, BOOL FirstConvention)
{
    /* A cyclic rotation puts the first rim vertex first without reversing winding. */
    ULONG Corner = (Index % 3u + (FirstConvention ? 1u : 0u)) % 3u;
    return Corner == 0u ? 0u : Index / 3u + Corner;
}

static BOOL
Ps4Gl3SubmitCountedDraw(
    PPS4OGL_GL3_STATE State, PPS4OGL_GL3_PROGRAM Program, const PS4OGL_GL3_VAO *Vao,
    GLenum Mode, ULONG First, ULONG Count, const UCHAR *OptionalIndices, GLenum IndexType,
    GLint BaseVertex, ULONG InstanceId)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_QUERY Q;
    GLenum OriginalMode = Mode;
    ULONG *MainIndices = NULL;
    ULONG Generated;
    BOOL Discard = Ps4OglIsRasterizerDiscardEnabled();
    BOOL ConditionalSkip = Ps4OglGl3SkipConditionalDraw(Input);
    BOOL FirstFanVertex = FALSE;
    const char *Expansion = "adjacency draw";

    if (!Program->GcnCompiled && Ps4OglIsCurrentCoreProfile())
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "draw without a core program executable");
        return TRUE;
    }

    if (Discard || ConditionalSkip || (Input != NULL &&
                    (Input->ActivePrimitiveQuerySlot != 0u || Input->ActiveOcclusionQuerySlot != 0u)))
    {
        PPS4OGL_FBO_STATE Fbo = Ps4OglGetCurrentFboState();
        if (Ps4OglFboCheckFramebufferStatus(Fbo, GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            Ps4Gl3SetError(State, GL_INVALID_FRAMEBUFFER_OPERATION, "draw");
            return TRUE;
        }
    }

    if (ConditionalSkip)
        return TRUE;

    if (Ps4OglGl3OcclusionActive(Input) && Count < Ps4Gl3MinimumPrimitiveVertices(Mode))
        return TRUE;

    switch (Mode)
    {
        case GL_LINES_ADJACENCY:
            Mode = GL_LINES;
            Count = (Count / 4u) * 2u;
            break;
        case GL_LINE_STRIP_ADJACENCY:
            Mode = GL_LINE_STRIP;
            Count = Count >= 4u ? Count - 2u : 0u;
            break;
        case GL_TRIANGLES_ADJACENCY:
            Mode = GL_TRIANGLES;
            Count = (Count / 6u) * 3u;
            break;
        case GL_TRIANGLE_STRIP_ADJACENCY:
            Mode = GL_TRIANGLE_STRIP;
            Count = Count >= 6u ? Count / 2u : 0u;
            break;
        case GL_TRIANGLE_FAN:
        {
            if (Discard)
                break;
            if (Ps4Gl3HasFlatInputs(Program))
            {
                /* Keep the legacy flat fan path unless the miniport can select the provoking vertex. */
                if (Input == NULL || !Ps4OglSupportsProvokingVertex())
                    break;
                FirstFanVertex = Input->ProvokingVertexMode == GL_FIRST_VERTEX_CONVENTION;
            }
            else if (!Program->Gcn.Vs.UsesVertexId)
                break;

            if (Count < 3u)
                return TRUE;
            if (Count - 2u > ULONG_MAX / 3u)
            {
                Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "triangle fan");
                return TRUE;
            }
            Expansion = "triangle fan";
            Mode = GL_TRIANGLES;
            Count = (Count - 2u) * 3u;
            break;
        }
        default:
            break;
    }

    if (!Discard && Mode != OriginalMode)
    {
        ULONG I;
        if (Count == 0u)
            return TRUE;
        if (Count <= ULONG_MAX / sizeof(*MainIndices))
            MainIndices = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)Count * sizeof(*MainIndices));
        if (MainIndices == NULL)
        {
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, Expansion);
            return TRUE;
        }
        /* Preserve the original vertex IDs while changing the primitive layout. */
        for (I = 0u; I < Count; ++I)
        {
            ULONG Source = OriginalMode == GL_LINES_ADJACENCY ? (I / 2u) * 4u + 1u + (I % 2u) :
                           OriginalMode == GL_LINE_STRIP_ADJACENCY ? I + 1u :
                           OriginalMode == GL_TRIANGLE_FAN ?
                           Ps4Gl3TriangleFanVertex(I, FirstFanVertex) :
                           I * 2u;
            if (!Ps4Gl3ReadDrawIndex(First, OptionalIndices, IndexType, Source, BaseVertex, &MainIndices[I]))
            {
                HeapFree(GetProcessHeap(), 0, MainIndices);
                Ps4Gl3SetError(State, GL_INVALID_OPERATION, Expansion);
                return TRUE;
            }
        }
        First = 0u;
        OptionalIndices = (const UCHAR *)MainIndices;
        IndexType = GL_UNSIGNED_INT;
        BaseVertex = 0;
    }

    /* Until transform feedback exists, only the primitive query observes a discarded draw. */
    if (!Discard)
    {
        BOOL Submitted = Ps4Gl3SubmitIndexedDraw(State, Program, Vao, Mode, First, Count,
                                                OptionalIndices, IndexType, BaseVertex, InstanceId);
        if (MainIndices != NULL)
            HeapFree(GetProcessHeap(), 0, MainIndices);
        if (!Submitted)
        {
            if (Mode != OriginalMode)
            {
                Ps4Gl3SetError(State, GL_INVALID_OPERATION, Expansion);
                return TRUE;
            }
            return FALSE;
        }
    }
    if (Input == NULL || Input->ActivePrimitiveQuerySlot == 0u)
        return TRUE;

    switch (Mode)
    {
        case GL_POINTS:         Generated = Count; break;
        case GL_LINES:          Generated = Count / 2u; break;
        case GL_LINE_LOOP:      Generated = Count >= 2u ? Count : 0u; break;
        case GL_LINE_STRIP:     Generated = Count >= 2u ? Count - 1u : 0u; break;
        case GL_TRIANGLES:      Generated = Count / 3u; break;
        case GL_TRIANGLE_STRIP:
        case GL_TRIANGLE_FAN:   Generated = Count >= 3u ? Count - 2u : 0u; break;
        default:               Generated = 0u; break;
    }

    Q = &Input->Queries[Input->ActivePrimitiveQuerySlot - 1u];
    Q->Result += min(Generated, UINT_MAX - Q->Result);
    return TRUE;
}

static BOOL
Ps4Gl3HandleDrawArraysEx(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Mode,
    _In_ GLint First,
    _In_ GLsizei Count,
    _In_ ULONG InstanceId)
{
    PPS4OGL_GL3_PROGRAM Program = Ps4Gl3CurrentProgram();
    PPS4OGL_GL3_VAO Vao;

    if (State == NULL || (!Ps4OglIsCurrentCoreProfile() && Program == NULL))
        return FALSE;

    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glDrawArrays");
        return TRUE;
    }

    if (First < 0 || Count < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDrawArrays");
        return TRUE;
    }
    if (!Ps4Gl3ValidateCoreDraw(State, Mode, Count, FALSE, "glDrawArrays") || Count == 0)
        return TRUE;
    if ((ULONGLONG)(ULONG)First + (ULONGLONG)(ULONG)Count > 0xFFFFFFFFULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDrawArrays");
        return TRUE;
    }

    Vao = Ps4Gl3CurrentVao(State);
    if (Program == NULL || Vao == NULL)
        return FALSE;

    return Ps4Gl3SubmitCountedDraw(State, Program, Vao, Mode,
                                  (ULONG)First, (ULONG)Count, NULL, 0, 0, InstanceId);
}

BOOL
Ps4OglGl3HandleDrawArrays(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Mode,
    _In_ GLint First,
    _In_ GLsizei Count)
{
    return Ps4Gl3HandleDrawArraysEx(State, Mode, First, Count, 0);
}

static ULONG
Ps4Gl3MinimumPrimitiveVertices(GLenum Mode)
{
    switch (Mode)
    {
        case GL_POINTS:
            return 1u;
        case GL_LINES:
        case GL_LINE_LOOP:
        case GL_LINE_STRIP:
            return 2u;
        case GL_TRIANGLES:
        case GL_TRIANGLE_STRIP:
        case GL_TRIANGLE_FAN:
        case GL_POLYGON:
            return 3u;
        case GL_QUADS:
        case GL_QUAD_STRIP:
        case GL_LINES_ADJACENCY:
        case GL_LINE_STRIP_ADJACENCY:
            return 4u;
        case GL_TRIANGLES_ADJACENCY:
        case GL_TRIANGLE_STRIP_ADJACENCY:
            return 6u;
        default:
            return 0u;
    }
}

static BOOL
Ps4Gl3SubmitRestartedDraw(
    _Inout_ PPS4OGL_GL3_STATE State,
    _Inout_ PPS4OGL_GL3_PROGRAM Program,
    _In_ const PS4OGL_GL3_VAO *Vao,
    _In_ GLenum Mode,
    _In_ ULONG Count,
    _In_ const UCHAR *Src,
    _In_ GLenum Type,
    _In_ SIZE_T ElemSize,
    _In_ GLuint RestartIndex,
    _In_ GLint BaseVertex,
    _In_ ULONG InstanceId)
{
    ULONG MinVertices = Ps4Gl3MinimumPrimitiveVertices(Mode);
    ULONG First = 0, I;

    if (MinVertices == 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glDrawElements");
        return TRUE;
    }

    for (I = 0; I <= Count; ++I)
    {
        ULONG Raw;

        if (I != Count &&
            Ps4Gl3ReadDrawIndex(0, Src, Type, I, 0, &Raw) &&
            Raw != RestartIndex)
        {
            continue;
        }

        if (I - First >= MinVertices &&
            !Ps4Gl3SubmitCountedDraw(State, Program, Vao, Mode, 0, I - First,
                                    Src + (SIZE_T)First * ElemSize, Type,
                                    BaseVertex, InstanceId))
        {
            Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glDrawElements");
            break;
        }
        First = I + 1u;
    }
    return TRUE;
}

static BOOL
Ps4Gl3HandleDrawElementsEx(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Mode,
    _In_ GLsizei Count,
    _In_ GLenum Type,
    _In_ const GLvoid *IndexPtr,
    _In_ GLint BaseVertex,
    _In_ ULONG InstanceId)
{
    PPS4OGL_GL3_PROGRAM Program = Ps4Gl3CurrentProgram();
    PPS4OGL_GL3_VAO Vao;
    SIZE_T ElemSize;
    GLuint RestartIndex;
    const UCHAR *Src = NULL;

    if (State == NULL || (!Ps4OglIsCurrentCoreProfile() && Program == NULL))
        return FALSE;

    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glDrawElements");
        return TRUE;
    }

    if (Count < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDrawElements");
        return TRUE;
    }
    switch (Type)
    {
        case GL_UNSIGNED_BYTE:  ElemSize = 1; break;
        case GL_UNSIGNED_SHORT: ElemSize = 2; break;
        case GL_UNSIGNED_INT:   ElemSize = 4; break;
        default:
            Ps4Gl3SetError(State, GL_INVALID_ENUM, "glDrawElements");
            return TRUE;
    }
    if (!Ps4Gl3ValidateCoreDraw(State, Mode, Count, TRUE, "glDrawElements") || Count == 0)
        return TRUE;

    Vao = Ps4Gl3CurrentVao(State);
    if (Program == NULL || Vao == NULL)
        return FALSE;

    if (Vao->ElementBuffer != NULL)
    {
        const PS4OGL_GL3_BUFFER *Ebo = Vao->ElementBuffer;
        SIZE_T Off = (SIZE_T)(UINT_PTR)IndexPtr;
        if (Ebo->Mapped || Ebo->Data == NULL ||
            Off > Ebo->Size || (SIZE_T)Count > (Ebo->Size - Off) / ElemSize)
        {
            Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glDrawElements");
            return TRUE;
        }
        Src = Ebo->Data + Off;
    }
    else
    {
        if (IndexPtr == NULL)
            return FALSE;
        Src = (const UCHAR *)IndexPtr;
    }

    if (Ps4OglGetPrimitiveRestartIndex(&RestartIndex))
        return Ps4Gl3SubmitRestartedDraw(State, Program, Vao, Mode, (ULONG)Count, Src,
                                         Type, ElemSize, RestartIndex, BaseVertex, InstanceId);

    return Ps4Gl3SubmitCountedDraw(State, Program, Vao, Mode,
                                  0, (ULONG)Count, Src, Type, BaseVertex, InstanceId);
}

BOOL
Ps4OglGl3HandleDrawElements(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Mode,
    _In_ GLsizei Count,
    _In_ GLenum Type,
    _In_ const GLvoid *IndexPtr)
{
    return Ps4Gl3HandleDrawElementsEx(State, Mode, Count, Type, IndexPtr, 0, 0);
}

BOOL
Ps4OglGl3HandleGetIntegerv(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Pname,
    _Out_ GLint *Params)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_VAO Vao;
    PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
    INT Major = 3, Minor = 3;
    BOOL Core = FALSE;

    if (State == NULL || Input == NULL || Params == NULL)
        return FALSE;

    Ps4OglGetCurrentProfile(&Major, &Minor, &Core);
    Vao = Ps4Gl3CurrentVao(State);

    if (Native != NULL && !Native->InsideBeginEnd)
    {
        switch (Pname)
        {
            case GL_STENCIL_BACK_FUNC:             *Params = (GLint)Native->Stencil.BackFunction; return TRUE;
            case GL_STENCIL_BACK_REF:              *Params = Native->Stencil.BackRef; return TRUE;
            case GL_STENCIL_BACK_VALUE_MASK:       *Params = (GLint)Native->Stencil.BackValueMask; return TRUE;
            case GL_STENCIL_BACK_WRITEMASK:         *Params = (GLint)Native->Stencil.BackWriteMask; return TRUE;
            case GL_STENCIL_BACK_FAIL:             *Params = (GLint)Native->Stencil.BackFailFunc; return TRUE;
            case GL_STENCIL_BACK_PASS_DEPTH_FAIL:  *Params = (GLint)Native->Stencil.BackZFailFunc; return TRUE;
            case GL_STENCIL_BACK_PASS_DEPTH_PASS:  *Params = (GLint)Native->Stencil.BackZPassFunc; return TRUE;
            default: break;
        }
    }

    switch (Pname)
    {
        case GL_MAJOR_VERSION:
            *Params = Major;
            return TRUE;
        case GL_MINOR_VERSION:
            *Params = Minor;
            return TRUE;
        case GL_CONTEXT_PROFILE_MASK:
            *Params = Core ? GL_CONTEXT_CORE_PROFILE_BIT : GL_CONTEXT_COMPATIBILITY_PROFILE_BIT;
            return TRUE;
        case GL_CONTEXT_FLAGS:
            *Params = Ps4OglGetCurrentContextFlags();
            return TRUE;
        case GL_RASTERIZER_DISCARD:
            *Params = Ps4OglIsRasterizerDiscardEnabled();
            return TRUE;
        case GL_SAMPLE_MASK:
            *Params = Ps4OglIsSampleMaskEnabled();
            return TRUE;
        case GL_MAX_SAMPLE_MASK_WORDS:
            *Params = PS4OGL_GL3_SAMPLE_MASK_WORDS;
            return TRUE;
        case GL_NUM_EXTENSIONS:
        {
            GLuint Count = 0;
            while (Ps4OglGetExtensionNameByIndex(Count) != NULL)
                Count++;
            *Params = (GLint)Count;
            return TRUE;
        }
        case GL_CURRENT_PROGRAM:
            *Params = Input->Program != NULL ? (GLint)Input->Program->Id : 0;
            return TRUE;
        case GL_ARRAY_BUFFER_BINDING:
            *Params = (GLint)Ps4Gl3BufferName(Input->Buffers[Ps4Gl3ArrayBuffer]);
            return TRUE;
        case GL_ELEMENT_ARRAY_BUFFER_BINDING:
            *Params = (Vao != NULL) ? (GLint)Ps4Gl3BufferName(Vao->ElementBuffer) : 0;
            return TRUE;
        case GL_PIXEL_PACK_BUFFER_BINDING:
            *Params = (GLint)Ps4Gl3BufferName(Input->Buffers[Ps4Gl3PackBuffer]);
            return TRUE;
        case GL_PIXEL_UNPACK_BUFFER_BINDING:
            *Params = (GLint)Ps4Gl3BufferName(Input->Buffers[Ps4Gl3UnpackBuffer]);
            return TRUE;
        case GL_UNIFORM_BUFFER_BINDING:
            *Params = (GLint)Ps4Gl3BufferName(Input->Buffers[Ps4Gl3UniformBuffer]);
            return TRUE;
        case GL_COPY_READ_BUFFER_BINDING:
            *Params = (GLint)Ps4Gl3BufferName(Input->Buffers[Ps4Gl3CopyReadBuffer]);
            return TRUE;
        case GL_COPY_WRITE_BUFFER_BINDING:
            *Params = (GLint)Ps4Gl3BufferName(Input->Buffers[Ps4Gl3CopyWriteBuffer]);
            return TRUE;
        case GL_TEXTURE_BUFFER:
            *Params = (GLint)Ps4Gl3BufferName(Input->Buffers[Ps4Gl3TextureBuffer]);
            return TRUE;
        case GL_SAMPLER_BINDING:
        {
            ULONG Unit = Ps4OglFboGetActiveTextureUnit(Ps4OglGetCurrentFboState());
            PPS4OGL_GL3_SAMPLER Sampler = Input->BoundSamplers[Unit];
            *Params = Sampler != NULL ? (GLint)Sampler->Id : 0;
            return TRUE;
        }
        case GL_VERTEX_ARRAY_BINDING:
            *Params = (GLint)Input->BoundVaoId;
            return TRUE;
        case GL_ACTIVE_TEXTURE:
            *Params = (GLint)(GL_TEXTURE0 + Ps4OglFboGetActiveTextureUnit(Ps4OglGetCurrentFboState()));
            return TRUE;
        case GL_PRIMITIVE_RESTART:
        case GL_PRIMITIVE_RESTART_INDEX:
        {
            GLuint Index;
            BOOL Enabled = Ps4OglGetPrimitiveRestartIndex(&Index);
            *Params = (Pname == GL_PRIMITIVE_RESTART) ? Enabled : (GLint)Index;
            return TRUE;
        }

        /* Core 3.2/3.3 + WineD3D hardware limits */
        case GL_MAX_COLOR_ATTACHMENTS:
        case GL_MAX_DRAW_BUFFERS:
            *Params = PS4OGL_GL3_MAX_DRAW_BUFFERS;
            return TRUE;
        case GL_MAX_RENDERBUFFER_SIZE:
        case GL_MAX_TEXTURE_SIZE:
        case GL_MAX_CUBE_MAP_TEXTURE_SIZE:
        case GL_MAX_RECTANGLE_TEXTURE_SIZE:
        case GL_MAX_FRAMEBUFFER_WIDTH:
        case GL_MAX_FRAMEBUFFER_HEIGHT:
            *Params = 8192;
            return TRUE;
        case GL_MAX_3D_TEXTURE_SIZE:
        case GL_MAX_ARRAY_TEXTURE_LAYERS:
            *Params = PS4OGL_FBO_MAX_VOLUME_DIM;
            return TRUE;
        case GL_MAX_TEXTURE_IMAGE_UNITS:
            *Params = GLSL_GCN_MAX_SAMPLERS;
            return TRUE;
        case GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS:
        case GL_MAX_GEOMETRY_TEXTURE_IMAGE_UNITS:
            *Params = 0;
            return TRUE;
        case GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS:
            *Params = PS4OGL_MAX_COMBINED_TEX_UNITS;
            return TRUE;
        case GL_MAX_TEXTURE_UNITS:
        case GL_MAX_TEXTURE_COORDS:
            *Params = 8;
            return TRUE;
        case GL_MAX_VERTEX_ATTRIBS:
            *Params = PS4OGL_GL3_MAX_ATTRIBS;
            return TRUE;
        case GL_MAX_VERTEX_UNIFORM_COMPONENTS:
        case GL_MAX_FRAGMENT_UNIFORM_COMPONENTS:
            /* Both stages share one constant block, less one vector for gl_FragCoord. */
            *Params = (GLSL_GCN_MAX_CB0_BYTES - 16u) / 32u * 4u;
            return TRUE;
        case GL_MAX_GEOMETRY_UNIFORM_COMPONENTS:
            *Params = 0;
            return TRUE;
        case GL_MAX_VERTEX_UNIFORM_VECTORS:
        case GL_MAX_FRAGMENT_UNIFORM_VECTORS:
            *Params = (GLSL_GCN_MAX_CB0_BYTES - 16u) / 32u;
            return TRUE;
        case GL_MAX_VARYING_COMPONENTS:
        case GL_MAX_FRAGMENT_INPUT_COMPONENTS:
        case GL_MAX_VERTEX_OUTPUT_COMPONENTS:
            *Params = 64;
            return TRUE;
        case GL_MAX_VARYING_VECTORS:
            *Params = 16;
            return TRUE;
        case GL_MAX_CLIP_DISTANCES:
            *Params = 8;
            return TRUE;
        case GL_MAX_SAMPLES:
        case GL_MAX_COLOR_TEXTURE_SAMPLES:
        case GL_MAX_DEPTH_TEXTURE_SAMPLES:
        case GL_MAX_INTEGER_SAMPLES:
        case GL_SAMPLE_BUFFERS:
        case GL_SAMPLES:
            return Ps4OglFboHandleGetIntegerv(Ps4OglGetCurrentFboState(), Pname, Params);
        case GL_MAX_UNIFORM_BUFFER_BINDINGS:
            *Params = PS4OGL_GL3_MAX_UBOS;
            return TRUE;
        case GL_MAX_UNIFORM_BLOCK_SIZE:
        case GL_MAX_ELEMENTS_VERTICES:
        case GL_MAX_ELEMENTS_INDICES:
            *Params = 65536;
            return TRUE;
        case GL_MAX_TEXTURE_BUFFER_SIZE:
            *Params = PS4OGL_MAX_TEXTURE_BUFFER_SIZE;
            return TRUE;
        case GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT:
            *Params = PS4OGL_GL3_UBO_OFFSET_ALIGNMENT;
            return TRUE;
        case GL_TEXTURE_BUFFER_OFFSET_ALIGNMENT:
            *Params = 256;
            return TRUE;
        case GL_MIN_MAP_BUFFER_ALIGNMENT:
            *Params = 64;
            return TRUE;
        case GL_MAX_VERTEX_UNIFORM_BLOCKS:
        case GL_MAX_FRAGMENT_UNIFORM_BLOCKS:
            *Params = GLSL_GCN_MAX_UBOS;
            return TRUE;
        case GL_MAX_GEOMETRY_UNIFORM_BLOCKS:
            *Params = 0;
            return TRUE;
        case GL_MAX_COMBINED_UNIFORM_BLOCKS:
            *Params = GLSL_GCN_MAX_UBOS; /* A block used by both stages takes one slot. */
            return TRUE;
        case GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT:
            *Params = 16;
            return TRUE;
        case GL_MAX_TRANSFORM_FEEDBACK_SEPARATE_ATTRIBS:
        case GL_MAX_TRANSFORM_FEEDBACK_SEPARATE_COMPONENTS:
        case GL_MAX_TRANSFORM_FEEDBACK_INTERLEAVED_COMPONENTS:
            *Params = 0;
            return TRUE;
        case GL_PROVOKING_VERTEX:
            *Params = (GLint)Input->ProvokingVertexMode;
            return TRUE;
        case GL_BLEND_EQUATION_RGB:
            *Params = (GLint)State->BlendEquationRgb;
            return TRUE;
        case GL_BLEND_EQUATION_ALPHA:
            *Params = (GLint)State->BlendEquationAlpha;
            return TRUE;
        case GL_BLEND_SRC_RGB:
            *Params = (GLint)State->BlendSrcRgb;
            return TRUE;
        case GL_BLEND_DST_RGB:
            *Params = (GLint)State->BlendDstRgb;
            return TRUE;
        case GL_BLEND_SRC_ALPHA:
            *Params = (GLint)State->BlendSrcAlpha;
            return TRUE;
        case GL_BLEND_DST_ALPHA:
            *Params = (GLint)State->BlendDstAlpha;
            return TRUE;
        case GL_CLAMP_READ_COLOR:
            *Params = (GLint)State->ClampReadColor;
            return TRUE;
        default:
            return FALSE;
    }
}

static void APIENTRY
Ps4Gl3_glGenBuffers(GLsizei n, GLuint *buffers)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    GLsizei I;

    if (State == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glGenBuffers");
        return;
    }
    if (n < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGenBuffers");
        return;
    }
    if (buffers == NULL)
        return;

    AcquireSRWLockExclusive(&State->BufferLock);
    for (I = 0; I < n; I++)
    {
        GLuint Id = State->NextBufferId++;
        while (Id == 0 || Ps4Gl3FindBufferLocked(State, Id) != NULL)
            Id = State->NextBufferId++;
        if (Ps4Gl3CreateBufferLocked(State, Id) == NULL)
        {
            ReleaseSRWLockExclusive(&State->BufferLock);
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glGenBuffers");
            return;
        }
        buffers[I] = Id;
    }
    ReleaseSRWLockExclusive(&State->BufferLock);
}

static PPS4OGL_GL3_BUFFER *
Ps4Gl3GetBufferBindingSlot(
    _Inout_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Target)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    if (Input == NULL)
        return NULL;
    switch (Target)
    {
        case GL_ARRAY_BUFFER:
            return &Input->Buffers[Ps4Gl3ArrayBuffer];
        case GL_ELEMENT_ARRAY_BUFFER:
        {
            PPS4OGL_GL3_VAO Vao = Ps4Gl3CurrentVao(State);
            return (Vao != NULL) ? &Vao->ElementBuffer : NULL;
        }
        case GL_PIXEL_PACK_BUFFER:
            return &Input->Buffers[Ps4Gl3PackBuffer];
        case GL_PIXEL_UNPACK_BUFFER:
            return &Input->Buffers[Ps4Gl3UnpackBuffer];
        case GL_COPY_READ_BUFFER:
            return &Input->Buffers[Ps4Gl3CopyReadBuffer];
        case GL_COPY_WRITE_BUFFER:
            return &Input->Buffers[Ps4Gl3CopyWriteBuffer];
        case GL_UNIFORM_BUFFER:
            return &Input->Buffers[Ps4Gl3UniformBuffer];
        case GL_TEXTURE_BUFFER:
            return &Input->Buffers[Ps4Gl3TextureBuffer];
        default:
            return NULL;
    }
}

static void APIENTRY
Ps4Gl3_glDeleteBuffers(GLsizei n, const GLuint *buffers)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    GLsizei I;

    if (State == NULL || Input == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glDeleteBuffers");
        return;
    }
    if (n < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDeleteBuffers");
        return;
    }
    if (buffers == NULL)
        return;

    for (I = 0; I < n; I++)
    {
        PPS4OGL_GL3_BUFFER Buffer = NULL;
        GLuint Id = buffers[I];
        ULONG J;
        if (Id == 0)
            continue;
        AcquireSRWLockExclusive(&State->BufferLock);
        for (J = 0; J < State->BufferCount; J++)
        {
            if (State->Buffers[J]->Id == Id)
            {
                Buffer = State->Buffers[J];
                State->BufferCount--;
                if (J < State->BufferCount)
                    State->Buffers[J] = State->Buffers[State->BufferCount];
                break;
            }
        }
        ReleaseSRWLockExclusive(&State->BufferLock);
        if (Buffer != NULL)
        {
            Ps4Gl3UnbindContextBuffers(Input, Buffer);
            Ps4Gl3UnbindVaoBuffers(Ps4Gl3CurrentVao(State), Buffer);
            Ps4Gl3ReleaseBuffer(Buffer);
        }
    }
}

static GLboolean APIENTRY
Ps4Gl3_glIsBuffer(GLuint buffer)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    const PS4OGL_GL3_BUFFER *Buffer;
    GLboolean Exists;
    if (State == NULL || buffer == 0)
        return GL_FALSE;
    AcquireSRWLockShared(&State->BufferLock);
    Buffer = Ps4Gl3FindBufferLocked(State, buffer);
    Exists = (Buffer != NULL && Buffer->BoundOnce) ? GL_TRUE : GL_FALSE;
    ReleaseSRWLockShared(&State->BufferLock);
    return Exists;
}

static void APIENTRY
Ps4Gl3_glBindBuffer(GLenum target, GLuint buffer)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER *Slot, Buffer;

    if (State == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glBindBuffer");
        return;
    }

    if (target == GL_ELEMENT_ARRAY_BUFFER &&
        !Ps4Gl3RequireVertexArray(State, "glBindBuffer"))
        return;
    Slot = Ps4Gl3GetBufferBindingSlot(State, target);
    if (Slot == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glBindBuffer");
        return;
    }
    if (!Ps4Gl3AcquireBufferForBinding(State, buffer, &Buffer, "glBindBuffer"))
        return;
    Ps4Gl3SetBufferBinding(Slot, Buffer);
    Ps4Gl3ReleaseBuffer(Buffer);
}

static PPS4OGL_GL3_BUFFER
Ps4Gl3GetBoundBuffer(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Target,
    _In_ LPCSTR Where)
{
    PPS4OGL_GL3_BUFFER *Slot = Ps4Gl3GetBufferBindingSlot(State, Target);

    if (Slot == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, Where);
        return NULL;
    }
    if (*Slot == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return NULL;
    }
    return *Slot;
}

static void APIENTRY
Ps4Gl3_glBufferData(GLenum target, GLsizeiptr size, const GLvoid *data, GLenum usage)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER Buf;

    if (State == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glBufferData");
        return;
    }
    if (size < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glBufferData");
        return;
    }

    Buf = Ps4Gl3GetBoundBuffer(State, target, "glBufferData");
    if (Buf == NULL)
        return;

    if ((SIZE_T)size > Buf->Capacity || (Buf->Data == NULL && size == 0))
    {
        UCHAR *NewData;
        SIZE_T AllocSize = (SIZE_T)size > 0 ? (SIZE_T)size : 1;
        if (Buf->Data == NULL)
            NewData = (UCHAR *)HeapAlloc(GetProcessHeap(), 0, AllocSize);
        else
            NewData = (UCHAR *)HeapReAlloc(GetProcessHeap(), 0, Buf->Data, AllocSize);
        if (NewData == NULL)
        {
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glBufferData");
            return;
        }
        Buf->Data = NewData;
        Buf->Capacity = AllocSize;
    }

    Buf->Size = (SIZE_T)size;
    Buf->Usage = usage;
    Buf->Mapped = GL_FALSE;
    Buf->MapOffset = 0;
    Buf->MapLength = 0;
    Buf->MapAccess = GL_READ_WRITE;
    Buf->MapFlags = 0;

    if (size > 0 && Buf->Data != NULL)
    {
        if (data != NULL)
            CopyMemory(Buf->Data, data, (SIZE_T)size);
        else
            ZeroMemory(Buf->Data, (SIZE_T)size);
    }
}

static void APIENTRY
Ps4Gl3_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid *data)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER Buf;

    if (State == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glBufferSubData");
        return;
    }
    if (offset < 0 || size < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glBufferSubData");
        return;
    }

    Buf = Ps4Gl3GetBoundBuffer(State, target, "glBufferSubData");
    if (Buf == NULL)
        return;

    if ((SIZE_T)offset > Buf->Size || (SIZE_T)size > Buf->Size - (SIZE_T)offset)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glBufferSubData");
        return;
    }
    if (size > 0 && data != NULL && Buf->Data != NULL)
        CopyMemory(Buf->Data + offset, data, (SIZE_T)size);
}

static void APIENTRY
Ps4Gl3_glGetBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, GLvoid *data)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER Buf;

    if (State == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glGetBufferSubData");
        return;
    }
    if (offset < 0 || size < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetBufferSubData");
        return;
    }

    Buf = Ps4Gl3GetBoundBuffer(State, target, "glGetBufferSubData");
    if (Buf == NULL)
        return;

    if ((SIZE_T)offset > Buf->Size || (SIZE_T)size > Buf->Size - (SIZE_T)offset)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetBufferSubData");
        return;
    }
    if (size > 0 && data != NULL && Buf->Data != NULL)
        CopyMemory(data, Buf->Data + offset, (SIZE_T)size);
}

static BOOL
Ps4Gl3GetBufferParameter(GLenum Target, GLenum Pname, GLint64 *Value, LPCSTR Where)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER Buf;

    if (State == NULL || Value == NULL)
        return FALSE;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return FALSE;
    }
    Buf = Ps4Gl3GetBoundBuffer(State, Target, Where);
    if (Buf == NULL)
        return FALSE;

    switch (Pname)
    {
        case GL_BUFFER_SIZE:
            *Value = (GLint64)Buf->Size;
            break;
        case GL_BUFFER_USAGE:
            *Value = (GLint64)Buf->Usage;
            break;
        case GL_BUFFER_ACCESS:
            *Value = (Buf->Mapped ? Buf->MapAccess : GL_READ_WRITE);
            break;
        case GL_BUFFER_ACCESS_FLAGS:
            *Value = (Buf->Mapped ? Buf->MapFlags : 0);
            break;
        case GL_BUFFER_MAPPED:
            *Value = Buf->Mapped ? GL_TRUE : GL_FALSE;
            break;
        case GL_BUFFER_MAP_OFFSET:
            *Value = Buf->Mapped ? (GLint64)Buf->MapOffset : 0;
            break;
        case GL_BUFFER_MAP_LENGTH:
            *Value = Buf->Mapped ? (GLint64)Buf->MapLength : 0;
            break;
        default:
            Ps4Gl3SetError(State, GL_INVALID_ENUM, Where);
            return FALSE;
    }
    return TRUE;
}

static void APIENTRY
Ps4Gl3_glGetBufferParameteriv(GLenum target, GLenum pname, GLint *params)
{
    GLint64 Value;

    if (params != NULL && Ps4Gl3GetBufferParameter(target, pname, &Value, "glGetBufferParameteriv"))
        *params = (Value > INT_MAX) ? INT_MAX : (GLint)Value;
}

static void APIENTRY
Ps4Gl3_glGetBufferParameteri64v(GLenum target, GLenum pname, GLint64 *params)
{
    Ps4Gl3GetBufferParameter(target, pname, params, "glGetBufferParameteri64v");
}

static void APIENTRY
Ps4Gl3_glGetBufferPointerv(GLenum target, GLenum pname, GLvoid **params)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER Buf;

    if (State == NULL || params == NULL)
        return;
    if (pname != GL_BUFFER_MAP_POINTER)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glGetBufferPointerv");
        return;
    }
    Buf = Ps4Gl3GetBoundBuffer(State, target, "glGetBufferPointerv");
    if (Buf == NULL)
    {
        *params = NULL;
        return;
    }
    *params = (Buf->Mapped && Buf->Data != NULL) ? (GLvoid *)(Buf->Data + Buf->MapOffset) : NULL;
}

static GLvoid *APIENTRY
Ps4Gl3_glMapBuffer(GLenum target, GLenum access)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER Buf;

    if (State == NULL)
        return NULL;
    if (access != GL_READ_ONLY && access != GL_WRITE_ONLY && access != GL_READ_WRITE)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glMapBuffer");
        return NULL;
    }
    Buf = Ps4Gl3GetBoundBuffer(State, target, "glMapBuffer");
    if (Buf == NULL)
        return NULL;
    if (Buf->Mapped)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glMapBuffer");
        return NULL;
    }
    if (Buf->Data == NULL)
    {
        SIZE_T AllocSize = Buf->Size > 0 ? Buf->Size : 1;
        Buf->Data = (UCHAR *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, AllocSize);
        if (Buf->Data == NULL)
        {
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glMapBuffer");
            return NULL;
        }
        Buf->Capacity = AllocSize;
    }

    Buf->Mapped = GL_TRUE;
    Buf->MapAccess = access;
    Buf->MapFlags = (access == GL_READ_ONLY) ? GL_MAP_READ_BIT
                  : (access == GL_WRITE_ONLY) ? GL_MAP_WRITE_BIT
                  : (GL_MAP_READ_BIT | GL_MAP_WRITE_BIT);
    Buf->MapOffset = 0;
    Buf->MapLength = Buf->Size;
    return Buf->Data;
}

static GLvoid *APIENTRY
Ps4Gl3_glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access)
{
    const GLbitfield ReadIncompatible = GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT |
                                        GL_MAP_UNSYNCHRONIZED_BIT;
    const GLbitfield ValidAccess = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_FLUSH_EXPLICIT_BIT | ReadIncompatible;
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER Buf;

    if (State == NULL)
        return NULL;
    if (offset < 0 || length < 0 || (access & ~ValidAccess) != 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glMapBufferRange");
        return NULL;
    }
    Buf = Ps4Gl3GetBoundBuffer(State, target, "glMapBufferRange");
    if (Buf == NULL)
        return NULL;
    if ((SIZE_T)offset > Buf->Size || (SIZE_T)length > Buf->Size - (SIZE_T)offset)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glMapBufferRange");
        return NULL;
    }
    if (Buf->Mapped || length == 0 || (access & (GL_MAP_READ_BIT | GL_MAP_WRITE_BIT)) == 0 ||
        ((access & GL_MAP_READ_BIT) != 0 && (access & ReadIncompatible) != 0) ||
        ((access & GL_MAP_FLUSH_EXPLICIT_BIT) != 0 && (access & GL_MAP_WRITE_BIT) == 0))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glMapBufferRange");
        return NULL;
    }
    if (Buf->Data == NULL)
    {
        SIZE_T AllocSize = Buf->Size > 0 ? Buf->Size : 1;
        Buf->Data = (UCHAR *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, AllocSize);
        if (Buf->Data == NULL)
        {
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glMapBufferRange");
            return NULL;
        }
        Buf->Capacity = AllocSize;
    }

    Buf->Mapped = GL_TRUE;
    Buf->MapFlags = access;
    if ((access & (GL_MAP_READ_BIT | GL_MAP_WRITE_BIT)) == (GL_MAP_READ_BIT | GL_MAP_WRITE_BIT))
        Buf->MapAccess = GL_READ_WRITE;
    else if (access & GL_MAP_READ_BIT)
        Buf->MapAccess = GL_READ_ONLY;
    else
        Buf->MapAccess = GL_WRITE_ONLY;
    Buf->MapOffset = (SIZE_T)offset;
    Buf->MapLength = (SIZE_T)length;
    return Buf->Data + (SIZE_T)offset;
}

static void APIENTRY
Ps4Gl3_glFlushMappedBufferRange(GLenum target, GLintptr offset, GLsizeiptr length)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER Buf;

    if (State == NULL)
        return;
    Buf = Ps4Gl3GetBoundBuffer(State, target, "glFlushMappedBufferRange");
    if (Buf == NULL)
        return;
    if (!Buf->Mapped || (Buf->MapFlags & GL_MAP_FLUSH_EXPLICIT_BIT) == 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glFlushMappedBufferRange");
        return;
    }
    if (offset < 0 || length < 0 ||
        (SIZE_T)offset > Buf->MapLength || (SIZE_T)length > Buf->MapLength - (SIZE_T)offset)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glFlushMappedBufferRange");
        return;
    }
}

static GLboolean APIENTRY
Ps4Gl3_glUnmapBuffer(GLenum target)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER Buf;

    if (State == NULL)
        return GL_FALSE;
    Buf = Ps4Gl3GetBoundBuffer(State, target, "glUnmapBuffer");
    if (Buf == NULL)
        return GL_FALSE;
    if (!Buf->Mapped)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glUnmapBuffer");
        return GL_FALSE;
    }
    Buf->Mapped = GL_FALSE;
    Buf->MapOffset = 0;
    Buf->MapLength = 0;
    Buf->MapFlags = 0;
    return GL_TRUE;
}

static void APIENTRY
Ps4Gl3_glCopyBufferSubData(
    GLenum readTarget,
    GLenum writeTarget,
    GLintptr readOffset,
    GLintptr writeOffset,
    GLsizeiptr size)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_BUFFER ReadBuf;
    PPS4OGL_GL3_BUFFER WriteBuf;

    if (State == NULL)
        return;
    if (readOffset < 0 || writeOffset < 0 || size < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glCopyBufferSubData");
        return;
    }
    ReadBuf = Ps4Gl3GetBoundBuffer(State, readTarget, "glCopyBufferSubData");
    WriteBuf = Ps4Gl3GetBoundBuffer(State, writeTarget, "glCopyBufferSubData");
    if (ReadBuf == NULL || WriteBuf == NULL)
        return;
    if ((SIZE_T)readOffset > ReadBuf->Size || (SIZE_T)size > ReadBuf->Size - (SIZE_T)readOffset ||
        (SIZE_T)writeOffset > WriteBuf->Size || (SIZE_T)size > WriteBuf->Size - (SIZE_T)writeOffset)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glCopyBufferSubData");
        return;
    }
    if (ReadBuf->Mapped || WriteBuf->Mapped)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glCopyBufferSubData");
        return;
    }
    if (ReadBuf == WriteBuf && size > 0 &&
        (SIZE_T)readOffset < (SIZE_T)writeOffset + (SIZE_T)size &&
        (SIZE_T)writeOffset < (SIZE_T)readOffset + (SIZE_T)size)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glCopyBufferSubData");
        return;
    }
    if (size > 0 && ReadBuf->Data != NULL && WriteBuf->Data != NULL)
        MoveMemory(WriteBuf->Data + writeOffset, ReadBuf->Data + readOffset, (SIZE_T)size);
}

static void APIENTRY
Ps4Gl3_glGenVertexArrays(GLsizei n, GLuint *arrays)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    GLsizei I;

    if (State == NULL || Input == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glGenVertexArrays");
        return;
    }
    if (n < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGenVertexArrays");
        return;
    }
    if (arrays == NULL)
        return;

    for (I = 0; I < n; I++)
    {
        GLuint Id = Input->NextVaoId++;
        while (Id == 0 || Ps4Gl3FindVao(Input, Id) != NULL)
            Id = Input->NextVaoId++;
        if (Ps4Gl3CreateVaoWithId(Input, Id) == NULL)
        {
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glGenVertexArrays");
            return;
        }
        arrays[I] = Id;
    }
}

static void APIENTRY
Ps4Gl3_glDeleteVertexArrays(GLsizei n, const GLuint *arrays)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    GLsizei I;

    if (State == NULL || Input == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glDeleteVertexArrays");
        return;
    }
    if (n < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDeleteVertexArrays");
        return;
    }
    if (arrays == NULL)
        return;

    for (I = 0; I < n; I++)
    {
        GLuint Id = arrays[I];
        ULONG J;
        if (Id == 0)
            continue;
        if (Input->BoundVaoId == Id)
            Input->BoundVaoId = 0;
        for (J = 0; J < Input->VaoCount; J++)
        {
            if (Input->Vaos[J].Id == Id)
            {
                Ps4Gl3UnbindVaoBuffers(&Input->Vaos[J], NULL);
                Input->VaoCount--;
                if (J < Input->VaoCount)
                    Input->Vaos[J] = Input->Vaos[Input->VaoCount];
                break;
            }
        }
    }
}

static GLboolean APIENTRY
Ps4Gl3_glIsVertexArray(GLuint array)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_VAO Vao;

    if (Input == NULL || array == 0)
        return GL_FALSE;
    Vao = Ps4Gl3FindVao(Input, array);
    return Vao != NULL && Vao->BoundOnce ? GL_TRUE : GL_FALSE;
}

static void APIENTRY
Ps4Gl3_glBindVertexArray(GLuint array)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_VAO Vao;

    if (State == NULL || Input == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glBindVertexArray");
        return;
    }
    if (array != 0)
    {
        Vao = Ps4Gl3FindVao(Input, array);
        if (Vao == NULL)
        {
            Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glBindVertexArray");
            return;
        }
        Vao->BoundOnce = GL_TRUE;
    }
    Input->BoundVaoId = array;
}

static void APIENTRY
Ps4Gl3_glEnableVertexAttribArray(GLuint index)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_VAO Vao;
    if (State == NULL)
        return;
    if (index >= PS4OGL_GL3_MAX_ATTRIBS)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glEnableVertexAttribArray");
        return;
    }
    if (!Ps4Gl3RequireVertexArray(State, "glEnableVertexAttribArray"))
        return;
    Vao = Ps4Gl3CurrentVao(State);
    if (Vao != NULL)
        Vao->Attribs[index].Enabled = GL_TRUE;
}

static void APIENTRY
Ps4Gl3_glDisableVertexAttribArray(GLuint index)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_VAO Vao;
    if (State == NULL)
        return;
    if (index >= PS4OGL_GL3_MAX_ATTRIBS)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDisableVertexAttribArray");
        return;
    }
    if (!Ps4Gl3RequireVertexArray(State, "glDisableVertexAttribArray"))
        return;
    Vao = Ps4Gl3CurrentVao(State);
    if (Vao != NULL)
        Vao->Attribs[index].Enabled = GL_FALSE;
}

static BOOL
Ps4Gl3ValidateAttribPointer(
    PPS4OGL_GL3_STATE State, PPS4OGL_GL3_INPUT_STATE Input, const GLvoid *Pointer, LPCSTR Where)
{
    if (!Ps4Gl3RequireVertexArray(State, Where))
        return FALSE;
    if (Ps4OglIsCurrentCoreProfile() && Input->Buffers[Ps4Gl3ArrayBuffer] == NULL && Pointer != NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return FALSE;
    }
    return TRUE;
}

static void APIENTRY
Ps4Gl3_glVertexAttribPointer(
    GLuint index,
    GLint size,
    GLenum type,
    GLboolean normalized,
    GLsizei stride,
    const GLvoid *pointer)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_VAO Vao;

    if (State == NULL || Input == NULL)
        return;
    if (index >= PS4OGL_GL3_MAX_ATTRIBS ||
        ((size < 1 || size > 4) && size != GL_BGRA) ||
        stride < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glVertexAttribPointer");
        return;
    }
    if (Ps4Gl3TypeSize(type) == 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glVertexAttribPointer");
        return;
    }

    if (!Ps4Gl3ValidateAttribPointer(State, Input, pointer, "glVertexAttribPointer"))
        return;
    Vao = Ps4Gl3CurrentVao(State);
    if (Vao == NULL)
        return;

    Vao->Attribs[index].Size = size;
    Vao->Attribs[index].Type = type;
    Vao->Attribs[index].Normalized = normalized;
    Vao->Attribs[index].IsInteger = GL_FALSE;
    Vao->Attribs[index].Stride = stride;
    Vao->Attribs[index].Pointer = pointer;
    Ps4Gl3SetBufferBinding(&Vao->Attribs[index].Buffer, Input->Buffers[Ps4Gl3ArrayBuffer]);
}

static void APIENTRY
Ps4Gl3_glVertexAttribIPointer(
    GLuint index,
    GLint size,
    GLenum type,
    GLsizei stride,
    const GLvoid *pointer)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_VAO Vao;

    if (State == NULL || Input == NULL)
        return;
    if (index >= PS4OGL_GL3_MAX_ATTRIBS || size < 1 || size > 4 || stride < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glVertexAttribIPointer");
        return;
    }
    if (type != GL_BYTE && type != GL_UNSIGNED_BYTE &&
        type != GL_SHORT && type != GL_UNSIGNED_SHORT &&
        type != GL_INT && type != GL_UNSIGNED_INT)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glVertexAttribIPointer");
        return;
    }

    if (!Ps4Gl3ValidateAttribPointer(State, Input, pointer, "glVertexAttribIPointer"))
        return;
    Vao = Ps4Gl3CurrentVao(State);
    if (Vao == NULL)
        return;

    Vao->Attribs[index].Size = size;
    Vao->Attribs[index].Type = type;
    Vao->Attribs[index].Normalized = GL_FALSE;
    Vao->Attribs[index].IsInteger = GL_TRUE;
    Vao->Attribs[index].Stride = stride;
    Vao->Attribs[index].Pointer = pointer;
    Ps4Gl3SetBufferBinding(&Vao->Attribs[index].Buffer, Input->Buffers[Ps4Gl3ArrayBuffer]);
}

static void APIENTRY
Ps4Gl3_glVertexAttribDivisor(GLuint index, GLuint divisor)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_VAO Vao;

    if (State == NULL)
        return;
    if (index >= PS4OGL_GL3_MAX_ATTRIBS)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glVertexAttribDivisor");
        return;
    }
    if (!Ps4Gl3RequireVertexArray(State, "glVertexAttribDivisor"))
        return;
    Vao = Ps4Gl3CurrentVao(State);
    if (Vao != NULL)
        Vao->Attribs[index].Divisor = divisor;
}

static void APIENTRY
Ps4Gl3_glVertexAttrib1f(GLuint index, GLfloat x)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    if (Input == NULL || index >= PS4OGL_GL3_MAX_ATTRIBS)
        return;
    Input->GenericAttribs[index][0] = x;
    Input->GenericAttribs[index][1] = 0.0f;
    Input->GenericAttribs[index][2] = 0.0f;
    Input->GenericAttribs[index][3] = 1.0f;
}

static void APIENTRY
Ps4Gl3_glVertexAttrib1fv(GLuint index, const GLfloat *v)
{
    if (v != NULL)
        Ps4Gl3_glVertexAttrib1f(index, v[0]);
}

static void APIENTRY
Ps4Gl3_glVertexAttrib2f(GLuint index, GLfloat x, GLfloat y)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    if (Input == NULL || index >= PS4OGL_GL3_MAX_ATTRIBS)
        return;
    Input->GenericAttribs[index][0] = x;
    Input->GenericAttribs[index][1] = y;
    Input->GenericAttribs[index][2] = 0.0f;
    Input->GenericAttribs[index][3] = 1.0f;
}

static void APIENTRY
Ps4Gl3_glVertexAttrib2fv(GLuint index, const GLfloat *v)
{
    if (v != NULL)
        Ps4Gl3_glVertexAttrib2f(index, v[0], v[1]);
}

static void APIENTRY
Ps4Gl3_glVertexAttrib3f(GLuint index, GLfloat x, GLfloat y, GLfloat z)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    if (Input == NULL || index >= PS4OGL_GL3_MAX_ATTRIBS)
        return;
    Input->GenericAttribs[index][0] = x;
    Input->GenericAttribs[index][1] = y;
    Input->GenericAttribs[index][2] = z;
    Input->GenericAttribs[index][3] = 1.0f;
}

static void APIENTRY
Ps4Gl3_glVertexAttrib3fv(GLuint index, const GLfloat *v)
{
    if (v != NULL)
        Ps4Gl3_glVertexAttrib3f(index, v[0], v[1], v[2]);
}

static void APIENTRY
Ps4Gl3_glVertexAttrib4f(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    if (Input == NULL || index >= PS4OGL_GL3_MAX_ATTRIBS)
        return;
    Input->GenericAttribs[index][0] = x;
    Input->GenericAttribs[index][1] = y;
    Input->GenericAttribs[index][2] = z;
    Input->GenericAttribs[index][3] = w;
}

static void APIENTRY
Ps4Gl3_glVertexAttrib4fv(GLuint index, const GLfloat *v)
{
    if (v != NULL)
        Ps4Gl3_glVertexAttrib4f(index, v[0], v[1], v[2], v[3]);
}

static void APIENTRY
Ps4Gl3_glVertexAttrib4Nub(GLuint index, GLubyte x, GLubyte y, GLubyte z, GLubyte w)
{
    Ps4Gl3_glVertexAttrib4f(index,
                            (GLfloat)x * (1.0f / 255.0f),
                            (GLfloat)y * (1.0f / 255.0f),
                            (GLfloat)z * (1.0f / 255.0f),
                            (GLfloat)w * (1.0f / 255.0f));
}

static void APIENTRY
Ps4Gl3_glVertexAttrib4Nubv(GLuint index, const GLubyte *v)
{
    if (v != NULL)
        Ps4Gl3_glVertexAttrib4Nub(index, v[0], v[1], v[2], v[3]);
}

static void APIENTRY
Ps4Gl3_glVertexAttrib4ubv(GLuint index, const GLubyte *v)
{
    if (v != NULL)
        Ps4Gl3_glVertexAttrib4f(index, (GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]);
}

static void APIENTRY
Ps4Gl3_glVertexAttrib4sv(GLuint index, const GLshort *v)
{
    if (v != NULL)
        Ps4Gl3_glVertexAttrib4f(index, (GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]);
}

static void APIENTRY
Ps4Gl3_glVertexAttrib4Nsv(GLuint index, const GLshort *v)
{
    if (v != NULL)
    {
        Ps4Gl3_glVertexAttrib4f(index,
                                (v[0] == -32768) ? -1.0f : ((GLfloat)v[0] * (1.0f / 32767.0f)),
                                (v[1] == -32768) ? -1.0f : ((GLfloat)v[1] * (1.0f / 32767.0f)),
                                (v[2] == -32768) ? -1.0f : ((GLfloat)v[2] * (1.0f / 32767.0f)),
                                (v[3] == -32768) ? -1.0f : ((GLfloat)v[3] * (1.0f / 32767.0f)));
    }
}

static void APIENTRY
Ps4Gl3_glVertexAttrib4Nusv(GLuint index, const GLushort *v)
{
    if (v != NULL)
    {
        Ps4Gl3_glVertexAttrib4f(index,
                                (GLfloat)v[0] * (1.0f / 65535.0f),
                                (GLfloat)v[1] * (1.0f / 65535.0f),
                                (GLfloat)v[2] * (1.0f / 65535.0f),
                                (GLfloat)v[3] * (1.0f / 65535.0f));
    }
}

static void APIENTRY
Ps4Gl3_glPrimitiveRestartIndex(GLuint index)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();

    if (State == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glPrimitiveRestartIndex");
        return;
    }
    Ps4OglSetPrimitiveRestartIndex(index);
}

static void
Ps4Gl3DrawRangeElements(
    GLenum mode,
    GLuint start,
    GLuint end,
    GLsizei count,
    GLenum type,
    const GLvoid *indices,
    GLint basevertex,
    LPCSTR where)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, where);
        return;
    }
    if (end < start)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, where);
        return;
    }
    Ps4Gl3HandleDrawElementsEx(State, mode, count, type, indices, basevertex, 0);
}

static void APIENTRY
Ps4Gl3_glDrawRangeElements(
    GLenum mode,
    GLuint start,
    GLuint end,
    GLsizei count,
    GLenum type,
    const GLvoid *indices)
{
    Ps4Gl3DrawRangeElements(mode, start, end, count, type, indices, 0, "glDrawRangeElements");
}

static void APIENTRY
Ps4Gl3_glDrawElementsBaseVertex(
    GLenum mode,
    GLsizei count,
    GLenum type,
    const GLvoid *indices,
    GLint basevertex)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State != NULL)
        Ps4Gl3HandleDrawElementsEx(State, mode, count, type, indices, basevertex, 0);
}

static void APIENTRY
Ps4Gl3_glDrawRangeElementsBaseVertex(
    GLenum mode,
    GLuint start,
    GLuint end,
    GLsizei count,
    GLenum type,
    const GLvoid *indices,
    GLint basevertex)
{
    Ps4Gl3DrawRangeElements(mode, start, end, count, type, indices, basevertex,
                           "glDrawRangeElementsBaseVertex");
}

static GLsizei
Ps4Gl3GetInstancedDrawIterations(
    PPS4OGL_GL3_STATE State, GLsizei Count, GLsizei InstanceCount, LPCSTR Where)
{
    if (State == NULL)
        return 0;
    if (Count < 0 || InstanceCount < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, Where);
        return 0;
    }
    return (Count == 0 || InstanceCount == 0) ? 1 : InstanceCount;
}

static void APIENTRY
Ps4Gl3_glDrawArraysInstanced(
    GLenum mode,
    GLint first,
    GLsizei count,
    GLsizei instancecount)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    GLsizei Iterations = Ps4Gl3GetInstancedDrawIterations(State, count, instancecount,
                                                         "glDrawArraysInstanced");
    GLsizei Inst;
    for (Inst = 0; Inst < Iterations; Inst++)
        Ps4Gl3HandleDrawArraysEx(State, mode, first, instancecount == 0 ? 0 : count, (ULONG)Inst);
}

static void APIENTRY
Ps4Gl3_glDrawElementsInstanced(
    GLenum mode,
    GLsizei count,
    GLenum type,
    const GLvoid *indices,
    GLsizei instancecount)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    GLsizei Iterations = Ps4Gl3GetInstancedDrawIterations(State, count, instancecount,
                                                         "glDrawElementsInstanced");
    GLsizei Inst;
    for (Inst = 0; Inst < Iterations; Inst++)
        Ps4Gl3HandleDrawElementsEx(State, mode, instancecount == 0 ? 0 : count,
                                    type, indices, 0, (ULONG)Inst);
}

static void APIENTRY
Ps4Gl3_glDrawElementsInstancedBaseVertex(
    GLenum mode,
    GLsizei count,
    GLenum type,
    const GLvoid *indices,
    GLsizei instancecount,
    GLint basevertex)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    GLsizei Iterations = Ps4Gl3GetInstancedDrawIterations(State, count, instancecount,
                                                         "glDrawElementsInstancedBaseVertex");
    GLsizei Inst;
    for (Inst = 0; Inst < Iterations; Inst++)
        Ps4Gl3HandleDrawElementsEx(State, mode, instancecount == 0 ? 0 : count,
                                    type, indices, basevertex, (ULONG)Inst);
}

static void APIENTRY
Ps4Gl3_glMultiDrawElementsBaseVertex(
    GLenum mode,
    const GLsizei *count,
    GLenum type,
    const GLvoid *const *indices,
    GLsizei drawcount,
    const GLint *basevertex)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    BOOL Empty = TRUE;
    GLsizei I;
    if (State == NULL ||
        !Ps4OglValidateMultiDraw(drawcount, count, indices, "glMultiDrawElementsBaseVertex"))
    {
        return;
    }
    for (I = 0; I < drawcount; I++)
    {
        if (count[I] == 0)
            continue;
        if (basevertex == NULL)
        {
            Ps4Gl3SetError(State, GL_INVALID_VALUE, "glMultiDrawElementsBaseVertex");
            return;
        }
        Ps4Gl3HandleDrawElementsEx(State, mode, count[I], type, indices[I], basevertex[I], 0);
        Empty = FALSE;
    }
    if (Empty)
        Ps4Gl3HandleDrawElementsEx(State, mode, 0, type, NULL, 0, 0);
}

static GLuint APIENTRY
Ps4Gl3_glCreateShader(GLenum type)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SHADER Shader;

    if (State == NULL)
        return 0;
    if (type != GL_VERTEX_SHADER && type != GL_FRAGMENT_SHADER && type != GL_GEOMETRY_SHADER)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glCreateShader");
        return 0;
    }

    if (State->ShaderCount == State->ShaderCapacity)
    {
        ULONG NewCap = State->ShaderCapacity == 0 ? 16 : State->ShaderCapacity * 2;
        PPS4OGL_GL3_SHADER NewArr;
        SIZE_T Bytes = (SIZE_T)NewCap * sizeof(PS4OGL_GL3_SHADER);
        if (State->Shaders == NULL)
            NewArr = (PPS4OGL_GL3_SHADER)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Bytes);
        else
            NewArr = (PPS4OGL_GL3_SHADER)HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, State->Shaders, Bytes);
        if (NewArr == NULL)
        {
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glCreateShader");
            return 0;
        }
        State->Shaders = NewArr;
        State->ShaderCapacity = NewCap;
    }

    Shader = &State->Shaders[State->ShaderCount++];
    ZeroMemory(Shader, sizeof(*Shader));
    Shader->Id = (GLuint)InterlockedIncrement(&State->LastObjectId);
    Shader->Type = type;
    return Shader->Id;
}

static void APIENTRY
Ps4Gl3_glDeleteShader(GLuint shader)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SHADER S;

    if (State == NULL || shader == 0)
        return;
    S = Ps4Gl3FindShader(State, shader);
    if (S == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDeleteShader");
        return;
    }
    S->DeletePending = GL_TRUE;
    Ps4Gl3MaybeReapShader(State, shader);
}

static GLboolean APIENTRY
Ps4Gl3_glIsShader(GLuint shader)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL || shader == 0)
        return GL_FALSE;
    return Ps4Gl3FindShader(State, shader) != NULL ? GL_TRUE : GL_FALSE;
}

static void APIENTRY
Ps4Gl3_glShaderSource(
    GLuint shader,
    GLsizei count,
    const GLchar *const *string,
    const GLint *length)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SHADER S;
    SIZE_T TotalLen = 0;
    GLsizei I;
    CHAR *Buf;
    SIZE_T Off = 0;

    if (State == NULL)
        return;
    if (count < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glShaderSource");
        return;
    }
    S = Ps4Gl3FindShader(State, shader);
    if (S == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glShaderSource");
        return;
    }

    for (I = 0; I < count; I++)
    {
        LPCSTR Part = (string != NULL) ? string[I] : NULL;
        if (Part == NULL)
            continue;
        if (length != NULL && length[I] >= 0)
            TotalLen += (SIZE_T)length[I];
        else
            TotalLen += strlen(Part);
    }

    Buf = (CHAR *)HeapAlloc(GetProcessHeap(), 0, TotalLen + 1);
    if (Buf == NULL)
    {
        Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glShaderSource");
        return;
    }

    for (I = 0; I < count; I++)
    {
        LPCSTR Part = (string != NULL) ? string[I] : NULL;
        SIZE_T Len;
        if (Part == NULL)
            continue;
        Len = (length != NULL && length[I] >= 0) ? (SIZE_T)length[I] : strlen(Part);
        if (Len > 0)
        {
            CopyMemory(Buf + Off, Part, Len);
            Off += Len;
        }
    }
    Buf[Off] = '\0';

    if (S->Source != NULL && S->Source != S->CompiledSource)
        HeapFree(GetProcessHeap(), 0, S->Source);
    S->Source = Buf;
    S->SourceLength = Off;
}

static void APIENTRY
Ps4Gl3_glCompileShader(GLuint shader)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SHADER S;
    CHAR *Clean;
    LPCSTR NonSpace;

    if (State == NULL)
        return;
    S = Ps4Gl3FindShader(State, shader);
    if (S == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glCompileShader");
        return;
    }

    Ps4Gl3DiscardCompiledShaderSource(S);
    S->InfoLog[0] = '\0';

    if (S->Type == GL_GEOMETRY_SHADER)
    {
        Ps4Gl3CopyString(S->InfoLog, sizeof(S->InfoLog), "error: geometry shaders are not supported by the PS4 backend");
        return;
    }

    if (S->Source == NULL || S->SourceLength == 0)
    {
        Ps4Gl3CopyString(S->InfoLog, sizeof(S->InfoLog), "error: empty shader source");
        return;
    }

    Clean = Ps4Gl3StripComments(S->Source);
    if (Clean == NULL)
    {
        Ps4Gl3CopyString(S->InfoLog, sizeof(S->InfoLog), "error: out of memory");
        return;
    }

    NonSpace = Ps4Gl3SkipSpace(Clean);
    if (*NonSpace == '\0')
    {
        Ps4Gl3CopyString(S->InfoLog, sizeof(S->InfoLog), "error: empty shader source");
        HeapFree(GetProcessHeap(), 0, Clean);
        return;
    }

    if (Ps4OglIsCurrentCoreProfile() &&
        !GlslGcnValidateShaderSyntax(S->Source, S->Type == GL_FRAGMENT_SHADER,
                                     S->InfoLog, sizeof(S->InfoLog)))
    {
        HeapFree(GetProcessHeap(), 0, Clean);
        return;
    }

    /* Note: WineD3D attaches helper shaders without main() (e.g. setup_vs_output);
     * do not reject shaders solely for lacking main(). */
    Ps4Gl3AnalyzeShaderSource(S, Clean);
    HeapFree(GetProcessHeap(), 0, Clean);
    S->CompiledSource = S->Source;
}

static void APIENTRY
Ps4Gl3_glGetShaderiv(GLuint shader, GLenum pname, GLint *params)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SHADER S;

    if (State == NULL || params == NULL)
        return;
    S = Ps4Gl3FindShader(State, shader);
    if (S == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetShaderiv");
        return;
    }

    switch (pname)
    {
        case GL_SHADER_TYPE:
            *params = (GLint)S->Type;
            break;
        case GL_DELETE_STATUS:
            *params = S->DeletePending ? GL_TRUE : GL_FALSE;
            break;
        case GL_COMPILE_STATUS:
            *params = S->CompiledSource != NULL ? GL_TRUE : GL_FALSE;
            break;
        case GL_INFO_LOG_LENGTH:
            *params = (S->InfoLog[0] != '\0') ? (GLint)(strlen(S->InfoLog) + 1) : 0;
            break;
        case GL_SHADER_SOURCE_LENGTH:
            *params = (S->Source != NULL) ? (GLint)(S->SourceLength + 1) : 0;
            break;
        default:
            Ps4Gl3SetError(State, GL_INVALID_ENUM, "glGetShaderiv");
            break;
    }
}

static void APIENTRY
Ps4Gl3_glGetShaderInfoLog(GLuint shader, GLsizei maxLength, GLsizei *length, GLchar *infoLog)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SHADER S;
    SIZE_T Len;

    if (State == NULL)
        return;
    if (maxLength < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetShaderInfoLog");
        return;
    }
    S = Ps4Gl3FindShader(State, shader);
    if (S == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetShaderInfoLog");
        return;
    }

    Len = strlen(S->InfoLog);
    if (maxLength == 0)
    {
        if (length != NULL)
            *length = 0;
        return;
    }
    if (Len >= (SIZE_T)maxLength)
        Len = (SIZE_T)maxLength - 1;
    if (infoLog != NULL)
    {
        CopyMemory(infoLog, S->InfoLog, Len);
        infoLog[Len] = '\0';
    }
    if (length != NULL)
        *length = (GLsizei)Len;
}

static void APIENTRY
Ps4Gl3_glGetShaderSource(GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *source)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SHADER S;
    SIZE_T Len;

    if (State == NULL)
        return;
    if (bufSize < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetShaderSource");
        return;
    }
    S = Ps4Gl3FindShader(State, shader);
    if (S == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetShaderSource");
        return;
    }

    Len = (S->Source != NULL) ? S->SourceLength : 0;
    if (bufSize == 0)
    {
        if (length != NULL)
            *length = 0;
        return;
    }
    if (Len >= (SIZE_T)bufSize)
        Len = (SIZE_T)bufSize - 1;
    if (source != NULL)
    {
        if (Len > 0 && S->Source != NULL)
            CopyMemory(source, S->Source, Len);
        source[Len] = '\0';
    }
    if (length != NULL)
        *length = (GLsizei)Len;
}

static GLuint APIENTRY
Ps4Gl3_glCreateProgram(void)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;

    if (State == NULL)
        return 0;

    AcquireSRWLockExclusive(&State->ProgramLock);
    if (State->ProgramCount == State->ProgramCapacity)
    {
        ULONG NewCap = State->ProgramCapacity == 0 ? 16 : State->ProgramCapacity * 2;
        PPS4OGL_GL3_PROGRAM *NewArr = NULL;
        SIZE_T Bytes = (SIZE_T)NewCap * sizeof(*NewArr);
        if (NewCap > State->ProgramCapacity && Bytes / sizeof(*NewArr) == NewCap)
        {
            if (State->Programs == NULL)
                NewArr = HeapAlloc(GetProcessHeap(), 0, Bytes);
            else
                NewArr = HeapReAlloc(GetProcessHeap(), 0, State->Programs, Bytes);
        }
        if (NewArr == NULL)
        {
            ReleaseSRWLockExclusive(&State->ProgramLock);
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glCreateProgram");
            return 0;
        }
        State->Programs = NewArr;
        State->ProgramCapacity = NewCap;
    }

    Prog = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Prog));
    if (Prog == NULL)
    {
        ReleaseSRWLockExclusive(&State->ProgramLock);
        Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glCreateProgram");
        return 0;
    }
    Prog->Id = (GLuint)InterlockedIncrement(&State->LastObjectId);
    Prog->PosLocation = -1;
    Prog->ColorLocation = -1;
    Prog->TexCoordLocation = -1;
    Prog->MatrixUniformCount = 0;
    {
        ULONG Mi;
        for (Mi = 0; Mi < PS4OGL_GL3_MAX_MAT4_UNIFORMS; Mi++)
            Prog->MatrixUniformIdx[Mi] = -1;
    }
    Prog->PosFixupUniformIdx = -1;
    Prog->SamplerUniformIdx = -1;
    Prog->ColorUniformIdx = -1;
    State->Programs[State->ProgramCount++] = Prog;
    ReleaseSRWLockExclusive(&State->ProgramLock);
    return Prog->Id;
}

static void APIENTRY
Ps4Gl3_glDeleteProgram(GLuint program)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;

    if (State == NULL || program == 0)
        return;
    AcquireSRWLockExclusive(&State->ProgramLock);
    Prog = Ps4Gl3FindProgramLocked(State, program);
    if (Prog == NULL)
    {
        ReleaseSRWLockExclusive(&State->ProgramLock);
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDeleteProgram");
        return;
    }
    Prog->DeletePending = GL_TRUE;
    Ps4Gl3MaybeReapProgramLocked(State, Prog);
    ReleaseSRWLockExclusive(&State->ProgramLock);
}

static GLboolean APIENTRY
Ps4Gl3_glIsProgram(GLuint program)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL || program == 0)
        return GL_FALSE;
    return Ps4Gl3FindProgram(State, program) != NULL ? GL_TRUE : GL_FALSE;
}

static void APIENTRY
Ps4Gl3_glAttachShader(GLuint program, GLuint shader)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    PPS4OGL_GL3_SHADER S;
    ULONG I;

    if (State == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    S = Ps4Gl3FindShader(State, shader);
    if (Prog == NULL || S == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glAttachShader");
        return;
    }
    for (I = 0; I < Prog->AttachedCount; I++)
    {
        if (Prog->AttachedShaders[I] == shader)
        {
            Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glAttachShader");
            return;
        }
    }
    if (Prog->AttachedCount >= PS4OGL_GL3_MAX_ATTACHED)
    {
        Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glAttachShader");
        return;
    }
    Prog->AttachedShaders[Prog->AttachedCount++] = shader;
    S->AttachCount++;
}

static void APIENTRY
Ps4Gl3_glDetachShader(GLuint program, GLuint shader)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    ULONG I;

    if (State == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDetachShader");
        return;
    }
    for (I = 0; I < Prog->AttachedCount; I++)
    {
        if (Prog->AttachedShaders[I] == shader)
        {
            PPS4OGL_GL3_SHADER S = Ps4Gl3FindShader(State, shader);
            Prog->AttachedCount--;
            if (I < Prog->AttachedCount)
                Prog->AttachedShaders[I] = Prog->AttachedShaders[Prog->AttachedCount];
            if (S != NULL && S->AttachCount > 0)
                S->AttachCount--;
            Ps4Gl3MaybeReapShader(State, shader);
            return;
        }
    }
    Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glDetachShader");
}

static void APIENTRY
Ps4Gl3_glGetAttachedShaders(
    GLuint program,
    GLsizei maxCount,
    GLsizei *count,
    GLuint *shaders)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    GLsizei CopyCount, I;

    if (State == NULL)
        return;
    if (maxCount < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetAttachedShaders");
        return;
    }
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetAttachedShaders");
        return;
    }

    CopyCount = (GLsizei)Prog->AttachedCount;
    if (CopyCount > maxCount)
        CopyCount = maxCount;
    if (shaders != NULL)
    {
        for (I = 0; I < CopyCount; I++)
            shaders[I] = Prog->AttachedShaders[I];
    }
    if (count != NULL)
        *count = CopyCount;
}

static void APIENTRY
Ps4Gl3_glBindAttribLocation(GLuint program, GLuint index, const GLchar *name)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    ULONG I;

    if (State == NULL || name == NULL)
        return;
    if (index >= PS4OGL_GL3_MAX_ATTRIBS)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glBindAttribLocation");
        return;
    }
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glBindAttribLocation");
        return;
    }
    for (I = 0; I < Prog->ExplicitBindingCount; I++)
    {
        if (strcmp(Prog->ExplicitBindings[I].Name, name) == 0)
        {
            Prog->ExplicitBindings[I].Location = index;
            return;
        }
    }
    if (Prog->ExplicitBindingCount < PS4OGL_GL3_MAX_BOUND_ATTRIBS)
    {
        Ps4Gl3CopyString(Prog->ExplicitBindings[Prog->ExplicitBindingCount].Name,
                         sizeof(Prog->ExplicitBindings[Prog->ExplicitBindingCount].Name),
                         name);
        Prog->ExplicitBindings[Prog->ExplicitBindingCount].Location = index;
        Prog->ExplicitBindingCount++;
    }
}

static GLint
Ps4Gl3FindProgramUniformByName(
    _In_ const PS4OGL_GL3_PROGRAM *Prog,
    _In_ LPCSTR Name)
{
    ULONG I;
    SIZE_T Len;
    LPCSTR LBracket;

    if (Name == NULL || Name[0] == '\0')
        return -1;
    for (I = 0; I < Prog->UniformCount; I++)
    {
        if (strcmp(Prog->Uniforms[I].Name, Name) == 0)
            return (GLint)I;
    }

    /* OpenGL spec: "foo[k]" addresses element k of array uniform "foo" (or "foo[0]"). */
    Len = strlen(Name);
    LBracket = strrchr(Name, '[');
    if (LBracket != NULL && LBracket > Name && Name[Len - 1] == ']')
    {
        ULONG ElemIdx = 0;
        LPCSTR P = LBracket + 1;
        BOOL ValidDigits = (*P >= '0' && *P <= '9');

        while (P < Name + Len - 1)
        {
            if (*P < '0' || *P > '9')
            {
                ValidDigits = FALSE;
                break;
            }
            if (ElemIdx < 0x7FFFu)
                ElemIdx = ElemIdx * 10u + (ULONG)(*P - '0');
            P++;
        }

        if (ValidDigits && ElemIdx < 0x7FFFu)
        {
            CHAR BaseName[PS4OGL_GL3_MAX_NAME];
            SIZE_T BaseLen = (SIZE_T)(LBracket - Name);
            if (BaseLen >= sizeof(BaseName))
                BaseLen = sizeof(BaseName) - 1;
            CopyMemory(BaseName, Name, BaseLen);
            BaseName[BaseLen] = '\0';

            for (I = 0; I < Prog->UniformCount; I++)
            {
                const PS4OGL_GL3_PROGRAM_UNIFORM *U = &Prog->Uniforms[I];
                ULONG ArrSz = (U->ArraySize > 0u) ? U->ArraySize : 1u;
                BOOL Match = (strcmp(U->Name, BaseName) == 0);
                if (!Match &&
                    strncmp(U->Name, BaseName, BaseLen) == 0 &&
                    strcmp(U->Name + BaseLen, "[0]") == 0)
                {
                    Match = TRUE;
                }
                if (Match && ElemIdx < ArrSz)
                    return (GLint)(((ElemIdx & 0x7FFFu) << 16) | (I & 0xFFFFu));
            }
        }
    }

    return -1;
}

static VOID
Ps4Gl3AddProgramUniform(
    _Inout_ PPS4OGL_GL3_PROGRAM Prog,
    _In_ const PS4OGL_GL3_SHADER_UNIFORM *Src)
{
    PS4OGL_GL3_PROGRAM_UNIFORM *Dst;
    if (Ps4Gl3FindProgramUniformByName(Prog, Src->Name) >= 0)
        return;
    if (Prog->UniformCount >= PS4OGL_GL3_MAX_UNIFORMS)
        return;
    Dst = &Prog->Uniforms[Prog->UniformCount++];
    ZeroMemory(Dst, sizeof(*Dst));
    Ps4Gl3CopyString(Dst->Name, sizeof(Dst->Name), Src->Name);
    Dst->Kind = Src->Kind;
    Dst->ArraySize = 1u;
    Dst->GcnUniformIdx = -1;

    if (strcmp(Src->Name, "pos_fixup") == 0)
    {
        /* Neutral pos_fixup: scale=(1,1), bias=(0,0) */
        Dst->FloatVal[0] = 1.0f;
        Dst->FloatVal[1] = 1.0f;
        Dst->FloatVal[2] = 0.0f;
        Dst->FloatVal[3] = 0.0f;
    }
    else if (Src->Kind == Ps4Gl3UniformMat4)
    {
        Ps4Gl3SetIdentityMat4(Dst->FloatVal);
    }
    else if (Src->Kind == Ps4Gl3UniformMat3)
    {
        Dst->FloatVal[0] = 1.0f;
        Dst->FloatVal[4] = 1.0f;
        Dst->FloatVal[8] = 1.0f;
    }
    else if (Src->Kind == Ps4Gl3UniformMat2)
    {
        Dst->FloatVal[0] = 1.0f;
        Dst->FloatVal[3] = 1.0f;
    }
    else if (Src->Kind == Ps4Gl3UniformVec4)
    {
        Dst->FloatVal[0] = 1.0f;
        Dst->FloatVal[1] = 1.0f;
        Dst->FloatVal[2] = 1.0f;
        Dst->FloatVal[3] = 1.0f;
    }
    else if (Src->Kind == Ps4Gl3UniformSampler2D || Src->Kind == Ps4Gl3UniformInt)
    {
        Dst->IntVal[0] = 0;
    }
}

static VOID
Ps4Gl3AddProgramUbo(
    _Inout_ PPS4OGL_GL3_PROGRAM Prog,
    _In_ LPCSTR Name)
{
    ULONG I;
    if (Name == NULL || Name[0] == '\0' || Prog->UboCount >= PS4OGL_GL3_MAX_UBOS)
        return;
    for (I = 0; I < Prog->UboCount; I++)
    {
        if (strcmp(Prog->Ubos[I].Name, Name) == 0)
            return;
    }
    Ps4Gl3CopyString(Prog->Ubos[Prog->UboCount].Name,
                     sizeof(Prog->Ubos[Prog->UboCount].Name),
                     Name);
    Prog->Ubos[Prog->UboCount].Binding = 0;
    Prog->Ubos[Prog->UboCount].ByteSize = 256u;
    Prog->Ubos[Prog->UboCount].CbSlot = 0u;
    Prog->UboCount++;
}

static PS4OGL_GL3_UNIFORM_KIND
Ps4Gl3MapGcnUniformKind(
    _In_ const GLSL_GCN_UNIFORM_DESC *G)
{
    if (G->BaseType == GLSL_BT_SAMPLER)
        return Ps4Gl3UniformSampler2D;
    if (G->BaseType == GLSL_BT_INT || G->BaseType == GLSL_BT_UINT || G->BaseType == GLSL_BT_BOOL)
        return Ps4Gl3UniformInt;
    if (G->Cols == 4u && G->Rows == 4u)
        return Ps4Gl3UniformMat4;
    if (G->Cols == 3u && G->Rows == 3u)
        return Ps4Gl3UniformMat3;
    if (G->Cols == 2u && G->Rows == 2u)
        return Ps4Gl3UniformMat2;
    if (G->Cols == 1u)
    {
        if (G->Rows == 4u) return Ps4Gl3UniformVec4;
        if (G->Rows == 3u) return Ps4Gl3UniformVec3;
        if (G->Rows == 2u) return Ps4Gl3UniformVec2;
    }
    return Ps4Gl3UniformFloat;
}

static LPCSTR
Ps4Gl3ConcatStageSources(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ const PS4OGL_GL3_PROGRAM *Prog,
    _In_ GLenum StageType,
    _Out_ CHAR **AllocatedOut)
{
    ULONG MatchCount = 0;
    LPCSTR SingleSrc = NULL;
    SIZE_T TotalLen = 128;
    CHAR VersionLine[96];
    CHAR *Buf;
    CHAR *Dst;
    ULONG I;

    *AllocatedOut = NULL;
    VersionLine[0] = '\0';

    for (I = 0; I < Prog->AttachedCount; I++)
    {
        PPS4OGL_GL3_SHADER S = Ps4Gl3FindShader(State, Prog->AttachedShaders[I]);
        if (S != NULL && S->Type == StageType && S->CompiledSource != NULL)
        {
            MatchCount++;
            SingleSrc = S->CompiledSource;
            TotalLen += strlen(SingleSrc) + 2;
        }
    }

    if (MatchCount == 0u)
        return NULL;
    if (MatchCount == 1u)
        return SingleSrc;

    /* Find first #version directive so secondary helper shaders don't emit duplicate #version. */
    for (I = 0; I < Prog->AttachedCount; I++)
    {
        PPS4OGL_GL3_SHADER S = Ps4Gl3FindShader(State, Prog->AttachedShaders[I]);
        LPCSTR P;
        if (S == NULL || S->Type != StageType || S->CompiledSource == NULL)
            continue;
        P = S->CompiledSource;
        while (*P != '\0')
        {
            LPCSTR LineStart = P;
            while (*P == ' ' || *P == '\t')
                P++;
            if (strncmp(P, "#version", 8) == 0 && VersionLine[0] == '\0')
            {
                LPCSTR End = P;
                SIZE_T L;
                while (*End != '\0' && *End != '\n' && *End != '\r')
                    End++;
                L = (SIZE_T)(End - P);
                if (L >= sizeof(VersionLine) - 1)
                    L = sizeof(VersionLine) - 2;
                CopyMemory(VersionLine, P, L);
                VersionLine[L] = '\n';
                VersionLine[L + 1] = '\0';
                break;
            }
            P = LineStart;
            while (*P != '\0' && *P != '\n')
                P++;
            if (*P == '\n')
                P++;
        }
        if (VersionLine[0] != '\0')
            break;
    }

    Buf = (CHAR *)HeapAlloc(GetProcessHeap(), 0, TotalLen);
    if (Buf == NULL)
        return NULL;

    Dst = Buf;
    if (VersionLine[0] != '\0')
    {
        SIZE_T VL = strlen(VersionLine);
        CopyMemory(Dst, VersionLine, VL);
        Dst += VL;
    }

    for (I = 0; I < Prog->AttachedCount; I++)
    {
        PPS4OGL_GL3_SHADER S = Ps4Gl3FindShader(State, Prog->AttachedShaders[I]);
        LPCSTR P;
        if (S == NULL || S->Type != StageType || S->CompiledSource == NULL)
            continue;
        P = S->CompiledSource;
        while (*P != '\0')
        {
            LPCSTR LineStart = P;
            LPCSTR Trim = P;
            LPCSTR LineEnd;
            while (*Trim == ' ' || *Trim == '\t')
                Trim++;
            LineEnd = P;
            while (*LineEnd != '\0' && *LineEnd != '\n')
                LineEnd++;
            if (*LineEnd == '\n')
                LineEnd++;

            if (strncmp(Trim, "#version", 8) != 0)
            {
                SIZE_T Chunk = (SIZE_T)(LineEnd - LineStart);
                CopyMemory(Dst, LineStart, Chunk);
                Dst += Chunk;
            }
            P = LineEnd;
        }
        *Dst++ = '\n';
    }
    *Dst = '\0';

    *AllocatedOut = Buf;
    return Buf;
}

static BOOL
Ps4Gl3BuildGcnProgram(
    _In_ PPS4OGL_GL3_STATE State,
    _Inout_ PPS4OGL_GL3_PROGRAM Prog,
    _Out_ GLSL_GCN_PROGRAM_OUT *Gcn)
{
    CHAR *VsAlloc = NULL;
    CHAR *FsAlloc = NULL;
    LPCSTR VsSrc;
    LPCSTR FsSrc;
    GLSL_GCN_LINK_INPUT LinkIn;
    ULONG I;
    BOOL Built = FALSE;

    VsSrc = Ps4Gl3ConcatStageSources(State, Prog, GL_VERTEX_SHADER, &VsAlloc);
    FsSrc = Ps4Gl3ConcatStageSources(State, Prog, GL_FRAGMENT_SHADER, &FsAlloc);
    if (VsSrc == NULL || FsSrc == NULL)
    {
        Ps4Gl3CopyString(Prog->InfoLog, sizeof(Prog->InfoLog), "error: could not assemble GLSL stage sources");
        goto Cleanup;
    }

    ZeroMemory(&LinkIn, sizeof(LinkIn));
    LinkIn.VsSource = VsSrc;
    LinkIn.FsSource = FsSrc;
    LinkIn.FragBindings = Prog->FragBindings;
    LinkIn.FragBindingCount = Prog->FragBindingCount;
    LinkIn.FragExportLimit = Ps4OglSupportsMrt() ? 0u : 1u;
    LinkIn.FragBuildBlendVariant = 1u;
    LinkIn.ExplicitAttribCount = (Prog->ExplicitBindingCount < GLSL_GCN_MAX_ATTRIBS)
        ? Prog->ExplicitBindingCount
        : GLSL_GCN_MAX_ATTRIBS;
    for (I = 0; I < LinkIn.ExplicitAttribCount; I++)
    {
        Ps4Gl3CopyString(LinkIn.ExplicitAttribs[I].Name,
                         sizeof(LinkIn.ExplicitAttribs[I].Name),
                         Prog->ExplicitBindings[I].Name);
        LinkIn.ExplicitAttribs[I].Location = (int)Prog->ExplicitBindings[I].Location;
    }

    Built = GlslGcnLinkProgram(&LinkIn, Gcn) != 0;
    if (!Built)
        Ps4Gl3CopyString(Prog->InfoLog, sizeof(Prog->InfoLog),
                         Gcn->ErrorLog[0] != '\0' ? Gcn->ErrorLog : "error: GCN link failed");

Cleanup:
    if (VsAlloc != NULL)
        HeapFree(GetProcessHeap(), 0, VsAlloc);
    if (FsAlloc != NULL)
        HeapFree(GetProcessHeap(), 0, FsAlloc);
    return Built;
}

static VOID
Ps4Gl3ApplyGcnReflection(_Inout_ PPS4OGL_GL3_PROGRAM Prog)
{
    ULONG I;

    /* Reconcile reflected attributes with the compiled GCN VS input slots/locations. */
    Prog->AttribCount = 0;
    for (I = 0; I < Prog->Gcn.AttribCount && Prog->AttribCount < PS4OGL_GL3_MAX_ATTRIBS; I++)
    {
        const GLSL_GCN_ATTRIB_DESC *GA = &Prog->Gcn.Attribs[I];
        PS4OGL_GL3_PROGRAM_ATTRIB *PA;
        if (GA->BuiltIn != GLSL_ATTRIB_GENERIC)
            continue;
        PA = &Prog->Attribs[Prog->AttribCount++];
        Ps4Gl3CopyString(PA->Name, sizeof(PA->Name), GA->Name);
        PA->Location = GA->Location;
        PA->Components = (INT)GA->Components;
    }

    /* Reconcile reflected user uniforms with CB0 offsets/array sizes/samplers. */
    Prog->UniformCount = 0;
    for (I = 0; I < Prog->Gcn.UniformCount && Prog->UniformCount < PS4OGL_GL3_MAX_UNIFORMS; I++)
    {
        const GLSL_GCN_UNIFORM_DESC *GU = &Prog->Gcn.Uniforms[I];
        PS4OGL_GL3_PROGRAM_UNIFORM *PU;

        if (GU->BuiltIn != GLSL_BUILTIN_NONE)
            continue;

        PU = &Prog->Uniforms[Prog->UniformCount++];
        ZeroMemory(PU, sizeof(*PU));
        Ps4Gl3CopyString(PU->Name, sizeof(PU->Name), GU->Name);
        PU->Kind = Ps4Gl3MapGcnUniformKind(GU);
        PU->GlType = (GLenum)GU->GlType;
        PU->ArraySize = (GU->ArraySize > 0u) ? GU->ArraySize : 1u;
        PU->GcnUniformIdx = (INT)I;

        if (strcmp(GU->Name, "pos_fixup") == 0)
        {
            PU->FloatVal[0] = 1.0f;
            PU->FloatVal[1] = 1.0f;
            PU->FloatVal[2] = 0.0f;
            PU->FloatVal[3] = 0.0f;
            if (GU->CbOffset != 0xFFFFFFFFu && GU->CbOffset + 16u <= Prog->Gcn.Cb0Bytes)
                CopyMemory(Prog->Cb0Shadow + GU->CbOffset, PU->FloatVal, 16u);
        }
    }

    /* Reconcile reflected UBOs (CB1..CB3). */
    Prog->UboCount = 0;
    for (I = 0; I < Prog->Gcn.UboCount && Prog->UboCount < PS4OGL_GL3_MAX_UBOS; I++)
    {
        const GLSL_GCN_UBO_DESC *GB = &Prog->Gcn.Ubos[I];
        PS4OGL_GL3_PROGRAM_UBO *PB = &Prog->Ubos[Prog->UboCount++];
        Ps4Gl3CopyString(PB->Name, sizeof(PB->Name), GB->BlockName);
        PB->Binding = (GB->ExplicitBinding >= 0 && GB->ExplicitBinding < PS4OGL_GL3_MAX_UBOS)
            ? (GLuint)GB->ExplicitBinding
            : 0u;
        PB->ByteSize = (GB->ByteSize > 0u) ? GB->ByteSize : 256u;
        PB->CbSlot = GB->CbSlot;
    }
}

static VOID
Ps4Gl3AddMergedAttrib(
    _Inout_ PPS4OGL_GL3_PROGRAM Prog,
    _In_ const PS4OGL_GL3_SHADER_INPUT *Src,
    _Inout_updates_(PS4OGL_GL3_MAX_ATTRIBS) BOOL *UsedLocs)
{
    ULONG I;
    PS4OGL_GL3_PROGRAM_ATTRIB *Attr;
    GLint Loc = -1;
    ULONG B;

    for (I = 0; I < Prog->AttribCount; I++)
    {
        if (strcmp(Prog->Attribs[I].Name, Src->Name) == 0)
        {
            if (Prog->Attribs[I].Location < 0 &&
                Src->ExplicitLocation >= 0 &&
                Src->ExplicitLocation < PS4OGL_GL3_MAX_ATTRIBS)
            {
                Prog->Attribs[I].Location = Src->ExplicitLocation;
                UsedLocs[Src->ExplicitLocation] = TRUE;
            }
            return;
        }
    }
    if (Prog->AttribCount >= PS4OGL_GL3_MAX_ATTRIBS)
        return;

    Attr = &Prog->Attribs[Prog->AttribCount++];
    Ps4Gl3CopyString(Attr->Name, sizeof(Attr->Name), Src->Name);
    Attr->Components = Src->Components;

    if (Src->ExplicitLocation >= 0 && Src->ExplicitLocation < PS4OGL_GL3_MAX_ATTRIBS)
    {
        Loc = Src->ExplicitLocation;
    }
    else
    {
        for (B = 0; B < Prog->ExplicitBindingCount; B++)
        {
            if (strcmp(Prog->ExplicitBindings[B].Name, Attr->Name) == 0)
            {
                Loc = (GLint)Prog->ExplicitBindings[B].Location;
                break;
            }
        }
    }

    Attr->Location = Loc;
    if (Loc >= 0 && Loc < PS4OGL_GL3_MAX_ATTRIBS)
        UsedLocs[Loc] = TRUE;
}

static GLint
Ps4Gl3FindProgramAttribLocByName(
    _In_ const PS4OGL_GL3_PROGRAM *Prog,
    _In_ LPCSTR Name)
{
    ULONG I;
    if (Name == NULL || Name[0] == '\0')
        return -1;
    for (I = 0; I < Prog->AttribCount; I++)
    {
        if (strcmp(Prog->Attribs[I].Name, Name) == 0)
            return Prog->Attribs[I].Location;
    }
    return -1;
}

static void APIENTRY
Ps4Gl3_glLinkProgram(GLuint program)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    GLSL_GCN_PROGRAM_OUT *Gcn;
    UCHAR *Cb0Shadow = NULL;
    BOOL GcnBuilt;
    BOOL HasVs = FALSE;
    BOOL HasFs = FALSE;
    CHAR MergedPosName[PS4OGL_GL3_MAX_NAME];
    CHAR MergedColorName[PS4OGL_GL3_MAX_NAME];
    CHAR MergedTexCoordName[PS4OGL_GL3_MAX_NAME];
    CHAR MergedMatrixNames[PS4OGL_GL3_MAX_MAT4_UNIFORMS][PS4OGL_GL3_MAX_NAME];
    ULONG MergedMatrixCount = 0;
    CHAR MergedFragColorUniform[PS4OGL_GL3_MAX_NAME];
    CHAR MergedSamplerUniform[PS4OGL_GL3_MAX_NAME];
    BOOL MergedHasFragConstColor = FALSE;
    GLfloat MergedFragConstColor[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    BOOL MergedIsFfpTransformed = FALSE;
    BOOL MergedForcePosWOne = FALSE;
    BOOL MergedSwapColorRB = FALSE;
    BOOL MergedHasSampler2D = FALSE;
    BOOL MergedFsUsesVertexColor = FALSE;
    ULONG I, J;
    BOOL UsedLocs[PS4OGL_GL3_MAX_ATTRIBS];

    if (State == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glLinkProgram");
        return;
    }

    Prog->Linked = GL_FALSE;
    Prog->Validated = GL_FALSE;
    Prog->InfoLog[0] = '\0';

    if (Prog->CaptureVaryingsRequested)
    {
        Ps4Gl3CopyString(Prog->InfoLog, sizeof(Prog->InfoLog),
                         "error: transform feedback capture is not supported by the PS4 backend");
        return;
    }

    for (I = 0; I < Prog->AttachedCount; I++)
    {
        PPS4OGL_GL3_SHADER S = Ps4Gl3FindShader(State, Prog->AttachedShaders[I]);
        if (S == NULL || S->CompiledSource == NULL)
        {
            Ps4Gl3CopyString(Prog->InfoLog, sizeof(Prog->InfoLog), "error: attached shader is not compiled");
            return;
        }
        if (S->Type == GL_VERTEX_SHADER)
            HasVs = TRUE;
        else if (S->Type == GL_FRAGMENT_SHADER)
            HasFs = TRUE;
    }

    if (!HasVs || !HasFs)
    {
        Ps4Gl3CopyString(Prog->InfoLog, sizeof(Prog->InfoLog), "error: program requires vertex and fragment shaders");
        return;
    }

    Gcn = HeapAlloc(GetProcessHeap(), 0, sizeof(*Gcn));
    if (Gcn == NULL)
    {
        Ps4Gl3CopyString(Prog->InfoLog, sizeof(Prog->InfoLog), "error: out of memory allocating GCN program");
        Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glLinkProgram");
        return;
    }

    GcnBuilt = Ps4Gl3BuildGcnProgram(State, Prog, Gcn);
    if (!GcnBuilt && Ps4OglIsCurrentCoreProfile())
    {
        HeapFree(GetProcessHeap(), 0, Gcn);
        return;
    }
    if (GcnBuilt)
    {
        Gcn->Cb0Bytes = max(Gcn->Cb0Bytes, 16u);
        Cb0Shadow = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Gcn->Cb0Bytes);
        if (Cb0Shadow == NULL)
        {
            GlslGcnFreeProgram(Gcn);
            HeapFree(GetProcessHeap(), 0, Gcn);
            Ps4Gl3CopyString(Prog->InfoLog, sizeof(Prog->InfoLog), "error: out of memory allocating uniform storage");
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glLinkProgram");
            return;
        }
    }

    /* A failed relink must leave executables already installed in a context intact. */
    Ps4Gl3ReleaseProgramGcn(State, Prog);
    if (GcnBuilt)
    {
        Prog->Gcn = *Gcn;
        Prog->GcnCompiled = TRUE;
        Prog->Cb0Shadow = Cb0Shadow;
    }
    HeapFree(GetProcessHeap(), 0, Gcn);

    Prog->AttribCount = 0;
    Prog->UniformCount = 0;
    Prog->UboCount = 0;
    Prog->PosLocation = -1;
    Prog->ColorLocation = -1;
    Prog->TexCoordLocation = -1;
    for (I = 0; I < PS4OGL_GL3_MAX_MAT4_UNIFORMS; I++)
        Prog->MatrixUniformIdx[I] = -1;
    Prog->MatrixUniformCount = 0;
    Prog->PosFixupUniformIdx = -1;
    Prog->SamplerUniformIdx = -1;
    Prog->ColorUniformIdx = -1;
    Prog->HasFragConstColor = FALSE;
    Prog->IsFfpTransformed = FALSE;
    Prog->ForcePosWOne = FALSE;
    Prog->SwapColorRB = FALSE;
    Prog->IsTextured = FALSE;
    Prog->TexturedOnly = FALSE;

    MergedPosName[0] = '\0';
    MergedColorName[0] = '\0';
    MergedTexCoordName[0] = '\0';
    MergedFragColorUniform[0] = '\0';
    MergedSamplerUniform[0] = '\0';
    ZeroMemory(UsedLocs, sizeof(UsedLocs));

    /* Merge all attached VS and FS shaders (WineD3D attaches helper shaders alongside main). */
    for (I = 0; I < Prog->AttachedCount; I++)
    {
        PPS4OGL_GL3_SHADER S = Ps4Gl3FindShader(State, Prog->AttachedShaders[I]);
        if (S == NULL)
            continue;

        for (J = 0; J < S->UniformCount; J++)
            Ps4Gl3AddProgramUniform(Prog, &S->Uniforms[J]);
        for (J = 0; J < S->UboCount; J++)
            Ps4Gl3AddProgramUbo(Prog, S->UboNames[J]);

        if (S->Type == GL_VERTEX_SHADER)
        {
            for (J = 0; J < S->InputCount; J++)
                Ps4Gl3AddMergedAttrib(Prog, &S->Inputs[J], UsedLocs);

            if (MergedPosName[0] == '\0' && S->PosInputName[0] != '\0')
                Ps4Gl3CopyString(MergedPosName, sizeof(MergedPosName), S->PosInputName);
            if (MergedColorName[0] == '\0' && S->ColorInputName[0] != '\0')
                Ps4Gl3CopyString(MergedColorName, sizeof(MergedColorName), S->ColorInputName);
            if (MergedTexCoordName[0] == '\0' && S->TexCoordInputName[0] != '\0')
                Ps4Gl3CopyString(MergedTexCoordName, sizeof(MergedTexCoordName), S->TexCoordInputName);

            for (J = 0; J < S->MatrixUniformCount && MergedMatrixCount < PS4OGL_GL3_MAX_MAT4_UNIFORMS; J++)
            {
                ULONG K;
                BOOL Exists = FALSE;
                for (K = 0; K < MergedMatrixCount; K++)
                {
                    if (strcmp(MergedMatrixNames[K], S->MatrixUniforms[J]) == 0)
                    {
                        Exists = TRUE;
                        break;
                    }
                }
                if (!Exists)
                {
                    Ps4Gl3CopyString(MergedMatrixNames[MergedMatrixCount],
                                     sizeof(MergedMatrixNames[MergedMatrixCount]),
                                     S->MatrixUniforms[J]);
                    MergedMatrixCount++;
                }
            }

            if (S->IsFfpTransformed)
                MergedIsFfpTransformed = TRUE;
            if (S->ForcePosWOne)
                MergedForcePosWOne = TRUE;
            if (S->SwapColorRB)
                MergedSwapColorRB = TRUE;
        }
        else if (S->Type == GL_FRAGMENT_SHADER)
        {
            if (MergedFragColorUniform[0] == '\0' && S->FragColorUniform[0] != '\0')
                Ps4Gl3CopyString(MergedFragColorUniform, sizeof(MergedFragColorUniform), S->FragColorUniform);
            if (!MergedHasFragConstColor && S->HasFragConstColor)
            {
                MergedHasFragConstColor = TRUE;
                CopyMemory(MergedFragConstColor, S->FragConstColor, sizeof(MergedFragConstColor));
            }
            if (S->HasSampler2D)
                MergedHasSampler2D = TRUE;
            if (MergedSamplerUniform[0] == '\0' && S->SamplerUniformName[0] != '\0')
                Ps4Gl3CopyString(MergedSamplerUniform, sizeof(MergedSamplerUniform), S->SamplerUniformName);
            if (S->FsUsesVertexColor)
                MergedFsUsesVertexColor = TRUE;
        }
    }

    for (I = 0; I < Prog->AttribCount; I++)
    {
        if (Prog->Attribs[I].Location < 0)
        {
            ULONG Slot;
            for (Slot = 0; Slot < PS4OGL_GL3_MAX_ATTRIBS; Slot++)
            {
                if (!UsedLocs[Slot])
                {
                    Prog->Attribs[I].Location = (GLint)Slot;
                    UsedLocs[Slot] = TRUE;
                    break;
                }
            }
        }
    }

    if (GcnBuilt)
        Ps4Gl3ApplyGcnReflection(Prog);

    Prog->MatrixUniformCount = 0;
    for (I = 0; I < MergedMatrixCount && I < PS4OGL_GL3_MAX_MAT4_UNIFORMS; I++)
    {
        GLint Idx = Ps4Gl3FindProgramUniformByName(Prog, MergedMatrixNames[I]);
        if (Idx >= 0)
            Prog->MatrixUniformIdx[Prog->MatrixUniformCount++] = Idx;
    }

    Prog->PosFixupUniformIdx = Ps4Gl3FindProgramUniformByName(Prog, "pos_fixup");
    Prog->IsFfpTransformed = MergedIsFfpTransformed;
    Prog->ForcePosWOne = MergedForcePosWOne;
    Prog->SwapColorRB = MergedSwapColorRB;

    if (MergedFragColorUniform[0] != '\0')
        Prog->ColorUniformIdx = Ps4Gl3FindProgramUniformByName(Prog, MergedFragColorUniform);
    if (MergedHasFragConstColor)
    {
        Prog->HasFragConstColor = TRUE;
        CopyMemory(Prog->FragConstColor, MergedFragConstColor, sizeof(Prog->FragConstColor));
    }

    if (MergedHasSampler2D)
    {
        Prog->IsTextured = TRUE;
        if (MergedSamplerUniform[0] != '\0')
            Prog->SamplerUniformIdx = Ps4Gl3FindProgramUniformByName(Prog, MergedSamplerUniform);
        if (Prog->SamplerUniformIdx < 0)
        {
            for (I = 0; I < Prog->UniformCount; I++)
            {
                if (Prog->Uniforms[I].Kind == Ps4Gl3UniformSampler2D)
                {
                    Prog->SamplerUniformIdx = (GLint)I;
                    break;
                }
            }
        }
        Prog->TexturedOnly = !MergedFsUsesVertexColor;
    }

    if (MergedPosName[0] != '\0')
        Prog->PosLocation = Ps4Gl3FindProgramAttribLocByName(Prog, MergedPosName);
    if (MergedColorName[0] != '\0')
        Prog->ColorLocation = Ps4Gl3FindProgramAttribLocByName(Prog, MergedColorName);
    if (MergedTexCoordName[0] != '\0')
        Prog->TexCoordLocation = Ps4Gl3FindProgramAttribLocByName(Prog, MergedTexCoordName);

    /* Position fallback: prefer vs_in0 / shader_in_0 / pos-like name / first attribute */
    if (Prog->PosLocation < 0)
    {
        Prog->PosLocation = Ps4Gl3FindProgramAttribLocByName(Prog, "vs_in0");
        if (Prog->PosLocation < 0)
            Prog->PosLocation = Ps4Gl3FindProgramAttribLocByName(Prog, "shader_in_0");
        if (Prog->PosLocation < 0)
        {
            for (I = 0; I < Prog->AttribCount; I++)
            {
                if (Ps4Gl3IsPosAttrName(Prog->Attribs[I].Name))
                {
                    Prog->PosLocation = Prog->Attribs[I].Location;
                    break;
                }
            }
        }
        if (Prog->PosLocation < 0 && Prog->AttribCount > 0)
            Prog->PosLocation = Prog->Attribs[0].Location;
    }

    /* Texcoord fallback */
    if (Prog->TexCoordLocation < 0)
    {
        for (I = 0; I < Prog->AttribCount; I++)
        {
            if (Prog->Attribs[I].Location != Prog->PosLocation &&
                Prog->Attribs[I].Location != Prog->ColorLocation &&
                Ps4Gl3IsTexCoordAttrName(Prog->Attribs[I].Name))
            {
                Prog->TexCoordLocation = Prog->Attribs[I].Location;
                break;
            }
        }
    }

    /* Color fallback: prefer color-like name, then WineD3D SM4/FFP vs_in1/vs_in3/vs_in5/vs_in2 */
    if (Prog->ColorLocation < 0 && Prog->AttribCount > 1)
    {
        for (I = 0; I < Prog->AttribCount; I++)
        {
            if (Prog->Attribs[I].Location != Prog->PosLocation &&
                Prog->Attribs[I].Location != Prog->TexCoordLocation &&
                Ps4Gl3IsColorAttrName(Prog->Attribs[I].Name))
            {
                Prog->ColorLocation = Prog->Attribs[I].Location;
                break;
            }
        }
        if (Prog->ColorLocation < 0 &&
            Prog->ColorUniformIdx < 0 &&
            !Prog->HasFragConstColor &&
            !Prog->TexturedOnly)
        {
            static const LPCSTR CandidateNames[] = {
                "vs_in1", "shader_in_1", "vs_in3", "vs_in5", "vs_in2"
            };
            ULONG C;
            for (C = 0; C < ARRAYSIZE(CandidateNames); C++)
            {
                GLint Loc = Ps4Gl3FindProgramAttribLocByName(Prog, CandidateNames[C]);
                if (Loc >= 0 && Loc != Prog->PosLocation && Loc != Prog->TexCoordLocation)
                {
                    Prog->ColorLocation = Loc;
                    break;
                }
            }
            if (Prog->ColorLocation < 0)
            {
                for (I = 0; I < Prog->AttribCount; I++)
                {
                    if (Prog->Attribs[I].Location != Prog->PosLocation &&
                        Prog->Attribs[I].Location != Prog->TexCoordLocation)
                    {
                        Prog->ColorLocation = Prog->Attribs[I].Location;
                        break;
                    }
                }
            }
        }
    }

    Prog->Linked = GL_TRUE;
    Prog->Validated = GL_TRUE;
}

static void APIENTRY
Ps4Gl3_glValidateProgram(GLuint program)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    if (State == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glValidateProgram");
        return;
    }
    Prog->Validated = Prog->Linked;
}

static void APIENTRY
Ps4Gl3_glUseProgram(GLuint program)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_PROGRAM Prog = NULL;

    if (State == NULL || Input == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glUseProgram");
        return;
    }
    AcquireSRWLockExclusive(&State->ProgramLock);
    if (program != 0)
    {
        Prog = Ps4Gl3FindProgramLocked(State, program);
        if (Prog == NULL || !Prog->Linked ||
            (!Prog->GcnCompiled && Ps4OglIsCurrentCoreProfile()))
        {
            GLenum Error = Prog == NULL ? GL_INVALID_VALUE : GL_INVALID_OPERATION;
            ReleaseSRWLockExclusive(&State->ProgramLock);
            Ps4Gl3SetError(State, Error, "glUseProgram");
            return;
        }
    }
    Ps4Gl3SetProgramBindingLocked(State, Input, Prog);
    ReleaseSRWLockExclusive(&State->ProgramLock);
}

static void APIENTRY
Ps4Gl3_glGetProgramiv(GLuint program, GLenum pname, GLint *params)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    ULONG I;

    if (State == NULL || params == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetProgramiv");
        return;
    }

    switch (pname)
    {
        case GL_DELETE_STATUS:
            *params = Prog->DeletePending ? GL_TRUE : GL_FALSE;
            break;
        case GL_LINK_STATUS:
            *params = Prog->Linked ? GL_TRUE : GL_FALSE;
            break;
        case GL_VALIDATE_STATUS:
            *params = Prog->Validated ? GL_TRUE : GL_FALSE;
            break;
        case GL_INFO_LOG_LENGTH:
            *params = (Prog->InfoLog[0] != '\0') ? (GLint)(strlen(Prog->InfoLog) + 1) : 0;
            break;
        case GL_ATTACHED_SHADERS:
            *params = (GLint)Prog->AttachedCount;
            break;
        case GL_ACTIVE_ATTRIBUTES:
            *params = (GLint)Prog->AttribCount;
            break;
        case GL_ACTIVE_ATTRIBUTE_MAX_LENGTH:
        {
            SIZE_T MaxLen = 0;
            for (I = 0; I < Prog->AttribCount; I++)
            {
                SIZE_T L = strlen(Prog->Attribs[I].Name) + 1;
                if (L > MaxLen)
                    MaxLen = L;
            }
            *params = (GLint)MaxLen;
            break;
        }
        case GL_ACTIVE_UNIFORMS:
            *params = (GLint)Prog->UniformCount;
            break;
        case GL_ACTIVE_UNIFORM_MAX_LENGTH:
        {
            SIZE_T MaxLen = 0;
            for (I = 0; I < Prog->UniformCount; I++)
            {
                SIZE_T L = strlen(Prog->Uniforms[I].Name) + 1;
                if (L > MaxLen)
                    MaxLen = L;
            }
            *params = (GLint)MaxLen;
            break;
        }
        case GL_ACTIVE_UNIFORM_BLOCKS:
            *params = (GLint)Prog->UboCount;
            break;
        case GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH:
        {
            SIZE_T MaxLen = 0;
            for (I = 0; I < Prog->UboCount; I++)
            {
                SIZE_T L = strlen(Prog->Ubos[I].Name) + 1;
                if (L > MaxLen)
                    MaxLen = L;
            }
            *params = (GLint)MaxLen;
            break;
        }
        default:
            Ps4Gl3SetError(State, GL_INVALID_ENUM, "glGetProgramiv");
            break;
    }
}

static void APIENTRY
Ps4Gl3_glGetProgramInfoLog(GLuint program, GLsizei maxLength, GLsizei *length, GLchar *infoLog)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    SIZE_T Len;

    if (State == NULL)
        return;
    if (maxLength < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetProgramInfoLog");
        return;
    }
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetProgramInfoLog");
        return;
    }

    Len = strlen(Prog->InfoLog);
    if (maxLength == 0)
    {
        if (length != NULL)
            *length = 0;
        return;
    }
    if (Len >= (SIZE_T)maxLength)
        Len = (SIZE_T)maxLength - 1;
    if (infoLog != NULL)
    {
        CopyMemory(infoLog, Prog->InfoLog, Len);
        infoLog[Len] = '\0';
    }
    if (length != NULL)
        *length = (GLsizei)Len;
}

static GLenum
Ps4Gl3UniformKindToGlType(
    _In_ PS4OGL_GL3_UNIFORM_KIND Kind)
{
    switch (Kind)
    {
        case Ps4Gl3UniformFloat:     return GL_FLOAT;
        case Ps4Gl3UniformVec2:      return GL_FLOAT_VEC2;
        case Ps4Gl3UniformVec3:      return GL_FLOAT_VEC3;
        case Ps4Gl3UniformVec4:      return GL_FLOAT_VEC4;
        case Ps4Gl3UniformMat2:      return GL_FLOAT_MAT2;
        case Ps4Gl3UniformMat3:      return GL_FLOAT_MAT3;
        case Ps4Gl3UniformMat4:      return GL_FLOAT_MAT4;
        case Ps4Gl3UniformInt:       return GL_INT;
        case Ps4Gl3UniformSampler2D: return GL_SAMPLER_2D;
        default:                     return GL_FLOAT;
    }
}

static void APIENTRY
Ps4Gl3_glGetActiveUniform(
    GLuint program,
    GLuint index,
    GLsizei bufSize,
    GLsizei *length,
    GLint *size,
    GLenum *type,
    GLchar *name)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    SIZE_T Len;

    if (State == NULL)
        return;
    if (bufSize < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetActiveUniform");
        return;
    }
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL || index >= Prog->UniformCount)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetActiveUniform");
        return;
    }

    if (size != NULL)
        *size = (Prog->Uniforms[index].ArraySize > 0u) ? (GLint)Prog->Uniforms[index].ArraySize : 1;
    if (type != NULL)
        *type = (Prog->Uniforms[index].GlType != 0)
            ? Prog->Uniforms[index].GlType
            : Ps4Gl3UniformKindToGlType(Prog->Uniforms[index].Kind);

    Len = strlen(Prog->Uniforms[index].Name);
    if (bufSize == 0)
    {
        if (length != NULL)
            *length = 0;
        return;
    }
    if (Len >= (SIZE_T)bufSize)
        Len = (SIZE_T)bufSize - 1;
    if (name != NULL)
    {
        CopyMemory(name, Prog->Uniforms[index].Name, Len);
        name[Len] = '\0';
    }
    if (length != NULL)
        *length = (GLsizei)Len;
}

static void APIENTRY
Ps4Gl3_glGetActiveAttrib(
    GLuint program,
    GLuint index,
    GLsizei bufSize,
    GLsizei *length,
    GLint *size,
    GLenum *type,
    GLchar *name)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    SIZE_T Len;

    if (State == NULL)
        return;
    if (bufSize < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetActiveAttrib");
        return;
    }
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL || index >= Prog->AttribCount)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetActiveAttrib");
        return;
    }

    if (size != NULL)
        *size = 1;
    if (type != NULL)
    {
        switch (Prog->Attribs[index].Components)
        {
            case 1:  *type = GL_FLOAT; break;
            case 2:  *type = GL_FLOAT_VEC2; break;
            case 3:  *type = GL_FLOAT_VEC3; break;
            default: *type = GL_FLOAT_VEC4; break;
        }
    }

    Len = strlen(Prog->Attribs[index].Name);
    if (bufSize == 0)
    {
        if (length != NULL)
            *length = 0;
        return;
    }
    if (Len >= (SIZE_T)bufSize)
        Len = (SIZE_T)bufSize - 1;
    if (name != NULL)
    {
        CopyMemory(name, Prog->Attribs[index].Name, Len);
        name[Len] = '\0';
    }
    if (length != NULL)
        *length = (GLsizei)Len;
}

static void APIENTRY
Ps4Gl3_glGetUniformfv(GLuint program, GLint location, GLfloat *params)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    PS4OGL_GL3_PROGRAM_UNIFORM *U;
    ULONG UIdx;
    ULONG ElemIdx;
    ULONG Count;

    if (State == NULL || params == NULL || location < 0)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    UIdx = (ULONG)location & 0xFFFFu;
    ElemIdx = ((ULONG)location >> 16) & 0x7FFFu;
    if (Prog == NULL || UIdx >= Prog->UniformCount)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glGetUniformfv");
        return;
    }
    U = &Prog->Uniforms[UIdx];
    if (ElemIdx >= ((U->ArraySize > 0u) ? U->ArraySize : 1u))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glGetUniformfv");
        return;
    }
    if (Prog->GcnCompiled && Prog->Cb0Shadow != NULL && U->GcnUniformIdx >= 0 &&
        (ULONG)U->GcnUniformIdx < Prog->Gcn.UniformCount)
    {
        const GLSL_GCN_UNIFORM_DESC *G = &Prog->Gcn.Uniforms[U->GcnUniformIdx];
        if (G->SamplerSlot >= 0)
        {
            ULONG Slot = (ULONG)G->SamplerSlot + ElemIdx;
            params[0] = (Slot < GLSL_GCN_MAX_SAMPLERS) ? (GLfloat)Prog->SamplerUnits[Slot] : 0.0f;
            return;
        }
        if (G->CbOffset != 0xFFFFFFFFu)
        {
            ULONG Off = G->CbOffset + ElemIdx * G->ElementStride;
            ULONG Col, Row;
            if (G->Cols > 1u)
            {
                for (Col = 0; Col < G->Cols; Col++)
                {
                    if (Off + Col * 16u + G->Rows * 4u <= Prog->Gcn.Cb0Bytes)
                    {
                        const GLfloat *Src = (const GLfloat *)(Prog->Cb0Shadow + Off + Col * 16u);
                        for (Row = 0; Row < G->Rows; Row++)
                            params[Col * G->Rows + Row] = Src[Row];
                    }
                }
                return;
            }
            if (Off + G->Rows * 4u <= Prog->Gcn.Cb0Bytes)
            {
                if (G->BaseType == GLSL_BT_INT || G->BaseType == GLSL_BT_BOOL)
                {
                    const GLint *Src = (const GLint *)(Prog->Cb0Shadow + Off);
                    for (Row = 0; Row < G->Rows; Row++)
                        params[Row] = (GLfloat)Src[Row];
                }
                else if (G->BaseType == GLSL_BT_UINT)
                {
                    const GLuint *Src = (const GLuint *)(Prog->Cb0Shadow + Off);
                    for (Row = 0; Row < G->Rows; Row++)
                        params[Row] = (GLfloat)Src[Row];
                }
                else
                {
                    CopyMemory(params, Prog->Cb0Shadow + Off, G->Rows * sizeof(GLfloat));
                }
                return;
            }
        }
    }
    switch (U->Kind)
    {
        case Ps4Gl3UniformMat4: Count = 16; break;
        case Ps4Gl3UniformMat3: Count = 9; break;
        case Ps4Gl3UniformMat2: Count = 4; break;
        case Ps4Gl3UniformVec4: Count = 4; break;
        case Ps4Gl3UniformVec3: Count = 3; break;
        case Ps4Gl3UniformVec2: Count = 2; break;
        case Ps4Gl3UniformInt:
        case Ps4Gl3UniformSampler2D:
            params[0] = (GLfloat)U->IntVal[0];
            return;
        default:
            Count = 1;
            break;
    }
    CopyMemory(params, U->FloatVal, Count * sizeof(GLfloat));
}

static void APIENTRY
Ps4Gl3_glGetUniformiv(GLuint program, GLint location, GLint *params)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    PS4OGL_GL3_PROGRAM_UNIFORM *U;
    ULONG UIdx;
    ULONG ElemIdx;

    if (State == NULL || params == NULL || location < 0)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    UIdx = (ULONG)location & 0xFFFFu;
    ElemIdx = ((ULONG)location >> 16) & 0x7FFFu;
    if (Prog == NULL || UIdx >= Prog->UniformCount)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glGetUniformiv");
        return;
    }
    U = &Prog->Uniforms[UIdx];
    if (ElemIdx >= ((U->ArraySize > 0u) ? U->ArraySize : 1u))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glGetUniformiv");
        return;
    }
    if (Prog->GcnCompiled && Prog->Cb0Shadow != NULL && U->GcnUniformIdx >= 0 &&
        (ULONG)U->GcnUniformIdx < Prog->Gcn.UniformCount)
    {
        const GLSL_GCN_UNIFORM_DESC *G = &Prog->Gcn.Uniforms[U->GcnUniformIdx];
        if (G->SamplerSlot >= 0)
        {
            ULONG Slot = (ULONG)G->SamplerSlot + ElemIdx;
            params[0] = (Slot < GLSL_GCN_MAX_SAMPLERS) ? Prog->SamplerUnits[Slot] : 0;
            return;
        }
        if (G->CbOffset != 0xFFFFFFFFu)
        {
            ULONG Off = G->CbOffset + ElemIdx * G->ElementStride;
            ULONG Row;
            if (Off + G->Rows * 4u <= Prog->Gcn.Cb0Bytes)
            {
                if (G->BaseType == GLSL_BT_FLOAT)
                {
                    const GLfloat *Src = (const GLfloat *)(Prog->Cb0Shadow + Off);
                    for (Row = 0; Row < G->Rows; Row++)
                        params[Row] = (GLint)Src[Row];
                }
                else
                {
                    CopyMemory(params, Prog->Cb0Shadow + Off, G->Rows * sizeof(GLint));
                }
                return;
            }
        }
    }
    if (U->Kind == Ps4Gl3UniformInt || U->Kind == Ps4Gl3UniformSampler2D)
    {
        params[0] = U->IntVal[0];
    }
    else
    {
        ULONG Count = (U->Kind == Ps4Gl3UniformVec4) ? 4
                    : (U->Kind == Ps4Gl3UniformVec3) ? 3
                    : (U->Kind == Ps4Gl3UniformVec2) ? 2 : 1;
        ULONG I;
        for (I = 0; I < Count; I++)
            params[I] = (GLint)U->FloatVal[I];
    }
}

/* ARB_shader_objects compatibility wrappers (GLhandleARB == GLuint on Windows) */
static void APIENTRY
Ps4Gl3_glDeleteObjectARB(GLhandleARB obj)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL || obj == 0)
        return;
    if (Ps4Gl3FindShader(State, (GLuint)obj) != NULL)
        Ps4Gl3_glDeleteShader((GLuint)obj);
    else if (Ps4Gl3FindProgram(State, (GLuint)obj) != NULL)
        Ps4Gl3_glDeleteProgram((GLuint)obj);
}

static void APIENTRY
Ps4Gl3_glGetObjectParameterivARB(GLhandleARB obj, GLenum pname, GLint *params)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SHADER S;
    PPS4OGL_GL3_PROGRAM P;

    if (State == NULL || params == NULL)
        return;
    S = Ps4Gl3FindShader(State, (GLuint)obj);
    if (S != NULL)
    {
        if (pname == GL_OBJECT_TYPE_ARB)
        {
            *params = GL_SHADER_OBJECT_ARB;
            return;
        }
        Ps4Gl3_glGetShaderiv((GLuint)obj, pname, params);
        return;
    }
    P = Ps4Gl3FindProgram(State, (GLuint)obj);
    if (P != NULL)
    {
        if (pname == GL_OBJECT_TYPE_ARB)
        {
            *params = GL_PROGRAM_OBJECT_ARB;
            return;
        }
        Ps4Gl3_glGetProgramiv((GLuint)obj, pname, params);
        return;
    }
    Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetObjectParameterivARB");
}

static void APIENTRY
Ps4Gl3_glGetObjectParameterfvARB(GLhandleARB obj, GLenum pname, GLfloat *params)
{
    GLint Val = 0;
    if (params == NULL)
        return;
    Ps4Gl3_glGetObjectParameterivARB(obj, pname, &Val);
    *params = (GLfloat)Val;
}

static void APIENTRY
Ps4Gl3_glGetInfoLogARB(GLhandleARB obj, GLsizei maxLength, GLsizei *length, GLcharARB *infoLog)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return;
    if (Ps4Gl3FindShader(State, (GLuint)obj) != NULL)
        Ps4Gl3_glGetShaderInfoLog((GLuint)obj, maxLength, length, infoLog);
    else if (Ps4Gl3FindProgram(State, (GLuint)obj) != NULL)
        Ps4Gl3_glGetProgramInfoLog((GLuint)obj, maxLength, length, infoLog);
    else
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetInfoLogARB");
}

static GLhandleARB APIENTRY
Ps4Gl3_glGetHandleARB(GLenum pname)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return 0;
    if (pname == GL_PROGRAM_OBJECT_ARB)
    {
        PPS4OGL_GL3_PROGRAM Program = Ps4Gl3CurrentProgram();
        return Program != NULL ? (GLhandleARB)Program->Id : 0;
    }
    Ps4Gl3SetError(State, GL_INVALID_ENUM, "glGetHandleARB");
    return 0;
}

static GLint APIENTRY
Ps4Gl3_glGetAttribLocation(GLuint program, const GLchar *name)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    ULONG I;

    if (State == NULL || name == NULL)
        return -1;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetAttribLocation");
        return -1;
    }
    if (!Prog->Linked)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glGetAttribLocation");
        return -1;
    }
    for (I = 0; I < Prog->AttribCount; I++)
    {
        if (strcmp(Prog->Attribs[I].Name, name) == 0)
            return Prog->Attribs[I].Location;
    }
    return -1;
}

static GLint APIENTRY
Ps4Gl3_glGetUniformLocation(GLuint program, const GLchar *name)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;

    if (State == NULL || name == NULL)
        return -1;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetUniformLocation");
        return -1;
    }
    if (!Prog->Linked)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glGetUniformLocation");
        return -1;
    }
    return Ps4Gl3FindProgramUniformByName(Prog, name);
}

static BOOL
Ps4Gl3ResolveCurrentUniformLoc(
    _In_ GLint Location,
    _In_ LPCSTR Where,
    _Out_ PPS4OGL_GL3_PROGRAM *OutProg,
    _Out_ PS4OGL_GL3_PROGRAM_UNIFORM **OutUniform,
    _Out_ ULONG *OutElemIdx)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog = Ps4Gl3CurrentProgram();
    ULONG UIdx;
    ULONG ElemIdx;
    ULONG ArrSz;

    *OutProg = NULL;
    *OutUniform = NULL;
    *OutElemIdx = 0;

    if (State == NULL || Location < 0)
        return FALSE;
    UIdx = (ULONG)Location & 0xFFFFu;
    ElemIdx = ((ULONG)Location >> 16) & 0x7FFFu;
    if (Prog == NULL || UIdx >= Prog->UniformCount)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return FALSE;
    }
    ArrSz = (Prog->Uniforms[UIdx].ArraySize > 0u) ? Prog->Uniforms[UIdx].ArraySize : 1u;
    if (ElemIdx >= ArrSz)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return FALSE;
    }

    *OutProg = Prog;
    *OutUniform = &Prog->Uniforms[UIdx];
    *OutElemIdx = ElemIdx;
    return TRUE;
}

static VOID
Ps4Gl3WriteUniformIntArray(
    _In_ GLint Location,
    _In_ ULONG Comps,
    _In_ GLsizei Count,
    _In_reads_(Comps * Count) const GLint *Values,
    _In_ BOOL IsUnsigned,
    _In_ LPCSTR Where)
{
    PPS4OGL_GL3_PROGRAM Prog;
    PS4OGL_GL3_PROGRAM_UNIFORM *U;
    ULONG ElemIdx;
    ULONG C;

    if (Count <= 0 || Values == NULL)
        return;
    if (!Ps4Gl3ResolveCurrentUniformLoc(Location, Where, &Prog, &U, &ElemIdx))
        return;

    if (ElemIdx == 0u)
    {
        for (C = 0; C < Comps && C < 4u; C++)
            U->IntVal[C] = Values[C];
    }

    if (Prog->GcnCompiled && U->GcnUniformIdx >= 0 &&
        (ULONG)U->GcnUniformIdx < Prog->Gcn.UniformCount)
    {
        const GLSL_GCN_UNIFORM_DESC *G = &Prog->Gcn.Uniforms[U->GcnUniformIdx];
        ULONG MaxArr = (G->ArraySize > 0u) ? G->ArraySize : 1u;
        ULONG E;

        if (G->SamplerSlot >= 0)
        {
            for (E = 0; E < (ULONG)Count && (ElemIdx + E) < MaxArr; E++)
            {
                ULONG Slot = (ULONG)G->SamplerSlot + ElemIdx + E;
                if (Slot < GLSL_GCN_MAX_SAMPLERS)
                    Prog->SamplerUnits[Slot] = Values[E * Comps];
            }
            return;
        }

        if (Prog->Cb0Shadow != NULL && G->CbOffset != 0xFFFFFFFFu)
        {
            for (E = 0; E < (ULONG)Count && (ElemIdx + E) < MaxArr; E++)
            {
                ULONG Off = G->CbOffset + (ElemIdx + E) * G->ElementStride;
                if (Off + Comps * 4u > Prog->Gcn.Cb0Bytes)
                    break;
                if (G->BaseType == GLSL_BT_FLOAT)
                {
                    GLfloat *DstF = (GLfloat *)(Prog->Cb0Shadow + Off);
                    for (C = 0; C < Comps; C++)
                    {
                        DstF[C] = IsUnsigned
                            ? (GLfloat)(GLuint)Values[E * Comps + C]
                            : (GLfloat)Values[E * Comps + C];
                    }
                }
                else if (G->BaseType == GLSL_BT_BOOL)
                {
                    GLint *DstI = (GLint *)(Prog->Cb0Shadow + Off);
                    for (C = 0; C < Comps; C++)
                        DstI[C] = (Values[E * Comps + C] != 0) ? 1 : 0;
                }
                else
                {
                    CopyMemory(Prog->Cb0Shadow + Off, Values + E * Comps, Comps * sizeof(GLint));
                }
            }
        }
    }
}

static VOID
Ps4Gl3WriteUniformFloatArray(
    _In_ GLint Location,
    _In_ ULONG Comps,
    _In_ GLsizei Count,
    _In_reads_(Comps * Count) const GLfloat *Values,
    _In_ LPCSTR Where)
{
    PPS4OGL_GL3_PROGRAM Prog;
    PS4OGL_GL3_PROGRAM_UNIFORM *U;
    ULONG ElemIdx;
    ULONG C;

    if (Count <= 0 || Values == NULL)
        return;
    if (!Ps4Gl3ResolveCurrentUniformLoc(Location, Where, &Prog, &U, &ElemIdx))
        return;

    if (ElemIdx == 0u)
    {
        for (C = 0; C < Comps && C < 4u; C++)
            U->FloatVal[C] = Values[C];
        if (Comps == 3u)
            U->FloatVal[3] = 1.0f;
    }

    if (Prog->GcnCompiled && Prog->Cb0Shadow != NULL && U->GcnUniformIdx >= 0 &&
        (ULONG)U->GcnUniformIdx < Prog->Gcn.UniformCount)
    {
        const GLSL_GCN_UNIFORM_DESC *G = &Prog->Gcn.Uniforms[U->GcnUniformIdx];
        ULONG MaxArr = (G->ArraySize > 0u) ? G->ArraySize : 1u;
        ULONG E;

        if (G->CbOffset != 0xFFFFFFFFu)
        {
            for (E = 0; E < (ULONG)Count && (ElemIdx + E) < MaxArr; E++)
            {
                ULONG Off = G->CbOffset + (ElemIdx + E) * G->ElementStride;
                if (Off + Comps * 4u > Prog->Gcn.Cb0Bytes)
                    break;
                if (G->BaseType == GLSL_BT_BOOL)
                {
                    GLint *DstI = (GLint *)(Prog->Cb0Shadow + Off);
                    for (C = 0; C < Comps; C++)
                        DstI[C] = (Values[E * Comps + C] != 0.0f) ? 1 : 0;
                }
                else
                {
                    CopyMemory(Prog->Cb0Shadow + Off, Values + E * Comps, Comps * sizeof(GLfloat));
                }
            }
        }
    }
}

static VOID
Ps4Gl3WriteUniformMatrixArray(
    _In_ GLint Location,
    _In_ ULONG Rows,
    _In_ ULONG Cols,
    _In_ GLsizei Count,
    _In_ GLboolean Transpose,
    _In_reads_(Rows * Cols * Count) const GLfloat *Values,
    _In_ LPCSTR Where)
{
    PPS4OGL_GL3_PROGRAM Prog;
    PS4OGL_GL3_PROGRAM_UNIFORM *U;
    ULONG ElemIdx;
    ULONG R, C;

    if (Count <= 0 || Values == NULL)
        return;
    if (!Ps4Gl3ResolveCurrentUniformLoc(Location, Where, &Prog, &U, &ElemIdx))
        return;

    /* Update legacy element-0 tightly-packed column-major FloatVal for EX2 fallback. */
    if (ElemIdx == 0u && Rows * Cols <= 16u)
    {
        if (!Transpose)
        {
            CopyMemory(U->FloatVal, Values, Rows * Cols * sizeof(GLfloat));
        }
        else
        {
            for (R = 0; R < Rows; R++)
            {
                for (C = 0; C < Cols; C++)
                    U->FloatVal[C * Rows + R] = Values[R * Cols + C];
            }
        }
    }

    /* Write all Count matrices into CB0 using 16-byte-padded vec4 column layout (std140). */
    if (Prog->GcnCompiled && Prog->Cb0Shadow != NULL && U->GcnUniformIdx >= 0 &&
        (ULONG)U->GcnUniformIdx < Prog->Gcn.UniformCount)
    {
        const GLSL_GCN_UNIFORM_DESC *G = &Prog->Gcn.Uniforms[U->GcnUniformIdx];
        ULONG MaxArr = (G->ArraySize > 0u) ? G->ArraySize : 1u;
        ULONG E;

        if (G->CbOffset != 0xFFFFFFFFu)
        {
            for (E = 0; E < (ULONG)Count && (ElemIdx + E) < MaxArr; E++)
            {
                ULONG Off = G->CbOffset + (ElemIdx + E) * G->ElementStride;
                const GLfloat *SrcMat = Values + E * (Rows * Cols);
                for (C = 0; C < Cols; C++)
                {
                    GLfloat *DstCol;
                    if (Off + C * 16u + Rows * 4u > Prog->Gcn.Cb0Bytes)
                        break;
                    DstCol = (GLfloat *)(Prog->Cb0Shadow + Off + C * 16u);
                    for (R = 0; R < Rows; R++)
                    {
                        DstCol[R] = Transpose
                            ? SrcMat[R * Cols + C]
                            : SrcMat[C * Rows + R];
                    }
                    for (R = Rows; R < 4u && (Off + C * 16u + (R + 1u) * 4u <= Prog->Gcn.Cb0Bytes); R++)
                        DstCol[R] = 0.0f;
                }
            }
        }
    }
}

static void APIENTRY
Ps4Gl3_glUniform1i(GLint location, GLint v0)
{
    Ps4Gl3WriteUniformIntArray(location, 1, 1, &v0, FALSE, "glUniform1i");
}

static void APIENTRY
Ps4Gl3_glUniform2i(GLint location, GLint v0, GLint v1)
{
    GLint V[2] = { v0, v1 };
    Ps4Gl3WriteUniformIntArray(location, 2, 1, V, FALSE, "glUniform2i");
}

static void APIENTRY
Ps4Gl3_glUniform3i(GLint location, GLint v0, GLint v1, GLint v2)
{
    GLint V[3] = { v0, v1, v2 };
    Ps4Gl3WriteUniformIntArray(location, 3, 1, V, FALSE, "glUniform3i");
}

static void APIENTRY
Ps4Gl3_glUniform4i(GLint location, GLint v0, GLint v1, GLint v2, GLint v3)
{
    GLint V[4] = { v0, v1, v2, v3 };
    Ps4Gl3WriteUniformIntArray(location, 4, 1, V, FALSE, "glUniform4i");
}

static void APIENTRY
Ps4Gl3_glUniform1iv(GLint location, GLsizei count, const GLint *value)
{
    Ps4Gl3WriteUniformIntArray(location, 1, count, value, FALSE, "glUniform1iv");
}

static void APIENTRY
Ps4Gl3_glUniform2iv(GLint location, GLsizei count, const GLint *value)
{
    Ps4Gl3WriteUniformIntArray(location, 2, count, value, FALSE, "glUniform2iv");
}

static void APIENTRY
Ps4Gl3_glUniform3iv(GLint location, GLsizei count, const GLint *value)
{
    Ps4Gl3WriteUniformIntArray(location, 3, count, value, FALSE, "glUniform3iv");
}

static void APIENTRY
Ps4Gl3_glUniform4iv(GLint location, GLsizei count, const GLint *value)
{
    Ps4Gl3WriteUniformIntArray(location, 4, count, value, FALSE, "glUniform4iv");
}

static void APIENTRY
Ps4Gl3_glUniform1ui(GLint location, GLuint v0)
{
    GLint V = (GLint)v0;
    Ps4Gl3WriteUniformIntArray(location, 1, 1, &V, TRUE, "glUniform1ui");
}

static void APIENTRY
Ps4Gl3_glUniform2ui(GLint location, GLuint v0, GLuint v1)
{
    GLint V[2] = { (GLint)v0, (GLint)v1 };
    Ps4Gl3WriteUniformIntArray(location, 2, 1, V, TRUE, "glUniform2ui");
}

static void APIENTRY
Ps4Gl3_glUniform3ui(GLint location, GLuint v0, GLuint v1, GLuint v2)
{
    GLint V[3] = { (GLint)v0, (GLint)v1, (GLint)v2 };
    Ps4Gl3WriteUniformIntArray(location, 3, 1, V, TRUE, "glUniform3ui");
}

static void APIENTRY
Ps4Gl3_glUniform4ui(GLint location, GLuint v0, GLuint v1, GLuint v2, GLuint v3)
{
    GLint V[4] = { (GLint)v0, (GLint)v1, (GLint)v2, (GLint)v3 };
    Ps4Gl3WriteUniformIntArray(location, 4, 1, V, TRUE, "glUniform4ui");
}

static void APIENTRY
Ps4Gl3_glUniform1uiv(GLint location, GLsizei count, const GLuint *value)
{
    Ps4Gl3WriteUniformIntArray(location, 1, count, (const GLint *)value, TRUE, "glUniform1uiv");
}

static void APIENTRY
Ps4Gl3_glUniform2uiv(GLint location, GLsizei count, const GLuint *value)
{
    Ps4Gl3WriteUniformIntArray(location, 2, count, (const GLint *)value, TRUE, "glUniform2uiv");
}

static void APIENTRY
Ps4Gl3_glUniform3uiv(GLint location, GLsizei count, const GLuint *value)
{
    Ps4Gl3WriteUniformIntArray(location, 3, count, (const GLint *)value, TRUE, "glUniform3uiv");
}

static void APIENTRY
Ps4Gl3_glUniform4uiv(GLint location, GLsizei count, const GLuint *value)
{
    Ps4Gl3WriteUniformIntArray(location, 4, count, (const GLint *)value, TRUE, "glUniform4uiv");
}

static void APIENTRY
Ps4Gl3_glUniform1f(GLint location, GLfloat v0)
{
    Ps4Gl3WriteUniformFloatArray(location, 1, 1, &v0, "glUniform1f");
}

static void APIENTRY
Ps4Gl3_glUniform2f(GLint location, GLfloat v0, GLfloat v1)
{
    GLfloat V[2] = { v0, v1 };
    Ps4Gl3WriteUniformFloatArray(location, 2, 1, V, "glUniform2f");
}

static void APIENTRY
Ps4Gl3_glUniform3f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2)
{
    GLfloat V[3] = { v0, v1, v2 };
    Ps4Gl3WriteUniformFloatArray(location, 3, 1, V, "glUniform3f");
}

static void APIENTRY
Ps4Gl3_glUniform4f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3)
{
    GLfloat V[4] = { v0, v1, v2, v3 };
    Ps4Gl3WriteUniformFloatArray(location, 4, 1, V, "glUniform4f");
}

static void APIENTRY
Ps4Gl3_glUniform1fv(GLint location, GLsizei count, const GLfloat *value)
{
    Ps4Gl3WriteUniformFloatArray(location, 1, count, value, "glUniform1fv");
}

static void APIENTRY
Ps4Gl3_glUniform2fv(GLint location, GLsizei count, const GLfloat *value)
{
    Ps4Gl3WriteUniformFloatArray(location, 2, count, value, "glUniform2fv");
}

static void APIENTRY
Ps4Gl3_glUniform3fv(GLint location, GLsizei count, const GLfloat *value)
{
    Ps4Gl3WriteUniformFloatArray(location, 3, count, value, "glUniform3fv");
}

static void APIENTRY
Ps4Gl3_glUniform4fv(GLint location, GLsizei count, const GLfloat *value)
{
    Ps4Gl3WriteUniformFloatArray(location, 4, count, value, "glUniform4fv");
}

static void APIENTRY
Ps4Gl3_glUniformMatrix2fv(
    GLint location,
    GLsizei count,
    GLboolean transpose,
    const GLfloat *value)
{
    Ps4Gl3WriteUniformMatrixArray(location, 2, 2, count, transpose, value, "glUniformMatrix2fv");
}

static void APIENTRY
Ps4Gl3_glUniformMatrix3fv(
    GLint location,
    GLsizei count,
    GLboolean transpose,
    const GLfloat *value)
{
    Ps4Gl3WriteUniformMatrixArray(location, 3, 3, count, transpose, value, "glUniformMatrix3fv");
}

static void APIENTRY
Ps4Gl3_glUniformMatrix4fv(
    GLint location,
    GLsizei count,
    GLboolean transpose,
    const GLfloat *value)
{
    Ps4Gl3WriteUniformMatrixArray(location, 4, 4, count, transpose, value, "glUniformMatrix4fv");
}

/* =========================================================================
 * ARB_uniform_buffer_object + Indexed State Queries
 * ========================================================================= */

static GLuint APIENTRY
Ps4Gl3_glGetUniformBlockIndex(GLuint program, const GLchar *uniformBlockName)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    ULONG I;

    if (State == NULL || uniformBlockName == NULL)
        return GL_INVALID_INDEX;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetUniformBlockIndex");
        return GL_INVALID_INDEX;
    }
    for (I = 0; I < Prog->UboCount; I++)
    {
        if (strcmp(Prog->Ubos[I].Name, uniformBlockName) == 0)
            return I;
    }
    return GL_INVALID_INDEX;
}

static void APIENTRY
Ps4Gl3_glUniformBlockBinding(GLuint program, GLuint uniformBlockIndex, GLuint uniformBlockBinding)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;

    if (State == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL || uniformBlockIndex >= Prog->UboCount || uniformBlockBinding >= PS4OGL_GL3_MAX_UBOS)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glUniformBlockBinding");
        return;
    }
    Prog->Ubos[uniformBlockIndex].Binding = uniformBlockBinding;
}

static VOID
Ps4Gl3BindUniformBuffer(
    PPS4OGL_GL3_STATE State, GLuint Index, GLuint Name, GLintptr Offset, GLsizeiptr Size, LPCSTR Where)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_BUFFER Buffer;
    PS4OGL_GL3_UBO_BINDING *Binding;

    if (Input == NULL || !Ps4Gl3AcquireBufferForBinding(State, Name, &Buffer, Where))
        return;
    Binding = &Input->UboBindings[Index];
    Ps4Gl3SetBufferBinding(&Input->Buffers[Ps4Gl3UniformBuffer], Buffer);
    Ps4Gl3SetBufferBinding(&Binding->Buffer, Buffer);
    Binding->Offset = Buffer != NULL ? Offset : 0;
    Binding->Size = Buffer != NULL ? Size : 0;
    Ps4Gl3ReleaseBuffer(Buffer);
}

static void APIENTRY
Ps4Gl3_glBindBufferBase(GLenum target, GLuint index, GLuint buffer)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();

    if (State == NULL)
        return;
    if (target == GL_UNIFORM_BUFFER)
    {
        if (index >= PS4OGL_GL3_MAX_UBOS)
        {
            Ps4Gl3SetError(State, GL_INVALID_VALUE, "glBindBufferBase");
            return;
        }
        Ps4Gl3BindUniformBuffer(State, index, buffer, 0, 0, "glBindBufferBase");
    }
}

static void APIENTRY
Ps4Gl3_glBindBufferRange(
    GLenum target,
    GLuint index,
    GLuint buffer,
    GLintptr offset,
    GLsizeiptr size)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();

    if (State == NULL)
        return;
    if (offset < 0 || size < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glBindBufferRange");
        return;
    }
    if (target == GL_UNIFORM_BUFFER)
    {
        if (index >= PS4OGL_GL3_MAX_UBOS ||
            (buffer != 0 && (size == 0 || offset % PS4OGL_GL3_UBO_OFFSET_ALIGNMENT != 0)))
        {
            Ps4Gl3SetError(State, GL_INVALID_VALUE, "glBindBufferRange");
            return;
        }
        Ps4Gl3BindUniformBuffer(State, index, buffer, offset, size, "glBindBufferRange");
    }
}

static void APIENTRY
Ps4Gl3_glGetActiveUniformBlockiv(
    GLuint program,
    GLuint uniformBlockIndex,
    GLenum pname,
    GLint *params)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;

    if (State == NULL || params == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL || uniformBlockIndex >= Prog->UboCount)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetActiveUniformBlockiv");
        return;
    }

    switch (pname)
    {
        case GL_UNIFORM_BLOCK_BINDING:
            *params = (GLint)Prog->Ubos[uniformBlockIndex].Binding;
            break;
        case GL_UNIFORM_BLOCK_DATA_SIZE:
            *params = (Prog->Ubos[uniformBlockIndex].ByteSize > 0u)
                ? (GLint)Prog->Ubos[uniformBlockIndex].ByteSize
                : 256;
            break;
        case GL_UNIFORM_BLOCK_NAME_LENGTH:
            *params = (GLint)(strlen(Prog->Ubos[uniformBlockIndex].Name) + 1);
            break;
        case GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS:
            *params = 0;
            break;
        case GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER:
        case GL_UNIFORM_BLOCK_REFERENCED_BY_FRAGMENT_SHADER:
            *params = GL_TRUE;
            break;
        default:
            *params = 0;
            break;
    }
}

static void APIENTRY
Ps4Gl3_glGetActiveUniformBlockName(
    GLuint program,
    GLuint uniformBlockIndex,
    GLsizei bufSize,
    GLsizei *length,
    GLchar *uniformBlockName)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    SIZE_T Len;

    if (State == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL || uniformBlockIndex >= Prog->UboCount || bufSize < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetActiveUniformBlockName");
        return;
    }
    Len = strlen(Prog->Ubos[uniformBlockIndex].Name);
    if (bufSize == 0)
    {
        if (length != NULL)
            *length = 0;
        return;
    }
    if (Len >= (SIZE_T)bufSize)
        Len = (SIZE_T)bufSize - 1;
    if (uniformBlockName != NULL)
    {
        CopyMemory(uniformBlockName, Prog->Ubos[uniformBlockIndex].Name, Len);
        uniformBlockName[Len] = '\0';
    }
    if (length != NULL)
        *length = (GLsizei)Len;
}

static void APIENTRY
Ps4Gl3_glGetUniformIndices(
    GLuint program,
    GLsizei uniformCount,
    const GLchar *const *uniformNames,
    GLuint *uniformIndices)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    GLsizei I;

    if (State == NULL || uniformCount < 0 || uniformNames == NULL || uniformIndices == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetUniformIndices");
        return;
    }
    for (I = 0; I < uniformCount; I++)
    {
        GLint Idx = Ps4Gl3FindProgramUniformByName(Prog, uniformNames[I]);
        uniformIndices[I] = (Idx >= 0) ? (GLuint)(Idx & 0xFFFFu) : GL_INVALID_INDEX;
    }
}

static void APIENTRY
Ps4Gl3_glGetActiveUniformsiv(
    GLuint program,
    GLsizei uniformCount,
    const GLuint *uniformIndices,
    GLenum pname,
    GLint *params)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    GLsizei I;

    if (State == NULL || uniformCount < 0 || uniformIndices == NULL || params == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetActiveUniformsiv");
        return;
    }
    for (I = 0; I < uniformCount; I++)
    {
        GLuint Idx = uniformIndices[I];
        if (Idx >= Prog->UniformCount)
        {
            params[I] = -1;
            continue;
        }
        switch (pname)
        {
            case GL_UNIFORM_TYPE:
                params[I] = (GLint)((Prog->Uniforms[Idx].GlType != 0)
                    ? Prog->Uniforms[Idx].GlType
                    : Ps4Gl3UniformKindToGlType(Prog->Uniforms[Idx].Kind));
                break;
            case GL_UNIFORM_SIZE:
                params[I] = (Prog->Uniforms[Idx].ArraySize > 0u)
                    ? (GLint)Prog->Uniforms[Idx].ArraySize
                    : 1;
                break;
            case GL_UNIFORM_NAME_LENGTH:
                params[I] = (GLint)(strlen(Prog->Uniforms[Idx].Name) + 1);
                break;
            case GL_UNIFORM_BLOCK_INDEX:
            case GL_UNIFORM_OFFSET:
            case GL_UNIFORM_ARRAY_STRIDE:
            case GL_UNIFORM_MATRIX_STRIDE:
                params[I] = -1;
                break;
            case GL_UNIFORM_IS_ROW_MAJOR:
                params[I] = GL_FALSE;
                break;
            default:
                params[I] = 0;
                break;
        }
    }
}

static void APIENTRY
Ps4Gl3_glGetActiveUniformName(
    GLuint program,
    GLuint uniformIndex,
    GLsizei bufSize,
    GLsizei *length,
    GLchar *uniformName)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    SIZE_T Len;

    if (State == NULL)
        return;
    Prog = Ps4Gl3FindProgram(State, program);
    if (Prog == NULL || uniformIndex >= Prog->UniformCount || bufSize < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetActiveUniformName");
        return;
    }
    Len = strlen(Prog->Uniforms[uniformIndex].Name);
    if (bufSize == 0)
    {
        if (length != NULL)
            *length = 0;
        return;
    }
    if (Len >= (SIZE_T)bufSize)
        Len = (SIZE_T)bufSize - 1;
    if (uniformName != NULL)
    {
        CopyMemory(uniformName, Prog->Uniforms[uniformIndex].Name, Len);
        uniformName[Len] = '\0';
    }
    if (length != NULL)
        *length = (GLsizei)Len;
}

static BOOL
Ps4Gl3GetIndexedInteger(GLenum target, GLuint index, GLint64 *data, const char *Where)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();

    if (State == NULL || Input == NULL || data == NULL)
        return FALSE;
    switch (target)
    {
        case GL_SAMPLE_MASK_VALUE:
            if (index >= PS4OGL_GL3_SAMPLE_MASK_WORDS)
            {
                Ps4Gl3SetError(State, GL_INVALID_VALUE, Where);
                return FALSE;
            }
            *data = (GLint)State->SampleMask;
            break;
        case GL_UNIFORM_BUFFER_BINDING:
        case GL_UNIFORM_BUFFER_START:
        case GL_UNIFORM_BUFFER_SIZE:
            if (index >= PS4OGL_GL3_MAX_UBOS)
            {
                Ps4Gl3SetError(State, GL_INVALID_VALUE, Where);
                return FALSE;
            }
            if (target == GL_UNIFORM_BUFFER_BINDING)
                *data = Ps4Gl3BufferName(Input->UboBindings[index].Buffer);
            else if (target == GL_UNIFORM_BUFFER_START)
                *data = Input->UboBindings[index].Offset;
            else
                *data = Input->UboBindings[index].Size;
            break;
        case GL_BLEND:
            if (index >= PS4OGL_GL3_MAX_DRAW_BUFFERS)
            {
                Ps4Gl3SetError(State, GL_INVALID_VALUE, Where);
                return FALSE;
            }
            *data = Ps4OglIsDrawBufferBlendEnabled(index);
            break;
        case GL_BLEND_SRC_RGB:
            *data = State->BlendSrcRgb;
            break;
        case GL_BLEND_DST_RGB:
            *data = State->BlendDstRgb;
            break;
        case GL_BLEND_SRC_ALPHA:
            *data = State->BlendSrcAlpha;
            break;
        case GL_BLEND_DST_ALPHA:
            *data = State->BlendDstAlpha;
            break;
        case GL_BLEND_EQUATION_RGB:
            *data = State->BlendEquationRgb;
            break;
        case GL_BLEND_EQUATION_ALPHA:
            *data = State->BlendEquationAlpha;
            break;
        default:
            *data = 0;
            break;
    }
    return TRUE;
}

static BOOL
Ps4Gl3QueryDrawBufferColorMask(GLuint Index, LPCSTR Where, ULONG *Mask)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return FALSE;
    if (Index >= PS4OGL_GL3_MAX_DRAW_BUFFERS)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, Where);
        return FALSE;
    }
    *Mask = Ps4OglGetDrawBufferColorMask(Index);
    return TRUE;
}

static void APIENTRY
Ps4Gl3_glGetIntegeri_v(GLenum target, GLuint index, GLint *data)
{
    GLint64 Val;

    if (data == NULL)
        return;
    if (target == GL_COLOR_WRITEMASK)
    {
        ULONG Mask;
        if (Ps4Gl3QueryDrawBufferColorMask(index, "glGetIntegeri_v", &Mask))
            for (ULONG I = 0u; I < 4u; ++I)
                data[I] = (Mask >> I) & 1u;
    }
    else if (Ps4Gl3GetIndexedInteger(target, index, &Val, "glGetIntegeri_v"))
        *data = (Val > INT_MAX) ? INT_MAX : (GLint)Val;
}

static void APIENTRY
Ps4Gl3_glGetBooleani_v(GLenum target, GLuint index, GLboolean *data)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();

    if (State == NULL || data == NULL)
        return;
    if (target == GL_COLOR_WRITEMASK)
    {
        ULONG Mask;
        if (Ps4Gl3QueryDrawBufferColorMask(index, "glGetBooleani_v", &Mask))
            for (ULONG I = 0u; I < 4u; ++I)
                data[I] = (Mask >> I) & 1u;
        return;
    }
    if (target == GL_BLEND || target == GL_SAMPLE_MASK_VALUE)
    {
        GLint64 Enabled;
        if (Ps4Gl3GetIndexedInteger(target, index, &Enabled, "glGetBooleani_v"))
            *data = Enabled ? GL_TRUE : GL_FALSE;
        return;
    }
    *data = GL_FALSE;
}

/* =========================================================================
 * ARB_sync
 * ========================================================================= */

#define PS4OGL_MAX_SERVER_WAIT_NS 1000000000ULL

static LONG64 Ps4Gl3NextSyncId;

static BOOL
Ps4Gl3SyncGetPoint(
    _Inout_ PPS4OGL_GL3_STATE State,
    _In_ GLsync Sync,
    _Out_ PS4OGL_SYNC_POINT *Point)
{
    PPS4OGL_GL3_SYNC_OBJ Obj;
    BOOL Found;

    AcquireSRWLockShared(&State->SyncLock);
    Obj = Ps4Gl3FindSync(State, Sync);
    Found = (Obj != NULL);
    if (Found)
        *Point = Obj->Point;
    ReleaseSRWLockShared(&State->SyncLock);
    return Found;
}

static void
Ps4Gl3SyncError(GLenum Error, const char *Where)
{
    Ps4OglNativeSetError(Ps4OglGetCurrentNativeState(), Error, Where);
}

static GLsync APIENTRY
Ps4Gl3_glFenceSync(GLenum condition, GLbitfield flags)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PS4OGL_SYNC_POINT Point;
    PPS4OGL_GL3_SYNC_OBJ Obj;
    ULONG_PTR Handle;

    if (State == NULL)
        return NULL;
    if (condition != GL_SYNC_GPU_COMMANDS_COMPLETE)
    {
        Ps4Gl3SyncError(GL_INVALID_ENUM, "glFenceSync");
        return NULL;
    }
    if (flags != 0)
    {
        Ps4Gl3SyncError(GL_INVALID_VALUE, "glFenceSync");
        return NULL;
    }

    Ps4OglCaptureSyncPoint(&Point);
    AcquireSRWLockExclusive(&State->SyncLock);
    if (State->SyncCount == State->SyncCapacity)
    {
        ULONG NewCap = State->SyncCapacity == 0 ? 16 :
                       State->SyncCapacity <= ULONG_MAX / 2 ? State->SyncCapacity * 2 : 0;
        PPS4OGL_GL3_SYNC_OBJ NewArr = NULL;
        SIZE_T Bytes = (SIZE_T)NewCap * sizeof(PS4OGL_GL3_SYNC_OBJ);
        if (NewCap != 0 && State->Syncs == NULL)
            NewArr = (PPS4OGL_GL3_SYNC_OBJ)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Bytes);
        else if (NewCap != 0)
            NewArr = (PPS4OGL_GL3_SYNC_OBJ)HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, State->Syncs, Bytes);
        if (NewArr == NULL)
        {
            ReleaseSRWLockExclusive(&State->SyncLock);
            Ps4Gl3SyncError(GL_OUT_OF_MEMORY, "glFenceSync");
            return NULL;
        }
        State->Syncs = NewArr;
        State->SyncCapacity = NewCap;
    }

    Handle = (ULONG_PTR)InterlockedIncrement64(&Ps4Gl3NextSyncId);
    Obj = &State->Syncs[State->SyncCount++];
    Obj->HandleId = Handle;
    Obj->Point = Point;
    ReleaseSRWLockExclusive(&State->SyncLock);
    return (GLsync)Handle;
}

static GLboolean APIENTRY
Ps4Gl3_glIsSync(GLsync sync)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PS4OGL_SYNC_POINT Point;

    return State != NULL && Ps4Gl3SyncGetPoint(State, sync, &Point) ? GL_TRUE : GL_FALSE;
}

static void APIENTRY
Ps4Gl3_glDeleteSync(GLsync sync)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SYNC_OBJ Obj;

    if (State == NULL || sync == NULL)
        return;

    AcquireSRWLockExclusive(&State->SyncLock);
    Obj = Ps4Gl3FindSync(State, sync);
    if (Obj != NULL)
    {
        *Obj = State->Syncs[--State->SyncCount];
        ReleaseSRWLockExclusive(&State->SyncLock);
        return;
    }
    ReleaseSRWLockExclusive(&State->SyncLock);
    Ps4Gl3SyncError(GL_INVALID_VALUE, "glDeleteSync");
}

static void APIENTRY
Ps4Gl3_glWaitSync(GLsync sync, GLbitfield flags, GLuint64 timeout)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PS4OGL_SYNC_POINT Point;

    if (State == NULL)
        return;
    if (flags != 0 || timeout != GL_TIMEOUT_IGNORED ||
        !Ps4Gl3SyncGetPoint(State, sync, &Point))
    {
        Ps4Gl3SyncError(GL_INVALID_VALUE, "glWaitSync");
        return;
    }

    if (!Ps4OglQueueSyncPoint(&Point))
        Ps4Gl3SyncError(GL_INVALID_OPERATION, "glWaitSync");
}

static GLenum APIENTRY
Ps4Gl3_glClientWaitSync(GLsync sync, GLbitfield flags, GLuint64 timeout)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PS4OGL_SYNC_POINT Point;
    GLenum Result;

    if (State == NULL)
        return GL_WAIT_FAILED;
    if ((flags & ~GL_SYNC_FLUSH_COMMANDS_BIT) != 0 ||
        !Ps4Gl3SyncGetPoint(State, sync, &Point))
    {
        Ps4Gl3SyncError(GL_INVALID_VALUE, "glClientWaitSync");
        return GL_WAIT_FAILED;
    }

    Result = Ps4OglWaitSyncPoint(&Point, 0ULL);
    if (Result == GL_CONDITION_SATISFIED)
        return GL_ALREADY_SIGNALED;
    if (Result == GL_TIMEOUT_EXPIRED && (timeout != 0ULL || flags != 0))
    {
        if (flags & GL_SYNC_FLUSH_COMMANDS_BIT)
            Ps4OglFlushHwForSync(FALSE);
        Result = Ps4OglWaitSyncPoint(&Point, timeout);
    }
    if (Result == GL_WAIT_FAILED)
        Ps4Gl3SyncError(GL_INVALID_OPERATION, "glClientWaitSync");
    return Result;
}

static void APIENTRY
Ps4Gl3_glGetSynciv(
    GLsync sync,
    GLenum pname,
    GLsizei bufSize,
    GLsizei *length,
    GLint *values)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PS4OGL_SYNC_POINT Point;
    GLint Value;

    if (State == NULL)
        return;
    if (bufSize < 0 || !Ps4Gl3SyncGetPoint(State, sync, &Point))
    {
        Ps4Gl3SyncError(GL_INVALID_VALUE, "glGetSynciv");
        return;
    }
    if (pname != GL_OBJECT_TYPE && pname != GL_SYNC_STATUS &&
        pname != GL_SYNC_CONDITION && pname != GL_SYNC_FLAGS)
    {
        Ps4Gl3SyncError(GL_INVALID_ENUM, "glGetSynciv");
        return;
    }
    if (bufSize == 0 || values == NULL)
    {
        if (length != NULL)
            *length = 0;
        return;
    }

    switch (pname)
    {
        case GL_OBJECT_TYPE:
            Value = GL_SYNC_FENCE;
            break;
        case GL_SYNC_STATUS:
        {
            GLenum Result = Ps4OglWaitSyncPoint(&Point, 0ULL);
            if (Result == GL_WAIT_FAILED)
            {
                Ps4Gl3SyncError(GL_INVALID_OPERATION, "glGetSynciv");
                return;
            }
            Value = Result == GL_CONDITION_SATISFIED ? GL_SIGNALED : GL_UNSIGNALED;
            break;
        }
        case GL_SYNC_CONDITION:
            Value = GL_SYNC_GPU_COMMANDS_COMPLETE;
            break;
        default: /* GL_SYNC_FLAGS */
            Value = 0;
            break;
    }
    values[0] = Value;
    if (length != NULL)
        *length = 1;
}

static void APIENTRY
Ps4Gl3_glGetInteger64v(GLenum pname, GLint64 *data)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    GLfloat Color[4];
    GLint Val = 0;

    if (State == NULL || data == NULL)
        return;
    PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
    if (Native != NULL && Native->InsideBeginEnd)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glGetInteger64v");
        return;
    }
    if (pname == GL_BLEND_COLOR && Ps4OglGl3GetBlendColor(State, Color))
    {
        for (ULONG I = 0; I < ARRAYSIZE(Color); ++I)
            data[I] = Color[I] >= 1.0f ? INT64_MAX :
                      Color[I] <= -1.0f ? INT64_MIN :
                      (GLint64)((GLdouble)Color[I] * 2147483647.0);
        return;
    }
    if (pname == GL_MAX_SERVER_WAIT_TIMEOUT)
    {
        *data = PS4OGL_MAX_SERVER_WAIT_NS;
        return;
    }
    if (pname == GL_PRIMITIVE_RESTART_INDEX)
    {
        GLuint Index;
        Ps4OglGetPrimitiveRestartIndex(&Index);
        *data = Index;
        return;
    }
    if (Ps4OglGl3HandleGetIntegerv(State, pname, &Val))
    {
        *data = (GLint64)Val;
        return;
    }
    *data = 0;
}

static void APIENTRY
Ps4Gl3_glGetInteger64i_v(GLenum target, GLuint index, GLint64 *data)
{
    if (data == NULL)
        return;
    if (target == GL_COLOR_WRITEMASK)
    {
        ULONG Mask;
        if (Ps4Gl3QueryDrawBufferColorMask(index, "glGetInteger64i_v", &Mask))
            for (ULONG I = 0u; I < 4u; ++I)
                data[I] = (Mask >> I) & 1u;
    }
    else
        Ps4Gl3GetIndexedInteger(target, index, data, "glGetInteger64i_v");
}

/* =========================================================================
 * Blend / ColorMask / Indexed Enable / Stencil / Misc State
 * ========================================================================= */

static GLfloat
Ps4Gl3ClampBlendColor(GLfloat Value)
{
    return Value > 0.0f ? min(Value, 1.0f) : 0.0f;
}

static void APIENTRY
Ps4Gl3_glBlendColor(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return;
    State->BlendColor[0] = Ps4Gl3ClampBlendColor(red);
    State->BlendColor[1] = Ps4Gl3ClampBlendColor(green);
    State->BlendColor[2] = Ps4Gl3ClampBlendColor(blue);
    State->BlendColor[3] = Ps4Gl3ClampBlendColor(alpha);
    {
        PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
        if (Native != NULL)
            CopyMemory(Native->Color.BlendColor, State->BlendColor, sizeof(State->BlendColor));
    }
}

BOOL
Ps4OglGl3GetBlendColor(PPS4OGL_GL3_STATE State, GLfloat Color[4])
{
    if (State == NULL)
        return FALSE;
    CopyMemory(Color, State->BlendColor, sizeof(State->BlendColor));
    return TRUE;
}

static BOOL
Ps4Gl3ValidBlendEquation(GLenum Mode)
{
    return Mode == GL_FUNC_ADD || Mode == GL_FUNC_SUBTRACT ||
           Mode == GL_FUNC_REVERSE_SUBTRACT || Mode == GL_MIN || Mode == GL_MAX;
}

static void
Ps4Gl3SetBlendEquation(GLenum ModeRgb, GLenum ModeAlpha, const char *Where)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return;
    if (!Ps4Gl3ValidBlendEquation(ModeRgb) || !Ps4Gl3ValidBlendEquation(ModeAlpha))
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, Where);
        return;
    }
    State->BlendEquationRgb = ModeRgb;
    State->BlendEquationAlpha = ModeAlpha;
    {
        PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
        if (Native != NULL)
        {
            Native->Color.BlendEquationRgb = ModeRgb;
            Native->Color.BlendEquationAlpha = ModeAlpha;
        }
    }
}

static void APIENTRY
Ps4Gl3_glBlendEquation(GLenum mode)
{
    Ps4Gl3SetBlendEquation(mode, mode, "glBlendEquation");
}

static void APIENTRY
Ps4Gl3_glBlendEquationSeparate(GLenum modeRGB, GLenum modeAlpha)
{
    Ps4Gl3SetBlendEquation(modeRGB, modeAlpha, "glBlendEquationSeparate");
}

static BOOL
Ps4Gl3ValidBlendFactor(GLenum Factor, BOOL Source)
{
    switch (Factor)
    {
        case GL_ZERO:
        case GL_ONE:
        case GL_SRC_COLOR:
        case GL_ONE_MINUS_SRC_COLOR:
        case GL_DST_COLOR:
        case GL_ONE_MINUS_DST_COLOR:
        case GL_SRC_ALPHA:
        case GL_ONE_MINUS_SRC_ALPHA:
        case GL_DST_ALPHA:
        case GL_ONE_MINUS_DST_ALPHA:
        case GL_CONSTANT_COLOR:
        case GL_ONE_MINUS_CONSTANT_COLOR:
        case GL_CONSTANT_ALPHA:
        case GL_ONE_MINUS_CONSTANT_ALPHA:
            return TRUE;
        case GL_SRC_ALPHA_SATURATE:
            return Source;
        default:
            return FALSE;
    }
}

static void
Ps4Gl3SetBlendFactors(PPS4OGL_GL3_STATE State,
    GLenum sfactorRGB,
    GLenum dfactorRGB,
    GLenum sfactorAlpha,
    GLenum dfactorAlpha,
    const char *Where)
{
    PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
    if (!Ps4Gl3ValidBlendFactor(sfactorRGB, TRUE) ||
        !Ps4Gl3ValidBlendFactor(dfactorRGB, FALSE) ||
        !Ps4Gl3ValidBlendFactor(sfactorAlpha, TRUE) ||
        !Ps4Gl3ValidBlendFactor(dfactorAlpha, FALSE))
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, Where);
        return;
    }
    if (Native != NULL)
    {
        Native->Color.BlendSrc = sfactorRGB;
        Native->Color.BlendDst = dfactorRGB;
        Native->Color.BlendSrcAlpha = sfactorAlpha;
        Native->Color.BlendDstAlpha = dfactorAlpha;
        Native->Color.BlendEquationRgb = State->BlendEquationRgb;
        Native->Color.BlendEquationAlpha = State->BlendEquationAlpha;
    }

    State->BlendSrcRgb = sfactorRGB;
    State->BlendDstRgb = dfactorRGB;
    State->BlendSrcAlpha = sfactorAlpha;
    State->BlendDstAlpha = dfactorAlpha;
}

BOOL
Ps4OglGl3HandleBlendFunc(PPS4OGL_GL3_STATE State, GLenum Src, GLenum Dst)
{
    if (State == NULL)
        return FALSE;
    Ps4Gl3SetBlendFactors(State, Src, Dst, Src, Dst, "glBlendFunc");
    return TRUE;
}

static void APIENTRY
Ps4Gl3_glBlendFuncSeparate(
    GLenum sfactorRGB,
    GLenum dfactorRGB,
    GLenum sfactorAlpha,
    GLenum dfactorAlpha)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State != NULL)
        Ps4Gl3SetBlendFactors(State, sfactorRGB, dfactorRGB, sfactorAlpha, dfactorAlpha,
                             "glBlendFuncSeparate");
}

static void APIENTRY
Ps4Gl3_glBlendEquationi(GLuint buf, GLenum mode)
{
    if (buf == 0)
        Ps4Gl3_glBlendEquation(mode);
}

static void APIENTRY
Ps4Gl3_glBlendEquationSeparatei(GLuint buf, GLenum modeRGB, GLenum modeAlpha)
{
    if (buf == 0)
        Ps4Gl3_glBlendEquationSeparate(modeRGB, modeAlpha);
}

static void APIENTRY
Ps4Gl3_glBlendFunci(GLuint buf, GLenum src, GLenum dst)
{
    if (buf == 0)
        Ps4Gl3_glBlendFuncSeparate(src, dst, src, dst);
}

static void APIENTRY
Ps4Gl3_glBlendFuncSeparatei(
    GLuint buf,
    GLenum srcRGB,
    GLenum dstRGB,
    GLenum srcAlpha,
    GLenum dstAlpha)
{
    if (buf == 0)
        Ps4Gl3_glBlendFuncSeparate(srcRGB, dstRGB, srcAlpha, dstAlpha);
}

static void APIENTRY
Ps4Gl3_glColorMaski(
    GLuint index,
    GLboolean r,
    GLboolean g,
    GLboolean b,
    GLboolean a)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return;
    if (index >= PS4OGL_GL3_MAX_DRAW_BUFFERS)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glColorMaski");
        return;
    }
    Ps4OglSetDrawBufferColorMask(index, r, g, b, a);
}

static BOOL
Ps4Gl3ValidateIndexedBlend(GLenum Target, GLuint Index, LPCSTR Where)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return FALSE;
    if (Target != GL_BLEND)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, Where);
        return FALSE;
    }
    if (Index >= PS4OGL_GL3_MAX_DRAW_BUFFERS)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, Where);
        return FALSE;
    }
    return TRUE;
}

static void APIENTRY
Ps4Gl3_glEnablei(GLenum target, GLuint index)
{
    if (Ps4Gl3ValidateIndexedBlend(target, index, "glEnablei"))
        Ps4OglSetDrawBufferBlendEnable(index, TRUE);
}

static void APIENTRY
Ps4Gl3_glDisablei(GLenum target, GLuint index)
{
    if (Ps4Gl3ValidateIndexedBlend(target, index, "glDisablei"))
        Ps4OglSetDrawBufferBlendEnable(index, FALSE);
}

static GLboolean APIENTRY
Ps4Gl3_glIsEnabledi(GLenum target, GLuint index)
{
    return Ps4Gl3ValidateIndexedBlend(target, index, "glIsEnabledi") &&
           Ps4OglIsDrawBufferBlendEnabled(index) ? GL_TRUE : GL_FALSE;
}

static void APIENTRY
Ps4Gl3_glStencilFuncSeparate(GLenum face, GLenum func, GLint ref, GLuint mask)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
    if (State == NULL || Native == NULL)
        return;
    if (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK)
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glStencilFuncSeparate");
    else
    {
        if (face == GL_FRONT || face == GL_FRONT_AND_BACK)
        {
            Native->Stencil.Function = func;
            Native->Stencil.Ref = ref;
            Native->Stencil.ValueMask = mask;
        }
        if (face == GL_BACK || face == GL_FRONT_AND_BACK)
        {
            Native->Stencil.BackFunction = func;
            Native->Stencil.BackRef = ref;
            Native->Stencil.BackValueMask = mask;
        }
    }
}

static void APIENTRY
Ps4Gl3_glStencilOpSeparate(GLenum face, GLenum sfail, GLenum dpfail, GLenum dppass)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
    if (State == NULL || Native == NULL)
        return;
    if (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK)
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glStencilOpSeparate");
    else
    {
        if (face == GL_FRONT || face == GL_FRONT_AND_BACK)
        {
            Native->Stencil.FailFunc = sfail;
            Native->Stencil.ZFailFunc = dpfail;
            Native->Stencil.ZPassFunc = dppass;
        }
        if (face == GL_BACK || face == GL_FRONT_AND_BACK)
        {
            Native->Stencil.BackFailFunc = sfail;
            Native->Stencil.BackZFailFunc = dpfail;
            Native->Stencil.BackZPassFunc = dppass;
        }
    }
}

static void APIENTRY
Ps4Gl3_glStencilMaskSeparate(GLenum face, GLuint mask)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
    if (State == NULL || Native == NULL)
        return;
    if (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK)
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glStencilMaskSeparate");
    else
    {
        if (face == GL_FRONT || face == GL_FRONT_AND_BACK)
            Native->Stencil.WriteMask = mask;
        if (face == GL_BACK || face == GL_FRONT_AND_BACK)
            Native->Stencil.BackWriteMask = mask;
    }
}

static void APIENTRY
Ps4Gl3_glActiveStencilFaceEXT(GLenum face)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return;
    if (face != GL_FRONT && face != GL_BACK)
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glActiveStencilFaceEXT");
}

static void APIENTRY
Ps4Gl3_glClampColor(GLenum target, GLenum clamp)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return;
    if (target == GL_CLAMP_READ_COLOR)
        State->ClampReadColor = clamp;
}

static void APIENTRY
Ps4Gl3_glProvokingVertex(GLenum mode)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();

    if (State == NULL || Input == NULL)
        return;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glProvokingVertex");
        return;
    }
    if (mode != GL_FIRST_VERTEX_CONVENTION && mode != GL_LAST_VERTEX_CONVENTION)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glProvokingVertex");
        return;
    }
    Input->ProvokingVertexMode = mode;
}

static void APIENTRY
Ps4Gl3_glPointParameteri(GLenum pname, GLint param)
{
    (void)pname;
    (void)param;
}

static void APIENTRY
Ps4Gl3_glPointParameteriv(GLenum pname, const GLint *params)
{
    (void)pname;
    (void)params;
}

static void APIENTRY
Ps4Gl3_glPointParameterf(GLenum pname, GLfloat param)
{
    (void)pname;
    (void)param;
}

static void APIENTRY
Ps4Gl3_glPointParameterfv(GLenum pname, const GLfloat *params)
{
    (void)pname;
    (void)params;
}

/* =========================================================================
 * ARB_sampler_objects
 * ========================================================================= */

static void APIENTRY
Ps4Gl3_glGenSamplers(GLsizei count, GLuint *samplers)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    GLsizei I;

    if (State == NULL)
        return;
    if (count < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGenSamplers");
        return;
    }
    if (samplers == NULL)
        return;
    AcquireSRWLockExclusive(&State->SamplerLock);
    for (I = 0; I < count; I++)
    {
        GLuint Id = State->NextSamplerId++;
        while (Id == 0 || Ps4Gl3FindSamplerLocked(State, Id) != NULL)
            Id = State->NextSamplerId++;
        if (Ps4Gl3CreateSamplerLocked(State, Id) == NULL)
            break;
        samplers[I] = Id;
    }
    ReleaseSRWLockExclusive(&State->SamplerLock);
    if (I < count)
        Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glGenSamplers");
}

static void APIENTRY
Ps4Gl3_glDeleteSamplers(GLsizei count, const GLuint *samplers)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    GLsizei I;

    if (State == NULL || Input == NULL)
        return;
    if (count < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDeleteSamplers");
        return;
    }
    if (samplers == NULL)
        return;
    AcquireSRWLockExclusive(&State->SamplerLock);
    for (I = 0; I < count; I++)
    {
        GLuint Id = samplers[I];
        ULONG J, Unit;
        if (Id == 0)
            continue;
        for (J = 0; J < State->SamplerCount; J++)
        {
            PPS4OGL_GL3_SAMPLER S = State->Samplers[J];
            if (S->Id == Id)
            {
                State->Samplers[J] = State->Samplers[--State->SamplerCount];
                for (Unit = 0u; Unit < ARRAYSIZE(Input->BoundSamplers); ++Unit)
                {
                    if (Input->BoundSamplers[Unit] == S)
                    {
                        Input->BoundSamplers[Unit] = NULL;
                        Ps4Gl3ReleaseSampler(S);
                    }
                }
                Ps4Gl3ReleaseSampler(S);
                break;
            }
        }
    }
    ReleaseSRWLockExclusive(&State->SamplerLock);
}

static GLboolean APIENTRY
Ps4Gl3_glIsSampler(GLuint sampler)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    GLboolean Found;
    if (State == NULL || sampler == 0)
        return GL_FALSE;
    AcquireSRWLockShared(&State->SamplerLock);
    Found = Ps4Gl3FindSamplerLocked(State, sampler) != NULL ? GL_TRUE : GL_FALSE;
    ReleaseSRWLockShared(&State->SamplerLock);
    return Found;
}

static void APIENTRY
Ps4Gl3_glBindSampler(GLuint unit, GLuint sampler)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_SAMPLER S = NULL;
    if (State == NULL || Input == NULL)
        return;
    if (unit >= PS4OGL_MAX_COMBINED_TEX_UNITS)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glBindSampler");
        return;
    }
    if (sampler != 0)
    {
        AcquireSRWLockShared(&State->SamplerLock);
        S = Ps4Gl3FindSamplerLocked(State, sampler);
        if (S != NULL)
            InterlockedIncrement(&S->RefCount);
        ReleaseSRWLockShared(&State->SamplerLock);
        if (S == NULL)
        {
            Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glBindSampler");
            return;
        }
    }
    Ps4Gl3ReleaseSampler(Input->BoundSamplers[unit]);
    Input->BoundSamplers[unit] = S;
}

static VOID
Ps4Gl3SetSamplerParameter(GLuint Name, GLenum Pname, const GLint *Iv,
                          const GLfloat *Fv, BOOL Vector, BOOL RawBorder, PCSTR Caller)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SAMPLER S;
    GLenum Error = GL_NO_ERROR;
    GLfloat Param;
    if (State == NULL || (Iv == NULL && Fv == NULL))
        return;
    AcquireSRWLockExclusive(&State->SamplerLock);
    S = Ps4Gl3FindSamplerLocked(State, Name);
    if (S == NULL)
    {
        ReleaseSRWLockExclusive(&State->SamplerLock);
        Ps4Gl3SetError(State, GL_INVALID_VALUE, Caller);
        return;
    }
    Param = Fv != NULL ? Fv[0] : (GLfloat)Iv[0];
    switch (Pname)
    {
        case GL_TEXTURE_MIN_LOD:            S->Params.MinLod = Param; break;
        case GL_TEXTURE_MAX_LOD:            S->Params.MaxLod = Param; break;
        case GL_TEXTURE_LOD_BIAS:           S->Params.LodBias = Param; break;
        case GL_TEXTURE_MAX_ANISOTROPY_EXT: S->MaxAnisotropy = Param; break;
        case GL_TEXTURE_BORDER_COLOR:
            if (!Vector)
                Error = GL_INVALID_ENUM;
            else if (Fv != NULL)
                CopyMemory(S->Params.BorderColor, Fv, sizeof(S->Params.BorderColor));
            else
                for (ULONG I = 0; I < ARRAYSIZE(S->Params.BorderColor); ++I)
                    S->Params.BorderColor[I] = RawBorder ? (GLfloat)Iv[I] :
                                                            Ps4OglBorderColorFromInt(Iv[I]);
            break;
        default:
        {
            GLenum Value;
            if (Iv == NULL && !(Param >= 0.0f && Param < (GLfloat)UINT_MAX))
            {
                Error = GL_INVALID_ENUM;
                break;
            }
            Value = Iv != NULL ? (GLenum)Iv[0] : (GLenum)Param;
            if (Iv == NULL && (GLfloat)Value != Param)
            {
                Error = GL_INVALID_ENUM;
                break;
            }
            switch (Pname)
            {
                case GL_TEXTURE_MIN_FILTER:
                    if (Value == GL_NEAREST || Value == GL_LINEAR ||
                        Value == GL_NEAREST_MIPMAP_NEAREST || Value == GL_NEAREST_MIPMAP_LINEAR ||
                        Value == GL_LINEAR_MIPMAP_NEAREST || Value == GL_LINEAR_MIPMAP_LINEAR)
                        S->Params.MinFilter = Value;
                    else
                        Error = GL_INVALID_ENUM;
                    break;
                case GL_TEXTURE_MAG_FILTER:
                    if (Value == GL_NEAREST || Value == GL_LINEAR)
                        S->Params.MagFilter = Value;
                    else
                        Error = GL_INVALID_ENUM;
                    break;
                case GL_TEXTURE_WRAP_S:
                case GL_TEXTURE_WRAP_T:
                case GL_TEXTURE_WRAP_R:
                    if (Value != GL_REPEAT && Value != GL_MIRRORED_REPEAT &&
                        Value != GL_CLAMP_TO_EDGE && Value != GL_CLAMP_TO_BORDER &&
                        (Value != GL_CLAMP || Ps4OglIsCurrentCoreProfile()))
                        Error = GL_INVALID_ENUM;
                    else if (Pname == GL_TEXTURE_WRAP_S)
                        S->Params.WrapS = Value;
                    else if (Pname == GL_TEXTURE_WRAP_T)
                        S->Params.WrapT = Value;
                    else
                        S->Params.WrapR = Value;
                    break;
                case GL_TEXTURE_COMPARE_MODE:
                    if (Value == GL_NONE || Value == GL_COMPARE_REF_TO_TEXTURE)
                        S->Params.CompareMode = Value;
                    else
                        Error = GL_INVALID_ENUM;
                    break;
                case GL_TEXTURE_COMPARE_FUNC:
                    if (Value >= GL_NEVER && Value <= GL_ALWAYS)
                        S->Params.CompareFunc = Value;
                    else
                        Error = GL_INVALID_ENUM;
                    break;
                default:
                    Error = GL_INVALID_ENUM;
                    break;
            }
            break;
        }
    }
    ReleaseSRWLockExclusive(&State->SamplerLock);
    if (Error != GL_NO_ERROR)
        Ps4Gl3SetError(State, Error, Caller);
}

static void APIENTRY
Ps4Gl3_glSamplerParameteri(GLuint sampler, GLenum pname, GLint param)
{
    Ps4Gl3SetSamplerParameter(sampler, pname, &param, NULL, FALSE, FALSE, "glSamplerParameteri");
}

static void APIENTRY
Ps4Gl3_glSamplerParameterf(GLuint sampler, GLenum pname, GLfloat param)
{
    Ps4Gl3SetSamplerParameter(sampler, pname, NULL, &param, FALSE, FALSE, "glSamplerParameterf");
}

static void APIENTRY
Ps4Gl3_glSamplerParameteriv(GLuint sampler, GLenum pname, const GLint *params)
{
    Ps4Gl3SetSamplerParameter(sampler, pname, params, NULL, TRUE, FALSE, "glSamplerParameteriv");
}

static void APIENTRY
Ps4Gl3_glSamplerParameterfv(GLuint sampler, GLenum pname, const GLfloat *params)
{
    Ps4Gl3SetSamplerParameter(sampler, pname, NULL, params, TRUE, FALSE, "glSamplerParameterfv");
}

static void APIENTRY
Ps4Gl3_glSamplerParameterIiv(GLuint sampler, GLenum pname, const GLint *params)
{
    Ps4Gl3SetSamplerParameter(sampler, pname, params, NULL, TRUE, TRUE, "glSamplerParameterIiv");
}

static void APIENTRY
Ps4Gl3_glSamplerParameterIuiv(GLuint sampler, GLenum pname, const GLuint *params)
{
    Ps4Gl3SetSamplerParameter(sampler, pname, (const GLint *)params, NULL, TRUE, TRUE, "glSamplerParameterIuiv");
}

static VOID
Ps4Gl3GetSamplerParameter(GLuint Name, GLenum Pname, GLint *Iv, GLfloat *Fv, BOOL RawBorder, PCSTR Caller)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_SAMPLER S;
    GLfloat Values[4];
    ULONG Count = 1u, I;
    if (State == NULL || (Iv == NULL && Fv == NULL))
        return;
    AcquireSRWLockShared(&State->SamplerLock);
    S = Ps4Gl3FindSamplerLocked(State, Name);
    if (S == NULL)
    {
        ReleaseSRWLockShared(&State->SamplerLock);
        Ps4Gl3SetError(State, GL_INVALID_VALUE, Caller);
        return;
    }
    switch (Pname)
    {
        case GL_TEXTURE_MIN_FILTER:         Values[0] = (GLfloat)S->Params.MinFilter; break;
        case GL_TEXTURE_MAG_FILTER:         Values[0] = (GLfloat)S->Params.MagFilter; break;
        case GL_TEXTURE_WRAP_S:             Values[0] = (GLfloat)S->Params.WrapS; break;
        case GL_TEXTURE_WRAP_T:             Values[0] = (GLfloat)S->Params.WrapT; break;
        case GL_TEXTURE_WRAP_R:             Values[0] = (GLfloat)S->Params.WrapR; break;
        case GL_TEXTURE_COMPARE_MODE:       Values[0] = (GLfloat)S->Params.CompareMode; break;
        case GL_TEXTURE_COMPARE_FUNC:       Values[0] = (GLfloat)S->Params.CompareFunc; break;
        case GL_TEXTURE_MIN_LOD:            Values[0] = S->Params.MinLod; break;
        case GL_TEXTURE_MAX_LOD:            Values[0] = S->Params.MaxLod; break;
        case GL_TEXTURE_LOD_BIAS:           Values[0] = S->Params.LodBias; break;
        case GL_TEXTURE_MAX_ANISOTROPY_EXT: Values[0] = S->MaxAnisotropy; break;
        case GL_TEXTURE_BORDER_COLOR:
            CopyMemory(Values, S->Params.BorderColor, sizeof(Values));
            Count = ARRAYSIZE(Values);
            break;
        default:
            ReleaseSRWLockShared(&State->SamplerLock);
            Ps4Gl3SetError(State, GL_INVALID_ENUM, Caller);
            return;
    }
    ReleaseSRWLockShared(&State->SamplerLock);
    if (Fv != NULL)
        CopyMemory(Fv, Values, Count * sizeof(*Fv));
    else if (Pname == GL_TEXTURE_BORDER_COLOR && !RawBorder)
        for (I = 0u; I < Count; ++I)
            Iv[I] = Ps4OglBorderColorToInt(Values[I]);
    else
        for (I = 0u; I < Count; ++I)
        {
            GLfloat Value = Values[I];
            Iv[I] = Value >= (GLfloat)INT_MAX ? INT_MAX :
                    Value <= (GLfloat)INT_MIN ? INT_MIN :
                    Value == Value ? (GLint)Value : 0;
        }
}

static void APIENTRY
Ps4Gl3_glGetSamplerParameteriv(GLuint sampler, GLenum pname, GLint *params)
{
    Ps4Gl3GetSamplerParameter(sampler, pname, params, NULL, FALSE, "glGetSamplerParameteriv");
}

static void APIENTRY
Ps4Gl3_glGetSamplerParameterfv(GLuint sampler, GLenum pname, GLfloat *params)
{
    Ps4Gl3GetSamplerParameter(sampler, pname, NULL, params, FALSE, "glGetSamplerParameterfv");
}

static void APIENTRY
Ps4Gl3_glGetSamplerParameterIiv(GLuint sampler, GLenum pname, GLint *params)
{
    Ps4Gl3GetSamplerParameter(sampler, pname, params, NULL, TRUE, "glGetSamplerParameterIiv");
}

static void APIENTRY
Ps4Gl3_glGetSamplerParameterIuiv(GLuint sampler, GLenum pname, GLuint *params)
{
    Ps4Gl3GetSamplerParameter(sampler, pname, (GLint *)params, NULL, TRUE, "glGetSamplerParameterIuiv");
}

/* =========================================================================
 * Asynchronous Queries
 * ========================================================================= */

#define PS4OGL_OCCLUSION_BATCH_DRAWS 256u
#define PS4OGL_OCCLUSION_WAIT_MS 2000u

static BOOL
Ps4Gl3AddOcclusionSamples(const PS4_3D_OCCLUSION_RESULT *Snapshot, GLuint *Result)
{
    GLuint Count = *Result;
    BOOL AnyBackend = FALSE;
    ULONG Rb;

    for (Rb = 0u; Rb < PS4_3D_OCCLUSION_MAX_RBS; ++Rb)
    {
        ULONGLONG Start = Snapshot->Counters[Rb][0];
        ULONGLONG End = Snapshot->Counters[Rb][1];
        ULONGLONG Delta;

        if (Start == 0ULL && End == 0ULL)
            continue;
        if ((Start & End & PS4_3D_OCCLUSION_VALID) == 0ULL)
            return FALSE;
        Delta = (End - Start) & (PS4_3D_OCCLUSION_VALID - 1ULL);
        Count += (GLuint)min(Delta, (ULONGLONG)(UINT_MAX - Count));
        AnyBackend = TRUE;
    }
    if (AnyBackend)
        *Result = Count;
    return AnyBackend;
}

static GLenum
Ps4Gl3CollectOcclusion(PPS4OGL_GL3_QUERY Query)
{
    PS4_3D_OCCLUSION_RESULT *Snapshots;
    ULONGLONG Completed = 0ULL;
    ULONG I, Bytes = Query->OcclusionDraws * sizeof(*Snapshots);
    GLuint Total = Query->Result;
    GLenum Error = GL_INVALID_OPERATION;

    if (Query->OcclusionFence == 0ULL || Bytes == 0u ||
        Ps4KmtWaitFence(Query->OcclusionDevice, PS4GPU_RING_GFX, Query->OcclusionFence,
                        PS4OGL_OCCLUSION_WAIT_MS, &Completed) != STATUS_SUCCESS ||
        Completed < Query->OcclusionFence)
    {
        Ps4Gl3ReleaseOcclusionBo(Query);
        return Error;
    }

    Snapshots = HeapAlloc(GetProcessHeap(), 0, Bytes);
    if (Snapshots == NULL)
    {
        Ps4Gl3ReleaseOcclusionBo(Query);
        return GL_OUT_OF_MEMORY;
    }
    if (Ps4KmtBoRead(Query->OcclusionDevice, Query->OcclusionBo, 0ULL,
                     Snapshots, Bytes) == STATUS_SUCCESS)
    {
        for (I = 0u; I < Query->OcclusionDraws; ++I)
        {
            if (!Ps4Gl3AddOcclusionSamples(&Snapshots[I], &Total))
                break;
        }
        if (I == Query->OcclusionDraws)
        {
            Query->Result = Total;
            Error = GL_NO_ERROR;
        }
    }
    HeapFree(GetProcessHeap(), 0, Snapshots);
    Ps4Gl3ReleaseOcclusionBo(Query);
    return Error;
}

VOID
Ps4OglGl3PrepareOcclusionDraw(_Inout_ PPS4GPU_ESCAPE_GFX3D_PROG_DRAW Request)
{
    PPS4OGL_GL3_QUERY Query = Ps4Gl3GetActiveOcclusionQuery();

    if (Query == NULL || Query->Error != GL_NO_ERROR)
        return;

    /* Bound memory for long queries. New batches start with cleared RB slots. */
    if (Query->OcclusionDraws == PS4OGL_OCCLUSION_BATCH_DRAWS)
        Query->Error = Ps4Gl3CollectOcclusion(Query);
    if (Query->Error == GL_NO_ERROR && Query->OcclusionBo == 0u)
    {
        PS4KMT_BO Bo;
        PPS4KMT_DEVICE Device = Ps4OglGetOcclusionDevice();
        if (Device == NULL)
            Query->Error = GL_INVALID_OPERATION;
        else if (Ps4KmtBoCreate(Device,
                                PS4OGL_OCCLUSION_BATCH_DRAWS * sizeof(PS4_3D_OCCLUSION_RESULT),
                                4096ULL, PS4GPU_BO_DOMAIN_GTT,
                                PS4GPU_BO_FLAG_CPU_ACCESS | PS4GPU_BO_FLAG_ZERO_INIT,
                                &Bo) != STATUS_SUCCESS)
            Query->Error = GL_OUT_OF_MEMORY;
        else
        {
            Query->OcclusionDevice = Device;
            Query->OcclusionBo = Bo.Handle;
        }
    }
    if (Query->Error != GL_NO_ERROR)
    {
        Ps4Gl3SetError(Ps4OglGetCurrentGl3State(), Query->Error, "draw during occlusion query");
        return;
    }

    Request->OcclusionBoHandle = Query->OcclusionBo;
    Request->Cmd.DstAddress = (ULONGLONG)Query->OcclusionDraws * sizeof(PS4_3D_OCCLUSION_RESULT);
    Request->Cmd.DrawFlags |= PS4_3D_DRAW_OCCLUSION;
}

VOID
Ps4OglGl3RecordOcclusionFence(_In_ ULONGLONG Fence)
{
    PPS4OGL_GL3_QUERY Query = Ps4Gl3GetActiveOcclusionQuery();

    if (Query == NULL)
        return;
    if (Fence == 0ULL || Fence <= Query->OcclusionFence)
    {
        Query->Error = GL_INVALID_OPERATION;
        Ps4Gl3SetError(Ps4OglGetCurrentGl3State(), Query->Error, "occlusion draw fence");
        return;
    }
    Query->OcclusionFence = Fence;
    Query->OcclusionDraws++;
}

static PPS4OGL_GL3_INPUT_STATE
Ps4Gl3QueryInput(PPS4OGL_GL3_STATE State, LPCSTR Where)
{
    if (State == NULL)
        return NULL;
    if (Ps4Gl3InsideBeginEnd(State))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return NULL;
    }
    return Ps4OglGetCurrentGl3InputState();
}

static BOOL
Ps4Gl3ValidQueryTarget(GLenum Target)
{
    return Target == GL_PRIMITIVES_GENERATED ||
           Target == GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN ||
           Target == GL_SAMPLES_PASSED;
}

static GLint
Ps4Gl3QueryCounterBits(GLenum Target)
{
    if (Target == GL_SAMPLES_PASSED)
        return Ps4OglGetOcclusionDevice() != NULL ? 32 : 0;
    return Target == GL_PRIMITIVES_GENERATED && Ps4OglIsCurrentCoreProfile() ? 32 : 0;
}

static void APIENTRY
Ps4Gl3_glGenQueries(GLsizei n, GLuint *ids)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4Gl3QueryInput(State, "glGenQueries");
    GLsizei I;

    if (Input == NULL)
        return;
    if (n < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGenQueries");
        return;
    }
    if (ids == NULL)
        return;
    for (I = 0; I < n; I++)
    {
        GLuint Id = Input->NextQueryId++;
        while (Id == 0 || Ps4Gl3FindQuery(Input, Id) != NULL)
            Id = Input->NextQueryId++;
        if (Ps4Gl3ReserveQuery(Input, Id) == NULL)
        {
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glGenQueries");
            return;
        }
        ids[I] = Id;
    }
}

static void APIENTRY
Ps4Gl3_glDeleteQueries(GLsizei n, const GLuint *ids)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4Gl3QueryInput(State, "glDeleteQueries");
    GLsizei I;

    if (Input == NULL)
        return;
    if (n < 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glDeleteQueries");
        return;
    }
    if (ids == NULL)
        return;
    for (I = 0; I < n; I++)
    {
        PPS4OGL_GL3_QUERY Q = Ps4Gl3FindQuery(Input, ids[I]);
        if (Q == NULL)
            continue;
        if (Q->Active || Ps4Gl3QuerySlot(Input, Q) == Input->ConditionalQuerySlot)
            Q->NameDeleted = TRUE;
        else
            Ps4Gl3RemoveQuery(Input, Q);
    }
}

static GLboolean APIENTRY
Ps4Gl3_glIsQuery(GLuint id)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4Gl3QueryInput(State, "glIsQuery");
    PPS4OGL_GL3_QUERY Q = Input != NULL ? Ps4Gl3FindQuery(Input, id) : NULL;
    return Q != NULL && Q->Target != 0u ? GL_TRUE : GL_FALSE;
}

static void APIENTRY
Ps4Gl3_glBeginQuery(GLenum target, GLuint id)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4Gl3QueryInput(State, "glBeginQuery");
    PPS4OGL_GL3_QUERY Q;
    if (Input == NULL)
        return;
    if (!Ps4Gl3ValidQueryTarget(target))
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glBeginQuery");
        return;
    }
    Q = Ps4Gl3FindQuery(Input, id);
    if (id == 0u || Ps4Gl3FindActiveQuery(Input, target) != NULL ||
        (Q == NULL && Ps4OglIsCurrentCoreProfile()) ||
        (Q != NULL && (Q->Active || Ps4Gl3QuerySlot(Input, Q) == Input->ConditionalQuerySlot ||
                       (Q->Target != 0u && Q->Target != target))))
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glBeginQuery");
        return;
    }
    if (Q == NULL)
    {
        Q = Ps4Gl3ReserveQuery(Input, id);
        if (Q == NULL)
        {
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, "glBeginQuery");
            return;
        }
    }
    Ps4Gl3ReleaseOcclusionBo(Q);
    Q->Target = target;
    Q->Result = 0u;
    Q->Error = GL_NO_ERROR;
    Q->Active = TRUE;
    if (Ps4Gl3QueryCounterBits(target) != 0)
    {
        ULONG Slot = Ps4Gl3QuerySlot(Input, Q);
        if (target == GL_PRIMITIVES_GENERATED)
            Input->ActivePrimitiveQuerySlot = Slot;
        else if (target == GL_SAMPLES_PASSED)
            Input->ActiveOcclusionQuerySlot = Slot;
    }
}

static void APIENTRY
Ps4Gl3_glEndQuery(GLenum target)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4Gl3QueryInput(State, "glEndQuery");
    PPS4OGL_GL3_QUERY Q;
    if (Input == NULL)
        return;
    if (!Ps4Gl3ValidQueryTarget(target))
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glEndQuery");
        return;
    }
    Q = Ps4Gl3FindActiveQuery(Input, target);
    if (Q == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, "glEndQuery");
        return;
    }
    if (target == GL_PRIMITIVES_GENERATED)
        Input->ActivePrimitiveQuerySlot = 0u;
    else if (target == GL_SAMPLES_PASSED)
        Input->ActiveOcclusionQuerySlot = 0u;
    Q->Active = FALSE;
    if (Q->NameDeleted)
        Ps4Gl3RemoveQuery(Input, Q);
}

static void APIENTRY
Ps4Gl3_glGetQueryiv(GLenum target, GLenum pname, GLint *params)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4Gl3QueryInput(State, "glGetQueryiv");

    if (Input == NULL || params == NULL)
        return;
    if (!Ps4Gl3ValidQueryTarget(target))
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glGetQueryiv");
        return;
    }
    if (pname == GL_QUERY_COUNTER_BITS)
    {
        *params = Ps4Gl3QueryCounterBits(target);
        return;
    }
    if (pname == GL_CURRENT_QUERY)
    {
        PPS4OGL_GL3_QUERY Q = Ps4Gl3FindActiveQuery(Input, target);
        *params = Q != NULL ? (GLint)Q->Id : 0;
        return;
    }
    Ps4Gl3SetError(State, GL_INVALID_ENUM, "glGetQueryiv");
}

static BOOL
Ps4Gl3ResolveQuery(PPS4OGL_GL3_STATE State, PPS4OGL_GL3_QUERY Q,
                   GLenum Pname, GLuint *Result, LPCSTR Where)
{
    if (Q->Error == GL_NO_ERROR && Q->OcclusionFence != 0ULL)
    {
        if (Pname == GL_QUERY_RESULT_AVAILABLE)
        {
            ULONGLONG Completed = 0ULL;
            LONG Status = Ps4KmtWaitFence(Q->OcclusionDevice, PS4GPU_RING_GFX,
                                          Q->OcclusionFence, 0u, &Completed);
            if (Status == STATUS_SUCCESS || Status == STATUS_IO_TIMEOUT || Status == STATUS_TIMEOUT)
            {
                *Result = Completed >= Q->OcclusionFence ? GL_TRUE : GL_FALSE;
                return TRUE;
            }
            Q->Error = GL_INVALID_OPERATION;
        }
        else
        {
            Q->Error = Ps4Gl3CollectOcclusion(Q);
        }
    }
    if (Q->Error != GL_NO_ERROR)
    {
        Ps4Gl3ReleaseOcclusionBo(Q);
        Ps4Gl3SetError(State, Q->Error, Where);
        return FALSE;
    }
    *Result = Pname == GL_QUERY_RESULT_AVAILABLE ? GL_TRUE : Q->Result;
    return TRUE;
}

static BOOL
Ps4Gl3GetQueryResult(GLuint Id, GLenum Pname, GLuint *Result, LPCSTR Where)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4Gl3QueryInput(State, Where);
    PPS4OGL_GL3_QUERY Q;

    if (Input == NULL)
        return FALSE;
    if (Pname != GL_QUERY_RESULT && Pname != GL_QUERY_RESULT_AVAILABLE)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, Where);
        return FALSE;
    }
    Q = Ps4Gl3FindQuery(Input, Id);
    if (Q == NULL || Q->Target == 0u || Q->Active)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return FALSE;
    }
    return Ps4Gl3ResolveQuery(State, Q, Pname, Result, Where);
}

static void APIENTRY
Ps4Gl3_glGetQueryObjectiv(GLuint id, GLenum pname, GLint *params)
{
    GLuint Result;
    if (params != NULL && Ps4Gl3GetQueryResult(id, pname, &Result, "glGetQueryObjectiv"))
        *params = (GLint)min(Result, (GLuint)INT_MAX);
}

static void APIENTRY
Ps4Gl3_glGetQueryObjectuiv(GLuint id, GLenum pname, GLuint *params)
{
    if (params != NULL)
        Ps4Gl3GetQueryResult(id, pname, params, "glGetQueryObjectuiv");
}

static void APIENTRY
Ps4Gl3_glBeginConditionalRender(GLuint id, GLenum mode)
{
    const char *Where = "glBeginConditionalRender";
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4Gl3QueryInput(State, Where);
    PPS4OGL_GL3_QUERY Q;
    GLuint Available = GL_TRUE, Result = 1u;

    if (Input == NULL)
        return;
    if (!Ps4OglIsCurrentCoreProfile() || Input->ConditionalQuerySlot != 0u)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return;
    }
    if (mode != GL_QUERY_WAIT && mode != GL_QUERY_NO_WAIT &&
        mode != GL_QUERY_BY_REGION_WAIT && mode != GL_QUERY_BY_REGION_NO_WAIT)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, Where);
        return;
    }
    Q = Ps4Gl3FindQuery(Input, id);
    if (Q == NULL || Q->Target == 0u)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, Where);
        return;
    }
    if (Q->Active || Q->Target != GL_SAMPLES_PASSED)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return;
    }
    if ((mode == GL_QUERY_NO_WAIT || mode == GL_QUERY_BY_REGION_NO_WAIT) &&
        !Ps4Gl3ResolveQuery(State, Q, GL_QUERY_RESULT_AVAILABLE, &Available, Where))
        return;
    if (Available && !Ps4Gl3ResolveQuery(State, Q, GL_QUERY_RESULT, &Result, Where))
        return;

    /* A pending NO_WAIT predicate runs unconditionally. Region modes use the full count. */
    Input->ConditionalQuerySlot = Ps4Gl3QuerySlot(Input, Q);
    Input->ConditionalRenderDiscard = Result == 0u;
}

static void APIENTRY
Ps4Gl3_glEndConditionalRender(VOID)
{
    const char *Where = "glEndConditionalRender";
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4Gl3QueryInput(State, Where);
    PPS4OGL_GL3_QUERY Q;

    if (Input == NULL)
        return;
    if (Input->ConditionalQuerySlot == 0u)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return;
    }
    Q = &Input->Queries[Input->ConditionalQuerySlot - 1u];
    Input->ConditionalQuerySlot = 0u;
    Input->ConditionalRenderDiscard = FALSE;
    if (Q->NameDeleted)
        Ps4Gl3RemoveQuery(Input, Q);
}

/* =========================================================================
 * Vertex Attrib Queries, Multisample, Transform Feedback, Misc Core 3.0-3.3
 * ========================================================================= */

static void APIENTRY
Ps4Gl3_glGetVertexAttribiv(GLuint index, GLenum pname, GLint *params)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    PPS4OGL_GL3_VAO Vao;
    if (State == NULL || Input == NULL || params == NULL)
        return;
    if (index >= PS4OGL_GL3_MAX_ATTRIBS)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetVertexAttribiv");
        return;
    }
    Vao = Ps4Gl3CurrentVao(State);
    if (Vao == NULL)
        return;
    switch (pname)
    {
        case GL_VERTEX_ATTRIB_ARRAY_ENABLED:        *params = Vao->Attribs[index].Enabled ? GL_TRUE : GL_FALSE; break;
        case GL_VERTEX_ATTRIB_ARRAY_SIZE:           *params = Vao->Attribs[index].Size; break;
        case GL_VERTEX_ATTRIB_ARRAY_STRIDE:         *params = Vao->Attribs[index].Stride; break;
        case GL_VERTEX_ATTRIB_ARRAY_TYPE:           *params = (GLint)Vao->Attribs[index].Type; break;
        case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED:     *params = Vao->Attribs[index].Normalized ? GL_TRUE : GL_FALSE; break;
        case GL_VERTEX_ATTRIB_ARRAY_INTEGER:        *params = Vao->Attribs[index].IsInteger ? GL_TRUE : GL_FALSE; break;
        case GL_VERTEX_ATTRIB_ARRAY_DIVISOR:        *params = (GLint)Vao->Attribs[index].Divisor; break;
        case GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING: *params = (GLint)Ps4Gl3BufferName(Vao->Attribs[index].Buffer); break;
        case GL_CURRENT_VERTEX_ATTRIB:
            params[0] = (GLint)Input->GenericAttribs[index][0];
            params[1] = (GLint)Input->GenericAttribs[index][1];
            params[2] = (GLint)Input->GenericAttribs[index][2];
            params[3] = (GLint)Input->GenericAttribs[index][3];
            break;
        default:
            *params = 0;
            break;
    }
}

static void APIENTRY
Ps4Gl3_glGetVertexAttribfv(GLuint index, GLenum pname, GLfloat *params)
{
    PPS4OGL_GL3_INPUT_STATE Input = Ps4OglGetCurrentGl3InputState();
    if (Input == NULL || params == NULL || index >= PS4OGL_GL3_MAX_ATTRIBS)
        return;
    if (pname == GL_CURRENT_VERTEX_ATTRIB)
    {
        CopyMemory(params, Input->GenericAttribs[index], 4 * sizeof(GLfloat));
        return;
    }
    {
        GLint Val = 0;
        Ps4Gl3_glGetVertexAttribiv(index, pname, &Val);
        *params = (GLfloat)Val;
    }
}

static void APIENTRY
Ps4Gl3_glGetVertexAttribPointerv(GLuint index, GLenum pname, GLvoid **pointer)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_VAO Vao;
    if (State == NULL || pointer == NULL || index >= PS4OGL_GL3_MAX_ATTRIBS)
        return;
    (void)pname;
    Vao = Ps4Gl3CurrentVao(State);
    *pointer = (Vao != NULL) ? (GLvoid *)Vao->Attribs[index].Pointer : NULL;
}

static void APIENTRY
Ps4Gl3_glGetMultisamplefv(GLenum pname, GLuint index, GLfloat *val)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    (void)index;
    (void)val;
    Ps4Gl3SetError(State, pname == GL_SAMPLE_POSITION ? GL_INVALID_VALUE : GL_INVALID_ENUM,
                   "glGetMultisamplefv");
}

static void APIENTRY
Ps4Gl3_glSampleMaski(GLuint maskNumber, GLbitfield mask)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();

    if (!State)
        return;
    if (maskNumber >= PS4OGL_GL3_SAMPLE_MASK_WORDS)
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glSampleMaski");
    else
        State->SampleMask = mask;
}

static void APIENTRY
Ps4Gl3_glBeginTransformFeedback(GLenum primitiveMode)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();

    Ps4Gl3SetError(State,
        primitiveMode == GL_POINTS || primitiveMode == GL_LINES || primitiveMode == GL_TRIANGLES
            ? GL_INVALID_OPERATION : GL_INVALID_ENUM, "glBeginTransformFeedback");
}

static void APIENTRY
Ps4Gl3_glEndTransformFeedback(void)
{
    Ps4Gl3SetError(Ps4OglGetCurrentGl3State(), GL_INVALID_OPERATION, "glEndTransformFeedback");
}

static void APIENTRY
Ps4Gl3_glTransformFeedbackVaryings(
    GLuint program,
    GLsizei count,
    const GLchar *const *varyings,
    GLenum bufferMode)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;

    (void)varyings;
    if (!State)
        return;
    if (bufferMode != GL_INTERLEAVED_ATTRIBS && bufferMode != GL_SEPARATE_ATTRIBS)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glTransformFeedbackVaryings");
        return;
    }
    Prog = Ps4Gl3FindProgram(State, program);
    if (!Prog || count < 0 || (bufferMode == GL_SEPARATE_ATTRIBS && count > 0))
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glTransformFeedbackVaryings");
        return;
    }
    Prog->CaptureVaryingsRequested = count != 0;
}

static const GLubyte *APIENTRY
Ps4Gl3_glGetStringi(GLenum name, GLuint index)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    LPCSTR Ext;

    if (State == NULL)
        return NULL;
    if (name != GL_EXTENSIONS)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glGetStringi");
        return NULL;
    }

    Ext = Ps4OglGetExtensionNameByIndex(index);
    if (Ext == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, "glGetStringi");
        return NULL;
    }
    return (const GLubyte *)Ext;
}

static void APIENTRY
Ps4Gl3_glActiveTexture(GLenum texture)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    if (State == NULL)
        return;
    if (texture < GL_TEXTURE0 || texture >= GL_TEXTURE0 + PS4OGL_MAX_COMBINED_TEX_UNITS)
    {
        Ps4Gl3SetError(State, GL_INVALID_ENUM, "glActiveTexture");
        return;
    }
    Ps4OglOnActiveTextureUnitChanged((GLuint)(texture - GL_TEXTURE0));
}

static PPS4OGL_GL3_PROGRAM
Ps4Gl3FindFragDataProgram(PPS4OGL_GL3_STATE State, GLuint Id, LPCSTR Where)
{
    PPS4OGL_GL3_PROGRAM Program = Ps4Gl3FindProgram(State, Id);
    if (Program == NULL)
        Ps4Gl3SetError(State, Ps4Gl3FindShader(State, Id) ? GL_INVALID_OPERATION : GL_INVALID_VALUE, Where);
    return Program;
}

static VOID
Ps4Gl3BindFragDataLocation(GLuint Id, GLuint Color, GLuint Index, LPCSTR Name, LPCSTR Where)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    ULONG I;

    if (State == NULL)
        return;
    Prog = Ps4Gl3FindFragDataProgram(State, Id, Where);
    if (Prog == NULL)
        return;
    if (Name == NULL || Color >= PS4OGL_GL3_MAX_DRAW_BUFFERS || Index != 0u)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, Where);
        return;
    }
    if (strncmp(Name, "gl_", 3u) == 0)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return;
    }
    if (strlen(Name) >= sizeof(Prog->FragBindings[0].Name))
        return;
    for (I = 0; I < Prog->FragBindingCount; ++I)
    {
        if (strcmp(Prog->FragBindings[I].Name, Name) == 0)
        {
            Prog->FragBindings[I].Location = (INT)Color;
            return;
        }
    }
    if (Prog->FragBindingCount == Prog->FragBindingCapacity)
    {
        GLSL_GCN_FRAG_BINDING *Bindings = NULL;
        ULONG Capacity = Prog->FragBindingCapacity;
        if (Capacity <= ULONG_MAX / 2u)
        {
            SIZE_T Bytes;
            Capacity = Capacity ? Capacity * 2u : 4u;
            Bytes = (SIZE_T)Capacity * sizeof(*Bindings);
            Bindings = Prog->FragBindings
                ? HeapReAlloc(GetProcessHeap(), 0, Prog->FragBindings, Bytes)
                : HeapAlloc(GetProcessHeap(), 0, Bytes);
        }
        if (Bindings == NULL)
        {
            Ps4Gl3SetError(State, GL_OUT_OF_MEMORY, Where);
            return;
        }
        Prog->FragBindings = Bindings;
        Prog->FragBindingCapacity = Capacity;
    }
    Ps4Gl3CopyString(Prog->FragBindings[I].Name, sizeof(Prog->FragBindings[I].Name), Name);
    Prog->FragBindings[I].Location = (INT)Color;
    ++Prog->FragBindingCount;
}

static void APIENTRY
Ps4Gl3_glBindFragDataLocation(GLuint program, GLuint colorNumber, const GLchar *name)
{
    Ps4Gl3BindFragDataLocation(program, colorNumber, 0u, name, "glBindFragDataLocation");
}

static void APIENTRY
Ps4Gl3_glBindFragDataLocationIndexed(GLuint program, GLuint colorNumber, GLuint index, const GLchar *name)
{
    Ps4Gl3BindFragDataLocation(program, colorNumber, index, name, "glBindFragDataLocationIndexed");
}

static GLint
Ps4Gl3GetFragDataLocation(GLuint Id, LPCSTR Name, LPCSTR Where)
{
    PPS4OGL_GL3_STATE State = Ps4OglGetCurrentGl3State();
    PPS4OGL_GL3_PROGRAM Prog;
    ULONG I;

    if (State == NULL)
        return -1;
    Prog = Ps4Gl3FindFragDataProgram(State, Id, Where);
    if (Prog == NULL)
        return -1;
    if (Name == NULL)
    {
        Ps4Gl3SetError(State, GL_INVALID_VALUE, Where);
        return -1;
    }
    if (!Prog->Linked)
    {
        Ps4Gl3SetError(State, GL_INVALID_OPERATION, Where);
        return -1;
    }
    for (I = 0; I < Prog->Gcn.FragOutputCount; ++I)
    {
        const GLSL_GCN_FRAG_OUTPUT *Output = &Prog->Gcn.FragOutputs[I];
        SIZE_T Length = strlen(Output->Name);
        LPCSTR Suffix;
        if (strncmp(Name, Output->Name, Length) != 0)
            continue;
        Suffix = Name + Length;
        if (*Suffix == '\0')
            return (GLint)Output->Location;
        if (Output->ArraySize != 0u && Suffix[0] == '[' &&
            Suffix[1] >= '0' && Suffix[1] <= '9' &&
            Suffix[2] == ']' && Suffix[3] == '\0')
        {
            ULONG Element = (ULONG)(Suffix[1] - '0');
            if (Element < Output->ArraySize)
                return (GLint)(Output->Location + Element);
        }
    }
    return -1;
}

static GLint APIENTRY
Ps4Gl3_glGetFragDataLocation(GLuint program, const GLchar *name)
{
    return Ps4Gl3GetFragDataLocation(program, name, "glGetFragDataLocation");
}

static GLint APIENTRY
Ps4Gl3_glGetFragDataIndex(GLuint program, const GLchar *name)
{
    return Ps4Gl3GetFragDataLocation(program, name, "glGetFragDataIndex") >= 0 ? 0 : -1;
}

PROC
Ps4OglGl3GetProcAddress(
    _In_ LPCSTR ProcName)
{
    static const struct {
        LPCSTR Name;
        PROC Proc;
    } Table[] = {
        /* Buffer Objects (Core + ARB) */
        { "glGenBuffers",                    (PROC)Ps4Gl3_glGenBuffers },
        { "glGenBuffersARB",                 (PROC)Ps4Gl3_glGenBuffers },
        { "glDeleteBuffers",                 (PROC)Ps4Gl3_glDeleteBuffers },
        { "glDeleteBuffersARB",              (PROC)Ps4Gl3_glDeleteBuffers },
        { "glIsBuffer",                      (PROC)Ps4Gl3_glIsBuffer },
        { "glIsBufferARB",                   (PROC)Ps4Gl3_glIsBuffer },
        { "glBindBuffer",                    (PROC)Ps4Gl3_glBindBuffer },
        { "glBindBufferARB",                 (PROC)Ps4Gl3_glBindBuffer },
        { "glBufferData",                    (PROC)Ps4Gl3_glBufferData },
        { "glBufferDataARB",                 (PROC)Ps4Gl3_glBufferData },
        { "glBufferSubData",                 (PROC)Ps4Gl3_glBufferSubData },
        { "glBufferSubDataARB",              (PROC)Ps4Gl3_glBufferSubData },
        { "glGetBufferSubData",              (PROC)Ps4Gl3_glGetBufferSubData },
        { "glGetBufferSubDataARB",           (PROC)Ps4Gl3_glGetBufferSubData },
        { "glGetBufferParameteriv",          (PROC)Ps4Gl3_glGetBufferParameteriv },
        { "glGetBufferParameterivARB",       (PROC)Ps4Gl3_glGetBufferParameteriv },
        { "glGetBufferParameteri64v",       (PROC)Ps4Gl3_glGetBufferParameteri64v },
        { "glGetBufferPointerv",             (PROC)Ps4Gl3_glGetBufferPointerv },
        { "glGetBufferPointervARB",          (PROC)Ps4Gl3_glGetBufferPointerv },
        { "glMapBuffer",                     (PROC)Ps4Gl3_glMapBuffer },
        { "glMapBufferARB",                  (PROC)Ps4Gl3_glMapBuffer },
        { "glUnmapBuffer",                   (PROC)Ps4Gl3_glUnmapBuffer },
        { "glUnmapBufferARB",                (PROC)Ps4Gl3_glUnmapBuffer },
        { "glMapBufferRange",                (PROC)Ps4Gl3_glMapBufferRange },
        { "glFlushMappedBufferRange",        (PROC)Ps4Gl3_glFlushMappedBufferRange },
        { "glCopyBufferSubData",             (PROC)Ps4Gl3_glCopyBufferSubData },

        /* VAOs (Core + ARB) */
        { "glGenVertexArrays",               (PROC)Ps4Gl3_glGenVertexArrays },
        { "glGenVertexArraysARB",            (PROC)Ps4Gl3_glGenVertexArrays },
        { "glDeleteVertexArrays",            (PROC)Ps4Gl3_glDeleteVertexArrays },
        { "glDeleteVertexArraysARB",         (PROC)Ps4Gl3_glDeleteVertexArrays },
        { "glIsVertexArray",                 (PROC)Ps4Gl3_glIsVertexArray },
        { "glIsVertexArrayARB",              (PROC)Ps4Gl3_glIsVertexArray },
        { "glBindVertexArray",               (PROC)Ps4Gl3_glBindVertexArray },
        { "glBindVertexArrayARB",            (PROC)Ps4Gl3_glBindVertexArray },

        /* Vertex Attributes & Draws (Core + ARB + EXT) */
        { "glEnableVertexAttribArray",       (PROC)Ps4Gl3_glEnableVertexAttribArray },
        { "glEnableVertexAttribArrayARB",    (PROC)Ps4Gl3_glEnableVertexAttribArray },
        { "glDisableVertexAttribArray",      (PROC)Ps4Gl3_glDisableVertexAttribArray },
        { "glDisableVertexAttribArrayARB",   (PROC)Ps4Gl3_glDisableVertexAttribArray },
        { "glVertexAttribPointer",           (PROC)Ps4Gl3_glVertexAttribPointer },
        { "glVertexAttribPointerARB",        (PROC)Ps4Gl3_glVertexAttribPointer },
        { "glVertexAttribIPointer",          (PROC)Ps4Gl3_glVertexAttribIPointer },
        { "glVertexAttribIPointerEXT",       (PROC)Ps4Gl3_glVertexAttribIPointer },
        { "glVertexAttribDivisor",           (PROC)Ps4Gl3_glVertexAttribDivisor },
        { "glVertexAttribDivisorARB",        (PROC)Ps4Gl3_glVertexAttribDivisor },
        { "glVertexAttrib1f",                (PROC)Ps4Gl3_glVertexAttrib1f },
        { "glVertexAttrib1fARB",             (PROC)Ps4Gl3_glVertexAttrib1f },
        { "glVertexAttrib1fv",               (PROC)Ps4Gl3_glVertexAttrib1fv },
        { "glVertexAttrib1fvARB",            (PROC)Ps4Gl3_glVertexAttrib1fv },
        { "glVertexAttrib2f",                (PROC)Ps4Gl3_glVertexAttrib2f },
        { "glVertexAttrib2fARB",             (PROC)Ps4Gl3_glVertexAttrib2f },
        { "glVertexAttrib2fv",               (PROC)Ps4Gl3_glVertexAttrib2fv },
        { "glVertexAttrib2fvARB",            (PROC)Ps4Gl3_glVertexAttrib2fv },
        { "glVertexAttrib3f",                (PROC)Ps4Gl3_glVertexAttrib3f },
        { "glVertexAttrib3fARB",             (PROC)Ps4Gl3_glVertexAttrib3f },
        { "glVertexAttrib3fv",               (PROC)Ps4Gl3_glVertexAttrib3fv },
        { "glVertexAttrib3fvARB",            (PROC)Ps4Gl3_glVertexAttrib3fv },
        { "glVertexAttrib4f",                (PROC)Ps4Gl3_glVertexAttrib4f },
        { "glVertexAttrib4fARB",             (PROC)Ps4Gl3_glVertexAttrib4f },
        { "glVertexAttrib4fv",               (PROC)Ps4Gl3_glVertexAttrib4fv },
        { "glVertexAttrib4fvARB",            (PROC)Ps4Gl3_glVertexAttrib4fv },
        { "glVertexAttrib4Nub",              (PROC)Ps4Gl3_glVertexAttrib4Nub },
        { "glVertexAttrib4NubARB",           (PROC)Ps4Gl3_glVertexAttrib4Nub },
        { "glVertexAttrib4Nubv",             (PROC)Ps4Gl3_glVertexAttrib4Nubv },
        { "glVertexAttrib4NubvARB",          (PROC)Ps4Gl3_glVertexAttrib4Nubv },
        { "glVertexAttrib4ubv",              (PROC)Ps4Gl3_glVertexAttrib4ubv },
        { "glVertexAttrib4ubvARB",           (PROC)Ps4Gl3_glVertexAttrib4ubv },
        { "glVertexAttrib4sv",               (PROC)Ps4Gl3_glVertexAttrib4sv },
        { "glVertexAttrib4svARB",            (PROC)Ps4Gl3_glVertexAttrib4sv },
        { "glVertexAttrib4Nsv",              (PROC)Ps4Gl3_glVertexAttrib4Nsv },
        { "glVertexAttrib4NsvARB",           (PROC)Ps4Gl3_glVertexAttrib4Nsv },
        { "glVertexAttrib4Nusv",             (PROC)Ps4Gl3_glVertexAttrib4Nusv },
        { "glVertexAttrib4NusvARB",          (PROC)Ps4Gl3_glVertexAttrib4Nusv },
        { "glGetVertexAttribiv",             (PROC)Ps4Gl3_glGetVertexAttribiv },
        { "glGetVertexAttribivARB",          (PROC)Ps4Gl3_glGetVertexAttribiv },
        { "glGetVertexAttribfv",             (PROC)Ps4Gl3_glGetVertexAttribfv },
        { "glGetVertexAttribfvARB",          (PROC)Ps4Gl3_glGetVertexAttribfv },
        { "glGetVertexAttribPointerv",       (PROC)Ps4Gl3_glGetVertexAttribPointerv },
        { "glGetVertexAttribPointervARB",    (PROC)Ps4Gl3_glGetVertexAttribPointerv },
        { "glDrawRangeElements",             (PROC)Ps4Gl3_glDrawRangeElements },
        { "glDrawRangeElementsEXT",          (PROC)Ps4Gl3_glDrawRangeElements },
        { "glDrawElementsBaseVertex",        (PROC)Ps4Gl3_glDrawElementsBaseVertex },
        { "glPrimitiveRestartIndex",         (PROC)Ps4Gl3_glPrimitiveRestartIndex },
        { "glDrawRangeElementsBaseVertex",   (PROC)Ps4Gl3_glDrawRangeElementsBaseVertex },
        { "glDrawArraysInstanced",           (PROC)Ps4Gl3_glDrawArraysInstanced },
        { "glDrawArraysInstancedARB",        (PROC)Ps4Gl3_glDrawArraysInstanced },
        { "glDrawArraysInstancedEXT",        (PROC)Ps4Gl3_glDrawArraysInstanced },
        { "glDrawElementsInstanced",         (PROC)Ps4Gl3_glDrawElementsInstanced },
        { "glDrawElementsInstancedARB",      (PROC)Ps4Gl3_glDrawElementsInstanced },
        { "glDrawElementsInstancedEXT",      (PROC)Ps4Gl3_glDrawElementsInstanced },
        { "glDrawElementsInstancedBaseVertex",(PROC)Ps4Gl3_glDrawElementsInstancedBaseVertex },
        { "glMultiDrawElementsBaseVertex",   (PROC)Ps4Gl3_glMultiDrawElementsBaseVertex },

        /* Shaders & Programs (Core + ARB_shader_objects) */
        { "glCreateShader",                  (PROC)Ps4Gl3_glCreateShader },
        { "glCreateShaderObjectARB",         (PROC)Ps4Gl3_glCreateShader },
        { "glDeleteShader",                  (PROC)Ps4Gl3_glDeleteShader },
        { "glIsShader",                      (PROC)Ps4Gl3_glIsShader },
        { "glShaderSource",                  (PROC)Ps4Gl3_glShaderSource },
        { "glShaderSourceARB",               (PROC)Ps4Gl3_glShaderSource },
        { "glCompileShader",                 (PROC)Ps4Gl3_glCompileShader },
        { "glCompileShaderARB",              (PROC)Ps4Gl3_glCompileShader },
        { "glGetShaderiv",                   (PROC)Ps4Gl3_glGetShaderiv },
        { "glGetShaderInfoLog",              (PROC)Ps4Gl3_glGetShaderInfoLog },
        { "glGetShaderSource",               (PROC)Ps4Gl3_glGetShaderSource },
        { "glGetShaderSourceARB",            (PROC)Ps4Gl3_glGetShaderSource },
        { "glCreateProgram",                 (PROC)Ps4Gl3_glCreateProgram },
        { "glCreateProgramObjectARB",        (PROC)Ps4Gl3_glCreateProgram },
        { "glDeleteProgram",                 (PROC)Ps4Gl3_glDeleteProgram },
        { "glDeleteObjectARB",               (PROC)Ps4Gl3_glDeleteObjectARB },
        { "glIsProgram",                     (PROC)Ps4Gl3_glIsProgram },
        { "glAttachShader",                  (PROC)Ps4Gl3_glAttachShader },
        { "glAttachObjectARB",               (PROC)Ps4Gl3_glAttachShader },
        { "glDetachShader",                  (PROC)Ps4Gl3_glDetachShader },
        { "glDetachObjectARB",               (PROC)Ps4Gl3_glDetachShader },
        { "glGetAttachedShaders",            (PROC)Ps4Gl3_glGetAttachedShaders },
        { "glGetAttachedShadersARB",         (PROC)Ps4Gl3_glGetAttachedShaders },
        { "glGetAttachedObjectsARB",         (PROC)Ps4Gl3_glGetAttachedShaders },
        { "glBindAttribLocation",            (PROC)Ps4Gl3_glBindAttribLocation },
        { "glBindAttribLocationARB",         (PROC)Ps4Gl3_glBindAttribLocation },
        { "glBindFragDataLocation",          (PROC)Ps4Gl3_glBindFragDataLocation },
        { "glBindFragDataLocationEXT",       (PROC)Ps4Gl3_glBindFragDataLocation },
        { "glBindFragDataLocationIndexed",   (PROC)Ps4Gl3_glBindFragDataLocationIndexed },
        { "glGetFragDataLocation",           (PROC)Ps4Gl3_glGetFragDataLocation },
        { "glGetFragDataLocationEXT",        (PROC)Ps4Gl3_glGetFragDataLocation },
        { "glGetFragDataIndex",              (PROC)Ps4Gl3_glGetFragDataIndex },
        { "glLinkProgram",                   (PROC)Ps4Gl3_glLinkProgram },
        { "glLinkProgramARB",                (PROC)Ps4Gl3_glLinkProgram },
        { "glValidateProgram",               (PROC)Ps4Gl3_glValidateProgram },
        { "glValidateProgramARB",            (PROC)Ps4Gl3_glValidateProgram },
        { "glUseProgram",                    (PROC)Ps4Gl3_glUseProgram },
        { "glUseProgramObjectARB",           (PROC)Ps4Gl3_glUseProgram },
        { "glGetProgramiv",                  (PROC)Ps4Gl3_glGetProgramiv },
        { "glGetProgramInfoLog",             (PROC)Ps4Gl3_glGetProgramInfoLog },
        { "glGetObjectParameterivARB",       (PROC)Ps4Gl3_glGetObjectParameterivARB },
        { "glGetObjectParameterfvARB",       (PROC)Ps4Gl3_glGetObjectParameterfvARB },
        { "glGetInfoLogARB",                 (PROC)Ps4Gl3_glGetInfoLogARB },
        { "glGetHandleARB",                  (PROC)Ps4Gl3_glGetHandleARB },
        { "glGetActiveUniform",              (PROC)Ps4Gl3_glGetActiveUniform },
        { "glGetActiveUniformARB",           (PROC)Ps4Gl3_glGetActiveUniform },
        { "glGetActiveAttrib",               (PROC)Ps4Gl3_glGetActiveAttrib },
        { "glGetActiveAttribARB",            (PROC)Ps4Gl3_glGetActiveAttrib },
        { "glGetAttribLocation",             (PROC)Ps4Gl3_glGetAttribLocation },
        { "glGetAttribLocationARB",          (PROC)Ps4Gl3_glGetAttribLocation },
        { "glGetUniformLocation",            (PROC)Ps4Gl3_glGetUniformLocation },
        { "glGetUniformLocationARB",         (PROC)Ps4Gl3_glGetUniformLocation },
        { "glGetUniformfv",                  (PROC)Ps4Gl3_glGetUniformfv },
        { "glGetUniformfvARB",               (PROC)Ps4Gl3_glGetUniformfv },
        { "glGetUniformiv",                  (PROC)Ps4Gl3_glGetUniformiv },
        { "glGetUniformivARB",               (PROC)Ps4Gl3_glGetUniformiv },

        /* Uniform Setters (Core + ARB + EXT) */
        { "glUniform1i",                     (PROC)Ps4Gl3_glUniform1i },
        { "glUniform1iARB",                  (PROC)Ps4Gl3_glUniform1i },
        { "glUniform2i",                     (PROC)Ps4Gl3_glUniform2i },
        { "glUniform2iARB",                  (PROC)Ps4Gl3_glUniform2i },
        { "glUniform3i",                     (PROC)Ps4Gl3_glUniform3i },
        { "glUniform3iARB",                  (PROC)Ps4Gl3_glUniform3i },
        { "glUniform4i",                     (PROC)Ps4Gl3_glUniform4i },
        { "glUniform4iARB",                  (PROC)Ps4Gl3_glUniform4i },
        { "glUniform1iv",                    (PROC)Ps4Gl3_glUniform1iv },
        { "glUniform1ivARB",                 (PROC)Ps4Gl3_glUniform1iv },
        { "glUniform2iv",                    (PROC)Ps4Gl3_glUniform2iv },
        { "glUniform2ivARB",                 (PROC)Ps4Gl3_glUniform2iv },
        { "glUniform3iv",                    (PROC)Ps4Gl3_glUniform3iv },
        { "glUniform3ivARB",                 (PROC)Ps4Gl3_glUniform3iv },
        { "glUniform4iv",                    (PROC)Ps4Gl3_glUniform4iv },
        { "glUniform4ivARB",                 (PROC)Ps4Gl3_glUniform4iv },
        { "glUniform1ui",                    (PROC)Ps4Gl3_glUniform1ui },
        { "glUniform1uiEXT",                 (PROC)Ps4Gl3_glUniform1ui },
        { "glUniform2ui",                    (PROC)Ps4Gl3_glUniform2ui },
        { "glUniform2uiEXT",                 (PROC)Ps4Gl3_glUniform2ui },
        { "glUniform3ui",                    (PROC)Ps4Gl3_glUniform3ui },
        { "glUniform3uiEXT",                 (PROC)Ps4Gl3_glUniform3ui },
        { "glUniform4ui",                    (PROC)Ps4Gl3_glUniform4ui },
        { "glUniform4uiEXT",                 (PROC)Ps4Gl3_glUniform4ui },
        { "glUniform1uiv",                   (PROC)Ps4Gl3_glUniform1uiv },
        { "glUniform1uivEXT",                (PROC)Ps4Gl3_glUniform1uiv },
        { "glUniform2uiv",                   (PROC)Ps4Gl3_glUniform2uiv },
        { "glUniform2uivEXT",                (PROC)Ps4Gl3_glUniform2uiv },
        { "glUniform3uiv",                   (PROC)Ps4Gl3_glUniform3uiv },
        { "glUniform3uivEXT",                (PROC)Ps4Gl3_glUniform3uiv },
        { "glUniform4uiv",                   (PROC)Ps4Gl3_glUniform4uiv },
        { "glUniform4uivEXT",                (PROC)Ps4Gl3_glUniform4uiv },
        { "glUniform1f",                     (PROC)Ps4Gl3_glUniform1f },
        { "glUniform1fARB",                  (PROC)Ps4Gl3_glUniform1f },
        { "glUniform2f",                     (PROC)Ps4Gl3_glUniform2f },
        { "glUniform2fARB",                  (PROC)Ps4Gl3_glUniform2f },
        { "glUniform3f",                     (PROC)Ps4Gl3_glUniform3f },
        { "glUniform3fARB",                  (PROC)Ps4Gl3_glUniform3f },
        { "glUniform4f",                     (PROC)Ps4Gl3_glUniform4f },
        { "glUniform4fARB",                  (PROC)Ps4Gl3_glUniform4f },
        { "glUniform1fv",                    (PROC)Ps4Gl3_glUniform1fv },
        { "glUniform1fvARB",                 (PROC)Ps4Gl3_glUniform1fv },
        { "glUniform2fv",                    (PROC)Ps4Gl3_glUniform2fv },
        { "glUniform2fvARB",                 (PROC)Ps4Gl3_glUniform2fv },
        { "glUniform3fv",                    (PROC)Ps4Gl3_glUniform3fv },
        { "glUniform3fvARB",                 (PROC)Ps4Gl3_glUniform3fv },
        { "glUniform4fv",                    (PROC)Ps4Gl3_glUniform4fv },
        { "glUniform4fvARB",                 (PROC)Ps4Gl3_glUniform4fv },
        { "glUniformMatrix2fv",              (PROC)Ps4Gl3_glUniformMatrix2fv },
        { "glUniformMatrix2fvARB",           (PROC)Ps4Gl3_glUniformMatrix2fv },
        { "glUniformMatrix3fv",              (PROC)Ps4Gl3_glUniformMatrix3fv },
        { "glUniformMatrix3fvARB",           (PROC)Ps4Gl3_glUniformMatrix3fv },
        { "glUniformMatrix4fv",              (PROC)Ps4Gl3_glUniformMatrix4fv },
        { "glUniformMatrix4fvARB",           (PROC)Ps4Gl3_glUniformMatrix4fv },

        /* UBOs (ARB_uniform_buffer_object) */
        { "glGetUniformBlockIndex",          (PROC)Ps4Gl3_glGetUniformBlockIndex },
        { "glUniformBlockBinding",           (PROC)Ps4Gl3_glUniformBlockBinding },
        { "glBindBufferBase",                (PROC)Ps4Gl3_glBindBufferBase },
        { "glBindBufferBaseEXT",             (PROC)Ps4Gl3_glBindBufferBase },
        { "glBindBufferRange",               (PROC)Ps4Gl3_glBindBufferRange },
        { "glBindBufferRangeEXT",            (PROC)Ps4Gl3_glBindBufferRange },
        { "glGetActiveUniformBlockiv",       (PROC)Ps4Gl3_glGetActiveUniformBlockiv },
        { "glGetActiveUniformBlockName",     (PROC)Ps4Gl3_glGetActiveUniformBlockName },
        { "glGetActiveUniformsiv",           (PROC)Ps4Gl3_glGetActiveUniformsiv },
        { "glGetUniformIndices",             (PROC)Ps4Gl3_glGetUniformIndices },
        { "glGetActiveUniformName",          (PROC)Ps4Gl3_glGetActiveUniformName },
        { "glGetIntegeri_v",                 (PROC)Ps4Gl3_glGetIntegeri_v },
        { "glGetIntegerIndexedvEXT",         (PROC)Ps4Gl3_glGetIntegeri_v },
        { "glGetBooleani_v",                 (PROC)Ps4Gl3_glGetBooleani_v },
        { "glGetBooleanIndexedvEXT",         (PROC)Ps4Gl3_glGetBooleani_v },

        /* Sync (ARB_sync) */
        { "glFenceSync",                     (PROC)Ps4Gl3_glFenceSync },
        { "glIsSync",                        (PROC)Ps4Gl3_glIsSync },
        { "glDeleteSync",                    (PROC)Ps4Gl3_glDeleteSync },
        { "glWaitSync",                      (PROC)Ps4Gl3_glWaitSync },
        { "glClientWaitSync",                (PROC)Ps4Gl3_glClientWaitSync },
        { "glGetSynciv",                     (PROC)Ps4Gl3_glGetSynciv },
        { "glGetInteger64v",                 (PROC)Ps4Gl3_glGetInteger64v },
        { "glGetInteger64i_v",               (PROC)Ps4Gl3_glGetInteger64i_v },

        /* Blend / ColorMask / Indexed Enable / Stencil / Misc */
        { "glBlendColor",                    (PROC)Ps4Gl3_glBlendColor },
        { "glBlendColorEXT",                 (PROC)Ps4Gl3_glBlendColor },
        { "glBlendEquation",                 (PROC)Ps4Gl3_glBlendEquation },
        { "glBlendEquationEXT",              (PROC)Ps4Gl3_glBlendEquation },
        { "glBlendEquationSeparate",         (PROC)Ps4Gl3_glBlendEquationSeparate },
        { "glBlendEquationSeparateEXT",      (PROC)Ps4Gl3_glBlendEquationSeparate },
        { "glBlendFuncSeparate",             (PROC)Ps4Gl3_glBlendFuncSeparate },
        { "glBlendFuncSeparateEXT",          (PROC)Ps4Gl3_glBlendFuncSeparate },
        { "glBlendEquationi",                (PROC)Ps4Gl3_glBlendEquationi },
        { "glBlendEquationiARB",             (PROC)Ps4Gl3_glBlendEquationi },
        { "glBlendEquationSeparatei",        (PROC)Ps4Gl3_glBlendEquationSeparatei },
        { "glBlendEquationSeparateiARB",     (PROC)Ps4Gl3_glBlendEquationSeparatei },
        { "glBlendFunci",                    (PROC)Ps4Gl3_glBlendFunci },
        { "glBlendFunciARB",                 (PROC)Ps4Gl3_glBlendFunci },
        { "glBlendFuncSeparatei",            (PROC)Ps4Gl3_glBlendFuncSeparatei },
        { "glBlendFuncSeparateiARB",         (PROC)Ps4Gl3_glBlendFuncSeparatei },
        { "glColorMaski",                    (PROC)Ps4Gl3_glColorMaski },
        { "glColorMaskIndexedEXT",           (PROC)Ps4Gl3_glColorMaski },
        { "glEnablei",                       (PROC)Ps4Gl3_glEnablei },
        { "glEnableIndexedEXT",              (PROC)Ps4Gl3_glEnablei },
        { "glDisablei",                      (PROC)Ps4Gl3_glDisablei },
        { "glDisableIndexedEXT",             (PROC)Ps4Gl3_glDisablei },
        { "glIsEnabledi",                    (PROC)Ps4Gl3_glIsEnabledi },
        { "glIsEnabledIndexedEXT",           (PROC)Ps4Gl3_glIsEnabledi },
        { "glStencilFuncSeparate",           (PROC)Ps4Gl3_glStencilFuncSeparate },
        { "glStencilOpSeparate",             (PROC)Ps4Gl3_glStencilOpSeparate },
        { "glStencilMaskSeparate",           (PROC)Ps4Gl3_glStencilMaskSeparate },
        { "glActiveStencilFaceEXT",          (PROC)Ps4Gl3_glActiveStencilFaceEXT },
        { "glClampColor",                    (PROC)Ps4Gl3_glClampColor },
        { "glClampColorARB",                 (PROC)Ps4Gl3_glClampColor },
        { "glProvokingVertex",               (PROC)Ps4Gl3_glProvokingVertex },
        { "glProvokingVertexEXT",            (PROC)Ps4Gl3_glProvokingVertex },
        { "glPointParameteri",               (PROC)Ps4Gl3_glPointParameteri },
        { "glPointParameteriv",              (PROC)Ps4Gl3_glPointParameteriv },
        { "glPointParameterf",               (PROC)Ps4Gl3_glPointParameterf },
        { "glPointParameterfARB",            (PROC)Ps4Gl3_glPointParameterf },
        { "glPointParameterfEXT",            (PROC)Ps4Gl3_glPointParameterf },
        { "glPointParameterfv",              (PROC)Ps4Gl3_glPointParameterfv },
        { "glPointParameterfvARB",           (PROC)Ps4Gl3_glPointParameterfv },
        { "glPointParameterfvEXT",           (PROC)Ps4Gl3_glPointParameterfv },

        /* Samplers (ARB_sampler_objects) */
        { "glGenSamplers",                   (PROC)Ps4Gl3_glGenSamplers },
        { "glDeleteSamplers",                (PROC)Ps4Gl3_glDeleteSamplers },
        { "glIsSampler",                     (PROC)Ps4Gl3_glIsSampler },
        { "glBindSampler",                   (PROC)Ps4Gl3_glBindSampler },
        { "glSamplerParameteri",             (PROC)Ps4Gl3_glSamplerParameteri },
        { "glSamplerParameterf",             (PROC)Ps4Gl3_glSamplerParameterf },
        { "glSamplerParameteriv",            (PROC)Ps4Gl3_glSamplerParameteriv },
        { "glSamplerParameterfv",            (PROC)Ps4Gl3_glSamplerParameterfv },
        { "glSamplerParameterIiv",           (PROC)Ps4Gl3_glSamplerParameterIiv },
        { "glSamplerParameterIuiv",          (PROC)Ps4Gl3_glSamplerParameterIuiv },
        { "glGetSamplerParameteriv",         (PROC)Ps4Gl3_glGetSamplerParameteriv },
        { "glGetSamplerParameterfv",         (PROC)Ps4Gl3_glGetSamplerParameterfv },
        { "glGetSamplerParameterIiv",        (PROC)Ps4Gl3_glGetSamplerParameterIiv },
        { "glGetSamplerParameterIuiv",       (PROC)Ps4Gl3_glGetSamplerParameterIuiv },

        /* Queries (ARB_occlusion_query) */
        { "glGenQueries",                    (PROC)Ps4Gl3_glGenQueries },
        { "glGenQueriesARB",                 (PROC)Ps4Gl3_glGenQueries },
        { "glDeleteQueries",                 (PROC)Ps4Gl3_glDeleteQueries },
        { "glDeleteQueriesARB",              (PROC)Ps4Gl3_glDeleteQueries },
        { "glIsQuery",                       (PROC)Ps4Gl3_glIsQuery },
        { "glIsQueryARB",                    (PROC)Ps4Gl3_glIsQuery },
        { "glBeginQuery",                    (PROC)Ps4Gl3_glBeginQuery },
        { "glBeginQueryARB",                 (PROC)Ps4Gl3_glBeginQuery },
        { "glEndQuery",                      (PROC)Ps4Gl3_glEndQuery },
        { "glEndQueryARB",                   (PROC)Ps4Gl3_glEndQuery },
        { "glGetQueryiv",                    (PROC)Ps4Gl3_glGetQueryiv },
        { "glGetQueryivARB",                 (PROC)Ps4Gl3_glGetQueryiv },
        { "glGetQueryObjectiv",              (PROC)Ps4Gl3_glGetQueryObjectiv },
        { "glGetQueryObjectivARB",           (PROC)Ps4Gl3_glGetQueryObjectiv },
        { "glGetQueryObjectuiv",             (PROC)Ps4Gl3_glGetQueryObjectuiv },
        { "glGetQueryObjectuivARB",          (PROC)Ps4Gl3_glGetQueryObjectuiv },

        /* Multisample & Transform Feedback */
        { "glGetMultisamplefv",              (PROC)Ps4Gl3_glGetMultisamplefv },
        { "glSampleMaski",                   (PROC)Ps4Gl3_glSampleMaski },
        { "glBeginTransformFeedback",        (PROC)Ps4Gl3_glBeginTransformFeedback },
        { "glEndTransformFeedback",          (PROC)Ps4Gl3_glEndTransformFeedback },
        { "glTransformFeedbackVaryings",     (PROC)Ps4Gl3_glTransformFeedbackVaryings },

        /* Core 3.0+ Queries & Multitexture */
        { "glGetStringi",                    (PROC)Ps4Gl3_glGetStringi },
        { "glActiveTexture",                 (PROC)Ps4Gl3_glActiveTexture },
        { "glActiveTextureARB",              (PROC)Ps4Gl3_glActiveTexture },
    };
    ULONG I;
    PROC FboProc;

    if (ProcName == NULL)
        return NULL;

    if (Ps4OglIsCurrentCoreProfile())
    {
        if (strcmp(ProcName, "glBeginConditionalRender") == 0)
            return (PROC)Ps4Gl3_glBeginConditionalRender;
        if (strcmp(ProcName, "glEndConditionalRender") == 0)
            return (PROC)Ps4Gl3_glEndConditionalRender;
    }

    for (I = 0; I < ARRAYSIZE(Table); I++)
    {
        if (strcmp(ProcName, Table[I].Name) == 0)
            return Table[I].Proc;
    }

    FboProc = Ps4OglFboGetProcAddress(ProcName);
    if (FboProc != NULL)
        return FboProc;


    return NULL;
}

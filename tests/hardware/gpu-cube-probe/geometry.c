/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"

#include <math.h>

typedef struct
{
    FLOAT Camera[3];
    FLOAT Clip[4];
} CUBE_POINT;

typedef struct
{
    UINT Indices[4];
    UINT Color;
    FLOAT Depth;
} CUBE_FACE;

static const FLOAT CubeCorners[8][3] =
{
    {-1.0f, -1.0f,  1.0f},
    { 1.0f, -1.0f,  1.0f},
    { 1.0f,  1.0f,  1.0f},
    {-1.0f,  1.0f,  1.0f},
    {-1.0f, -1.0f, -1.0f},
    { 1.0f, -1.0f, -1.0f},
    { 1.0f,  1.0f, -1.0f},
    {-1.0f,  1.0f, -1.0f},
};

static const UINT CubeTriangles[6][6] =
{
    {0, 1, 2, 0, 2, 3},
    {5, 4, 7, 5, 7, 6},
    {4, 0, 3, 4, 3, 7},
    {1, 5, 6, 1, 6, 2},
    {3, 2, 6, 3, 6, 7},
    {4, 5, 1, 4, 1, 0},
};

static const UINT CubeColors[6] =
{
    0xffff4040,
    0xff40ff40,
    0xff4080ff,
    0xffffff40,
    0xff40ffff,
    0xffff40ff,
};

static void CubeTransform(CUBE_POINT Points[8], CUBE_FACE Faces[6], DWORD Elapsed)
{
    const FLOAT AngleY = (FLOAT)Elapsed * 0.0012f + 0.35f;
    const FLOAT AngleX = 0.58f;
    const FLOAT CosY = cosf(AngleY);
    const FLOAT SinY = sinf(AngleY);
    const FLOAT CosX = cosf(AngleX);
    const FLOAT SinX = sinf(AngleX);
    const FLOAT Aspect = (FLOAT)CUBE_WIDTH / (FLOAT)CUBE_HEIGHT;
    const FLOAT Focal = 1.9f;
    UINT I, J;

    for (I = 0; I < 8; ++I)
    {
        FLOAT X = CubeCorners[I][0] * CosY + CubeCorners[I][2] * SinY;
        FLOAT Z = -CubeCorners[I][0] * SinY + CubeCorners[I][2] * CosY;
        FLOAT Y = CubeCorners[I][1] * CosX - Z * SinX;
        FLOAT CameraZ = CubeCorners[I][1] * SinX + Z * CosX + 4.8f;

        Points[I].Camera[0] = X;
        Points[I].Camera[1] = Y;
        Points[I].Camera[2] = CameraZ;
        Points[I].Clip[0] = Focal * X / (Aspect * CameraZ);
        Points[I].Clip[1] = Focal * Y / CameraZ;
        Points[I].Clip[2] = (CameraZ - 2.5f) / 4.6f;
        Points[I].Clip[3] = 1.0f;
    }

    for (I = 0; I < 6; ++I)
    {
        Faces[I].Indices[0] = I;
        Faces[I].Indices[1] = 0;
        Faces[I].Color = CubeColors[I];
        Faces[I].Depth = 0.0f;
        for (J = 0; J < 6; ++J)
            Faces[I].Depth += Points[CubeTriangles[I][J]].Camera[2];
    }
    for (I = 0; I < 5; ++I)
    {
        UINT Farthest = I;

        for (J = I + 1; J < 6; ++J)
            if (Faces[J].Depth > Faces[Farthest].Depth)
                Farthest = J;
        if (Farthest != I)
        {
            CUBE_FACE Swap = Faces[I];
            Faces[I] = Faces[Farthest];
            Faces[Farthest] = Swap;
        }
    }
}

static void CubeColor(UINT Argb, FLOAT Color[4])
{
    Color[0] = ((Argb >> 16) & 0xff) / 255.0f;
    Color[1] = ((Argb >> 8) & 0xff) / 255.0f;
    Color[2] = (Argb & 0xff) / 255.0f;
    Color[3] = ((Argb >> 24) & 0xff) / 255.0f;
}

VOID CubeBuildClipVertices(CUBE_CLIP_VERTEX *Vertices, DWORD Elapsed)
{
    CUBE_POINT Points[8];
    CUBE_FACE Faces[6];
    UINT I, J, Out = 0;

    CubeTransform(Points, Faces, Elapsed);
    for (I = 0; I < 6; ++I)
    {
        UINT Face = Faces[I].Indices[0];

        for (J = 0; J < 6; ++J)
        {
            UINT Point = CubeTriangles[Face][J];

            memcpy(Vertices[Out].Position, Points[Point].Clip,
                   sizeof(Vertices[Out].Position));
            CubeColor(Faces[I].Color, Vertices[Out].Color);
            ++Out;
        }
    }
}

VOID CubeBuildLegacyVertices(CUBE_LEGACY_VERTEX *Vertices, DWORD Elapsed)
{
    CUBE_POINT Points[8];
    CUBE_FACE Faces[6];
    UINT I, J, Out = 0;

    CubeTransform(Points, Faces, Elapsed);
    for (I = 0; I < 6; ++I)
    {
        UINT Face = Faces[I].Indices[0];

        for (J = 0; J < 6; ++J)
        {
            UINT Point = CubeTriangles[Face][J];

            Vertices[Out].X = (Points[Point].Clip[0] * 0.5f + 0.5f) *
                              (FLOAT)CUBE_WIDTH;
            Vertices[Out].Y = (0.5f - Points[Point].Clip[1] * 0.5f) *
                              (FLOAT)CUBE_HEIGHT;
            Vertices[Out].Z = Points[Point].Clip[2];
            Vertices[Out].Rhw = 1.0f;
            Vertices[Out].Color = Faces[I].Color;
            ++Out;
        }
    }
}

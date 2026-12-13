/*
 * PROJECT:     LiberNT native D3D11 on PlayStation 4
 * LICENSE:     See COPYING in the top-level directory
 * PURPOSE:     Optional native runtime to PS4 UMD signature metadata
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

#include <d3d10umddi.h>

/* Optional export, called after successful VS/PS creation. Pass OSGN/OSG1/OSG5
 * for VS or ISGN/ISG1 for PS. The payload excludes the tag and size and only
 * needs to live for this call. Absence of the export keeps register linkage. */
#define PS4_D3D11_SET_LINKAGE_SIGNATURE_V1 "Ps4D3d11SetLinkageSignatureV1"
typedef VOID (APIENTRY *PFN_PS4_D3D11_SET_LINKAGE_SIGNATURE_V1)(
    D3D10DDI_HSHADER Shader, UINT Tag, const BYTE *Data, UINT Size);

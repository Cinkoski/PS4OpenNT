# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     PS4 D3D11 resource access, event query and draw binding regressions
# COPYRIGHT:   Copyright 2026 LiberNT contributors

set(umd_source "${REACTOS_HOST_SOURCE_ROOT}/dll/directx/ps4d3d11/ps4d3d11.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${umd_source}")
file(READ "${umd_source}" umd)
string(REPLACE "\r\n" "\n" umd "${umd}")
# Sets a variable with the name of a driver function to the source of that function.
macro(umd_function entry)
    string(REGEX MATCH "\nstatic (VOID|HRESULT|UINT64|UINT|ULONG|BOOL|BOOLEAN|PS4_D3D11_QUERY \\*|PS4_3D_SRV_BINDING \\*|PS4_D3D11_UPLOAD \\*|PS4_D3D11_QUERY_STREAM \\*|PS4_D3D11_SHADER \\*|PS4_D3D11_SHADER_VARIANT \\*|PS4_GCN_COMPONENT_LINKAGE_RESULT|PS4_3D_FORMAT|DXGI_FORMAT)( APIENTRY)?\n${entry}\\([^;{}]*\\)\n\\{" signature "${umd}")
    if(NOT signature)
        message(FATAL_ERROR "Could not find ${entry} in ${umd_source}")
    endif()
    string(FIND "${umd}" "${signature}" start)
    string(SUBSTRING "${umd}" ${start} -1 body)
    string(FIND "${body}" "\n}\n" end)
    if(end LESS 0)
        message(FATAL_ERROR "Could not find the end of ${entry}")
    endif()
    math(EXPR length "${end} + 2")
    string(SUBSTRING "${body}" 0 ${length} ${entry})
endmacro()
foreach(entry Ps4WantsRenameRing Ps4FreeRenameSlots Ps4StageUpdate Ps4ResourceMap Ps4MarkResourceQueued Ps4AddRenameSlot Ps4LockUpload Ps4LockDiscardSlot Ps4DestroyRenameSlots Ps4ResourceUnmap Ps4DropHtile Ps4ResourceUpdateSubresourceUP Ps4ResourceDimensionsSupported
              Ps4FlushIfResourceQueued Ps4UploadBcBlocks Ps4ExpandBc123Blocks Ps4QueuePredicatedUpdate Ps4QueueClearUav
              Ps4AddAllocationRef Ps4AcquireEventBatch Ps4ReleaseEventBatch Ps4FlushCommandBuffer Ps4EnsureCommandSpace
              Ps4SoQueryStreams Ps4IsSoOverflowQuery Ps4AccumulateSoStats Ps4SampleQuery Ps4VisibleSamples
              Ps4QueryTypeSupported Ps4IsOcclusionQuery Ps4IsBatchFencedQuery Ps4GetQueryStream Ps4UnlinkSampleQuery
              Ps4TrimQueryPages Ps4FailQueryPages Ps4AcquireQueryPage Ps4RecordQuerySample
              Ps4AccumulatePipelineStats Ps4QueryPageSlice Ps4ReadQuerySamples Ps4DestroyQuery Ps4QueryBegin Ps4QueryEnd
              Ps4SetPredication Ps4CopyStructureCount
              Ps4QueuePredicateResult Ps4GetDrawPredicate Ps4PatchDrawPredicate Ps4PredicateAllows Ps4ReadQueryFence Ps4QueryGetData
              Ps4NoteReadAfterWrite Ps4ResourceReadAfterWriteHazard Ps4ShaderResourceViewReadAfterWriteHazard
              Ps4ResolveVertexStreams Ps4SameDrawSrv Ps4AssignVsBindingSlots Ps4BuildVsBindingMap
              Ps4PrepareSeparateDrawSrvs Ps4EmitSeparateDrawSrvs Ps4DrawMayBeElided
              Ps4ResolveConstantBufferRange Ps4VariantUsesDescriptors Ps4ResolveDrawCb
              Ps4InitDrawPool Ps4PlanMappedStage Ps4PlanGsBindings Ps4PlanTessBindings Ps4SrvFitsSoRecord Ps4GsSrvsFitSoRecord
              Ps4EmitDrawCb Ps4EmitDrawSrv Ps4EmitMappedBindings Ps4EmitGsBindings
              Ps4UsesExtSrvSlots Ps4IsExtSrvSlot Ps4MeasureExtSrvs Ps4EmitExtSrvs Ps4InitCmdHeader
              Ps4ExtSectionBytes Ps4AppendExtSection Ps4EnsureScratchRing Ps4EmitScratchRing Ps4EmitDispatch
              Ps4SoActiveSlots Ps4SelectSoCommandVersion
              Ps4SetRenderTargets Ps4FillUavBinding Ps4FillPsUavBinding
              Ps4ResolvePsVariant Ps4PlanDdiComponentLinkage Ps4LinkDrawInterpolators
              Ps4MsaaSlicePitch Ps4MsaaViewRangeValid Ps4CreateDepthStencilView
              Ps4MsaaTypelessDsvFormat Ps4ExperimentalMsaaDepthResourceFormat Ps4MsaaDepthViewFormat Ps4SoSetTargets Ps4DrawAutoCounted Ps4DrawAuto
              Ps4SetConstantBuffers Ps4SetShaderResources Ps4SetSamplers
              Ps4GsSetConstantBuffers Ps4GsSetShaderResources Ps4GsSetSamplers
              Ps4HsSetConstantBuffers Ps4HsSetShaderResources Ps4HsSetSamplers
              Ps4DsSetConstantBuffers Ps4DsSetShaderResources Ps4DsSetSamplers
              Ps4CreateGeometryShaderWithStreamOutputCommon Ps4CreateGeometryShaderWithStreamOutput10
              Ps4GsSetShader Ps4HsSetShader Ps4DsSetShader)
    umd_function(${entry})
endforeach()
configure_file(resource-map-test.c.in resource-map-test.c @ONLY)

add_executable(ps4d3d11_resource_map_test "${CMAKE_CURRENT_BINARY_DIR}/resource-map-test.c")
target_include_directories(ps4d3d11_resource_map_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include"
    "${REACTOS_HOST_SOURCE_ROOT}/dll/directx/ps4d3d11")
target_compile_features(ps4d3d11_resource_map_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.resource_map COMMAND ps4d3d11_resource_map_test)

configure_file(event-query-test.c.in event-query-test.c @ONLY)
add_executable(ps4d3d11_event_query_test "${CMAKE_CURRENT_BINARY_DIR}/event-query-test.c")
target_include_directories(ps4d3d11_event_query_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_event_query_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.event_query COMMAND ps4d3d11_event_query_test)

set(umd_header "${REACTOS_HOST_SOURCE_ROOT}/dll/directx/ps4d3d11/ps4d3d11.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${umd_header}")
file(READ "${umd_header}" umd_types)
string(REGEX MATCH "typedef struct _PS4_D3D11_SRV[^}]*} PS4_D3D11_SRV;" srv_type "${umd_types}")
string(REGEX MATCH "typedef struct _PS4_D3D11_UAV[^}]*} PS4_D3D11_UAV;" uav_type "${umd_types}")
string(REGEX MATCH "typedef struct _PS4_D3D11_SUBRESOURCE[^}]*} PS4_D3D11_SUBRESOURCE;" subresource_type "${umd_types}")
string(REGEX MATCH "typedef struct _PS4_DEPTH_SLICE[^}]*} PS4_DEPTH_SLICE;" depth_slice_type "${umd_types}")
string(REGEX MATCH "typedef struct _PS4_SEPARATE_DRAW_SRV[^}]*} PS4_SEPARATE_DRAW_SRV;" split_srv_type "${umd}")
string(REGEX MATCH "typedef struct _PS4_DRAW_CB[^}]*} PS4_DRAW_CB;" draw_cb_type "${umd}")
string(REGEX MATCH "typedef struct _PS4_GS_DRAW_BINDINGS[^}]*} PS4_GS_DRAW_BINDINGS;" gs_bindings_type "${umd}")
string(REGEX MATCH "typedef struct _PS4_DRAW_POOL[^}]*} PS4_DRAW_POOL;" draw_pool_type "${umd}")
string(REGEX MATCH "typedef struct _PS4_MAPPED_STAGE[^}]*} PS4_MAPPED_STAGE;" mapped_stage_type "${umd}")
string(REGEX MATCH "typedef struct _PS4_EXT_SRVS[^}]*} PS4_EXT_SRVS;" ext_srvs_type "${umd}")
if(NOT draw_cb_type OR NOT draw_pool_type OR NOT mapped_stage_type OR NOT gs_bindings_type OR NOT ext_srvs_type)
    message(FATAL_ERROR "Could not find the draw binding types in ${umd_source}")
endif()
if(NOT srv_type OR NOT split_srv_type OR NOT uav_type OR NOT subresource_type OR NOT depth_slice_type)
    message(FATAL_ERROR "Could not find the view types in ${umd_header} and ${umd_source}")
endif()
configure_file(draw-bindings-test.c.in draw-bindings-test.c @ONLY)
add_executable(ps4d3d11_draw_bindings_test "${CMAKE_CURRENT_BINARY_DIR}/draw-bindings-test.c"
    "${REACTOS_HOST_SOURCE_ROOT}/dll/directx/ps4d3d11/dxbc_gcn.c")
target_include_directories(ps4d3d11_draw_bindings_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include"
    "${REACTOS_HOST_SOURCE_ROOT}/dll/directx/ps4d3d11")
target_compile_features(ps4d3d11_draw_bindings_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.draw_bindings COMMAND ps4d3d11_draw_bindings_test)

configure_file(msaa-color-array-test.c.in msaa-color-array-test.c @ONLY)
add_executable(ps4d3d11_msaa_color_array_test "${CMAKE_CURRENT_BINARY_DIR}/msaa-color-array-test.c")
target_include_directories(ps4d3d11_msaa_color_array_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_msaa_color_array_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.msaa_color_array COMMAND ps4d3d11_msaa_color_array_test)

configure_file(msaa-depth-array-test.c.in msaa-depth-array-test.c @ONLY)
add_executable(ps4d3d11_msaa_depth_array_test "${CMAKE_CURRENT_BINARY_DIR}/msaa-depth-array-test.c")
target_include_directories(ps4d3d11_msaa_depth_array_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_msaa_depth_array_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.msaa_depth_array COMMAND ps4d3d11_msaa_depth_array_test)

foreach(entry Ps4DxgiFormatBpp Ps4DxgiToPs4Format Ps4MsaaColorFormatSupported Ps4ExperimentalMsaaDepthFormat
              Ps4MsaaTypelessFormat Ps4MsaaTypelessColorSupported Ps4MsaaColorViewSupported Ps4MsaaCopyCompatible
              Ps4CheckMultisampleQualityLevels)
    umd_function(${entry})
endforeach()
configure_file(msaa-format-test.c.in msaa-format-test.c @ONLY)
add_executable(ps4d3d11_msaa_format_test "${CMAKE_CURRENT_BINARY_DIR}/msaa-format-test.c")
target_include_directories(ps4d3d11_msaa_format_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_msaa_format_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.msaa_format COMMAND ps4d3d11_msaa_format_test)

foreach(entry Ps4DxgiToTextureFormat Ps4DxgiIsPacked422 Ps4IntegerFormatBits Ps4DxgiFormatHasGather Ps4CheckFormatSupport Ps4MipBlitFormat)
    umd_function(${entry})
endforeach()
file(STRINGS "${REACTOS_HOST_SOURCE_ROOT}/sdk/include/ddk/d3d10umddi.h" format_support_bits
    REGEX "^#define D3D[A-Z0-9_]*DDI_FORMAT_SUPPORT_[A-Z_]+ +")
string(REPLACE ";" "\n" format_support_bits "${format_support_bits}")
configure_file(format-table-test.c.in format-table-test.c @ONLY)
add_executable(ps4d3d11_format_table_test "${CMAKE_CURRENT_BINARY_DIR}/format-table-test.c")
target_include_directories(ps4d3d11_format_table_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_format_table_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.format_table COMMAND ps4d3d11_format_table_test)

configure_file(msaa-array-descriptor-test.c.in msaa-array-descriptor-test.c @ONLY)
add_executable(ps4d3d11_msaa_array_descriptor_test "${CMAKE_CURRENT_BINARY_DIR}/msaa-array-descriptor-test.c")
target_include_directories(ps4d3d11_msaa_array_descriptor_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_include_directories(ps4d3d11_msaa_array_descriptor_test PRIVATE
    "${REACTOS_HOST_SOURCE_ROOT}/drivers/directx/ps4gpu")
target_compile_features(ps4d3d11_msaa_array_descriptor_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.msaa_array_descriptor COMMAND ps4d3d11_msaa_array_descriptor_test)

set(gcn_dir "${REACTOS_HOST_SOURCE_ROOT}/dll/directx/ps4d3d11")
add_executable(ps4d3d11_gcn2_semantics_test
    gcn2-semantics-test.c gcn2-semantic-vm.c "${gcn_dir}/dxbc_gcn.c")
target_include_directories(ps4d3d11_gcn2_semantics_test PRIVATE
    "${gcn_dir}" "${CMAKE_CURRENT_SOURCE_DIR}"
    "${REACTOS_HOST_SOURCE_ROOT}/drivers/directx/ps4gpu"
    "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_gcn2_semantics_test PRIVATE c_std_99)
target_link_libraries(ps4d3d11_gcn2_semantics_test PRIVATE m)
add_test(NAME ps4d3d11.gcn2_semantics
    COMMAND ps4d3d11_gcn2_semantics_test)

add_executable(ps4d3d11_tessellation_test
    tessellation-test.c gcn2-semantic-vm.c "${gcn_dir}/dxbc_gcn.c")
target_include_directories(ps4d3d11_tessellation_test PRIVATE
    "${gcn_dir}" "${CMAKE_CURRENT_SOURCE_DIR}"
    "${REACTOS_HOST_SOURCE_ROOT}/drivers/directx/ps4gpu" "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_tessellation_test PRIVATE c_std_99)
target_link_libraries(ps4d3d11_tessellation_test PRIVATE m)
add_test(NAME ps4d3d11.tessellation COMMAND ps4d3d11_tessellation_test)

# The later register layouts only serve shaders that do not fit, so force them on the others too.
# In the scratch layout, at most the given number of VGPRs then holds the registers of the shader.
foreach(test register_limits:FIXED:256 register_limits:COMPACT:256 register_limits:SCRATCH:4
        gcn2_semantics:COMPACT:256 gcn2_semantics:SCRATCH:0 tessellation:COMPACT:256 tessellation:SCRATCH:0)
    string(REPLACE ":" ";" test "${test}")
    list(GET test 0 name)
    list(GET test 1 layout)
    list(GET test 2 vgprs)
    string(REPLACE "_" "-" source "${name}-test.c")
    string(TOLOWER "${name}_${layout}" name)
    add_executable(ps4d3d11_${name}_test ${source} gcn2-semantic-vm.c "${gcn_dir}/dxbc_gcn.c")
    target_compile_definitions(ps4d3d11_${name}_test PRIVATE
        GCN_FIRST_LAYOUT=GCN_LAYOUT_${layout} GCN_SCRATCH_LAYOUT_VGPRS=${vgprs}u)
    target_include_directories(ps4d3d11_${name}_test PRIVATE
        "${gcn_dir}" "${CMAKE_CURRENT_SOURCE_DIR}"
        "${REACTOS_HOST_SOURCE_ROOT}/drivers/directx/ps4gpu" "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
    target_compile_features(ps4d3d11_${name}_test PRIVATE c_std_99)
    target_link_libraries(ps4d3d11_${name}_test PRIVATE m)
    add_test(NAME ps4d3d11.${name} COMMAND ps4d3d11_${name}_test)
endforeach()

add_executable(ps4d3d11_shader_linkage_test shader-linkage-test.c "${gcn_dir}/dxbc_gcn.c")
target_include_directories(ps4d3d11_shader_linkage_test PRIVATE "${gcn_dir}" "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_shader_linkage_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.shader_linkage COMMAND ps4d3d11_shader_linkage_test)

configure_file(stage-bindings-test.c.in stage-bindings-test.c @ONLY)
add_executable(ps4d3d11_stage_bindings_test "${CMAKE_CURRENT_BINARY_DIR}/stage-bindings-test.c")
target_include_directories(ps4d3d11_stage_bindings_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_stage_bindings_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.stage_bindings COMMAND ps4d3d11_stage_bindings_test)

string(REGEX MATCH "typedef struct _PS4_D3D11_SHADER_VARIANT[^}]*} PS4_D3D11_SHADER_VARIANT;" variant_type "${umd_types}")
string(REGEX MATCH "typedef struct _PS4_D3D11_SHADER\n[^}]*} PS4_D3D11_SHADER;" shader_type "${umd_types}")
if(NOT variant_type OR NOT shader_type)
    message(FATAL_ERROR "Could not find the shader types in ${umd_header}")
endif()
configure_file(so-create-test.c.in so-create-test.c @ONLY)
add_executable(ps4d3d11_so_create_test "${CMAKE_CURRENT_BINARY_DIR}/so-create-test.c" "${gcn_dir}/dxbc_gcn.c")
target_include_directories(ps4d3d11_so_create_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include" "${gcn_dir}")
target_compile_features(ps4d3d11_so_create_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.so_create COMMAND ps4d3d11_so_create_test)

# The real draw path with the real device type; only the runtime and unrelated features are stubs.
set(tess_types "${umd_types}")
foreach(cut "#pragma once|#define PS4_D3D11_SHARED_DESC_MAGIC"
            "typedef struct _PS4_D3D11_VIDEO_DECODER|typedef struct _PS4_D3D11_COMMAND_LIST"
            "/* Entry points exported|")
    string(REPLACE "|" ";" cut "${cut}")
    list(GET cut 0 first)
    list(GET cut 1 last)
    string(FIND "${tess_types}" "${first}" start)
    if(start LESS 0)
        message(FATAL_ERROR "Could not find ${first} in ${umd_header}")
    endif()
    string(SUBSTRING "${tess_types}" 0 ${start} head)
    set(tail "")
    if(last)
        string(FIND "${tess_types}" "${last}" start)
        if(start LESS 0)
            message(FATAL_ERROR "Could not find ${last} in ${umd_header}")
        endif()
        string(SUBSTRING "${tess_types}" ${start} -1 tail)
    endif()
    set(tess_types "${head}${tail}")
endforeach()
string(REGEX MATCH "typedef struct _PS4_TESS_PIPELINE[^}]*} PS4_TESS_PIPELINE;" tess_pipeline_type "${umd}")
if(NOT tess_pipeline_type)
    message(FATAL_ERROR "Could not find PS4_TESS_PIPELINE in ${umd_source}")
endif()
set(tess_functions "")
foreach(entry Ps4HashInputElements Ps4HashLinkLayout Ps4PatchControlPoints Ps4TranslateTopology
              Ps4PrimitiveCountFromVertices Ps4AddAllocationRef Ps4AddPatchAddr Ps4EnsureCommandSpace
              Ps4InitCmdHeader Ps4DestroyShaderVariant Ps4VariantUsesDescriptors Ps4UsesExtSrvSlots
              Ps4SrvSlotsSupported Ps4InstallShaderProgram Ps4LogShaderError Ps4CompileShaderVariantInternal Ps4CompileShaderVariant
              Ps4CompilePointEsVariant Ps4ResolveVertexStreams Ps4FindShaderVariant Ps4TakeVariantSlot
              Ps4ResolveVsVariant Ps4KeepLowStreams Ps4PackLowStreams Ps4PrepareTessDraw Ps4TessLinkHash Ps4ResolveTessStage Ps4ResolveTessPipeline
              Ps4TessTopology Ps4EnsureTessRing Ps4EnsurePointGsRing Ps4EmitTessStages
              Ps4ScratchWaveBytes Ps4ExtSectionBytes Ps4AppendExtSection Ps4EnsureScratchRing Ps4EmitScratchRing Ps4ResolvePsVariant Ps4PlanDdiComponentLinkage
              Ps4LinkDrawInterpolators Ps4LinkCachedInterpolators Ps4CopySignatures Ps4InitShaderBytecode Ps4CreateTessShaderCommon
              Ps4CreateVertexShaderCommon Ps4CreatePixelShaderCommon Ps4CreateComputeShader Ps4BindShaderInterfaces
              Ps4VsSetShader Ps4PsSetShader Ps4CsSetShader
              Ps4VsSetShaderWithIfaces Ps4PsSetShaderWithIfaces Ps4CsSetShaderWithIfaces
              Ps4CreateTessShader Ps4BuildGeometryPrograms Ps4GetLayerCopyVs Ps4DestroyLayerCopies Ps4GetSoRasterGs Ps4CreateGeometryShaderCommon
              Ps4CreateGeometryShaderWithStreamOutputCommon Ps4GsSetShader Ps4DestroyShader Ps4SameDrawSrv Ps4AssignVsBindingSlots Ps4BuildVsBindingMap
              Ps4DrawMayBeElided Ps4ResolveConstantBufferRange Ps4ResolveDrawCb Ps4EmitDrawCb
              Ps4IsExtSrvSlot Ps4MeasureExtSrvs Ps4EmitExtSrvs Ps4InitDrawPool Ps4PlanMappedStage
              Ps4PlanGsBindings Ps4PlanTessBindings Ps4SrvFitsSoRecord Ps4GsSrvsFitSoRecord Ps4EmitDrawSrv Ps4EmitPsUavs
              Ps4SlotRange Ps4EmitPsUavCounters Ps4EmitMappedBindings
              Ps4EmitGsBindings Ps4TessUsesVolumeMips Ps4TessTables Ps4EmitTessBindings
              Ps4VsFitsPlainSoRecord Ps4ResolveSoVsVariant Ps4SoRasterizes
              Ps4SoActiveSlots Ps4SampleQuery Ps4PrepareSoTargets Ps4SelectSoCommandVersion Ps4QueueSoDraw
              Ps4LayerRows Ps4ViewSliceCount Ps4ViewLayers Ps4SlicePasses Ps4ViewportScissor Ps4DsvStencilOffset
              Ps4DropHtile Ps4UseHtile Ps4EmitDrawRecord Ps4EmitDrawSlices Ps4TryDrawRecord
              Ps4OutputsPosition Ps4EmitDrawRecords Ps4EmitDraw)
    umd_function(${entry})
    string(APPEND tess_functions "${${entry}}\n")
endforeach()
configure_file(tess-draw-test.c.in tess-draw-test.c @ONLY)
add_executable(ps4d3d11_tess_draw_test "${CMAKE_CURRENT_BINARY_DIR}/tess-draw-test.c" "${gcn_dir}/dxbc_gcn.c")
# The shaders and instances of the hardware cases. The view of the sources has only links to tests/host.
get_filename_component(real_dir "${CMAKE_CURRENT_LIST_FILE}" REALPATH)
get_filename_component(real_dir "${real_dir}" DIRECTORY)
target_include_directories(ps4d3d11_tess_draw_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include" "${gcn_dir}"
    "${real_dir}" "${real_dir}/../../hardware/ps4d3d11test")
target_compile_features(ps4d3d11_tess_draw_test PRIVATE c_std_99)
target_link_libraries(ps4d3d11_tess_draw_test PRIVATE m)
add_test(NAME ps4d3d11.tess_draw COMMAND ps4d3d11_tess_draw_test)

# The d3d11.dll of LiberNT with 009-libernt-d3d11-class-linkage.patch, up to its driver calls.
enable_language(CXX)
set(runtime_dir "${REACTOS_HOST_SOURCE_ROOT}/dll/directx/wine/d3d11")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${runtime_dir}/native.cpp")
file(READ "${runtime_dir}/native.cpp" runtime)
string(REPLACE "\r\n" "\n" runtime "${runtime}")
set(native_functions "")
foreach(range "static void ReplaceObject(|#undef NATIVE_SET_SHADER" "static void NativeReturnObject(|template<class Interface, UINT capacity>")
    string(REGEX REPLACE "\\|.*" "" first "${range}")
    string(REGEX REPLACE ".*\\|" "" last "${range}")
    string(FIND "${runtime}" "template<class Interface>\n${first}" start)
    if(start LESS 0)
        message(FATAL_ERROR "Could not find ${first} in ${runtime_dir}/native.cpp")
    endif()
    string(SUBSTRING "${runtime}" ${start} -1 body)
    string(FIND "${body}" "${last}" end)
    if(end LESS 0)
        message(FATAL_ERROR "Could not find ${last} in ${runtime_dir}/native.cpp")
    endif()
    string(SUBSTRING "${body}" 0 ${end} body)
    string(APPEND native_functions "${body}\n")
endforeach()
configure_file(linkage-runtime-test.cpp.in linkage-runtime-test.cpp @ONLY)
add_executable(ps4d3d11_linkage_runtime_test "${CMAKE_CURRENT_BINARY_DIR}/linkage-runtime-test.cpp")
target_include_directories(ps4d3d11_linkage_runtime_test PRIVATE "${runtime_dir}"
    "${real_dir}/../../hardware/ps4d3d11test")
target_compile_features(ps4d3d11_linkage_runtime_test PRIVATE cxx_std_11)
add_test(NAME ps4d3d11.linkage_runtime COMMAND ps4d3d11_linkage_runtime_test)

add_executable(ps4d3d11_point_gs_probe_test point-gs-probe-test.c "${gcn_dir}/dxbc_gcn.c")
target_include_directories(ps4d3d11_point_gs_probe_test PRIVATE "${gcn_dir}"
    "${REACTOS_HOST_SOURCE_ROOT}/sdk/include" "${REACTOS_HOST_SOURCE_ROOT}/drivers/directx/ps4gpu")
target_compile_features(ps4d3d11_point_gs_probe_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.point_gs_probe COMMAND ps4d3d11_point_gs_probe_test)

add_executable(ps4d3d11_fl11_policy_test fl11-policy-test.c)
target_include_directories(ps4d3d11_fl11_policy_test PRIVATE
    "${REACTOS_HOST_SOURCE_ROOT}/sdk/include" "${gcn_dir}")
target_compile_features(ps4d3d11_fl11_policy_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.fl11_policy COMMAND ps4d3d11_fl11_policy_test)

foreach(entry Ps4ReportsFeatureLevel11 Ps4GetCaps Ps4QueryUmdPrivateInfo)
    umd_function(${entry})
endforeach()
configure_file(fl11-capability-test.c.in fl11-capability-test.c @ONLY)
add_executable(ps4d3d11_fl11_capability_test
    "${CMAKE_CURRENT_BINARY_DIR}/fl11-capability-test.c")
target_include_directories(ps4d3d11_fl11_capability_test PRIVATE
    "${REACTOS_HOST_SOURCE_ROOT}/sdk/include" "${gcn_dir}")
target_compile_features(ps4d3d11_fl11_capability_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.fl11_capability COMMAND ps4d3d11_fl11_capability_test)

add_executable(ps4d3d11_bc_array_layout_test bc-array-layout-test.c)
target_include_directories(ps4d3d11_bc_array_layout_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_bc_array_layout_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.bc_array_layout COMMAND ps4d3d11_bc_array_layout_test)

add_executable(ps4d3d11_mip_layout_test mip-layout-test.c)
target_include_directories(ps4d3d11_mip_layout_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_mip_layout_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.mip_layout COMMAND ps4d3d11_mip_layout_test)

foreach(entry Ps4IsPitchAlignedForCb Ps4NativeMipLayout Ps4SetNativeMips Ps4UseNativeMips Ps4OpenNativeMips
              Ps4PackResourceMinLod Ps4NativeMipsSpan Ps4FillNativeMipsSrv Ps4FillSrvBinding
              Ps4EmitBcTiledCopy Ps4StencilOffset Ps4LayerRows Ps4ViewSliceCount Ps4ViewLayers)
    umd_function(${entry})
endforeach()
configure_file(native-mips-test.c.in native-mips-test.c @ONLY)
add_executable(ps4d3d11_native_mips_test "${CMAKE_CURRENT_BINARY_DIR}/native-mips-test.c")
target_include_directories(ps4d3d11_native_mips_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_native_mips_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.native_mips COMMAND ps4d3d11_native_mips_test)

foreach(entry Ps4HasSeparateStencilPlane Ps4StencilOffset Ps4DsvStencilOffset Ps4PlaceHtile Ps4DropHtile Ps4UseHtile Ps4PlaceDepthPlanes Ps4GetDepthSlice Ps4CopyDepthTexels Ps4GetDepthSource Ps4CopyDepthSlice
              Ps4TexturePrefersVram)
    umd_function(${entry})
endforeach()
configure_file(depth-texture-test.c.in depth-texture-test.c @ONLY)
add_executable(ps4d3d11_depth_texture_test "${CMAKE_CURRENT_BINARY_DIR}/depth-texture-test.c")
target_include_directories(ps4d3d11_depth_texture_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_depth_texture_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.depth_texture COMMAND ps4d3d11_depth_texture_test)

add_executable(ps4d3d11_record_ext_test record-ext-test.c)
target_include_directories(ps4d3d11_record_ext_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_record_ext_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.record_ext COMMAND ps4d3d11_record_ext_test)

add_executable(ps4d3d11_so_contract_test so-contract-test.c)
target_include_directories(ps4d3d11_so_contract_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_so_contract_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.so_contract COMMAND ps4d3d11_so_contract_test)

add_executable(ps4d3d11_clear_conversion_test clear-conversion-test.c)
target_include_directories(ps4d3d11_clear_conversion_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d11_clear_conversion_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.clear_conversion COMMAND ps4d3d11_clear_conversion_test)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME ps4d3d11.portability
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/portability-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT})
    add_test(NAME ps4d3d11.deferred_command_list
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/deferred-command-list-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT})
    set_tests_properties(ps4d3d11.deferred_command_list PROPERTIES SKIP_RETURN_CODE 77)
endif()
# The legacy ISA round-trip harness checks exercised encodings with llvm-mc.
# Semantic execution is covered by ps4d3d11.gcn2_semantics without llvm-mc.
if(EXISTS "/usr/bin/llvm-mc")
    add_executable(ps4d3d11_dxbc_gcn_test "${gcn_dir}/test_dxbc_gcn.c" "${gcn_dir}/dxbc_gcn.c")
    target_include_directories(ps4d3d11_dxbc_gcn_test PRIVATE "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
    target_compile_features(ps4d3d11_dxbc_gcn_test PRIVATE c_std_99)
    target_link_libraries(ps4d3d11_dxbc_gcn_test PRIVATE m)
    add_test(NAME ps4d3d11.dxbc_gcn COMMAND ps4d3d11_dxbc_gcn_test)
endif()

# The choice of Wine's tests in tests/hardware/ps4wined3d11test.
set(wine_dir "${real_dir}/../../hardware/ps4wined3d11test")
add_custom_command(OUTPUT wine-cases.h
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/wine-cases-input.c"
        "-DDEFAULTS=${CMAKE_CURRENT_SOURCE_DIR}/wine-cases-defaults.txt"
        -DOUTPUT=wine-cases.h -P "${wine_dir}/wine-cases.cmake"
    DEPENDS wine-cases-input.c wine-cases-defaults.txt "${wine_dir}/wine-cases.cmake"
    VERBATIM)
add_executable(ps4d3d11_wine_cases_test wine-cases-test.c "${CMAKE_CURRENT_BINARY_DIR}/wine-cases.h")
target_include_directories(ps4d3d11_wine_cases_test PRIVATE "${wine_dir}" "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(ps4d3d11_wine_cases_test PRIVATE c_std_99)
add_test(NAME ps4d3d11.wine_cases COMMAND ps4d3d11_wine_cases_test)

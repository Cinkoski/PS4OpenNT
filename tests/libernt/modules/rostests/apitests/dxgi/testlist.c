#define STANDALONE
#include <apitest.h>

extern void func_adapter_removal(void);
extern void func_format_support(void);
extern void func_stub_surface(void);
extern void func_d3d11_render_probe(void);
extern void func_dwm_render(void);
extern void func_completion_event(void);
extern void func_driver_error(void);
extern void func_memory_query_cost(void);
extern void func_d3d11_level9(void);
extern void func_factory_opengl(void);
extern void func_shared_fence(void);
extern void func_fence_neighbors(void);
extern void func_shared_name(void);
extern void func_gpu_priority(void);
extern void func_kmt_outputdupl(void);
extern void func_offer_resources(void);
extern void func_subresource_surface(void);
extern void func_feature_support(void);
extern void func_share_rules(void);
extern void func_shared_dimensions(void);
extern void func_keyedmutex_kill(void);
extern void func_d3d10_bindings(void);
extern void func_d3d10_create(void);
extern void func_copy_regions(void);
extern void func_adapter_outputs(void);
extern void func_render_only(void);
extern void func_counters(void);
extern void func_query_order(void);
extern void func_stream_output_offsets(void);
extern void func_query_predication(void);
extern void func_pipeline_stats_hardware(void);
extern void func_composition(void);
extern void func_composition_damage(void);
extern void func_composition_source(void);
extern void func_hwnd_source(void);
extern void func_frameless_present(void);
extern void func_hwnd_damage(void);
extern void func_composition_lifetime(void);
extern void func_texture_dimensions(void);
extern void func_texture_gather(void);
extern void func_indexed_shader_io(void);
extern void func_pull_model_interpolation(void);
extern void func_pull_model_interpolation_hlsl(void);
extern void func_texture_sample_offsets(void);
extern void func_input_coverage(void);
extern void func_input_coverage_hlsl(void);
extern void func_rasterizer_sample_info(void);
extern void func_sample_index(void);
extern void func_output_coverage(void);
extern void func_output_merger_sample_mask(void);
extern void func_conservative_depth(void);
extern void func_rasterizer_depth_bias(void);
extern void func_primitive_adjacency(void);
extern void func_indexed_cuts(void);
extern void func_early_depth_stencil(void);
extern void func_large_render_targets(void);
extern void func_large_mip_blit(void);
extern void func_clear_array_views(void);
extern void func_clear_volume_uav(void);
extern void func_small_vertex_formats(void);
extern void func_instance_step_rates(void);
extern void func_integer_render_targets(void);
extern void func_iadd_negate(void);
extern void func_signed_source_negate(void);
extern void func_clear_integer_rtv(void);
extern void func_clear_integer_rtv_r32_uint(void);
extern void func_two_sided_stencil(void);
extern void func_d32s8_depth_stencil(void);
extern void func_d32s8_plane_srvs(void);
extern void func_shader_lod(void);
extern void func_resource_min_lod(void);
extern void func_sampler_anisotropy(void);
extern void func_sampler_border_color(void);
extern void func_uav_memory_barrier(void);
extern void func_pixel_raw_uav(void);
extern void func_native_mip2d_sampling(void);
extern void func_bgrx_srgb_srv(void);
extern void func_wide_interpolation(void);
extern void func_bptc_sampling(void);
extern void func_bptc_transfer(void);
extern void func_bc_block_copy(void);
extern void func_bc_sampling(void);
extern void func_clip_cull_distance(void);
extern void func_primitive_id(void);
extern void func_shader_binding_slots(void);
extern void func_compute_binding_slots(void);
extern void func_constant_buffer_slots(void);
extern void func_vertex_texture_bindings(void);
extern void func_shader_msad(void);
extern void func_buffer_dimensions(void);
extern void func_buffer_dimensions_hlsl(void);
extern void func_rgb32_buffer_srv(void);
extern void func_shader_half_conversion(void);
extern void func_shader_constant_buffer_bounds(void);
extern void func_shader_switch(void);
extern void func_shader_lod_compile(void);
extern void func_render_targets(void);
extern void func_uav_counter_copy(void);
extern void func_uav_counter_shaders(void);
extern void func_uav_counters(void);
extern void func_multisample(void);
extern void func_multisample_rtv_copy(void);
extern void func_multisample_rtv_array(void);
extern void func_multisample_srv_array(void);
extern void func_multisample_dsv(void);
extern void func_multisample_dsv_array(void);
extern void func_multisample_dsv_copy(void);
extern void func_multisample_dsv_precision(void);
extern void func_multisample_depth_stencil_planes(void);
extern void func_multisample_packed_color(void);
extern void func_multisample_typed_color(void);
extern void func_multisample_center(void);
extern void func_multisample_predicated_resolve(void);
extern void func_multisample_frequency(void);
extern void func_multisample_coverage(void);
extern void func_multisample_input_coverage(void);
extern void func_multisample_dsv_load(void);
extern void func_multisample_d16_load(void);
extern void func_raster_coverage(void);
extern void func_null_texture(void);
extern void func_buffer_copy(void);
extern void func_copy_depth_stencil(void);
extern void func_volume_readback(void);
extern void func_viewport_levels(void);
extern void func_wait_vblank(void);
extern void func_sampler_default(void);
extern void func_umd_version(void);
extern void func_software_adapter(void);
extern void func_first_adapter(void);
extern void func_adapter_topology(void);
extern void func_swapchain_upload(void);
extern void func_tearing_present(void);
extern void func_factory_media(void);

const struct test winetest_testlist[] =
{
    { "adapter_removal", func_adapter_removal },
    { "format_support", func_format_support },
    { "stub_surface", func_stub_surface },
    { "d3d11_render_probe", func_d3d11_render_probe },
    { "dwm_render", func_dwm_render },
    { "completion_event", func_completion_event },
    { "driver_error", func_driver_error },
    { "memory_query_cost", func_memory_query_cost },
    { "d3d11_level9", func_d3d11_level9 },
    { "factory_opengl", func_factory_opengl },
    { "shared_fence", func_shared_fence },
    { "fence_neighbors", func_fence_neighbors },
    { "shared_name", func_shared_name },
    { "gpu_priority", func_gpu_priority },
    { "kmt_outputdupl", func_kmt_outputdupl },
    { "offer_resources", func_offer_resources },
    { "subresource_surface", func_subresource_surface },
    { "feature_support", func_feature_support },
    { "share_rules", func_share_rules },
    { "shared_dimensions", func_shared_dimensions },
    { "keyedmutex_kill", func_keyedmutex_kill },
    { "d3d10_bindings", func_d3d10_bindings },
    { "d3d10_create", func_d3d10_create },
    { "copy_regions", func_copy_regions },
    { "adapter_outputs", func_adapter_outputs },
    { "render_only", func_render_only },
    { "counters", func_counters },
    { "query_order", func_query_order },
    { "stream_output_offsets", func_stream_output_offsets },
    { "query_predication", func_query_predication },
    { "pipeline_stats_hardware", func_pipeline_stats_hardware },
    { "composition", func_composition },
    { "composition_damage", func_composition_damage },
    { "composition_source", func_composition_source },
    { "hwnd_source", func_hwnd_source },
    { "frameless_present", func_frameless_present },
    { "hwnd_damage", func_hwnd_damage },
    { "composition_lifetime", func_composition_lifetime },
    { "texture_dimensions", func_texture_dimensions },
    { "texture_gather", func_texture_gather },
    { "indexed_shader_io", func_indexed_shader_io },
    { "pull_model_interpolation", func_pull_model_interpolation },
    { "pull_model_interpolation_hlsl", func_pull_model_interpolation_hlsl },
    { "texture_sample_offsets", func_texture_sample_offsets },
    { "input_coverage", func_input_coverage },
    { "input_coverage_hlsl", func_input_coverage_hlsl },
    { "rasterizer_sample_info", func_rasterizer_sample_info },
    { "sample_index", func_sample_index },
    { "output_coverage", func_output_coverage },
    { "output_merger_sample_mask", func_output_merger_sample_mask },
    { "conservative_depth", func_conservative_depth },
    { "rasterizer_depth_bias", func_rasterizer_depth_bias },
    { "primitive_adjacency", func_primitive_adjacency },
    { "indexed_cuts", func_indexed_cuts },
    { "early_depth_stencil", func_early_depth_stencil },
    { "large_render_targets", func_large_render_targets },
    { "large_mip_blit", func_large_mip_blit },
    { "clear_array_views", func_clear_array_views },
    { "clear_volume_uav", func_clear_volume_uav },
    { "small_vertex_formats", func_small_vertex_formats },
    { "instance_step_rates", func_instance_step_rates },
    { "integer_render_targets", func_integer_render_targets },
    { "iadd_negate", func_iadd_negate },
    { "signed_source_negate", func_signed_source_negate },
    { "clear_integer_rtv", func_clear_integer_rtv },
    { "clear_integer_rtv_r32_uint", func_clear_integer_rtv_r32_uint },
    { "two_sided_stencil", func_two_sided_stencil },
    { "d32s8_depth_stencil", func_d32s8_depth_stencil },
    { "d32s8_plane_srvs", func_d32s8_plane_srvs },
    { "shader_lod", func_shader_lod },
    { "resource_min_lod", func_resource_min_lod },
    { "sampler_anisotropy", func_sampler_anisotropy },
    { "sampler_border_color", func_sampler_border_color },
    { "uav_memory_barrier", func_uav_memory_barrier },
    { "pixel_raw_uav", func_pixel_raw_uav },
    { "native_mip2d_sampling", func_native_mip2d_sampling },
    { "bgrx_srgb_srv", func_bgrx_srgb_srv },
    { "wide_interpolation", func_wide_interpolation },
    { "bptc_sampling", func_bptc_sampling },
    { "bptc_transfer", func_bptc_transfer },
    { "bc_block_copy", func_bc_block_copy },
    { "bc_sampling", func_bc_sampling },
    { "clip_cull_distance", func_clip_cull_distance },
    { "primitive_id", func_primitive_id },
    { "shader_binding_slots", func_shader_binding_slots },
    { "compute_binding_slots", func_compute_binding_slots },
    { "constant_buffer_slots", func_constant_buffer_slots },
    { "vertex_texture_bindings", func_vertex_texture_bindings },
    { "shader_msad", func_shader_msad },
    { "buffer_dimensions", func_buffer_dimensions },
    { "buffer_dimensions_hlsl", func_buffer_dimensions_hlsl },
    { "rgb32_buffer_srv", func_rgb32_buffer_srv },
    { "shader_half_conversion", func_shader_half_conversion },
    { "shader_constant_buffer_bounds", func_shader_constant_buffer_bounds },
    { "shader_switch", func_shader_switch },
    { "shader_lod_compile", func_shader_lod_compile },
    { "render_targets", func_render_targets },
    { "uav_counter_copy", func_uav_counter_copy },
    { "uav_counter_shaders", func_uav_counter_shaders },
    { "uav_counters", func_uav_counters },
    { "multisample", func_multisample },
    { "multisample_rtv_copy", func_multisample_rtv_copy },
    { "multisample_rtv_array", func_multisample_rtv_array },
    { "multisample_srv_array", func_multisample_srv_array },
    { "multisample_dsv", func_multisample_dsv },
    { "multisample_dsv_array", func_multisample_dsv_array },
    { "multisample_dsv_copy", func_multisample_dsv_copy },
    { "multisample_dsv_precision", func_multisample_dsv_precision },
    { "multisample_depth_stencil_planes", func_multisample_depth_stencil_planes },
    { "multisample_packed_color", func_multisample_packed_color },
    { "multisample_typed_color", func_multisample_typed_color },
    { "multisample_center", func_multisample_center },
    { "multisample_predicated_resolve", func_multisample_predicated_resolve },
    { "multisample_frequency", func_multisample_frequency },
    { "multisample_coverage", func_multisample_coverage },
    { "multisample_input_coverage", func_multisample_input_coverage },
    { "multisample_dsv_load", func_multisample_dsv_load },
    { "multisample_d16_load", func_multisample_d16_load },
    { "raster_coverage", func_raster_coverage },
    { "null_texture", func_null_texture },
    { "buffer_copy", func_buffer_copy },
    { "copy_depth_stencil", func_copy_depth_stencil },
    { "volume_readback", func_volume_readback },
    { "viewport_levels", func_viewport_levels },
    { "wait_vblank", func_wait_vblank },
    { "sampler_default", func_sampler_default },
    { "umd_version", func_umd_version },
    { "software_adapter", func_software_adapter },
    { "first_adapter", func_first_adapter },
    { "adapter_topology", func_adapter_topology },
    { "swapchain_upload", func_swapchain_upload },
    { "tearing_present", func_tearing_present },
    { "factory_media", func_factory_media },
    { 0, 0 }
};

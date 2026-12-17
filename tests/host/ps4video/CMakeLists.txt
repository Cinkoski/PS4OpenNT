find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME ps4video.h264_reference
        COMMAND "${CMAKE_COMMAND}" -E env "PS4_UVD_IMAGE_TEST=$<TARGET_FILE:ps4video_uvd_image_test>"
                "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_h264_reference.py")
    set_tests_properties(ps4video.h264_reference PROPERTIES SKIP_RETURN_CODE 77)
endif()

set(ps4gpu_dir "${REACTOS_HOST_SOURCE_ROOT}/drivers/directx/ps4gpu")
set(sdk_dir "${REACTOS_HOST_SOURCE_ROOT}/sdk")
set(ps4mft_dir "${REACTOS_HOST_SOURCE_ROOT}/dll/directx/ps4mft")
add_executable(ps4video_uvd_image_test uvd-image-test.c h264-au.c "${ps4gpu_dir}/ps4_uvd.c"
    "${ps4gpu_dir}/ps4_video_queue.c"
    "${sdk_dir}/lib/ps4kmt/ps4uvd_dxva.c")
target_include_directories(ps4video_uvd_image_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${ps4gpu_dir}"
    "${sdk_dir}/include" "${sdk_dir}/include/psdk")
target_compile_definitions(ps4video_uvd_image_test PRIVATE UNIT_TEST)
target_compile_features(ps4video_uvd_image_test PRIVATE c_std_11)
add_test(NAME ps4video.uvd_image COMMAND ps4video_uvd_image_test)

add_executable(ps4video_firmware_hash_test firmware-hash-test.c "${ps4gpu_dir}/ps4_fw_hash.c")
target_include_directories(ps4video_firmware_hash_test PRIVATE "${ps4gpu_dir}")
target_compile_definitions(ps4video_firmware_hash_test PRIVATE UNIT_TEST)
target_compile_features(ps4video_firmware_hash_test PRIVATE c_std_11)
add_test(NAME ps4video.firmware_hash COMMAND ps4video_firmware_hash_test)

add_executable(ps4video_video_queue_test video-queue-test.c "${ps4gpu_dir}/ps4_video_queue.c")
target_include_directories(ps4video_video_queue_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}" "${ps4gpu_dir}")
target_compile_definitions(ps4video_video_queue_test PRIVATE UNIT_TEST)
target_compile_features(ps4video_video_queue_test PRIVATE c_std_11)
add_test(NAME ps4video.queue COMMAND ps4video_video_queue_test)

add_executable(ps4video_vce_vector_test vce-vector-test.c "${ps4gpu_dir}/ps4_vce.c")
target_include_directories(ps4video_vce_vector_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}" "${ps4gpu_dir}" "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_definitions(ps4video_vce_vector_test PRIVATE UNIT_TEST)
target_compile_features(ps4video_vce_vector_test PRIVATE c_std_11)
add_test(NAME ps4video.vce_vectors COMMAND ps4video_vce_vector_test)

add_executable(ps4video_vce_sps_test vce-sps-test.c "${ps4gpu_dir}/ps4_vce_sps.c")
target_include_directories(ps4video_vce_sps_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}" "${ps4gpu_dir}" "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_definitions(ps4video_vce_sps_test PRIVATE UNIT_TEST)
target_compile_features(ps4video_vce_sps_test PRIVATE c_std_11)
add_test(NAME ps4video.vce_sps COMMAND ps4video_vce_sps_test)

add_executable(ps4video_mft_nv12_test mft-nv12-test.c
    "${ps4mft_dir}/ps4mft_nv12.c")
target_include_directories(ps4video_mft_nv12_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}" "${ps4mft_dir}")
target_compile_definitions(ps4video_mft_nv12_test PRIVATE UNIT_TEST)
target_compile_features(ps4video_mft_nv12_test PRIVATE c_std_11)
add_test(NAME ps4video.mft_nv12 COMMAND ps4video_mft_nv12_test)

if(Python3_Interpreter_FOUND)
    add_test(NAME ps4video.vce_lifecycle
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/vce-lifecycle-test.py"
            --root "${REACTOS_HOST_SOURCE_ROOT}" --cc "${CMAKE_C_COMPILER}")
endif()

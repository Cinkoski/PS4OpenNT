# SPDX-License-Identifier: GPL-3.0-or-later
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME ps4video.h264_reference
        COMMAND "${CMAKE_COMMAND}" -E env "PS4_UVD_IMAGE_TEST=$<TARGET_FILE:ps4video_uvd_image_test>"
                "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_h264_reference.py")
    set_tests_properties(ps4video.h264_reference PROPERTIES SKIP_RETURN_CODE 77)
endif()

set(ps4gpu_dir "${REACTOS_HOST_SOURCE_ROOT}/drivers/directx/ps4gpu")
set(sdk_dir "${REACTOS_HOST_SOURCE_ROOT}/sdk")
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

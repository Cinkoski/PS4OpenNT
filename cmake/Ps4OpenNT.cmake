# SPDX-License-Identifier: GPL-3.0-or-later
include_guard(GLOBAL)

if(NOT DEFINED LIBERNT_SDK_ROOT)
    message(FATAL_ERROR "Include Ps4OpenNTBootstrap.cmake before Ps4OpenNT.cmake")
endif()

find_package(LiberNTSdk CONFIG REQUIRED
    PATHS "${LIBERNT_SDK_ROOT}/cmake"
    NO_DEFAULT_PATH)

# Without pefixup a driver would build without its section and checksum fixes.
foreach(_ps4_tool IN ITEMS PEFIXUP SPEC2DEF WIDL)
    if(NOT LIBERNT_SDK_${_ps4_tool})
        message(FATAL_ERROR "${LIBERNT_SDK_ROOT} has no host tool ${_ps4_tool}")
    endif()
endforeach()

# Sources disable debug output with an empty "#define NDEBUG", so give CMake's
# command-line definition the same empty value to avoid a redefinition.
foreach(_ps4_language IN ITEMS C CXX)
    foreach(_ps4_config IN ITEMS RELEASE RELWITHDEBINFO MINSIZEREL)
        string(REGEX REPLACE "-DNDEBUG( |$)" "-DNDEBUG=\\1"
            CMAKE_${_ps4_language}_FLAGS_${_ps4_config}
            "${CMAKE_${_ps4_language}_FLAGS_${_ps4_config}}")
    endforeach()
endforeach()

function(ps4_link_sdk _target)
    cmake_parse_arguments(_sdk "" "" "IMPORTS;STATIC;LOCAL" ${ARGN})
    target_link_libraries(${_target} PRIVATE "-Wl,--start-group")
    foreach(_sdk_import IN LISTS _sdk_IMPORTS)
        if(TARGET "LiberNT::${_sdk_import}")
            target_link_libraries(${_target} PRIVATE "LiberNT::${_sdk_import}")
        else()
            message(FATAL_ERROR
                "SDK library ${_sdk_import} is not present in ${LIBERNT_SDK_ROOT}")
        endif()
        if(TARGET "LiberNT::${_sdk_import}_thunks")
            target_link_libraries(${_target}
                PRIVATE "LiberNT::${_sdk_import}_thunks")
        endif()
        if(_sdk_import STREQUAL "msvcrt")
            foreach(_sdk_crt_helper IN ITEMS msvcrtex oldnames)
                if(TARGET "LiberNT::${_sdk_crt_helper}")
                    target_link_libraries(${_target}
                        PRIVATE "LiberNT::${_sdk_crt_helper}")
                endif()
            endforeach()
        endif()
    endforeach()
    foreach(_sdk_static IN LISTS _sdk_STATIC)
        if(TARGET "LiberNT::${_sdk_static}")
            target_link_libraries(${_target} PRIVATE "LiberNT::${_sdk_static}")
        else()
            message(FATAL_ERROR
                "SDK static library ${_sdk_static} is not present in ${LIBERNT_SDK_ROOT}")
        endif()
    endforeach()
    target_link_libraries(${_target} PRIVATE ${_sdk_LOCAL})
    target_link_libraries(${_target} PRIVATE "-Wl,--end-group")
endfunction()

function(_ps4_configure_target _target _kind)
    target_include_directories(${_target} PRIVATE
        "${PS4OPENNT_ROOT}/sdk/include"
        "${PS4OPENNT_ROOT}/sdk/include/ps4"
        "${LIBERNT_SDK_INCLUDE_DIRS}")
    target_compile_definitions(${_target} PRIVATE
        __LIBERNT__
        __REACTOS__
        DBG=0
        USE_COMPILER_EXCEPTIONS
        _USE_NATIVE_SEH=1
        WINVER=0x0A00
        _WIN32_WINNT=0x0A00
        _WIN32_IE=0x0A00
        _WIN32_WINDOWS=0x0A00
        VER_PRODUCTMAJORVERSION=10
        VER_PRODUCTMINORVERSION=0
        VER_PRODUCTBUILD=26100
        VER_PRODUCTBUILD_QFE=1
        DLL_EXPORT_VERSION=0x0A00
        REACTOS_GRAPHICS_DRIVER_MODEL_WDDM=1
        DXGKDDI_INTERFACE_VERSION=0x11007
        D3D_UMD_INTERFACE_VERSION=0x6003
        MINGW_HAS_SECURE_API=1)
    if(LIBERNT_SDK_ARCH STREQUAL "amd64")
        target_compile_definitions(${_target} PRIVATE
            _AMD64_ _M_AMD64 _M_X64 _WIN64 __x86_64__)
    else()
        target_compile_definitions(${_target} PRIVATE
            _X86_ _M_IX86 i386 __i386__)
    endif()
    target_compile_options(${_target} PRIVATE
        $<$<COMPILE_LANGUAGE:C>:-std=gnu99>
        $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++11>
        -nostdlibinc
        -fms-extensions
        -fno-strict-aliasing
        -fno-common
        -mlong-double-64
        -fno-associative-math
        -fno-builtin-stpcpy
        -Werror
        -Wall
        -Wpointer-arith
        "-Wno-error=#pragma-messages"
        # The pinned LiberNT headers use anonymous tagged structs throughout.
        -Wno-microsoft-anon-tag
        -Wno-unused-variable
        -Wno-unused-but-set-variable)
    if(_kind STREQUAL "kernel")
        target_compile_options(${_target} PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
            $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>)
    endif()
    set_target_properties(${_target} PROPERTIES
        C_STANDARD 99
        C_EXTENSIONS ON
        PREFIX "")

    if(NOT _kind STREQUAL "kernel")
        target_compile_definitions(${_target} PRIVATE
            _DLL _CRT_DECLARE_NONSTDC_NAMES=1 _CRT_NONSTDC_NO_DEPRECATE
            __USE_CRTIMP _CRT_SUPPRESS_RESTRICT)
    endif()
endfunction()

function(_ps4_post_process _target _mode)
    add_custom_command(TARGET ${_target} POST_BUILD
        COMMAND "${LIBERNT_SDK_PEFIXUP}" "--${_mode}" "$<TARGET_FILE:${_target}>"
        VERBATIM)
endfunction()

function(ps4_add_kernel_driver _target)
    cmake_parse_arguments(_driver "" "ENTRYPOINT;FIXUP"
        "SOURCES;IMPORTS;STATIC;LOCAL;DEFINITIONS" ${ARGN})
    if(NOT _driver_ENTRYPOINT)
        set(_driver_ENTRYPOINT DriverEntry)
    endif()
    if(NOT _driver_FIXUP)
        set(_driver_FIXUP kernelmodedriver)
    endif()
    add_library(${_target} MODULE ${_driver_SOURCES})
    _ps4_configure_target(${_target} kernel)
    target_compile_definitions(${_target} PRIVATE ${_driver_DEFINITIONS})
    set_target_properties(${_target} PROPERTIES SUFFIX ".sys")
    target_link_options(${_target} PRIVATE
        -Wl,--allow-multiple-definition
        -Wl,--subsystem,native:10.00
        -Wl,-entry,${_driver_ENTRYPOINT}
        -Wl,--image-base,0x00010000
        -Wl,--major-image-version,10
        -Wl,--minor-image-version,00
        -Wl,--major-os-version,10
        -Wl,--minor-os-version,00
        -Wl,--exclude-all-symbols,-file-alignment=0x1000,-section-alignment=0x1000
        -Wl,/driver)
    set(_driver_static ${_driver_STATIC} setjmp memcmp)
    if(_libernt_builtins_target)
        target_link_libraries(${_target} PRIVATE "${_libernt_builtins_target}")
    endif()
    ps4_link_sdk(${_target}
        IMPORTS ${_driver_IMPORTS}
        STATIC ${_driver_static}
        LOCAL ${_driver_LOCAL})
    _ps4_post_process(${_target} ${_driver_FIXUP})
endfunction()

function(ps4_add_console _target)
    cmake_parse_arguments(_console "UNICODE" ""
        "SOURCES;IMPORTS;STATIC;LOCAL" ${ARGN})
    add_executable(${_target} ${_console_SOURCES})
    _ps4_configure_target(${_target} user)
    set(_console_entry mainCRTStartup)
    if(_console_UNICODE)
        target_compile_definitions(${_target} PRIVATE UNICODE _UNICODE)
        set(_console_entry wmainCRTStartup)
    endif()
    if(LIBERNT_SDK_ARCH STREQUAL "i386")
        set(_console_entry "_${_console_entry}")
        set(_console_load_config __load_config_used)
    else()
        set(_console_load_config _load_config_used)
    endif()
    target_link_options(${_target} PRIVATE
        -Wl,--subsystem,console:10.00
        -Wl,-entry,${_console_entry}
        -Wl,--major-image-version,10
        -Wl,--minor-image-version,00
        -Wl,--major-os-version,10
        -Wl,--minor-os-version,00
        -Wl,-u,${_console_load_config})
    set(_console_static ${_console_STATIC} loadconfig setjmp)
    if(_libernt_builtins_target)
        target_link_libraries(${_target} PRIVATE "${_libernt_builtins_target}")
    endif()
    if(LIBERNT_SDK_ARCH STREQUAL "i386")
        list(APPEND _console_static chkstk)
    endif()
    ps4_link_sdk(${_target}
        IMPORTS ${_console_IMPORTS}
        STATIC ${_console_static}
        LOCAL ${_console_LOCAL})
    _ps4_post_process(${_target} checksum)
endfunction()

function(ps4_add_win32_dll _target)
    cmake_parse_arguments(_dll "" "ENTRYPOINT"
        "SOURCES;IMPORTS;STATIC;LOCAL" ${ARGN})
    if(NOT _dll_ENTRYPOINT)
        set(_dll_ENTRYPOINT DllMainCRTStartup)
    endif()
    add_library(${_target} MODULE ${_dll_SOURCES})
    _ps4_configure_target(${_target} user)
    if(LIBERNT_SDK_ARCH STREQUAL "i386")
        set(_dll_ENTRYPOINT "_${_dll_ENTRYPOINT}@12")
    endif()
    if(LIBERNT_SDK_ARCH STREQUAL "i386")
        set(_dll_load_config __load_config_used)
    else()
        set(_dll_load_config _load_config_used)
    endif()
    set_target_properties(${_target} PROPERTIES SUFFIX ".dll")
    target_link_options(${_target} PRIVATE
        -Wl,--subsystem,windows:10.00
        -Wl,-entry,${_dll_ENTRYPOINT}
        -Wl,--major-image-version,10
        -Wl,--minor-image-version,00
        -Wl,--major-os-version,10
        -Wl,--minor-os-version,00
        -Wl,-u,${_dll_load_config})
    set(_dll_static ${_dll_STATIC} loadconfig setjmp)
    if(_libernt_builtins_target)
        target_link_libraries(${_target} PRIVATE "${_libernt_builtins_target}")
    endif()
    if(LIBERNT_SDK_ARCH STREQUAL "i386")
        list(APPEND _dll_static chkstk)
    endif()
    ps4_link_sdk(${_target}
        IMPORTS ${_dll_IMPORTS}
        STATIC ${_dll_static}
        LOCAL ${_dll_LOCAL})
    _ps4_post_process(${_target} checksum)
endfunction()

function(ps4_add_static_library _target)
    cmake_parse_arguments(_static "KERNEL" "" "SOURCES;DEFINITIONS" ${ARGN})
    add_library(${_target} STATIC ${_static_SOURCES})
    if(_static_KERNEL)
        _ps4_configure_target(${_target} kernel)
    else()
        _ps4_configure_target(${_target} user)
    endif()
    target_compile_definitions(${_target} PRIVATE ${_static_DEFINITIONS})
endfunction()

function(ps4_generate_module_definition _target)
    cmake_parse_arguments(_spec "" "MODULE;SPEC" "" ${ARGN})
    if(NOT _spec_MODULE OR NOT _spec_SPEC)
        message(FATAL_ERROR "ps4_generate_module_definition requires MODULE and SPEC")
    endif()
    get_filename_component(_spec_basename "${_spec_MODULE}" NAME_WLE)
    if(LIBERNT_SDK_ARCH STREQUAL "amd64")
        set(_spec_arch x86_64)
    else()
        set(_spec_arch i386)
    endif()
    set(_spec_definition
        "${CMAKE_CURRENT_BINARY_DIR}/${_spec_basename}.def")
    set(_spec_stubs
        "${CMAKE_CURRENT_BINARY_DIR}/${_spec_basename}_stubs.c")
    add_custom_command(
        OUTPUT "${_spec_definition}" "${_spec_stubs}"
        COMMAND "${LIBERNT_SDK_SPEC2DEF}"
            "-n=${_spec_MODULE}"
            "-a=${_spec_arch}"
            "-d=${_spec_definition}"
            "-s=${_spec_stubs}"
            "--version=0xA00"
            "${CMAKE_CURRENT_SOURCE_DIR}/${_spec_SPEC}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${_spec_SPEC}"
        VERBATIM)
    set_source_files_properties("${_spec_stubs}" PROPERTIES
        SKIP_PRECOMPILE_HEADERS ON
        COMPILE_OPTIONS -fno-builtin)
    target_sources(${_target} PRIVATE "${_spec_definition}" "${_spec_stubs}")
endfunction()

function(ps4_add_ps4kmt _target)
    if(TARGET ${_target})
        return()
    endif()
    ps4_add_static_library(${_target} KERNEL
        SOURCES
            "${PS4OPENNT_ROOT}/drivers/gpu/ps4kmt/ps4kmt.c"
            "${PS4OPENNT_ROOT}/drivers/gpu/ps4kmt/ps4uvd_dxva.c"
            "${PS4OPENNT_ROOT}/drivers/gpu/ps4kmt/ps4uvd_annexb.c")
endfunction()

function(ps4_add_softgpu_engine _target)
    cmake_parse_arguments(_softgpu "" "" "DEFINITIONS" ${ARGN})
    set(_softgpu_dir "${PS4OPENNT_ROOT}/drivers/gpu/ps4softgpu")
    ps4_add_static_library(${_target}
        SOURCES
            "${_softgpu_dir}/softgpu.c"
            "${_softgpu_dir}/platform_common.c"
            "${_softgpu_dir}/vidpn.c"
            "${_softgpu_dir}/pointer.c"
            "${_softgpu_dir}/dma.c"
            "${_softgpu_dir}/wddm2.c"
        DEFINITIONS
            ${_softgpu_DEFINITIONS}
            PS4GPU_WDDM_TARGET_LEVEL=3200
            PS4GPU_WDDM_DDI_VERSION=0x11007
            REACTOS_WDDM_TARGET_LEVEL=3200
            REACTOS_WDDM_TARGET_INTERFACE_VERSION=0x11007)
    target_compile_definitions(${_target} PUBLIC
        ${_softgpu_DEFINITIONS}
        PS4GPU_WDDM_TARGET_LEVEL=3200
        PS4GPU_WDDM_DDI_VERSION=0x11007
        REACTOS_WDDM_TARGET_LEVEL=3200
        REACTOS_WDDM_TARGET_INTERFACE_VERSION=0x11007)
    target_include_directories(${_target} PUBLIC "${_softgpu_dir}")
endfunction()

function(ps4_add_spec_import_library _target)
    cmake_parse_arguments(_import "" "MODULE;SPEC" "" ${ARGN})
    if(NOT _import_MODULE OR NOT _import_SPEC)
        message(FATAL_ERROR "ps4_add_spec_import_library requires MODULE and SPEC")
    endif()
    get_filename_component(_import_spec "${_import_SPEC}" ABSOLUTE
        BASE_DIR "${PS4OPENNT_ROOT}")
    get_filename_component(_import_basename "${_import_MODULE}" NAME_WLE)
    if(LIBERNT_SDK_ARCH STREQUAL "amd64")
        set(_import_arch x86_64)
        set(_import_machine i386:x86-64)
    else()
        set(_import_arch i386)
        set(_import_machine i386)
    endif()
    set(_import_definition
        "${CMAKE_CURRENT_BINARY_DIR}/${_import_basename}_import.def")
    set(_import_stubs
        "${CMAKE_CURRENT_BINARY_DIR}/${_import_basename}_import_stubs.c")
    set(_import_archive
        "${CMAKE_CURRENT_BINARY_DIR}/lib${_import_basename}.a")
    add_custom_command(
        OUTPUT "${_import_definition}" "${_import_stubs}"
        COMMAND "${LIBERNT_SDK_SPEC2DEF}"
            "-n=${_import_MODULE}"
            "-a=${_import_arch}"
            "-d=${_import_definition}"
            "-s=${_import_stubs}"
            "--version=0xA00"
            "${_import_spec}"
        DEPENDS "${_import_spec}"
        VERBATIM)
    add_custom_command(
        OUTPUT "${_import_archive}"
        COMMAND "${CMAKE_DLLTOOL}"
            -d "${_import_definition}"
            -k
            -l "${_import_archive}"
            -m "${_import_machine}"
            -t "lib${_import_basename}"
        DEPENDS "${_import_definition}"
        VERBATIM)
    add_custom_target("${_target}_generate" DEPENDS "${_import_archive}")
    add_library(${_target} STATIC IMPORTED GLOBAL)
    set_target_properties(${_target} PROPERTIES
        IMPORTED_LOCATION "${_import_archive}")
    add_dependencies(${_target} "${_target}_generate")
endfunction()

function(ps4_add_idl_registry _target)
    cmake_parse_arguments(_idl "" "" "SOURCES" ${ARGN})
    set(_idl_inputs)
    foreach(_idl_include IN LISTS LIBERNT_SDK_INCLUDE_DIRS)
        list(APPEND _idl_inputs "-I${_idl_include}" "-L${_idl_include}")
    endforeach()
    if(LIBERNT_SDK_ARCH STREQUAL "amd64")
        set(_idl_arch -m64 --win64 -b amd64-x-y)
        set(_idl_rc_target --target=pe-x86-64)
    else()
        set(_idl_arch -m32 --win32 -b i386-x-y)
        set(_idl_rc_target --target=pe-i386)
    endif()
    foreach(_idl_file IN LISTS _idl_SOURCES)
        get_filename_component(_idl_name "${_idl_file}" NAME_WE)
        set(_idl_res "${CMAKE_CURRENT_BINARY_DIR}/${_idl_name}_r.res")
        set(_idl_obj "${CMAKE_CURRENT_BINARY_DIR}/${_idl_name}_r.o")
        add_custom_command(
            OUTPUT "${_idl_res}"
            COMMAND "${LIBERNT_SDK_WIDL}"
                ${_idl_inputs}
                -D__LIBERNT__
                -D__REACTOS__
                -DDBG=0
                -DWINVER=0x0A00
                -D_WIN32_IE=0x0A00
                -D_WIN32_WINNT=0x0A00
                -D_WIN32_WINDOWS=0x0A00
                -DMINGW_HAS_SECURE_API=1
                -DDXGKDDI_INTERFACE_VERSION=0x11007
                -DDLL_EXPORT_VERSION=0x0A00
                ${_idl_arch}
                -nostdinc
                -Oicf
                -r
                -o "${_idl_res}"
                "${CMAKE_CURRENT_SOURCE_DIR}/${_idl_file}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${_idl_file}"
            VERBATIM)
        add_custom_command(
            OUTPUT "${_idl_obj}"
            COMMAND "${CMAKE_RC_COMPILER}"
                "${_idl_rc_target}"
                -O coff
                -i "${_idl_res}"
                -o "${_idl_obj}"
            DEPENDS "${_idl_res}"
            VERBATIM)
        set_source_files_properties("${_idl_obj}" PROPERTIES
            GENERATED TRUE
            EXTERNAL_OBJECT TRUE)
        target_sources(${_target} PRIVATE "${_idl_obj}")
    endforeach()
endfunction()

# SPDX-License-Identifier: GPL-3.0-or-later
#
# Add the packaged PS4 user-mode PE files to the LiberNT Code Integrity catalog.
# tools/ps4nt.py passes this file as CMAKE_PROJECT_REACTOS_INCLUDE, so CMake
# reads it inside project(), before sdk/cmake/ci.cmake collects the property.

if(PS4OPENNT_CI_SYSTEM_FILES)
    set_property(GLOBAL APPEND PROPERTY CI_SYSTEM_FILES
        ${PS4OPENNT_CI_SYSTEM_FILES})
endif()

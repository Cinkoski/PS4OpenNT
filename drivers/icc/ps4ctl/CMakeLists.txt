# Copyright 2026 LiberNT Project
# SPDX-License-Identifier: GPL-3.0-or-later

add_executable(ps4ctl ps4ctl.c ps4ctl.rc)
set_module_type(ps4ctl win32cui UNICODE)
add_importlibs(ps4ctl advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET ps4ctl DESTINATION reactos/system32 FOR all)

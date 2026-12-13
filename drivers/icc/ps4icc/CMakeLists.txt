# Copyright 2026 LiberNT Project
# SPDX-License-Identifier: GPL-3.0-or-later

add_library(ps4icc MODULE ps4icc.c ps4icc.rc)
set_module_type(ps4icc kernelmodedriver)
target_link_libraries(ps4icc wdmguid)
add_importlibs(ps4icc ntoskrnl hal)
add_cd_file(TARGET ps4icc DESTINATION reactos/system32/drivers FOR all)

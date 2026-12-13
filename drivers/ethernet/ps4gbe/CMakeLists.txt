add_definitions(
    -DNDIS_MINIPORT_DRIVER
    -DNDIS630_MINIPORT=1)

add_library(ps4gbe MODULE
    ps4gbe.c
    ps4gbe.rc)

set_module_type(ps4gbe kernelmodedriver)
add_importlibs(ps4gbe ndis hal ntoskrnl)
add_cd_file(TARGET ps4gbe DESTINATION reactos/system32/drivers FOR all)

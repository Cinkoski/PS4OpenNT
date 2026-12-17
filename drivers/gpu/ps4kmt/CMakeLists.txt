add_library(ps4kmt STATIC ps4kmt.c ps4uvd_dxva.c ps4uvd_annexb.c)
add_dependencies(ps4kmt psdk)

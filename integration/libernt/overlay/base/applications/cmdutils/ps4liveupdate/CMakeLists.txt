add_executable(ps4liveupdate ps4liveupdate.c)
set_module_type(ps4liveupdate win32cui)
add_importlibs(ps4liveupdate advapi32 kernel32 msvcrt)

# CMake support

| File | Purpose |
| --- | --- |
| [`Ps4OpenNT.cmake`](Ps4OpenNT.cmake) | Helpers that component `CMakeLists.txt` files use, such as `ps4_add_kernel_driver` |
| [`Ps4OpenNTBootstrap.cmake`](Ps4OpenNTBootstrap.cmake) | Shared setup for standalone component builds |
| [`LiberNTSdkConfig.cmake`](LiberNTSdkConfig.cmake) | CMake package file of the exported LiberNT SDK |
| [`toolchains/libernt.cmake`](toolchains/libernt.cmake) | Cross-compilation toolchain |

Configure a component with `-DLIBERNT_SDK_ROOT=<repository>/out/libernt-sdk/<arch>`; see [standalone components](../docs/libernt-ps4-integration.md#standalone-components).

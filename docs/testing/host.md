# Host tests

## PS4 LiberNT tests

The host-test directories are copied into LiberNT's `submodules/host-tests/` by the build script. Configure with the normal build and run the relevant CTest targets from the output directory:

Run the selected PS4-native host suite against the integrated checkout:

```sh
./tools/test-libernt-ps4-host.sh <integrated-LiberNT-checkout>
```

Use the narrowest regex first. Shader and ISA tests must run after any `dxbc_gcn`, `glsl_gcn`, packet, register or command-generation change. Memory tests must run after changes to WDDM, GPUVA, GART, SDMA or VidMm.

## LAN tool Python tests

```sh
cd tests/hardware/ps4-lan
python3 -m unittest -v \
  test-deploy-system.py \
  test-deploy-live-system.py \
  vidmm-animation-probe-test.py \
  vidmm-run-test.py \
  check-vidmm-sdma-ram-test.py
```

The deployment tests use temporary directories and mocked devices. They do not write a real disk.


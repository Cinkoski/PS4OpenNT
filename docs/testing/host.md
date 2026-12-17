# Host tests

## PS4 LiberNT tests

The host-test directories are copied into LiberNT's `submodules/host-tests/` by the build script. Configure with the normal build and run the relevant CTest targets from the output directory:

Run the selected PS4-native host suite against the integrated checkout:

```sh
./tools/test-libernt-ps4-host.sh <integrated-LiberNT-checkout>
```

Use the narrowest regex first. Shader and ISA tests must run after any `dxbc_gcn`, `glsl_gcn`, packet, register or command-generation change. Memory tests must run after changes to WDDM, GPUVA, GART, SDMA or VidMm.

The final AMD64/WoW64 GPU artifact set is hashed and checked as one LiberNT
package. Stage the expected layout below one package root, then write and verify
the manifest:

```sh
./tools/ps4gpu-package-manifest.py write \
  --model 9923 \
  --amd64-build <LiberNT-output> \
  --i386-build <LiberNT-output/_wow64_i386> \
  --firmware-root <external-firmware-directory> \
  --firmware <external-firmware-directory>/<file> \
  --require-firmware \
  --output <package-root>/manifest.json

./tools/ps4gpu-package-manifest.py verify \
  --manifest <package-root>/manifest.json \
  --package-root <package-root>
```

The verifier rejects missing artifacts, size changes and hash mismatches. It
does not prove hardware behavior; console qualification remains a separate
gate.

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


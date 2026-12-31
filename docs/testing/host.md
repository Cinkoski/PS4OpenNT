# Host tests

The `Tests` workflow in `.github/workflows/tests.yml` runs on every pull
request and on `main`. It runs the host suite, the boot stub build and unit
tests, and the LAN and deploy tool Python tests. The commands below reproduce a
failure locally.

## PS4 OpenNT tests

The host-test sources stay in `tests/host/`. A symlinked source view maps them
to the historical LiberNT paths expected by existing source-level tests:

```sh
./tools/prepare-ps4-test-view.py \
  --base-tree <residual-LiberNT-checkout> \
  --output out/host-test-view
```

Run the selected PS4-native host suite against that view:

```sh
./tools/test-libernt-ps4-host.sh out/host-test-view
```

Use the narrowest regex first. Shader and ISA tests must run after any `dxbc_gcn`, `glsl_gcn`, packet, register or command-generation change. Memory tests must run after changes to WDDM, GPUVA, GART, SDMA or VidMm.

`ps4d3d11.gcn2_semantics` executes compiler-emitted GFX7/Liverpool machine code
in a strict 64-lane host model and compares ALU, control flow, interpolation,
texture, buffer, LDS and atomic results with independent reference values.
`ps4d3d11.tessellation` runs FXC vertex, hull and domain shaders in sequence in the
same model. It compares every DWORD of the tessellation rings and the exports of the
domain shader with a CPU model. `ps4d3d11.tess_draw` runs the draw path of the user-mode
driver and checks the tessellation records with the validation of the miniport.
`ps4d3d9.constants` runs the constant upload, flush and lock paths of the D3D9 driver
against a GPU model that runs each batch as late as it may, and compares the constants
and vertices that each queued draw reads.
`ps4d3d11.linkage_runtime` runs the class linkage of the patched LiberNT `d3d11.dll` with a
recording driver.
`ps4ogl.glsl_gcn_semantics` applies the same execution model to linked GLSL
vertex and fragment shaders.
`ps4d3d11.dxbc_gcn` remains an additional `llvm-mc` encoding round-trip test;
it is not a semantic or hardware-conformance claim. The host semantic model
rejects paths outside its explicit ISA/resource model; it does not claim 100%
GCN2 silicon coverage or replace PS4 execution qualification.

The final AMD64/WoW64 GPU artifact set is hashed from the standalone component
and staged-package manifests:

```sh
./tools/ps4gpu-package-manifest.py write \
  --model 9923 \
  --components-manifest out/components/manifest.json \
  --package-root out/package \
  --firmware-root <external-firmware-directory> \
  --firmware <external-firmware-directory>/<file> \
  --require-firmware \
  --output out/package/gpu-manifest.json

./tools/ps4gpu-package-manifest.py verify \
  --manifest out/package/gpu-manifest.json \
  --package-root out/package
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
  test-add-ssh.py \
  test-gpu-session.py \
  test-gpu-agent.py \
  vidmm-animation-probe-test.py \
  vidmm-run-test.py \
  check-vidmm-sdma-ram-test.py
```

The deployment tests use temporary directories and mocked devices. They do not write a real disk.

For an approved one-warmboot driver update, use
`deploy-live-system.py update --reboot`; kernel, HAL or FAT boot changes are
refused by that path and remain offline deployment cases.


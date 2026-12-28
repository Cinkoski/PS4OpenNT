# Emulator and stub tests

The stub source lives in `boot/uefi`; tests live in `tests/emulator`. For a clean test copy:

```sh
mkdir -p out/boot-tests
cp -a boot/uefi/. out/boot-tests/
cp -a tests/emulator out/boot-tests/test
ISO=/path/to/libernt-boot-input \
  make -C out/boot-tests unit -j"$(nproc)"
```

The default unit command uses ASan/UBSan. If the local ASan runtime crashes at process teardown, run the same logic with UBSan only:

```sh
UNIT_SANITIZERS=-fsanitize=undefined \
ISO=/path/to/libernt-boot-input \
  make -C out/boot-tests unit -j1
```

QEMU tests additionally require QEMU, KVM where available, `cpio`, `xz`, and screen capture support:

```sh
make -C out/boot-tests test -j"$(nproc)"
```

The warm restart has its own targets. They need no ISO and also run without KVM:

```sh
for t in test-warmboot test-warmboot-usb test-warmboot-corrupt test-warmboot-scatter; do
  make -C out/boot-tests "$t" || break
done
```

The PS4-specific hardware probes are separated from QEMU. A successful emulator run does not qualify a real PS4 display, bridge, audio or warmboot path.


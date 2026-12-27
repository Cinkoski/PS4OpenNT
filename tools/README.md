# Tools

Run these from the repository root. Python scripts accept `--help` where they take arguments.

| Script | Purpose |
| --- | --- |
| `ps4nt.py` | Main entry point: build drivers or a whole system and deploy them; see [build and deploy](../docs/build-and-deploy.md) |
| `prepare-libernt-sdk.py` | Build and export the SDK from a clean pinned LiberNT checkout |
| `export-libernt-sdk.py` | Stage an SDK from an existing LiberNT build tree |
| `build-ps4-components.py` | Build the components listed in `package/components.json` |
| `package-ps4-components.py` | Stage built artifacts under `out/package/` |
| `package-ps4-gpu-driver.py` | Create the Windows PnP GPU driver payload |
| `ps4gpu-package-manifest.py` | Write and verify the GPU artifact hash manifest |
| `build-libernt-ps4.sh` | Prepare the patched residual LiberNT source tree |
| `calculate-ntfs-image-size.py` | NTFS partition sizing used by the boot bundle scripts |
| `filter-libernt-patch.py` | Strip or check patch hunks for extracted modules |
| `audit-libernt-patch.py` | Regenerate the patch ownership audit |
| `audit-standalone-boundary.py` | Check the separation between components and the SDK |
| `check-libernt-latest.py` | Reject stale integration targets in a LiberNT tree |
| `prepare-ps4-test-view.py` | Create the symlinked source view for host tests |
| `test-libernt-ps4-host.sh` | Build and run the host suite against that view |

`ps4nt.py deploy-*` writes to disks. Further deployment scripts for a console or disk, their tests and the catalog helper are in [`deploy/`](deploy/); read the [hardware procedure](../docs/testing/hardware.md) first.

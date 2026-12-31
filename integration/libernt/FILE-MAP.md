# LiberNT file map

`integration/libernt/residual-source-map.tsv` is the only source injection
used while preparing the residual LiberNT base. Each entry is:

```text
PS4OpenNT source path<TAB>LiberNT residual destination path
```

It contains only the PS4 SDK namespace and the NTOS restart handoff. Normal
drivers, UMDs, runtime shims, tools and tests are not listed.

`package/components.json` is the binary integration manifest. Its source
directories are configured directly, and its artifacts are staged into a
package by `tools/package-ps4-components.py`.

`extracted-modules.tsv` is the set of patch paths that must no longer contain
diff hunks because their complete replacement sources live in PS4OpenNT.
`tools/filter-libernt-patch.py --check` enforces that rule.

`001-libernt-ps4.patch` is therefore a residual shared-system patch, not an
application patch for PS4 components. `patch-audit.tsv` classifies every
remaining file and `SDK-BOUNDARY.md` records the retention policy. DWM and
Win32k/GDI are consumed unchanged from LiberNT and must not appear in the
patch. PS4 UMD loading, capabilities and shader metadata are not patched into
the LiberNT D3D runtimes. The one change to a D3D runtime is
`009-libernt-d3d11-class-linkage.patch`, which has nothing PS4-specific.

`001-libernt-ps4.patch` and the patches below are the only supported
LiberNT patches. The full system build (`tools/ps4nt.py build-system`) adds the packaged PS4 user-mode PE files
to the Code Integrity catalog through `cmake/ps4-ci-catalog.cmake`, without
modifying LiberNT; this is required for those components to load from the
resulting image. DWM, Win32k and GDI patches are not part of the supported PS4
integration stack.

`006-libernt-ntfs-cache-writeback.patch` writes back all held NTFS metadata on
each lazy writer tick instead of an eighth of it. It narrows, but does not
close, the window in which a power cut leaves folders corrupt. Remove it when
the pinned `ntfslib_new` orders or journals its metadata writes.

`007-libernt-ntfs-index-rollback.patch` backports the directory index change of
upstream commit 95016e3ce6f6 so that a failed insertion on a full volume keeps
existing names. Remove it once the pin contains that commit.

`008-libernt-advapi32-timezone-years.patch` exports
`GetDynamicTimeZoneInformationEffectiveYears` from `advapi32.dll`, which IL2CPP
games import. It backports LiberNT commit e1ae5f19c0de. Remove it once the pin
contains that commit.

`009-libernt-d3d11-class-linkage.patch` adds Direct3D 11 class linkage to
`d3d11.dll`, which refused such shaders before they reached a driver. A
standalone module cannot replace it, because the runtime owns shader creation
and `SetShader`. LiberNT has no equivalent; remove the patch once it does.

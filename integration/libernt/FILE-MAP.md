# LiberNT file map

`integration/libernt/residual-source-map.tsv` is the only source injection
used while preparing the residual LiberNT base. Each entry is:

```text
PS4OpenNT source path<TAB>LiberNT residual destination path
```

It contains only the PS4 SDK namespace, the software-volume contract and the
NTOS restart handoff. Normal drivers, UMDs, runtime shims, tools and tests are
not listed.

`package/components.json` is the binary integration manifest. Its source
directories are configured directly, and its artifacts are staged into a
package by `tools/package-ps4-components.py`.

`extracted-modules.tsv` is the set of patch paths that must no longer contain
diff hunks because their complete replacement sources live in PS4OpenNT.
`tools/filter-libernt-patch.py --check` enforces that rule.

`001-libernt-ps4.patch` is therefore a residual shared-system patch, not an
application patch for PS4 components. `patch-audit.tsv` classifies every
remaining file and `SDK-BOUNDARY.md` records the retention policy. Its
graphics changes are retained only as generic DWM or Win32k WDDM bug fixes;
PS4 UMD loading, capabilities and shader metadata are not patched into the
LiberNT D3D runtimes.

`005-libernt-ps4-ci-catalog.patch` is the only other supported LiberNT patch.
It lets the full base-image build add the packaged PS4 user-mode PE files to
the Code Integrity catalog; it is required for those components to load from
the resulting image. Win32k composition and GDI tuning patches are not part
of the supported PS4 integration stack.

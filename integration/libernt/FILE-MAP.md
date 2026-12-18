# LiberNT file map

`integration/libernt/residual-source-map.tsv` is the only source injection
used while preparing the residual LiberNT base. Each entry is:

```text
PS4OpenNT source path<TAB>LiberNT residual destination path
```

It contains only the PS4 SDK namespace, the software-volume contract, the
D3D9 loader bridge and the NTOS restart handoff. Normal drivers, UMDs, tools
and tests are not listed.

`package/components.json` is the binary integration manifest. Its source
directories are configured directly, and its artifacts are staged into a
package by `tools/package-ps4-components.py`.

`extracted-modules.tsv` is the set of patch paths that must no longer contain
diff hunks because their complete replacement sources live in PS4OpenNT.
`tools/filter-libernt-patch.py --check` enforces that rule.

`001-libernt-ps4.patch` is therefore a residual shared-system patch, not an
application patch for PS4 components. `patch-audit.tsv` classifies every
remaining file and `SDK-BOUNDARY.md` records the retention policy.

# LiberNT file map

`source-map.tsv` is the machine-readable source map. Each line is:

```text
PS4OpenNT source path<TAB>LiberNT destination path
```

The build script removes a destination only after the exported source exists, then copies the source into place. New integration files not represented as mapped component trees are copied from `overlay/`.

`001-libernt-ps4.patch` contains only existing LiberNT files that still need a
system-owned, public-contract, or registration change. PS4-owned driver
libraries, private ABIs, UVD backends, documentation, and diagnostics are
source-mapped instead. `patch-audit.tsv` classifies every remaining file and
`PATCH-BOUNDARY.md` records the policy for retaining it.

If an added PS4 component becomes self-contained, remove it from the patch and
add an explicit source-map entry rather than maintaining both copies.

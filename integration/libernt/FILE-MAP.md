# LiberNT file map

`source-map.tsv` is the machine-readable source map. Each line is:

```text
PS4OpenNT source path<TAB>LiberNT destination path
```

The build script removes a destination only after the exported source exists, then copies the source into place. New integration files not represented as mapped component trees are copied from `overlay/`.

`001-libernt-ps4.patch` contains modifications to existing LiberNT files: parent CMake registration, shared drivers, WDDM/DWM/graphics/audio/video, INF/image integration and required tests. If an added PS4 component later becomes self-contained, remove it from the patch and add an explicit source-map entry rather than maintaining both copies.

# Package manifest

[`components.json`](components.json) is the source of truth for builds and packaging. Each entry has:

| Field | Meaning |
| --- | --- |
| `id` | Name passed to `--component` |
| `source` | Module directory, relative to the repository root |
| `architectures` | `amd64`, `i386` or both |
| `artifacts` | Files the build produces |
| `install` | Target directory in the Windows image, or `null` if not installed |

Some entries have further fields, such as `cmake` for extra configure options.

[`tools/build-ps4-components.py`](../tools/build-ps4-components.py) builds the entries and [`tools/package-ps4-components.py`](../tools/package-ps4-components.py) stages them under `out/package/`.

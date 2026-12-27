# SPDX-License-Identifier: GPL-3.0-or-later
"""Read and edit Windows registry hive files.

The image tools use this where hivexsh is not available. Keys are named by the
offset of their cell; key("") is the root key. Edits do not touch timestamps, so
the same edits of the same hive always give the same file.
"""

from __future__ import annotations

import struct
from bisect import bisect_left


BLOCK = 4096
BIN_HEADER = 32
NONE = 0xFFFFFFFF
# A larger leaf no longer fits the size LiberNT and Windows use.
LEAF_MAX = 1012
# Hives since version 1.4 split larger values into segments.
SEGMENT = 16344
KEY_COMPRESSED = 0x20
VALUE_COMPRESSED = 0x01
INLINE = 0x80000000

REG_SZ = 1
REG_BINARY = 3

Value = tuple[str, int, bytes]


class RegfError(ValueError):
    """The hive is damaged or uses something this editor cannot handle."""


def _upcase(char: str) -> str:
    # Letters without a one-to-one mapping stay as they are, as in Windows.
    upper = char.upper()
    return upper if len(upper) == 1 and upper.lower() == char else char


def _units(name: str) -> tuple[int, ...]:
    """Return the upper-case UTF-16 units that names are compared by."""
    data = "".join(map(_upcase, name)).encode("utf-16-le", "surrogatepass")
    return struct.unpack(f"<{len(data) // 2}H", data)


def _hash(name: str) -> int:
    result = 0
    for unit in _units(name):
        result = (result * 37 + unit) & 0xFFFFFFFF
    return result


def _hint(name: str) -> int:
    """Return the first four characters, or 0 to force a full comparison."""
    try:
        return int.from_bytes(name[:4].encode("latin-1"), "little")
    except UnicodeEncodeError:
        return 0


def _encode_name(name: str) -> tuple[bytes, bool]:
    try:
        return name.encode("latin-1"), True
    except UnicodeEncodeError:
        return name.encode("utf-16-le", "surrogatepass"), False


def _decode_name(data: bytes, compressed: bool) -> str:
    if compressed:
        return data.decode("latin-1")
    return data.decode("utf-16-le", "surrogatepass")


class Hive:
    def __init__(self, data: bytes) -> None:
        if len(data) < BLOCK or data[:4] != b"regf":
            raise RegfError("not a registry hive")
        self._data = bytearray(data)
        if self._get("I", 508) != self._checksum():
            raise RegfError("wrong base block checksum")
        if self._get("I", 4) != self._get("I", 8):
            raise RegfError("the hive is dirty; its log was not applied")
        if self._get("I", 20) != 1:
            raise RegfError("unsupported hive version")
        self._minor = self._get("I", 24)
        end = BLOCK + self._get("I", 40)
        if end % BLOCK or not BLOCK < end <= len(data):
            raise RegfError("wrong hive size")
        del self._data[end:]
        self._used: dict[int, int] = {}
        self._free: dict[int, int] = {}
        self._scan()
        self.root = self._get("I", 36)
        self._key(self.root)

    # Raw access. Every offset but those of the base block is relative to the
    # first bin, as in the file, and names the data after the cell size.

    def _get(self, kind: str, position: int) -> int:
        return struct.unpack_from("<" + kind, self._data, position)[0]

    def _put(self, kind: str, position: int, value: int) -> None:
        struct.pack_into("<" + kind, self._data, position, value)

    def _checksum(self) -> int:
        result = 0
        for value in struct.unpack_from("<127I", self._data):
            result ^= value
        return {0: 1, 0xFFFFFFFF: 0xFFFFFFFE}.get(result, result)

    def _scan(self) -> None:
        position = BLOCK
        while position < len(self._data):
            size = self._get("I", position + 8)
            if (
                self._data[position:position + 4] != b"hbin"
                or self._get("I", position + 4) != position - BLOCK
                or not size
                or size % BLOCK
                or position + size > len(self._data)
            ):
                raise RegfError(f"damaged bin at {position:#x}")
            end = position + size
            position += BIN_HEADER
            while position < end:
                size = self._get("i", position)
                if not size or size % 8 or position + abs(size) > end:
                    raise RegfError(f"damaged cell at {position:#x}")
                cells = self._used if size < 0 else self._free
                cells[position - BLOCK] = abs(size)
                position += abs(size)

    def _cell(self, offset: int, needed: int, signature: bytes = b"") -> int:
        """Return the file position of a cell's data after checking it."""
        if self._used.get(offset, 0) < needed + 4:
            raise RegfError(f"damaged reference to cell {offset:#x}")
        position = BLOCK + offset + 4
        if not self._data.startswith(signature, position):
            raise RegfError(f"cell {offset:#x} is not {signature!r}")
        return position

    def _bytes(self, offset: int, size: int) -> bytes:
        position = self._cell(offset, size)
        return bytes(self._data[position:position + size])

    def _add_free(self, offset: int, size: int) -> None:
        # Bin headers lie between bins, so this never joins two of them.
        size += self._free.pop(offset + size, 0)
        for before, length in self._free.items():
            if before + length == offset:
                offset, size = before, length + size
                break
        self._free[offset] = size
        self._put("i", BLOCK + offset, size)

    def _release(self, offset: int) -> None:
        self._cell(offset, 0)
        self._add_free(offset, self._used.pop(offset))

    def _add_bin(self, needed: int) -> int:
        offset = len(self._data) - BLOCK
        size = -(-(needed + BIN_HEADER) // BLOCK) * BLOCK
        self._data += struct.pack("<4sII", b"hbin", offset, size).ljust(size, b"\0")
        self._put("I", 40, offset + size)
        self._free[offset + BIN_HEADER] = size - BIN_HEADER
        return offset + BIN_HEADER

    def _allocate(self, content: bytes) -> int:
        size = (len(content) + 4 + 7) // 8 * 8
        offset = next(
            (cell for cell, free in self._free.items() if free >= size), None
        )
        if offset is None:
            offset = self._add_bin(size)
        rest = self._free.pop(offset) - size
        if rest:
            self._free[offset + size] = rest
            self._put("i", BLOCK + offset + size, rest)
        self._used[offset] = size
        self._data[BLOCK + offset:BLOCK + offset + size] = (
            struct.pack("<i", -size) + content
        ).ljust(size, b"\0")
        return offset

    # Keys.

    def _key(self, key: int) -> int:
        position = self._cell(key, 76, b"nk")
        self._cell(key, 76 + self._get("H", position + 72))
        return position

    def name(self, key: int) -> str:
        position = self._key(key)
        size = self._get("H", position + 72)
        return _decode_name(
            bytes(self._data[position + 76:position + 76 + size]),
            bool(self._get("H", position + 2) & KEY_COMPRESSED),
        )

    def _read_list(self, offset: int) -> tuple[bytes, list[tuple[int, int]]]:
        """Return the signature and the (cell, hash or hint) pairs of a list."""
        position = self._cell(offset, 4)
        signature = bytes(self._data[position:position + 2])
        count = self._get("H", position + 2)
        if signature in (b"lf", b"lh"):
            data = self._bytes(offset, 4 + 8 * count)
            return signature, list(struct.iter_unpack("<II", data[4:]))
        if signature in (b"li", b"ri"):
            data = self._bytes(offset, 4 + 4 * count)
            return signature, [
                (cell, 0) for (cell,) in struct.iter_unpack("<I", data[4:])
            ]
        raise RegfError(f"unknown subkey list at cell {offset:#x}")

    def _write_list(self, signature: bytes, entries: list[tuple[int, int]]) -> int:
        content = struct.pack("<2sH", signature, len(entries))
        for cell, extra in entries:
            content += struct.pack("<I", cell)
            if signature in (b"lf", b"lh"):
                content += struct.pack("<I", extra)
        return self._allocate(content)

    def _leaves(self, key: int) -> list[tuple[int, bytes, list[tuple[int, int]]]]:
        """Return (cell, signature, entries) of each leaf below a key."""
        position = self._key(key)
        count = self._get("I", position + 20)
        if not count:
            return []
        offset = self._get("I", position + 28)
        signature, entries = self._read_list(offset)
        if signature == b"ri":
            leaves = [(cell, *self._read_list(cell)) for cell, _ in entries]
        else:
            leaves = [(offset, signature, entries)]
        if any(leaf[1] == b"ri" for leaf in leaves):
            raise RegfError(f"nested subkey index below cell {key:#x}")
        if sum(len(leaf[2]) for leaf in leaves) != count:
            raise RegfError(f"wrong subkey count in cell {key:#x}")
        return leaves

    def subkeys(self, key: int) -> list[int]:
        return [cell for leaf in self._leaves(key) for cell, _ in leaf[2]]

    def child(self, key: int, name: str) -> int | None:
        wanted = _units(name)
        for cell in self.subkeys(key):
            if _units(self.name(cell)) == wanted:
                return cell
        return None

    def key(self, path: str, start: int | None = None) -> int:
        """Find a key by its path below start, or below the root key."""
        key = self.root if start is None else start
        for part in filter(None, path.split("\\")):
            child = self.child(key, part)
            if child is None:
                raise KeyError(f"no registry key {part!r} in {path!r}")
            key = child
        return key

    def add_key(self, parent: int, name: str) -> int:
        """Add an empty key that shares the security of its parent."""
        if not name or "\\" in name or "\0" in name or len(_units(name)) > 255:
            raise ValueError(f"invalid key name {name!r}")
        if self.child(parent, name) is not None:
            raise ValueError(f"key {name!r} already exists")
        position = self._key(parent)
        security = self._get("I", position + 44)
        links = self._cell(security, 20, b"sk") + 12
        encoded, compressed = _encode_name(name)
        cell = self._allocate(
            struct.pack(
                "<2sHQ15IHH",
                b"nk",
                KEY_COMPRESSED if compressed else 0,
                self._get("Q", position + 4),
                0,                  # access bits
                parent,
                0, 0, NONE, NONE,   # stable and volatile subkeys
                0, NONE,            # values
                security,
                NONE,               # class
                0, 0, 0, 0,         # longest names and data below this key
                0,
                len(encoded),
                0,
            )
            + encoded
        )
        self._put("I", links, self._get("I", links) + 1)
        self._link(parent, cell, name)

        position = self._key(parent)
        self._put("I", position + 20, self._get("I", position + 20) + 1)
        # The upper half of this field holds flags.
        longest = max(self._get("H", position + 52), 2 * len(_units(name)))
        self._put("H", position + 52, longest)
        return cell

    def _link(self, parent: int, cell: int, name: str) -> None:
        """Insert a key into the sorted subkey lists of its parent."""
        leaves = self._leaves(parent)
        indexed = bool(leaves) and leaves[0][0] != self._get(
            "I", self._key(parent) + 28
        )
        if not leaves:
            signature = (
                b"lh" if self._minor >= 5 else b"lf" if self._minor >= 3 else b"li"
            )
            leaves = [(NONE, signature, [])]
        units = _units(name)
        # The first leaf that ends behind the name, or else the last one.
        index = next(
            (
                number
                for number, leaf in enumerate(leaves)
                if leaf[2] and _units(self.name(leaf[2][-1][0])) > units
            ),
            len(leaves) - 1,
        )
        old, signature, entries = leaves[index]
        place = bisect_left(
            entries, units, key=lambda entry: _units(self.name(entry[0]))
        )
        extra = {b"lh": _hash, b"lf": _hint}.get(signature, lambda _: 0)(name)
        entries.insert(place, (cell, extra))

        if old != NONE:
            self._release(old)
        half = len(entries) // 2 if len(entries) > LEAF_MAX else len(entries)
        new = [
            (self._write_list(signature, part), 0)
            for part in (entries[:half], entries[half:])
            if part
        ]
        cells = [(leaf[0], 0) for leaf in leaves]
        cells[index:index + 1] = new

        reference = self._key(parent) + 28
        if indexed:
            self._release(self._get("I", reference))
        if indexed or len(cells) > 1:
            self._put("I", reference, self._write_list(b"ri", cells))
        else:
            self._put("I", reference, cells[0][0])

    # Values.

    def _value_cells(self, key: int) -> list[int]:
        position = self._key(key)
        count = self._get("I", position + 36)
        if not count:
            return []
        data = self._bytes(self._get("I", position + 40), 4 * count)
        return list(struct.unpack(f"<{count}I", data))

    def _value_name(self, cell: int) -> str:
        position = self._cell(cell, 20, b"vk")
        size = self._get("H", position + 2)
        return _decode_name(
            self._bytes(cell, 20 + size)[20:],
            bool(self._get("H", position + 16) & VALUE_COMPRESSED),
        )

    def _segments(self, offset: int) -> tuple[int, list[int]]:
        """Return the list cell and the segment cells of a large value."""
        position = self._cell(offset, 8, b"db")
        count = self._get("H", position + 2)
        cells = self._get("I", position + 4)
        return cells, list(struct.unpack(f"<{count}I", self._bytes(cells, 4 * count)))

    def _is_big(self, size: int) -> bool:
        return self._minor >= 4 and size > SEGMENT

    def _value_data(self, cell: int) -> bytes:
        position = self._cell(cell, 20, b"vk")
        size = self._get("I", position + 4)
        if size & INLINE:
            size &= ~INLINE
            if size > 4:
                raise RegfError(f"damaged value at cell {cell:#x}")
            return bytes(self._data[position + 8:position + 8 + size])
        if not size:
            return b""
        offset = self._get("I", position + 8)
        if not self._is_big(size):
            return self._bytes(offset, size)
        data = b""
        for segment in self._segments(offset)[1]:
            data += self._bytes(segment, min(SEGMENT, size - len(data)))
        if len(data) != size:
            raise RegfError(f"damaged value at cell {cell:#x}")
        return data

    def values(self, key: int) -> list[Value]:
        """Return (name, type, data) of each value; the default has no name."""
        return [
            (
                self._value_name(cell),
                self._get("I", self._cell(cell, 20, b"vk") + 12),
                self._value_data(cell),
            )
            for cell in self._value_cells(key)
        ]

    def get_value(self, key: int, name: str) -> tuple[int, bytes]:
        wanted = _units(name)
        for found, kind, data in self.values(key):
            if _units(found) == wanted:
                return kind, data
        raise KeyError(f"no registry value {name!r} in {self.name(key)!r}")

    def _release_value(self, cell: int) -> None:
        position = self._cell(cell, 20, b"vk")
        size = self._get("I", position + 4)
        if size and not size & INLINE:
            offset = self._get("I", position + 8)
            if self._is_big(size):
                cells, segments = self._segments(offset)
                for segment in segments:
                    self._release(segment)
                self._release(cells)
            self._release(offset)
        self._release(cell)

    def set_values(self, key: int, values: list[Value]) -> None:
        """Replace all values of a key, as setval in hivexsh does."""
        names = [_units(name) for name, _, _ in values]
        if len(set(names)) != len(names):
            raise ValueError("a value is named twice")
        for name, _, data in values:
            if self._is_big(len(data)):
                raise ValueError(f"value {name!r} is too large to write")

        old = self._value_cells(key)
        for cell in old:
            self._release_value(cell)
        if old:
            self._release(self._get("I", self._key(key) + 40))

        cells = []
        for name, kind, data in values:
            encoded, compressed = _encode_name(name)
            size = len(data)
            if size <= 4:
                size |= INLINE
                offset = int.from_bytes(data, "little")
            else:
                offset = self._allocate(data)
            cells.append(self._allocate(
                struct.pack(
                    "<2sHIIIHH",
                    b"vk",
                    len(encoded),
                    size,
                    offset,
                    kind,
                    VALUE_COMPRESSED if compressed else 0,
                    0,
                )
                + encoded
            ))
        table = (
            self._allocate(struct.pack(f"<{len(cells)}I", *cells)) if cells else NONE
        )
        struct.pack_into("<II", self._data, self._key(key) + 36, len(cells), table)
        struct.pack_into(
            "<II",
            self._data,
            self._key(key) + 60,
            max((2 * len(name) for name in names), default=0),
            max((len(data) for _, _, data in values), default=0),
        )

    def save(self) -> bytes:
        """Return the hive file, marked as completely written."""
        sequence = (self._get("I", 4) + 1) & 0xFFFFFFFF
        self._put("I", 4, sequence)
        self._put("I", 8, sequence)
        self._put("I", 508, self._checksum())
        return bytes(self._data)


def string(text: str) -> bytes:
    """Return the data of a string value."""
    return (text + "\0").encode("utf-16-le")


def _script_value(text: str) -> tuple[int, bytes]:
    kind, _, rest = text.partition(":")
    if kind == "string":
        return REG_SZ, string(rest)
    if kind == "hex":
        number, separator, digits = rest.partition(":")
        if separator:
            return int(number, 0), bytes.fromhex(digits.replace(",", " "))
    raise ValueError(f"unsupported value {text!r}")


def apply_script(data: bytes, script: str) -> bytes:
    """Edit a hive with the hivexsh commands cd, add, setval and commit.

    Return the hive as of the last commit. Any other command, and any command
    that fails, raises an exception.
    """
    hive = Hive(data)
    path = [hive.root]
    result = None
    lines = iter(script.splitlines())
    for line in lines:
        command, _, argument = line.strip().partition(" ")
        argument = argument.strip()
        if not command or command.startswith("#"):
            continue
        if command == "cd" and argument:
            if argument.startswith("\\"):
                path = [hive.root]
            for part in filter(None, argument.split("\\")):
                if part == "..":
                    if len(path) == 1:
                        raise ValueError(f"no key above the root key: {line!r}")
                    path.pop()
                else:
                    path.append(hive.key(part, path[-1]))
        elif command == "add" and argument:
            hive.add_key(path[-1], argument)
        elif command == "setval":
            values = []
            for _ in range(int(argument)):
                name, value = next(lines, None), next(lines, None)
                if name is None or value is None:
                    raise ValueError("setval lacks a value")
                values.append(
                    ("" if name == "@" else name, *_script_value(value))
                )
            hive.set_values(path[-1], values)
        elif command == "commit" and not argument:
            result = hive.save()
        else:
            raise ValueError(f"unsupported hivexsh command {line!r}")
    if result is None:
        raise ValueError("the hivexsh script has no commit")
    return result

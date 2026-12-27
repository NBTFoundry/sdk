#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Read and write the original NBT's per-stage NVuc shader container."""

import argparse
import json
import shutil
from dataclasses import dataclass
from pathlib import Path
from struct import Struct


HEADER = Struct("<4sIHHIIIII")
ENTRY = Struct("<8I")
TARGET = 0x00500006
REVISION = 6
STAGES = {"vertex": 0x00020001, "fragment": 0x00020002}
CODE = 0x01
ZERO_WORDS = (0, 0, 0, 0, 0)
MAX_WORD = 0xFFFFFFFF


def aligned(size):
    return (size + 15) & ~15


def word(value):
    if type(value) is not int or not 0 <= value <= MAX_WORD:
        raise ValueError(f"expected an unsigned 32-bit integer, got {value!r}")
    return value


@dataclass
class Section:
    kind: int
    data: bytes
    words: tuple = ZERO_WORDS


@dataclass
class Shader:
    stage: str
    sections: list
    payload_order: list

    def layout(self):
        """Return file offsets by section type and the size of the whole object."""
        if self.stage not in STAGES or not 1 <= len(self.sections) <= 0xFFFF:
            raise ValueError("invalid shader stage or section count")
        sizes = {}
        for section in self.sections:
            if word(section.kind) in sizes:
                raise ValueError(f"duplicate section 0x{section.kind:x}")
            if len(section.words) != len(ZERO_WORDS):
                raise ValueError(f"section 0x{section.kind:x} requires five table words")
            for value in section.words:
                word(value)
            sizes[section.kind] = len(section.data)
        if not sizes.get(CODE) or sizes[CODE] % 4:
            raise ValueError("shader code must contain whole 32-bit words")
        stored = {kind for kind, size in sizes.items() if size}
        if len(self.payload_order) != len(stored) or set(self.payload_order) != stored:
            raise ValueError("payload_order must list each nonempty section exactly once")

        offsets = dict.fromkeys(sizes, 0)
        size = HEADER.size + ENTRY.size * len(self.sections)
        for kind in self.payload_order:
            offsets[kind] = size
            size += aligned(sizes[kind])
        return offsets, word(size)

    def to_bytes(self):
        offsets, size = self.layout()
        result = bytearray(size)
        HEADER.pack_into(result, 0, b"NVuc", 1, len(self.sections), REVISION,
                         TARGET, STAGES[self.stage], 0, size, 0)
        for index, section in enumerate(self.sections):
            offset = offsets[section.kind]
            ENTRY.pack_into(result, HEADER.size + ENTRY.size * index,
                            section.kind, len(section.data), offset, *section.words)
            if section.data:
                result[offset:offset + len(section.data)] = section.data
        return bytes(result)

    @classmethod
    def from_bytes(cls, data):
        if len(data) < HEADER.size:
            raise ValueError("truncated NVuc header")
        magic, version, count, revision, target, stage_code, reserved, size, tail = HEADER.unpack_from(data)
        if (magic, version, revision, target, reserved, tail) != (b"NVuc", 1, REVISION, TARGET, 0, 0):
            raise ValueError("unsupported original-NBT NVuc header")
        stage = next((name for name, code in STAGES.items() if code == stage_code), None)
        table_end = HEADER.size + ENTRY.size * count
        if stage is None or count == 0 or table_end > size or size != len(data):
            raise ValueError("invalid NVuc stage, section table or file size")

        entries = list(ENTRY.iter_unpack(data[HEADER.size:table_end]))
        stored = sorted((offset, length, kind) for kind, length, offset, *_ in entries if length)
        end = table_end
        for offset, length, kind in stored:
            padded_end = offset + aligned(length)
            if offset != end or padded_end > size or any(data[offset + length:padded_end]):
                raise ValueError(f"invalid offset, length or padding for section 0x{kind:x}")
            end = padded_end
        if end != size or any(offset for _, length, offset, *_ in entries if not length):
            raise ValueError("invalid empty section or trailing bytes")

        shader = cls(stage, [Section(kind, data[offset:offset + length], tuple(words))
                             for kind, length, offset, *words in entries],
                     [kind for _, _, kind in stored])
        shader.layout()
        return shader


def pack(manifest):
    spec = json.loads(manifest.read_text(encoding="utf-8"))
    entries = spec["sections"]
    sections = []
    for entry in entries:
        data = (manifest.parent / entry["file"]).read_bytes() if "file" in entry else b""
        if "size" in entry and word(entry["size"]) != len(data):
            raise ValueError(f"section 0x{word(entry['type']):x} changed size")
        sections.append(Section(word(entry["type"]), data, tuple(entry.get("words", ZERO_WORDS))))
    order = spec.get("payload_order", [section.kind for section in sections if section.data])
    shader = Shader(spec["stage"], sections, [word(kind) for kind in order])
    offsets, _ = shader.layout()
    for section, entry in zip(sections, entries):
        if "offset" in entry and word(entry["offset"]) != offsets[section.kind]:
            raise ValueError(f"section 0x{section.kind:x} moved")
    return shader.to_bytes()


def unpack(shader, directory):
    offsets, _ = shader.layout()
    directory.mkdir()
    try:
        entries = []
        for section in shader.sections:
            entry = {"type": section.kind, "words": list(section.words),
                     "size": len(section.data), "offset": offsets[section.kind]}
            if section.data:
                entry["file"] = f"section-{section.kind:02x}.bin"
                (directory / entry["file"]).write_bytes(section.data)
            entries.append(entry)
        spec = {"stage": shader.stage, "sections": entries, "payload_order": shader.payload_order}
        (directory / "shader.json").write_text(json.dumps(spec, indent=2) + "\n", encoding="utf-8")
    except OSError:
        shutil.rmtree(directory)
        raise


def write_new(path, data):
    destination = path.open("xb")
    try:
        with destination:
            destination.write(data)
    except OSError:
        path.unlink()
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    packing = commands.add_parser("pack", help="write an NVuc file from section data")
    packing.add_argument("manifest", type=Path)
    packing.add_argument("output", type=Path)
    unpacking = commands.add_parser("unpack", help="extract the section data and manifest")
    unpacking.add_argument("shader", type=Path)
    unpacking.add_argument("directory", type=Path, help="new directory for the section data")
    args = parser.parse_args()
    try:
        if args.command == "pack":
            write_new(args.output, pack(args.manifest))
        else:
            unpack(Shader.from_bytes(args.shader.read_bytes()), args.directory)
    except (OSError, KeyError, TypeError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()

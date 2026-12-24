#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Text catalogs in NBT Manager's languages and the C++ they become
(nbt/ui/text.hpp, docs/ui.md "Texts"):

    python3 tools/ui_text.py --catalog text --header src/texts.hpp \\
        --source src/texts.cpp --namespace myapp
    python3 tools/ui_text.py ... --check     # fail when the files are stale

A catalog is a folder with en.txt, fr.txt, de.txt, it.txt, es.txt, zh.txt
and ja.txt, and may have cs.txt, pl.txt, pt.txt (Portugal's), ru.txt, ko.txt
and zh-TW.txt: one `key = text` line per text; `#` starts a comment line.
en.txt defines the keys and their order; every other file has exactly the
same keys. A language without a file shows English (--all: it is an error).
Texts take `{1}` and `{2}`, filled with strings at run time
(nbt::ui::textf); a translation has the same placeholders as English.

A line `#@ max N` in en.txt limits the texts after it, in every language,
to N bytes of UTF-8 (where they appear: a phone page's texts 120; --max,
120 by default, until the first such line). A Chinese, Japanese or Korean
character takes three bytes, a Russian one two. The status line is not a
catalog text: NBT Manager takes 24 printable ASCII characters there.

The header declares `enum TextId { T_<KEY>, ..., kTextCount }`, the
catalog `extern const nbt::ui::Catalog <name>` and `tr(TextId)`, the text
in the language shown. The generated C++ is ASCII. After changing a Chinese,
Japanese or Korean text, regenerate the application's fonts
(tools/make_ui_fonts.py).
"""

import argparse
from pathlib import Path
import re
import sys

LANGUAGES = ("en", "fr", "de", "it", "es", "zh", "ja", "cs", "pl", "pt", "ru", "ko", "zh-TW")
# Added after applications had catalogs (SDK 0.27.0): a catalog may lack them.
OPTIONAL = ("cs", "pl", "pt", "ru", "ko", "zh-TW")
KEY = re.compile(r"^[a-z][a-z0-9_]*$")
PLACEHOLDER = re.compile(r"\{[^}]*\}")
LIMIT = re.compile(r"^#@\s*max\s+(\d+)\s*$")
TEXT_MAX = 120


class CatalogError(Exception):
    pass


def parse(path, default_max=TEXT_MAX):
    """The file's [(key, text, limit)], in order."""
    entries, seen, limit = [], set(), default_max
    for number, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        where = f"{path}:{number}"
        stripped = raw.strip()
        match = LIMIT.match(stripped)
        if match:
            limit = int(match.group(1))
            continue
        if not stripped or stripped.startswith("#"):
            continue
        key, sep, text = raw.partition(" = ")
        if not sep or not KEY.match(key):
            raise CatalogError(f"{where}: expected 'key = text'")
        text = text.rstrip()
        if key in seen:
            raise CatalogError(f"{where}: {key} appears twice")
        if not text or any(ord(c) < 0x20 or 0x7F <= ord(c) < 0xA0 for c in text):
            raise CatalogError(f"{where}: {key} is empty or has a control character")
        for placeholder in PLACEHOLDER.findall(text):
            if placeholder not in ("{1}", "{2}"):
                raise CatalogError(f"{where}: {key} has {placeholder}; only {{1}} and {{2}}")
        seen.add(key)
        entries.append((key, text, limit, where))
    return entries


def load(folder, default_max=TEXT_MAX, every=False):
    """({code: {key: text}}, keys in English order, {key: limit}); checks
    every file of the catalog. An OPTIONAL language without a file is left
    out, or an error with `every`."""
    folder = Path(folder)
    english = parse(folder / "en.txt", default_max)
    keys = [key for key, _, _, _ in english]
    limits = {key: limit for key, _, limit, _ in english}
    catalogs = {"en": {key: text for key, text, _, _ in english}}
    for key, text, limit, where in english:
        if len(text.encode("utf-8")) > limit:
            raise CatalogError(f"{where}: {key} is longer than {limit} bytes")
    for code in LANGUAGES[1:]:
        path = folder / f"{code}.txt"
        if not path.is_file():
            if code in OPTIONAL and not every:
                continue
            raise CatalogError(f"{path}: missing")
        entries = {key: (text, where) for key, text, _, where in parse(path, default_max)}
        missing = [key for key in keys if key not in entries]
        extra = [key for key in entries if key not in catalogs["en"]]
        if missing or extra:
            raise CatalogError(f"{path}: missing {missing}, unknown {extra}")
        for key in keys:
            text, where = entries[key]
            want = sorted(PLACEHOLDER.findall(catalogs["en"][key]))
            if sorted(PLACEHOLDER.findall(text)) != want:
                raise CatalogError(f"{where}: {key} needs the placeholders {want}")
            if len(text.encode("utf-8")) > limits[key]:
                raise CatalogError(f"{where}: {key} is longer than {limits[key]} bytes")
        catalogs[code] = {key: text for key, (text, _) in entries.items()}
    return catalogs, keys, limits


def c_string(text):
    out = []
    for byte in text.encode("utf-8"):
        char = chr(byte)
        if char in '"\\':
            out.append("\\" + char)
        elif 0x20 <= byte < 0x7F:
            out.append(char)
        else:
            out.append(f"\\{byte:03o}")
    return '"' + "".join(out) + '"'


def opening(namespace):
    return [f"namespace {part} {{" for part in namespace.split("::")]


def closing(namespace):
    return [f"}}  // namespace {part}" for part in reversed(namespace.split("::"))]


def header(args, keys, limits):
    guard = re.sub(r"[^A-Za-z0-9]", "_", args.guard or args.header.name).upper()
    lines = [
        "// SPDX-License-Identifier: MPL-2.0",
        f"/* Generated by tools/ui_text.py from {args.catalog_label}/en.txt: do not edit. */",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        '#include "nbt/ui/text.hpp"',
        "",
        *opening(args.namespace),
        "",
        "enum TextId {",
    ]
    for key in keys:
        note = f"  // at most {limits[key]} bytes" if limits[key] != args.max else ""
        lines.append(f"  {args.prefix}{key.upper()},{note}")
    lines += [
        "  kTextCount",
        "};",
        "",
        f"extern const ::nbt::ui::Catalog {args.name};",
        "",
        "/* The text in the language shown (nbt::ui::set_language). */",
        f"inline const char* {args.function}(TextId id) {{",
        f"  return ::nbt::ui::text({args.name}, static_cast<unsigned>(id));",
        "}",
        "",
        *closing(args.namespace),
        "",
        f"#endif  // {guard}",
        "",
    ]
    return "\n".join(lines)


def source(args, catalogs, keys):
    lines = [
        "// SPDX-License-Identifier: MPL-2.0",
        f"/* Generated by tools/ui_text.py from {args.catalog_label}/<code>.txt: do not edit.",
        " * One row per text, in the languages' order (nbt/ui/text.hpp). */",
        f'#include "{args.include}"',
        "",
        *opening(args.namespace),
        "namespace {",
        "",
        f"const char* const kRows[{max(len(keys), 1)} * {len(LANGUAGES)}] = {{",
    ]
    for key in keys:
        row = ", ".join(c_string(catalogs[code][key] if code in catalogs else "") for code in LANGUAGES)
        lines.append(f"    {row},  // {key}")
    if not keys:
        lines.append("    " + ", ".join('""' for _ in LANGUAGES) + ",")
    lines += [
        "};",
        "",
        "}  // namespace",
        "",
        f"const ::nbt::ui::Catalog {args.name} = {{kRows, {len(keys)}u}};",
        "",
        *closing(args.namespace),
        "",
    ]
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--catalog", type=Path, required=True, help="the folder of <code>.txt files")
    parser.add_argument("--header", type=Path, required=True)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--include", help="how the source includes the header (default: its name)")
    parser.add_argument("--namespace", required=True, help="C++ namespace, e.g. myapp or nbt::ui::kit")
    parser.add_argument("--name", default="kTexts", help="the Catalog's name (kTexts)")
    parser.add_argument("--function", default="tr", help="the accessor's name (tr)")
    parser.add_argument("--prefix", default="T_", help="the ids' prefix (T_)")
    parser.add_argument("--guard", help="the header's include guard")
    parser.add_argument("--max", type=int, default=TEXT_MAX, help="bytes per text before any #@ max (120)")
    parser.add_argument("--all", action="store_true", help="every language needs its file")
    parser.add_argument("--check", action="store_true", help="fail when the generated files are stale")
    args = parser.parse_args()
    args.include = args.include or args.header.name
    args.catalog_label = args.catalog.as_posix().rstrip("/")
    try:
        catalogs, keys, limits = load(args.catalog, args.max, args.all)
    except CatalogError as error:
        print(f"ui_text: {error}", file=sys.stderr)
        return 1
    outputs = {args.header: header(args, keys, limits), args.source: source(args, catalogs, keys)}
    stale = [path for path, text in outputs.items()
             if not path.is_file() or path.read_text(encoding="utf-8") != text]
    if args.check:
        for path in stale:
            print(f"ui_text: {path} is stale: run tools/ui_text.py", file=sys.stderr)
        return 1 if stale else 0
    for path in stale:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(outputs[path], encoding="utf-8")
        print(f"ui_text: wrote {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

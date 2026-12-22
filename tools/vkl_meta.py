#!/usr/bin/env python3
"""
@file vkl_meta.py
@brief Generates include/vkl/meta_generated.hpp from clang's AST.

Reads every public header through clang (-ast-dump=json), then writes
constexpr descriptions of:
  - every enum in namespace vke: enumerators by name, with their ///< docs;
  - every struct marked VKL_REFLECT: fields (member pointer, type as spelled,
    default initializer as written, doc).
The AST knows what the compiler knows, so the output can't drift from the code
the way a hand-written table does; --check fails when the file is stale.

Usage: python tools/vkl_meta.py --build build/clang-debug [--check]
"""

from __future__ import annotations

import argparse
import json
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Final

ROOT: Final[Path] = Path(__file__).resolve().parent.parent
OUT: Final[Path] = ROOT / "include" / "vkl" / "meta_generated.hpp"
SKIP: Final[frozenset[str]] = frozenset({"meta.hpp", "meta_generated.hpp"})

Node = dict[str, Any]


@dataclass
class EnumDesc:
    """One enum of namespace vke."""

    name: str
    doc: str
    header: str
    values: list[tuple[str, str]] = field(default_factory=list)   # (enumerator, doc)


@dataclass
class FieldDesc:
    """One field of a VKL_REFLECT struct."""

    name: str
    type: str
    default: str
    doc: str


@dataclass
class StructDesc:
    """One VKL_REFLECT struct."""

    name: str
    doc: str
    header: str
    fields: list[FieldDesc] = field(default_factory=list)


def compile_flags(build: Path) -> tuple[str, list[str]]:
    """
    @brief The compiler, include paths, defines and -std of a vkl source, from compile_commands.json.

    Any src/*.cpp entry has the full set (library includes + third-party SYSTEM
    paths); a unity build lists unity files, which carry the same flags.
    @param build Configured build folder.
    @return The compiler, and the flags to parse the headers exactly as the library build does.
    """
    entries: list[dict[str, str]] = json.loads((build / "compile_commands.json").read_text())
    entry = next(e for e in entries if "/src/" in e["file"] or "Unity/unity_" in e["file"])
    args: list[str] = shlex.split(entry["command"])
    flags: list[str] = []
    i = 0
    while i < len(args):
        if args[i] == "-isystem":   # two tokens: flag, then path
            flags += args[i:i + 2]
            i += 2
            continue
        if args[i].startswith(("-I", "-D", "-std")):
            flags.append(args[i])
        i += 1
    compiler: str = next((a for a in args if Path(a).name.startswith("clang++")), "")   # ccache may come first
    return compiler, flags


def dump(compiler: str, flags: list[str], tu: Path, name_filter: str) -> list[Node]:
    """
    @brief Runs clang's JSON AST dump, filtered to declarations named *name_filter*.

    The whole TU with the standard library is hundreds of MB; the filter keeps
    the namespaces we describe. The filtered output is several JSON documents
    in a row, so they are decoded one after another.
    @return The top-level nodes.
    """
    cmd: list[str] = ["clang++", *flags, "-x", "c++", "-fsyntax-only", "-fparse-all-comments",
                      "-Xclang", "-ast-dump=json", "-Xclang", f"-ast-dump-filter={name_filter}", str(tu)]
    # The build's own clang: its standard library is known to compile vkl. A GCC build falls back to the newest one
    versions: list[str] = [f"clang++-{n}" for n in range(30, 17, -1)]
    clang: str | None = next((c for c in (compiler, *versions, "clang++") if c and shutil.which(c)), None)
    if clang is None:
        sys.exit("vkl_meta: clang++ not found")
    cmd[0] = clang
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit(f"vkl_meta: clang failed:\n{result.stderr[:2000]}")
    text: str = result.stdout
    decoder = json.JSONDecoder()
    nodes: list[Node] = []
    pos: int = text.find("{")
    while pos >= 0:
        node, end = decoder.raw_decode(text, pos)   # one document, then look for the next '{'
        nodes.append(node)
        pos = text.find("{", end)
    return nodes


class Walker:
    """
    @brief Walks the dump in source order, keeping track of the current file.

    clang's JSON writes "file" only when it changes from the previous location,
    so the file of a node is the last one seen in document order.
    """

    def __init__(self) -> None:
        self.file: str = ""
        self.enums: dict[str, EnumDesc] = {}
        self.structs: dict[str, StructDesc] = {}

    def _track(self, node: Node) -> None:
        for where in (node.get("loc", {}), node.get("range", {}).get("begin", {}), node.get("range", {}).get("end", {})):
            if "file" in where:
                self.file = where["file"]
            elif "includedFrom" in where and "spellingLoc" in where:
                pass

    def walk(self, node: Node, scope: list[str]) -> None:
        """
        @brief Visits one node: records enums and VKL_REFLECT structs, recurses into namespaces.
        @param node AST node.
        @param scope Enclosing namespaces and records, outermost first.
        """
        self._track(node)
        kind: str = node.get("kind", "")
        if kind == "NamespaceDecl":
            for child in node.get("inner", []):
                self.walk(child, [*scope, node.get("name", "")])
            return
        if kind == "EnumDecl" and scope[:1] == ["vke"] and "name" in node:
            self._enum(node, scope)
        elif kind == "CXXRecordDecl" and node.get("completeDefinition") and self._reflected(node):
            self._struct(node, scope)
        elif kind == "CXXRecordDecl" and node.get("completeDefinition"):   # nested types live in the record
            for child in node.get("inner", []):
                self.walk(child, [*scope, node.get("name", "")])
            return
        for child in node.get("inner", []):   # keep the file tracking in step
            self._skim(child)

    def _skim(self, node: Node) -> None:
        self._track(node)
        for child in node.get("inner", []):
            self._skim(child)

    def _reflected(self, node: Node) -> bool:
        """
        The JSON dump of an AnnotateAttr carries no string (the text dump does),
        so: an AnnotateAttr child, and VKL_REFLECT written right before the
        record's name in the source (the macro is the only annotate vkl uses).
        """
        if not any(attr.get("kind") == "AnnotateAttr" for attr in node.get("inner", [])):
            return False
        offset: int | None = node.get("loc", {}).get("offset")
        if offset is None or not self.file:
            return False
        before: bytes = Path(self.file).read_bytes()[max(0, offset - 40):offset]
        return b"VKL_REFLECT" in before

    def _enum(self, node: Node, scope: list[str]) -> None:
        qualified: str = "::".join([*scope, node["name"]])
        desc = self.enums.setdefault(qualified, EnumDesc(qualified, "", self.file))
        for child in node.get("inner", []):
            if child.get("kind") == "FullComment":
                desc.doc = comment_text(child)
            elif child.get("kind") == "EnumConstantDecl":
                value_doc: str = next((comment_text(c) for c in child.get("inner", []) if c.get("kind") == "FullComment"), "")
                if all(v[0] != child["name"] for v in desc.values):
                    desc.values.append((child["name"], value_doc))

    def _struct(self, node: Node, scope: list[str]) -> None:
        qualified: str = "::".join([*scope, node["name"]])
        desc = StructDesc(qualified, "", self.file)
        source: bytes = Path(self.file).read_bytes() if self.file else b""
        for child in node.get("inner", []):
            if child.get("kind") == "FullComment":
                desc.doc = comment_text(child)
            elif child.get("kind") == "FieldDecl":
                desc.fields.append(FieldDesc(child["name"], child["type"]["qualType"],
                                             default_text(child, source), field_doc(child)))
        self.structs[qualified] = desc


def comment_text(node: Node) -> str:
    """
    @brief The prose of a Doxygen comment: every TextComment, whitespace collapsed.
    """
    parts: list[str] = []

    def collect(n: Node) -> None:
        if n.get("kind") == "TextComment":
            parts.append(n.get("text", ""))
        for c in n.get("inner", []):
            collect(c)

    collect(node)
    return re.sub(r"\s+", " ", " ".join(parts)).strip()


def field_doc(node: Node) -> str:
    return next((comment_text(c) for c in node.get("inner", []) if c.get("kind") == "FullComment"), "")


def default_text(node: Node, source: bytes) -> str:
    """
    @brief A field's in-class initializer, as written: sliced from the file by the AST's offsets.

    The initializer is the field's first child that isn't a comment; its range
    ends at the start of its last token, hence + tokLen.
    """
    if not node.get("hasInClassInitializer"):
        return ""
    init: Node | None = next((c for c in node.get("inner", []) if c.get("kind") != "FullComment"), None)
    if init is None or not source:
        return ""
    begin: Node = init.get("range", {}).get("begin", {})
    end: Node = init.get("range", {}).get("end", {})
    if "offset" not in begin or "offset" not in end:
        return ""
    text: str = source[begin["offset"]:end["offset"] + end.get("tokLen", 0)].decode()
    return re.sub(r"\s+", " ", text).strip()


def cpp_string(text: str) -> str:
    """C++ string literal for 'text' (JSON escaping is a valid subset for these characters)."""
    return json.dumps(text, ensure_ascii=False)


def render(enums: list[EnumDesc], structs: list[StructDesc]) -> str:
    """
    @brief The generated header: one variable-template specialization per enum and struct.
    """
    headers: list[str] = sorted({Path(d.header).name for d in [*enums, *structs] if d.header})
    lines: list[str] = [
        "// Generated by tools/vkl_meta.py from clang's AST. Do not edit: python build.py --meta",
        "#pragma once",
        '#include "meta.hpp"',
        *[f'#include "{h}"' for h in headers],
        "",
        "namespace vkl::meta",
        "{",
    ]
    for e in enums:
        lines.append(f"    template <>")
        lines.append(f"    inline constexpr auto enum_info<{e.name}> = EnumInfo<{e.name}, {len(e.values)}>{{")
        lines.append(f"        {cpp_string(e.name)}, {cpp_string(e.doc)},")
        lines.append("        { {")
        for value, doc in e.values:
            lines.append(f"            {{ {e.name}::{value}, {cpp_string(value)}, {cpp_string(doc)} }},")
        lines.append("        } },")
        lines.append("    };")
        lines.append("")
    for s in structs:
        lines.append("    template <>")
        lines.append(f"    inline constexpr auto struct_info<{s.name}> = StructInfo{{")
        lines.append(f"        {cpp_string(s.name)}, {cpp_string(s.doc)},")
        lines.append("        std::tuple{")
        for f in s.fields:
            lines.append(f"            Field{{ {cpp_string(f.name)}, &{s.name}::{f.name}, {cpp_string(f.type)}, "
                         f"{cpp_string(f.default)}, {cpp_string(f.doc)} }},")
        lines.append("        },")
        lines.append("    };")
        lines.append("")
    lines.append("}")
    return "\n".join(lines) + "\n"


def main() -> None:
    """
    @brief Parse the headers, collect, render; write or (--check) compare.
    """
    parser = argparse.ArgumentParser(description="Generate vkl/meta_generated.hpp from the AST")
    parser.add_argument("--build", type=Path, required=True, help="configured build folder (compile_commands.json)")
    parser.add_argument("--check", action="store_true", help="fail if the file on disk is stale")
    args = parser.parse_args()

    headers: list[Path] = sorted(p for p in (ROOT / "include" / "vkl").glob("*.hpp") if p.name not in SKIP)
    compiler, flags = compile_flags(Path(str(args.build)).resolve())

    with tempfile.NamedTemporaryFile("w", suffix=".cpp", delete=False) as tu:
        tu.write("".join(f'#include <vkl/{h.name}>\n' for h in headers))
        tu_path = Path(tu.name)

    walker = Walker()
    for name_filter in ("vke", "vkl"):
        walker.file = ""
        for node in dump(compiler, flags, tu_path, name_filter):
            walker.walk(node, [])
    tu_path.unlink()

    enums: list[EnumDesc] = sorted((e for e in walker.enums.values() if e.values), key=lambda e: e.name)
    structs: list[StructDesc] = sorted(walker.structs.values(), key=lambda s: s.name)
    text: str = render(enums, structs)

    if args.check:
        current: str = OUT.read_text() if OUT.is_file() else ""
        if current != text:
            sys.exit(f"vkl_meta: {OUT.relative_to(ROOT)} is stale: run python build.py --meta")
        print(f"vkl_meta: up to date ({len(enums)} enums, {len(structs)} structs)")
        return
    OUT.write_text(text)
    print(f"vkl_meta: {len(enums)} enums, {len(structs)} structs -> {OUT.relative_to(ROOT)}")


if __name__ == "__main__":
    main()

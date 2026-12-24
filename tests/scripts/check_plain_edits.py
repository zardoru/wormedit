#!/usr/bin/env python3
"""Keep src/edits/ in C++ a first-time contributor can read.

Functions, if, for with an index, enums and plain structs are enough for the rules in that folder.
Machinery that needs more belongs in src/core, which calls the plain rule. See "The plain folder"
in docs/chart-editor-plan/decisions/code-style.md.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
TOO_MUCH = [
    (r"\btemplate\s*<", "a template"),
    (r"\b(?:concept|requires)\b", "a concept"),
    (r"\bconst(?:expr|eval|init)\b", "constexpr"),
    (r"\bauto\b", "auto (write the type's name)"),
    (r"\bstd::(?:variant|visit|function|expected|ranges|views|tuple|span)\b", "std::{0}"),
    (r"\[[&=\w\s,]*\]\s*(?:\([^)]*\)\s*(?:->\s*\w+\s*)?)?\{", "a lambda"),
    (r"\bvirtual\b", "a virtual function"),
]
COMMENT_OR_STRING = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', re.S)


def blank(match: re.Match[str]) -> str:
    return re.sub(r"[^\n]", " ", match.group())


def problems(name: str, text: str) -> list[str]:
    code = COMMENT_OR_STRING.sub(blank, text)
    found = []
    for pattern, label in TOO_MUCH:
        for match in re.finditer(pattern, code):
            line = code.count("\n", 0, match.start()) + 1
            what = label.format(match.group().removeprefix("std::"))
            found.append(f"{name}:{line}: uses {what}")
    return found


def main() -> int:
    # The check must notice each thing it bans, and leave plain code alone.
    for sample in ("template <class T>", "constexpr int a = 1;", "auto x = 1;", "std::variant<int> v;",
                   "run([&](int key) { return key; });", "virtual void f();", "requires true"):
        assert problems("sample", sample), sample
    assert not problems("sample", 'int a[] = {1}; // auto\nint b = a[0]; puts("template <");')

    files = sorted(p for p in (ROOT / "src/edits").rglob("*") if p.suffix in {".cpp", ".h"})
    assert files, "src/edits is missing"
    found = [p for f in files for p in problems(f.relative_to(ROOT).as_posix(), f.read_text(encoding="utf-8"))]
    if found:
        print("\n".join(found))
        print("src/edits is where newcomers start, so it stays in basic C++.\n"
              "Write it with a function, if or for, or move the machinery to src/core.")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())

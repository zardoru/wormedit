#!/usr/bin/env python3
"""Make the mistakes a first-time contributor makes, and require a useful answer to each.

Runs scripts/check-edits (check-edits.cmd on Windows) on a copy of the files it reads. The last
lines must say what to do: silence, a bare crash or a hang is a failure here.
"""
import concurrent.futures
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
MOVES = "src/edits/move_notes.cpp"
NOTES = "src/edits/notes.cpp"
ROW = '        {"rotate-right", "Rotate lanes right", rotate_right, rotation},\n'
SWAP = """int swap_outside_keys(int key, int count) {
    if (key == 0) return count - 1;
    if (key == count - 1) return 0;
    return key;
}

"""
SWAP_ROW = '        {"swap-outside", "Swap outside keys", swap_outside_keys},\n'
BUILD = "Your change didn't build."

# name, replacements (file, old, new), succeeds, text that must appear
CASES = [
    ("untouched", [], True, "checks passed."),
    ("the exercise in first-edit.md",
     [(MOVES, "// To add a button", SWAP + "// To add a button"), (MOVES, ROW, ROW + SWAP_ROW),
      ("tests/core/edit_rules_tests.cpp", '    expect_move("rotate-left",  "ABCD", "BCDA");\n',
       '    expect_move("swap-outside", "ABCD", "DBCA");\n')], True, "ABCD -> DBCA"),
    ("printing a value", [(MOVES, "    if (key == 0)", '    printf("key %d\\n", key);\n    if (key == 0)')],
     True, "key 3"),
    ("missing semicolon", [(MOVES, "return key - 1;", "return key - 1")], False, BUILD),
    ("= instead of ==", [(MOVES, "if (key == 0)", "if (key = 0)")], False, BUILD),
    ("forgotten return", [(MOVES, "    return key + 1;\n", "")], False, BUILD),
    ("result that goes nowhere", [(MOVES, "    return key - 1;", "    key - 1;\n    return key;")], False, BUILD),
    ("semicolon after if", [(MOVES, "if (key == 0) return", "if (key == 0);\n    return")], False, BUILD),
    ("key out of range", [(MOVES, "return count - 1;", "return count;")], False,
     "With 4 keys, Rotate lanes left moves key 0 to 4. Use a key from 0 to 3."),
    ("two notes on one key", [(MOVES, "return key + 1;", "return key;")], False,
     "One note would be lost."),
    ("rule changed on purpose",
     [(NOTES, "if (armed == note_kind_t::roll) return note_kind_t::roll;", "")], False,
     "update the check at"),
    # Dividing by zero crashes only on some processors, so crash in a way that all of them notice.
    ("crash", [(MOVES, "    if (key == 0)", "    int* list = nullptr;\n    if (list[key] == 0)")],
     False, "then crashed during the last check named above."),
    ("endless loop", [(MOVES, "    return key + 1;",
                       '    while (key < count) { fflush(stdout); }\n    return key + 1;')],
     False, "Look for a loop that never ends."),
]


def run(case) -> str | None:
    name, edits, succeeds, expected = case
    with tempfile.TemporaryDirectory(prefix="wormedit edits ") as folder:
        # A space in the path, as in "Downloads\wormedit-main (1)".
        copy = pathlib.Path(folder) / "wormedit-main (1)"
        for part in ("include", "src/edits", "scripts", "cmake/check_cxx23.cpp",
                     "tests/core/edit_rules_tests.cpp"):
            target = copy / part
            target.parent.mkdir(parents=True, exist_ok=True)
            (shutil.copytree if (ROOT / part).is_dir() else shutil.copy)(ROOT / part, target)
        for file, old, new in edits:
            text = (copy / file).read_text(encoding="utf-8")
            if old not in text:
                return f"{name}: '{old.strip()}' is gone from {file}; update this test and docs/first-edit.md"
            (copy / file).write_text(text.replace(old, new, 1), encoding="utf-8")
        command = (["cmd.exe", "/d", "/c", "scripts\\check-edits.cmd"] if os.name == "nt"
                   else ["bash", "scripts/check-edits"])
        result = subprocess.run(command, cwd=copy, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=110)
        output = result.stdout.decode("utf-8", errors="replace")
        if (result.returncode == 0) != succeeds or expected not in output:
            return f"{name}: exit {result.returncode}, wanted '{expected}'. Output:\n{output}"
    return None


def main() -> int:
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        failures = [problem for problem in pool.map(run, CASES) if problem]
    print("\n\n".join(failures) or f"{len(CASES)} newcomer mistakes and exercises get a clear answer.")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

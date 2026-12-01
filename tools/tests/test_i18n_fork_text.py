"""The fork's own text stays in the catalog.

Two checks over the source tree, with no build and no network:

* In the directories the fork owns outright, no English sentence stands as a literal: the raw scan of
  tools/i18n-check.py finds nothing there that is not marked `// check-i18n:ignore-line`.
* Every named placeholder of a fork key is filled where the key is used: the names given to `i18n::tr` and
  `i18n::trp` at a call site are exactly the `{name}` fields of the key's text.

It does not prove that a key is shown in the right place, that a placeholder gets the right value, or that text
in a fork file inside an upstream directory (`src/ui/dialogs`, `src/app/page`, ...) is behind a key; a key named
through a table field or a constant is not checked for its fields.
"""

import importlib.util
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("i18n_check", ROOT / "tools" / "i18n-check.py")
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)

# Directories whose files are all the fork's.
FORK_DIRECTORIES = ("src/workbench", "src/editing", "src/formats", "src/media", "src/ui/workbench")
CALL = re.compile(r"i18n::trp?\s*\(")
FIELD = re.compile(r"\{([A-Za-z_][A-Za-z0-9_]*)\}")


def sources(directories):
    for directory in directories:
        yield from sorted(p for p in (ROOT / directory).rglob("*") if p.suffix in (".cpp", ".h"))


def flatten(node, prefix=""):
    if isinstance(node, str):
        return {prefix: node}
    found = {}
    for name, value in node.items():
        found.update(flatten(value, f"{prefix}.{name}" if prefix else name))
    return found


def call_arguments(text, start):
    """The top-level arguments of the call whose opening parenthesis ends at `start`."""
    depth, quote, escaped, parts, current = 1, False, False, [], []
    for index in range(start, len(text)):
        char = text[index]
        if quote:
            current.append(char)
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == '"':
                quote = False
            continue
        if char == '"':
            quote = True
        elif char in "([{":
            depth += 1
        elif char in ")]}":
            depth -= 1
            if depth == 0:
                parts.append("".join(current).strip())
                return parts
        elif char == "," and depth == 1:
            parts.append("".join(current).strip())
            current = []
            continue
        current.append(char)
    return parts


class ForkText(unittest.TestCase):
    def test_no_english_literal_stands_in_a_fork_only_directory(self):
        found = []
        for path in sources(FORK_DIRECTORIES):
            for number, literal in check.raw_hits(path, path.read_text(encoding="utf-8")):
                found.append(f"{path.relative_to(ROOT)}:{number}: {literal!r}")
        self.assertEqual(found, [], "English text not behind i18n::tr; add a key or mark a non-UI token")

    def test_the_names_a_call_passes_are_the_fields_of_its_key(self):
        keys = flatten(json.loads((ROOT / "tools" / "i18n-fork-keys.json").read_text(encoding="utf-8")))
        problems, checked, skipped = [], 0, 0
        for path in sources(["src"]):
            text = path.read_text(encoding="utf-8")
            for match in CALL.finditer(text):
                arguments = call_arguments(text, match.end())
                key = re.fullmatch(r'"([^"]+)"', arguments[0]) if arguments else None
                if not key or key.group(1) not in keys:
                    skipped += 1  # not a fork key named by a literal: a table field, a variable or upstream's
                    continue
                plural = match.group(0).startswith("i18n::trp")
                names = [re.fullmatch(r'"([^"]*)"', a) for a in arguments[(2 if plural else 1) :: 2]]
                if any(n is None for n in names) or len(arguments) % 2 != (0 if plural else 1):
                    skipped += 1  # a name that is not a literal, or an odd argument list
                    continue
                passed = {n.group(1) for n in names}
                wanted = set(FIELD.findall(keys[key.group(1)]))
                if plural:
                    # trp supplies {count}, which a text need not show; the plural text has the same fields.
                    passed.add("count")
                    wanted.add("count")
                    wanted |= set(FIELD.findall(keys.get(key.group(1) + "-plural", "")))
                checked += 1
                if passed != wanted:
                    line = text.count("\n", 0, match.start()) + 1
                    problems.append(
                        f"{path.relative_to(ROOT)}:{line}: {key.group(1)} wants {sorted(wanted)}, gets {sorted(passed)}"
                    )
        print(f"placeholder check: {checked} calls checked, {skipped} skipped")
        self.assertGreater(checked, 0, "no call was checked: the scan reads nothing")
        self.assertEqual(problems, [])


if __name__ == "__main__":
    unittest.main()

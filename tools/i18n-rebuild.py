#!/usr/bin/env python3
"""
Rebuilds assets/translations/en.json from upstream's catalog and the fork's own keys.

The catalog is never merged by hand. Upstream's file, read from a git ref, is combined with the keys in
tools/i18n-fork-keys.json (the same nested layout as the catalog) and written in canonical form: sorted by code
point at every level, two-space indent, raw UTF-8, final newline.

Fork keys are `<feature>.<component>.<role>`. The feature may be one upstream has; the component may not: the tool
refuses a fork component that exists upstream, as an object or as an entry, so upstream's keys are never edited or
removed. After every build it checks that the catalog
restricted to upstream's keys equals upstream's file byte for byte.

Usage:
  python tools/i18n-rebuild.py                    # rebuild against upstream/main
  python tools/i18n-rebuild.py --upstream REF     # rebuild against another ref
  python tools/i18n-rebuild.py --check            # fail when the catalog is not what a rebuild against the merged
                                                  # upstream point (merge base of HEAD and upstream/main) writes

No network: the ref is read with `git show`.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CATALOG = "assets/translations/en.json"
FORK_KEYS = "tools/i18n-fork-keys.json"
DEFAULT_REF = "upstream/main"


class RebuildError(Exception):
    pass


def canonical(tree: dict) -> str:
    return json.dumps(tree, indent=2, ensure_ascii=False, sort_keys=True) + "\n"


def flatten(node: object, prefix: str = "") -> dict[str, str]:
    """Dotted key to text for every entry of a catalog tree."""
    if isinstance(node, str):
        return {prefix: node}
    if not isinstance(node, dict):
        raise RebuildError(f"{prefix or 'catalog'}: expected an object or a string")
    found: dict[str, str] = {}
    for name, value in node.items():
        found.update(flatten(value, f"{prefix}.{name}" if prefix else name))
    return found


def merge(upstream: dict, fork: dict) -> dict:
    """Upstream's tree with the fork's objects added; a fork object that upstream has is an error."""
    merged = json.loads(json.dumps(upstream))
    for group, objects in fork.items():
        if not isinstance(objects, dict):
            raise RebuildError(f"fork key {group}: a key needs a group and an object before its name")
        target = merged.setdefault(group, {})
        if not isinstance(target, dict):
            raise RebuildError(f"fork group {group} is an entry upstream")
        for name, entries in objects.items():
            if name in target:
                raise RebuildError(f"fork object {group}.{name} exists upstream; fork keys need an object of their own")
            if not isinstance(entries, dict) or not entries:
                raise RebuildError(f"fork object {group}.{name} must hold entries")
            target[name] = entries
    return merged


def restrict(catalog: dict, upstream: dict) -> dict:
    """The catalog cut down to the keys upstream's file names."""
    kept = set(flatten(upstream))
    result: dict = {}
    for key, text in flatten(catalog).items():
        if key not in kept:
            continue
        node = result
        *path, leaf = key.split(".")
        for part in path:
            node = node.setdefault(part, {})
        node[leaf] = text
    return result


def build(upstream_text: str, fork_text: str) -> str:
    """The catalog text for upstream's file and the fork's keys; checks upstream's part stays byte for byte."""
    upstream = json.loads(upstream_text)
    if canonical(upstream) != upstream_text:
        raise RebuildError("upstream's catalog is not in canonical form")
    if canonical(json.loads(fork_text)) != fork_text:
        raise RebuildError(f"{FORK_KEYS} is not in canonical form; write it with sorted keys and two-space indent")
    merged = merge(upstream, json.loads(fork_text))
    if canonical(restrict(merged, upstream)) != upstream_text:
        raise RebuildError("the catalog restricted to upstream's keys differs from upstream's file")
    return canonical(merged)


def upstream_catalog(root: Path, ref: str) -> str:
    if ref.startswith("-"):
        raise RebuildError(f"{ref!r} is not a git ref")
    done = subprocess.run(
        ["git", "-C", str(root), "show", f"{ref}:{CATALOG}"], capture_output=True, text=True, encoding="utf-8"
    )
    if done.returncode != 0:
        raise RebuildError(f"cannot read {CATALOG} at {ref}: {done.stderr.strip()}")
    return done.stdout


def merged_point(root: Path) -> str:
    """The newest upstream commit HEAD contains: what the catalog was built against, whatever upstream did since."""
    done = subprocess.run(
        ["git", "-C", str(root), "merge-base", "HEAD", DEFAULT_REF], capture_output=True, text=True, encoding="utf-8"
    )
    if done.returncode != 0:
        raise RebuildError(f"no merge base of HEAD and {DEFAULT_REF}: {done.stderr.strip()}")
    return done.stdout.strip()


def run(root: Path, ref: str | None, check: bool) -> int:
    if ref is None:
        ref = merged_point(root) if check else DEFAULT_REF
    wanted = build(upstream_catalog(root, ref), (root / FORK_KEYS).read_text(encoding="utf-8"))
    path = root / CATALOG
    if check:
        if not path.exists() or path.read_text(encoding="utf-8") != wanted:
            print(f"{CATALOG} is not what a rebuild against {ref} writes; run tools/i18n-rebuild.py", file=sys.stderr)
            return 1
        return 0
    path.write_text(wanted, encoding="utf-8")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--upstream", default=None, help="git ref holding upstream's catalog (default: upstream/main; with --check, the merge base of HEAD and upstream/main)")
    parser.add_argument("--check", action="store_true", help="write nothing; fail when the catalog differs")
    parser.add_argument("--root", type=Path, default=ROOT, help="repository to work in")
    args = parser.parse_args(argv)
    try:
        return run(args.root, args.upstream, args.check)
    except RebuildError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())

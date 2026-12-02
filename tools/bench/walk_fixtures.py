#!/usr/bin/env python3
"""Builds the folder-walk benchmark trees under .cache/bench-trees, deterministically and with bounded memory.

    python tools/bench/walk_fixtures.py build [--only t500k,t2m] [--root DIR]
    python tools/bench/walk_fixtures.py verify [--only t500k,t2m] [--root DIR]   # re-counts the disk against manifest.json
    python tools/bench/walk_fixtures.py clean [--root DIR]

A tree is shaped like a real one: a heavy-tailed fan-out with a few folders of tens of thousands of entries, depth up
to 12, mostly small files (some empty, some sparse), hard links across folders, symlinks and hidden names. A finished
tree holds a marker and a manifest of the true counts; a second `build` verifies it by marker and builds nothing.
It reuses the marker, name words and refusal rule of perf_fixtures.py. Python standard library only.
"""

import argparse
import json
import math
import os
import random
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from perf_fixtures import EXTENSIONS, MARKER, WORDS, FixtureError, begin, write_marked  # noqa: E402

REPO = Path(__file__).resolve().parents[2]
DEFAULT_ROOT = REPO / ".cache" / "bench-trees"
MANIFEST = "manifest.json"
MIN_FREE_BYTES = 20 << 30
TOP_FOLDERS = 12
MAX_DEPTH = 12
MAX_PICKS = 8
MAX_POOL = 50_000
INLINE_BYTES = 4096
MAX_FILE_BYTES = 200_000
# entries: names below the root (folders, files, hard link names, symlinks); big: folders with tens of thousands.
PROFILES = {
    "t500k": {"entries": 500_000, "seed": 501, "big": (3, 15_000, 40_000)},
    "t2m": {"entries": 2_300_000, "seed": 2301, "big": (8, 25_000, 60_000)},
}
# "wide": the root holds this many empty subfolders and nothing else.
for _count in (3_000, 10_000, 30_000, 100_000, 300_000):
    PROFILES[f"wide{_count // 1000}k"] = {"entries": _count, "wide": _count, "seed": 0, "min_free": 2 << 30}
FOLDER_SHARE = 0.05       # folders per entry
LINK_SHARE = 0.012        # extra hard link names per regular file
SYMLINK_SHARE = 0.005     # symlinks per regular file
HIDDEN_SHARE = 0.03       # hidden files and folders
EMPTY_SHARE = 0.3         # empty files


def folder_plan(rng: random.Random, folders: int) -> list[tuple[int, int]]:
    """(parent, depth) per folder; depth 1 is directly below the root. Same pick rule as perf_fixtures.tree_plan,
    plus one chain that reaches MAX_DEPTH."""
    plan = [(-1, 1)] * TOP_FOLDERS
    for index in range(TOP_FOLDERS, folders):
        if index < TOP_FOLDERS + MAX_DEPTH - 1:
            plan.append((index - 1 if index > TOP_FOLDERS else 0, plan[index - 1][1] + 1 if index > TOP_FOLDERS else 2))
            continue
        parent = rng.randrange(TOP_FOLDERS)
        for _ in range(MAX_PICKS):
            picks = [rng.randrange(max(0, index - 40), index) if rng.random() < 0.5 else rng.randrange(index)
                     for _ in range(2)]
            pick = min(picks, key=lambda candidate: plan[candidate][1])
            if plan[pick][1] < MAX_DEPTH:
                parent = pick
                break
        plan.append((parent, plan[parent][1] + 1))
    return plan


def file_counts(rng: random.Random, folders: int, regular: int, big: tuple[int, int, int]) -> list[int]:
    """Regular files per folder: Pareto weights, with a few folders forced to tens of thousands."""
    count, low, high = big
    forced = {index: rng.randint(low, high) for index in rng.sample(range(TOP_FOLDERS, folders), count)}
    rest = [index for index in range(folders) if index not in forced]
    weights = [rng.paretovariate(1.6) for _ in rest]
    scale = (regular - sum(forced.values())) / sum(weights)
    counts = [0] * folders
    for index, weight in zip(rest, weights):
        counts[index] = max(0, round(weight * scale))
    for index, value in forced.items():
        counts[index] = value
    # Rounding leaves the sum a few off; the largest folders take the difference one entry at a time.
    difference = regular - sum(counts)
    order = sorted(rest, key=lambda index: -counts[index])
    for step in range(abs(difference)):
        counts[order[step % len(order)]] += 1 if difference > 0 else -1
    return counts


def file_size(rng: random.Random) -> int:
    if rng.random() < EMPTY_SHARE:
        return 0
    return min(int(math.exp(rng.gauss(math.log(400), 1.8))), MAX_FILE_BYTES)


def make_file(path: str, size: int) -> None:
    descriptor = os.open(path, os.O_CREAT | os.O_WRONLY | os.O_EXCL, 0o644)
    try:
        if 0 < size <= INLINE_BYTES:
            os.write(descriptor, b"x" * size)
        elif size > INLINE_BYTES:
            os.ftruncate(descriptor, size)  # sparse: apparent size without the data
    finally:
        os.close(descriptor)


class Truth:
    """What the builder created, counted as it goes."""

    def __init__(self) -> None:
        self.folders = 0
        self.regular_names = 0
        self.distinct_regular = 0
        self.extra_link_names = 0
        self.linked_files: set[int] = set()
        self.symlinks = 0
        self.hidden = 0
        self.file_bytes = 0
        self.symlink_bytes = 0
        self.max_folder_depth = 0
        self.largest_folder = 0

    def manifest(self) -> dict:
        return {
            "entries": self.folders + self.regular_names + self.symlinks,
            "folders": self.folders,
            "regular_names": self.regular_names,
            "distinct_regular_files": self.distinct_regular,
            "extra_hard_link_names": self.extra_link_names,
            "hard_linked_files": len(self.linked_files),
            "symlinks": self.symlinks,
            "hidden_names": self.hidden,
            "apparent_bytes_files": self.file_bytes,
            "apparent_bytes_symlinks": self.symlink_bytes,
            "apparent_bytes": self.file_bytes + self.symlink_bytes,
            "max_folder_depth": self.max_folder_depth,
            "largest_folder_entries": self.largest_folder,
        }


def build_wide(target: Path, count: int) -> dict:
    """One folder of `count` empty subfolders: the largest listing a walk can meet that holds only folders."""
    truth = Truth()
    for number in range(count):
        os.mkdir(os.path.join(target, f"d-{number:06d}"))
    truth.folders = count
    truth.max_folder_depth = 1
    truth.largest_folder = count
    return truth.manifest()


def build_tree(target: Path, spec: dict) -> dict:
    if "wide" in spec:
        return build_wide(target, spec["wide"])
    rng = random.Random(spec["seed"])
    folders = round(spec["entries"] * FOLDER_SHARE)
    links = round((spec["entries"] - folders) * LINK_SHARE / (1 + LINK_SHARE + SYMLINK_SHARE))
    symlinks = round((spec["entries"] - folders) * SYMLINK_SHARE / (1 + LINK_SHARE + SYMLINK_SHARE))
    regular = spec["entries"] - folders - links - symlinks
    plan = folder_plan(rng, folders)
    counts = file_counts(rng, folders, regular, spec["big"])
    truth = Truth()
    paths: list[str] = []
    for index, (parent, depth) in enumerate(plan):
        hidden = rng.random() < HIDDEN_SHARE
        name = f"{'.' if hidden else ''}{rng.choice(WORDS)}-{index:06d}"
        path = os.path.join(str(target) if parent < 0 else paths[parent], name)
        os.mkdir(path)
        paths.append(path)
        truth.folders += 1
        truth.hidden += hidden
        truth.max_folder_depth = max(truth.max_folder_depth, depth)
    pool: list[tuple[str, int]] = []  # (path, size) of regular files hard links may point to
    for index, folder in enumerate(paths):
        entries = counts[index]
        for number in range(entries):
            hidden = rng.random() < HIDDEN_SHARE
            name = f"{rng.choice(WORDS)}-{number:05d}.{rng.choice(EXTENSIONS)}"
            path = os.path.join(folder, f".{name}" if hidden else name)
            size = file_size(rng)
            make_file(path, size)
            truth.hidden += hidden
            truth.file_bytes += size
            truth.distinct_regular += 1
            if len(pool) < MAX_POOL:
                pool.append((path, size))
            else:
                pool[rng.randrange(MAX_POOL)] = (path, size)
        truth.regular_names += entries
        extra = round((index + 1) * links / folders) - round(index * links / folders)
        for number in range(extra):
            source, _ = pool[rng.randrange(len(pool))]
            os.link(source, os.path.join(folder, f"link-{number:03d}.lnk"))
            truth.regular_names += 1
            truth.extra_link_names += 1
            truth.linked_files.add(os.stat(source).st_ino)
        symlinks_here = round((index + 1) * symlinks / folders) - round(index * symlinks / folders)
        for number in range(symlinks_here):
            destination = f"target-{rng.randrange(1000)}"
            os.symlink(destination, os.path.join(folder, f"sym-{number:03d}.lnk"))
            truth.symlinks += 1
            truth.symlink_bytes += len(destination)
        truth.largest_folder = max(truth.largest_folder, entries + extra + symlinks_here)
    return truth.manifest()


def disk_cost(target: Path) -> dict:
    result = subprocess.run(["du", "-sB1", str(target)], capture_output=True, text=True, check=True)
    return {"du_allocated_bytes": int(result.stdout.split()[0])}


def count_disk(target: Path) -> dict:
    """Independent re-count by scandir: entries, folders, depth and apparent bytes with hard links counted once."""
    entries = folders = 0
    seen: set[int] = set()
    apparent = 0
    deepest = 0
    stack = [(str(target), 0)]
    while stack:
        folder, depth = stack.pop()
        with os.scandir(folder) as listing:
            for item in listing:
                if item.name == MARKER or (depth == 0 and item.name == MANIFEST):
                    continue
                entries += 1
                info = item.stat(follow_symlinks=False)
                if item.is_dir(follow_symlinks=False):
                    folders += 1
                    deepest = max(deepest, depth + 1)
                    stack.append((item.path, depth + 1))
                elif info.st_ino not in seen:
                    seen.add(info.st_ino)
                    apparent += info.st_size
    return {"entries": entries, "folders": folders, "apparent_bytes": apparent, "max_folder_depth": deepest}


def verify(target: Path) -> list[str]:
    manifest = json.loads((target / MANIFEST).read_text())
    found = count_disk(target)
    return [f"{key}: manifest {manifest[key]} disk {value}" for key, value in found.items() if manifest[key] != value]


def build_one(root: Path, name: str) -> str:
    spec = PROFILES[name]
    if (root / name / MARKER).is_file():
        return f"{name}: finished already, nothing built"
    free = shutil.disk_usage(root if root.exists() else root.parent).free
    needed = spec.get("min_free", MIN_FREE_BYTES)
    if free < needed:
        raise FixtureError(f"only {free >> 30} GiB free; {name} needs {needed >> 30} GiB of headroom")
    target = begin(root, name)
    assert target is not None
    before = shutil.disk_usage(root).free
    try:
        manifest = build_tree(target, spec)
        os.sync()
        manifest["fs_free_delta_bytes"] = before - shutil.disk_usage(root).free
        manifest.update(disk_cost(target))
        problems = verify_manifest(target, manifest)
        if problems:
            raise FixtureError(f"{name} does not match what was built: {problems}")
    except BaseException:
        shutil.rmtree(target)  # a half-built tree has no marker and is never kept
        raise
    (target / MANIFEST).write_text(json.dumps(manifest, indent=2) + "\n")
    write_marked(target, name)
    return f"{name}: built {manifest['entries']} entries"


def verify_manifest(target: Path, manifest: dict) -> list[str]:
    found = count_disk(target)
    return [f"{key}: built {manifest[key]} disk {value}" for key, value in found.items() if manifest[key] != value]


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=("build", "verify", "clean"))
    parser.add_argument("--only", default=",".join(PROFILES))
    parser.add_argument("--root", type=Path, default=DEFAULT_ROOT)
    args = parser.parse_args(argv)
    names = [name for name in args.only.split(",") if name]
    unknown = [name for name in names if name not in PROFILES]
    if unknown:
        print(f"unknown tree {unknown}; known: {sorted(PROFILES)}", file=sys.stderr)
        return 2
    if args.command == "build":
        args.root.mkdir(parents=True, exist_ok=True)
        for name in names:
            print(build_one(args.root, name), flush=True)
    elif args.command == "verify":
        for name in names:
            problems = verify(args.root / name)
            print(f"{name}: {'matches manifest' if not problems else problems}")
            if problems:
                return 1
    else:
        for name in names:
            target = args.root / name
            if (target / MARKER).is_file():
                print(f"removing {target}", flush=True)
                shutil.rmtree(target)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

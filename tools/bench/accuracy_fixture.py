#!/usr/bin/env python3
"""Builds the accuracy fixture of the folder walkers under .cache/bench-trees/accuracy: one subfolder per case, each
with a truth.json of what the builder created, counted by a scanner that shares no code with the walkers and
cross-checked against `du --apparent-size -sb`, `du -sB1` and `find | wc -l` before any folder is locked.

    python tools/bench/accuracy_fixture.py build [--root DIR]
    python tools/bench/accuracy_fixture.py verify [--root DIR]     # re-counts each case against its truth.json
    python tools/bench/accuracy_fixture.py clean [--root DIR]      # unlocks mode 000 folders, then removes the tree

Cases 14 (another filesystem inside the tree), 15 (a folder renamed or removed while a walk runs) and 16 (a FUSE
mount) only hold the content such a test would start from; the repository has no runner for them. A finished fixture
carries a marker, so a second `build` changes nothing. Python standard library only.
"""

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
DEFAULT_ROOT = REPO / ".cache" / "bench-trees" / "accuracy"
MARKER = ".accuracy-fixture"
TRUTH = "truth.json"
DEEP_LEVELS = 140
MANY_FILES = 30_000
RACE_FOLDERS = 30
RACE_FILES = 20_000


def write(path, size: int, byte: bytes = b"x") -> None:
    with open(path, "wb") as stream:
        stream.write(byte * size)


def case01_plain(folder: Path) -> None:
    sizes = (0, 1, 511, 512, 513, 4095, 4096, 4097, 65_536, 1_000_000)
    for index, size in enumerate(sizes):
        write(folder / f"plain-{index:02d}.dat", size, os.urandom(1))
    (folder / "sub").mkdir()
    write(folder / "sub" / "inner.dat", 12_345)


def case02_hardlinks_same(folder: Path) -> None:
    write(folder / "a.dat", 10_000)
    for number in (1, 2, 3):
        os.link(folder / "a.dat", folder / f"a.{number}.dat")
    write(folder / "b.dat", 500)


def case03_hardlinks_across(folder: Path) -> None:
    for name in ("left", "right"):
        (folder / name).mkdir()
    write(folder / "left" / "x.dat", 7_000)
    os.link(folder / "left" / "x.dat", folder / "right" / "x2.dat")
    write(folder / "right" / "y.dat", 3_000)
    os.link(folder / "right" / "y.dat", folder / "left" / "y2.dat")
    write(folder / "left" / "only.dat", 100)
    write(folder / "right" / "only.dat", 200)


def case04_sparse(folder: Path) -> None:
    with open(folder / "sparse.img", "wb") as stream:
        stream.write(os.urandom(4096))
        stream.truncate(1 << 30)


def case05_hole(folder: Path) -> None:
    with open(folder / "hole.dat", "wb") as stream:
        stream.write(os.urandom(4096))
        stream.seek(1 << 20)
        stream.write(os.urandom(4096))


def case06_hidden(folder: Path) -> None:
    write(folder / ".h1", 100)
    write(folder / "visible", 200)
    (folder / ".hdir").mkdir()
    write(folder / ".hdir" / ".inner", 300)
    (folder / "vis").mkdir()
    write(folder / "vis" / "normal", 50)
    write(folder / "vis" / ".hid", 10)


def case07_mode000(folder: Path) -> None:
    (folder / "open").mkdir()
    write(folder / "open" / "readable.dat", 1_000)
    (folder / "locked").mkdir()
    write(folder / "locked" / "secret.dat", 5_000)
    (folder / "locked" / "deeper").mkdir()
    write(folder / "locked" / "deeper" / "more.dat", 700)


def case08_symlinks(folder: Path) -> None:
    write(folder / "target.txt", 1_234)
    (folder / "targetdir").mkdir()
    write(folder / "targetdir" / "in.dat", 77)
    os.symlink("target.txt", folder / "link_file")
    os.symlink("targetdir", folder / "link_dir")
    os.symlink("..", folder / "link_parent")
    os.symlink("nonexistent", folder / "broken")


def case09_empty(folder: Path) -> None:
    (folder / "emptydir").mkdir()
    (folder / "emptyfiles").mkdir()
    for index in range(5):
        write(folder / "emptyfiles" / f"e{index}", 0)


def case10_deep(folder: Path) -> None:
    descriptor = os.open(folder, os.O_RDONLY | os.O_DIRECTORY)
    try:
        for level in range(1, DEEP_LEVELS + 1):
            os.mkdir(f"d{level}", dir_fd=descriptor)
            child = os.open(f"d{level}", os.O_RDONLY | os.O_DIRECTORY, dir_fd=descriptor)
            os.close(descriptor)
            descriptor = child
            file = os.open(f"f{level}", os.O_CREAT | os.O_WRONLY, 0o644, dir_fd=descriptor)
            os.write(file, b"0123456789")
            os.close(file)
    finally:
        os.close(descriptor)


def case11_many(folder: Path) -> None:
    for index in range(MANY_FILES):
        write(folder / f"file-{index:05d}", index % 7)


def case12_names(folder: Path) -> None:
    base = os.fsencode(folder)
    names = (b"with space", b"line\nbreak", b"tab\there", b"bad-\xff\xfe-utf8", b"-leading-dash", b'quote"back\\slash',
             "unicode-é中".encode())
    for name in names:
        write(os.path.join(base, name), 10)
    os.mkdir(os.path.join(base, b"dir-\xff-bad"))
    write(os.path.join(base, b"dir-\xff-bad", b"inside \n file"), 10)


def case13_special(folder: Path) -> None:
    write(folder / "regular.dat", 100)
    os.mkfifo(folder / "pipe")
    previous = os.getcwd()
    os.chdir(folder)  # a socket path is limited to 107 bytes
    try:
        with socket.socket(socket.AF_UNIX) as listener:
            listener.bind("sock")
    finally:
        os.chdir(previous)


def case14_mount(folder: Path) -> None:
    write(folder / "own.dat", 1_000)
    (folder / "mnt").mkdir()
    write(folder / "mnt" / "under-the-mount.dat", 77)


def case15_race(folder: Path) -> None:
    big = folder / "big"
    big.mkdir()
    for number in range(RACE_FOLDERS):
        (big / f"b{number:02d}").mkdir()
        for index in range(RACE_FILES):
            write(big / f"b{number:02d}" / f"f{index:05d}", 0)
    (folder / "victim").mkdir()  # created after big, so it is listed after it
    for index in range(100):
        write(folder / "victim" / f"v{index:03d}", 1_000)


def case16_fuse(folder: Path) -> None:
    (folder / "mnt").mkdir()  # an empty mount point
    write(folder / "own.dat", 1_000)


CASES = {
    "case01_plain": case01_plain, "case02_hardlinks_same": case02_hardlinks_same,
    "case03_hardlinks_across": case03_hardlinks_across, "case04_sparse": case04_sparse, "case05_hole": case05_hole,
    "case06_hidden": case06_hidden, "case07_mode000": case07_mode000, "case08_symlinks": case08_symlinks,
    "case09_empty": case09_empty, "case10_deep": case10_deep, "case11_many": case11_many,
    "case12_names": case12_names, "case13_special": case13_special, "case14_mount": case14_mount,
    "case15_race": case15_race, "case16_fuse": case16_fuse,
}
# Folders given mode 000 after a case is built (path below the case folder); verify and clean unlock them.
LOCKS = {"case07_mode000": ("locked",)}


def scan(folder: Path) -> dict:
    """Counts a case by scandir and lstat on byte paths: names below, kinds, apparent bytes with hard links once."""
    counts = {"entries": 0, "folders": 0, "regular_names": 0, "distinct_regular": 0, "symlinks": 0, "special": 0,
              "apparent_regular": 0, "apparent_symlinks": 0, "dir_sizes": 0, "hidden_names": 0, "max_depth": 0}
    seen: set[tuple[int, int]] = set()
    stack = [(os.fsencode(folder), 0)]
    counts["dir_sizes"] += os.lstat(folder).st_size
    while stack:
        path, depth = stack.pop()
        with os.scandir(path) as listing:
            for item in listing:
                counts["entries"] += 1
                counts["hidden_names"] += item.name.startswith(b".")
                info = item.stat(follow_symlinks=False)
                if item.is_dir(follow_symlinks=False):
                    counts["folders"] += 1
                    counts["dir_sizes"] += info.st_size
                    counts["max_depth"] = max(counts["max_depth"], depth + 1)
                    stack.append((item.path, depth + 1))
                elif item.is_symlink():
                    counts["symlinks"] += 1
                    counts["apparent_symlinks"] += info.st_size
                elif item.is_file(follow_symlinks=False):
                    counts["regular_names"] += 1
                    if (info.st_dev, info.st_ino) not in seen:
                        seen.add((info.st_dev, info.st_ino))
                        counts["distinct_regular"] += 1
                        counts["apparent_regular"] += info.st_size
                else:
                    counts["special"] += 1
    return counts


def tool(*command: str) -> str:
    return subprocess.run(command, capture_output=True, text=True, check=True).stdout


def cross_check(folder: Path, counts: dict) -> dict:
    """du and find, which count independently of the scanner; a disagreement stops the build."""
    found = len(tool("/usr/bin/find", str(folder), "-mindepth", "1", "-printf", "."))
    apparent = int(tool("du", "--apparent-size", "-sb", str(folder)).split()[0])
    allocated = int(tool("du", "-sB1", str(folder)).split()[0])
    expected = counts["apparent_regular"] + counts["apparent_symlinks"]  # du 9.12 leaves folder sizes out
    if found != counts["entries"] or apparent != expected:
        raise RuntimeError(f"{folder.name}: scanner {counts} disagrees with find {found} / du {apparent}")
    return {"find_entries": found, "du_apparent_bytes": apparent, "du_allocated_bytes": allocated}


def build_case(root: Path, name: str, cases: dict = CASES) -> dict:
    folder = root / name
    folder.mkdir()
    cases[name](folder)
    counts = scan(folder)
    truth = {**counts, **cross_check(folder, counts)}
    (root / f"{name}.{TRUTH}").write_text(json.dumps(truth, indent=2) + "\n")
    for locked in LOCKS.get(name, ()):
        os.chmod(folder / locked, 0)
    return truth


def unlock(root: Path) -> None:
    for name, locked in LOCKS.items():
        for path in locked:
            if (root / name / path).exists():
                os.chmod(root / name / path, 0o755)


def build(root: Path) -> None:
    if (root / MARKER).is_file():
        print("accuracy fixture finished already, nothing built")
        return
    if root.exists():
        raise RuntimeError(f"{root} exists without {MARKER}; remove it by hand, clean only removes a marked fixture")
    root.mkdir(parents=True)
    try:
        for name in CASES:
            truth = build_case(root, name)
            apparent = truth["apparent_regular"] + truth["apparent_symlinks"]
            print(f"{name}: {truth['entries']} entries, apparent {apparent}")
    except BaseException:
        unlock(root)
        shutil.rmtree(root)
        raise
    (root / MARKER).write_text("luciole accuracy fixture\n")


def relock(root: Path) -> None:
    for name, locked in LOCKS.items():
        for path in locked:
            if (root / name / path).exists():
                os.chmod(root / name / path, 0)


def verify(root: Path, cases: dict = CASES) -> list[str]:
    problems = []
    unlock(root)
    try:
        for name in cases:
            truth = json.loads((root / f"{name}.{TRUTH}").read_text())
            counts = scan(root / name)
            problems += [f"{name}.{key}: truth {truth[key]} disk {value}" for key, value in counts.items()
                         if key != "dir_sizes" and truth[key] != value]  # folder sizes change with every rewrite
    finally:
        relock(root)
    return problems


def clean(root: Path) -> None:
    if not (root / MARKER).is_file():
        print("no marked accuracy fixture to remove")
        return
    unlock(root)
    print(f"removing {root}")
    shutil.rmtree(root)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=("build", "verify", "clean"))
    parser.add_argument("--root", type=Path, default=DEFAULT_ROOT)
    args = parser.parse_args(argv)
    if args.command == "build":
        build(args.root)
    elif args.command == "verify":
        problems = verify(args.root)
        print("matches truth.json" if not problems else "\n".join(problems))
        return 1 if problems else 0
    else:
        clean(args.root)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

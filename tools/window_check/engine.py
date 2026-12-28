"""Which text engine the app can see in its sandbox: the one given, beside the binary, or none."""

import mmap
from pathlib import Path

ENGINE_NAME = "incant-engine"
# Where distributions and Meson's default prefix put Luciole's helper programs.
LIBEXEC_FOLDERS = tuple(Path(prefix) / folder / "luciole" for prefix in ("/usr", "/usr/local")
                        for folder in ("libexec", "lib", "lib64"))
_END = b"/luciole\0"


def compiled_folders(binary: Path) -> set[Path]:
    """The NUL-terminated absolute paths in the binary that end in /luciole, its libexec folder among them."""
    found = set()
    with open(binary, "rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        end = data.find(_END)
        while end >= 0:
            text = data[data.rfind(b"\0", 0, end) + 1:end + len(_END) - 1]
            if text.startswith(b"/"):
                found.add(Path(text.decode(errors="surrogateescape")))
            end = data.find(_END, end + 1)
    return found


def host_engines(binary: Path, hidden: list[Path]) -> list[Path]:
    """The engines of the host that the app could find and the sandbox would show, each as the file it resolves to."""
    found = set()
    for folder in {binary.parent, *LIBEXEC_FOLDERS, *compiled_folders(binary)}:
        try:
            engine = (folder / ENGINE_NAME).resolve(strict=True)
        except OSError:
            # No engine there; a string of the binary need not even be a usable path.
            continue
        if engine.is_file() and not any(engine.is_relative_to(cover) for cover in hidden):
            found.add(engine)
    return sorted(found)


def engine_binds(binary: Path, engine: Path | None, hidden: list[Path]) -> list[tuple[Path, Path]]:
    """Read-only binds as (source, destination): /dev/null over every engine of the host, so that the app cannot run
    it, and the given engine beside the binary, where the app looks first."""
    beside = binary.parent / ENGINE_NAME
    binds = [(Path("/dev/null"), path) for path in host_engines(binary, hidden) if engine is None or path != beside]
    if engine is not None:
        binds.append((engine, beside))
    return binds

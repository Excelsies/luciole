"""The text engine in the app's file system view: the one --engine names beside the binary, and no other."""

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOL))

from app import app_command  # noqa: E402
from isolation import Profile, hidden_folders  # noqa: E402

PLAIN = {"PATH": "/usr/bin:/bin"}


def program(path: Path, text: str, libexec: Path | None = None) -> Path:
    """An executable script; `libexec` is stored after its end, as a compiled-in folder is in a binary."""
    path.parent.mkdir(parents=True, exist_ok=True)
    data = f"#!/bin/sh\n{text}\nexit 0\n".encode()
    if libexec is not None:
        data += b"\0" + str(libexec).encode() + b"\0"
    path.write_bytes(data)
    path.chmod(0o755)
    return path


class EngineInTheSandbox(unittest.TestCase):
    def folder(self, parent: Path) -> Path:
        folder = Path(tempfile.mkdtemp(prefix="wc-engine-", dir=parent)).resolve()
        self.addCleanup(shutil.rmtree, folder)
        return folder

    def setUp(self):
        # Under .cache, inside the home folder the sandbox hides.
        (TOOL.parents[1] / ".cache").mkdir(exist_ok=True)
        self.work = self.folder(TOOL.parents[1] / ".cache")
        # /var/tmp is not hidden: an engine there is one installed on the host.
        self.libexec = self.folder(Path("/var/tmp")) / "libexec" / "luciole"
        self.installed = program(self.libexec / "incant-engine", "echo installed")
        self.fixture = self.work / "fixture"
        self.fixture.mkdir()
        self.run_folder = self.work / "run"
        self.run_folder.mkdir()

    def seen(self, engine: Path | None, probe: str, binary_folder: Path | None = None) -> str:
        """What a script in the app's place prints in the app's sandbox."""
        binary = program((binary_folder or self.work / "bin") / "luciole", probe, self.libexec)
        command = app_command(binary, self.fixture, Profile(self.run_folder), hidden_folders(PLAIN), engine)
        result = subprocess.run(command, env=PLAIN, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def look(self, engine: Path | None) -> str:
        """Runs each engine the app would look for, beside the binary and then in its libexec folder."""
        probe = ('for folder in "$(dirname "$(readlink -f "$0")")" ' f"'{self.libexec}'; do\n"
                 '  file="$folder/incant-engine"\n'
                 '  if [ -f "$file" ] && [ -x "$file" ]; then "$file"; fi\n'
                 "done")
        return self.seen(engine, probe)

    def test_without_an_engine_an_installed_one_is_hidden(self):
        self.assertEqual(self.look(None), "")
        self.assertIn("echo installed", self.installed.read_text())

    def test_without_an_engine_one_beside_the_binary_is_hidden(self):
        beside = self.folder(Path("/var/tmp"))
        program(beside / "incant-engine", "echo beside")
        probe = 'file="$(dirname "$0")/incant-engine"; if [ -f "$file" ]; then "$file"; fi'
        self.assertEqual(self.seen(None, probe, beside), "")

    def test_an_installed_engine_behind_a_link_is_hidden(self):
        target = program(self.libexec.parent / "real-engine", "echo linked")
        self.installed.unlink()
        self.installed.symlink_to(target)
        self.assertEqual(self.look(None), "")

    def test_a_given_engine_is_the_only_one_and_lies_beside_the_binary(self):
        engine = program(self.work / "engines" / "some-engine", "echo given")
        self.assertEqual(self.look(engine), "given\n")

    def test_a_given_engine_is_read_only(self):
        engine = program(self.work / "engines" / "incant-engine", "echo given")
        probe = 'if ! { echo changed >> "$(dirname "$0")/incant-engine"; } 2>/dev/null; then echo refused; fi'
        self.assertEqual(self.seen(engine, probe), "refused\n")
        self.assertNotIn("changed", engine.read_text())


if __name__ == "__main__":
    unittest.main()

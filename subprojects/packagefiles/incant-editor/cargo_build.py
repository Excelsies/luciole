"""Builds incant-engine for meson: cargo_build.py CARGO MANIFEST TARGET_DIR OUTPUT NOTICES DEPFILE.

The program is copied to OUTPUT and the notices the engine's build script writes to NOTICES, and DEPFILE names the
sources cargo read. Where cargo put them is taken from its messages, so CARGO_BUILD_TARGET and cargo's own
configuration may move them.
"""

import json
import shutil
import subprocess
import sys
from pathlib import Path


def main(cargo, manifest, target_dir, output, notices, depfile):
    run = subprocess.run(
        [cargo, "build", "--release", "--locked", "--offline", "--package", "incant-engine",
         "--manifest-path", manifest, "--target-dir", target_dir,
         "--message-format=json-render-diagnostics"],
        stdout=subprocess.PIPE, text=True, check=False,
    )
    if run.returncode != 0:
        return run.returncode
    messages = [json.loads(line) for line in run.stdout.splitlines()]
    programs = [message["executable"] for message in messages
                if message["reason"] == "compiler-artifact" and message["executable"]]
    if len(programs) != 1:
        print(f"cargo built {len(programs)} programs, expected incant-engine alone", file=sys.stderr)
        return 1
    shutil.copy(programs[0], output)
    # The build script writes them beside the folder `build` that holds its OUT_DIR, which is beside the program only
    # while cargo's build folder is its target folder.
    scripts = [message["out_dir"] for message in messages if message["reason"] == "build-script-executed"]
    builds = [folder for script in scripts for folder in Path(script).parents if folder.name == "build"]
    if len(scripts) != 1 or not builds:
        print(f"cannot tell where the notices are from the build scripts' folders {scripts}", file=sys.stderr)
        return 1
    shutil.copyfile(builds[0].with_name("THIRD-PARTY-NOTICES"), notices)
    _, sources = Path(programs[0] + ".d").read_text().split(": ", 1)
    escaped = output.replace(" ", "\\ ")
    Path(depfile).write_text(f"{escaped}: {sources}")
    return 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))

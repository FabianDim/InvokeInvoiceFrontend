"""Relocate Homebrew dylib references left by macdeployqt in the internal bundle."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

app = Path(sys.argv[1]).resolve()
frameworks = app / "Contents/Frameworks"
pending = [p for p in app.rglob("*") if p.is_file() and not p.is_symlink()]
while pending:
    binary = pending.pop()
    with binary.open("rb") as f:
        if f.read(4) not in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"):
            continue
    lines = subprocess.check_output(["otool", "-L", binary], text=True).splitlines()[1:]
    ids = subprocess.check_output(["otool", "-D", binary], text=True).splitlines()[1:]
    for line in lines:
        reference = line.strip().split(" (compatibility version")[0]
        if not reference.startswith(("/opt/homebrew/", "/usr/local/")):
            continue
        binary.chmod(binary.stat().st_mode | 0o200)
        if reference in ids:
            subprocess.run(["install_name_tool", "-id", "@rpath/" + binary.name, binary], check=True)
            continue
        if ".framework/" in reference:
            destination = frameworks / reference.split("/lib/")[-1]
            if not destination.is_file():
                raise RuntimeError(f"Unbundled framework: {reference}")
        else:
            destination = frameworks / Path(reference).name
            if not destination.exists():
                shutil.copy2(reference, destination)
                pending.append(destination)
        relative = os.path.relpath(destination, binary.parent)
        subprocess.run(["install_name_tool", "-change", reference, "@loader_path/" + relative, binary], check=True)

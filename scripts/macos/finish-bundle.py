"""Complete the conda-forge dylib closure after macdeployqt copies Qt's plugins."""
import re
import shutil
import subprocess
import sys
from pathlib import Path

contents = Path(sys.argv[1]).resolve() / "Contents"
prefix = Path(sys.argv[2]).resolve()
frameworks = contents / "Frameworks"
(contents / "Resources/qt.conf").write_text(
    "[Paths]\nPlugins = PlugIns\nQmlImports = Resources/qml\n"
)
pending = [path for path in contents.rglob("*.dylib") if not path.is_symlink()]
pending.append(contents / "MacOS/Frame")
visited = set()
while pending:
    binary = pending.pop()
    if binary in visited:
        continue
    visited.add(binary)
    changes = []
    loads = subprocess.check_output(["otool", "-L", binary], text=True)
    for line in loads.splitlines()[1:]:
        reference = line.strip().split(" (compatibility")[0]
        if reference.startswith(("/System/Library/", "/usr/lib/")):
            continue
        name = Path(reference).name
        if name == binary.name:  # dylib install name
            continue
        target = frameworks / name
        if not target.exists():
            shutil.copy2(prefix / "lib" / name, target)
            pending.append(target)
        if reference != "@rpath/" + name:
            changes.extend(["-change", reference, "@rpath/" + name])

    commands = subprocess.check_output(["otool", "-l", binary], text=True)
    for rpath in re.findall(r"cmd LC_RPATH\s+cmdsize \d+\s+path (.*?) \(offset", commands):
        if rpath.startswith("/") or rpath.startswith("@loader_path/.."):
            changes.extend(["-delete_rpath", rpath])
    if changes:
        subprocess.run(["install_name_tool", *changes, binary], check=True)
    subprocess.run(["lipo", binary, "-verify_arch", "arm64"], check=True)

executable = contents / "MacOS/Frame"
commands = subprocess.check_output(["otool", "-l", executable], text=True)
if "path @executable_path/../Frameworks " not in commands:
    subprocess.run(["install_name_tool", "-add_rpath", "@executable_path/../Frameworks", executable], check=True)
for path in contents.rglob("*"):
    if path.is_symlink() and not path.resolve(strict=True).is_relative_to(contents):
        sys.exit(f"External bundle symlink: {path}")
print(f"Verified arm64 dependencies for {len(visited)} binaries.")

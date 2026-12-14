"""Check the producer's complete C++ file inventory before overlaying the C tree."""

from pathlib import Path
import sys

c_root, cxx_root = map(Path, sys.argv[1:3])
target = sys.argv[3]
share = f"share/{target}"
contract = f"{share}/cxx-sysroot-outputs.txt"
shared = "include/c++/v1/"


def files(root):
    result = set()
    for path in root.rglob("*"):
        if path.is_symlink() or not (path.is_dir() or path.is_file()):
            sys.exit(f"Unexpected sysroot entry: {path}")
        if path.is_file():
            result.add(str(path.relative_to(root)))
    return result


combined = c_root.samefile(cxx_root)
c_files = files(c_root)
cxx_files = c_files if combined else files(cxx_root)
if not combined and c_files & cxx_files:
    sys.exit(f"Overlapping C and C++ files: {sorted(c_files & cxx_files)}")

recorded = (cxx_root / contract).read_text().splitlines()
required = {f"lib/{target}/eh/libunwind.a"}
for variant in ("eh", "noeh"):
    required.add(f"include/{target}/{variant}/c++/v1/__config_site")
    for library in ("libc++", "libc++abi", "libc++experimental"):
        required.add(f"lib/{target}/{variant}/{library}.a")
for component in ("libcxx", "libcxxabi", "libunwind"):
    required.add(f"{share}/LICENSES/{component}-LICENSE.TXT")

headers = {name for name in cxx_files if name.startswith(shared)}
expected = required | headers
if shared + "__config_site" in headers or shared + "iostream" not in headers:
    sys.exit("Missing shared headers or misplaced __config_site")
if recorded != sorted(expected) or not expected <= cxx_files:
    sys.exit(f"Invalid {contract} or missing files: {sorted(expected - cxx_files)}")
if not combined and cxx_files != expected | {contract}:
    sys.exit(f"Unexpected companion files: {sorted(cxx_files - expected - {contract})}")
c_required = set((c_root / share / "sysroot-outputs.txt").read_text().splitlines())
if not c_required <= c_files or c_required & (expected | {contract}):
    sys.exit("Missing or overlapping C outputs")

"""Prepare a private Noctalia tree. Never patch either source checkout."""
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


upstream = Path(sys.argv[1])
patch = Path(__file__).with_name('noctalia-input.patch')
destination = Path("noctalia")
with TemporaryDirectory(dir=".") as tmp:
    root = Path(tmp)
    # The XDG theme resolver lives beside, rather than inside, the UI lib.
    # Stage just its translation units under the library's include root.
    resolver = [f"src/system/{name}.{ext}" for name in ("icon_resolver", "freedesktop_key_file")
                for ext in ("h", "cpp")]
    archive = subprocess.check_output(["git", "-C", upstream, "archive", "HEAD", "lib", *resolver])
    subprocess.run(["tar", "-xC", root], input=archive, check=True)
    (root / "src/system").rename(root / "lib/system")
    (root / "src").rmdir()
    subprocess.run(["patch", "-s", "-F0", "-p1", "-d", root, "-i", patch.resolve()], check=True)
    if not destination.exists():
        root.rename(destination)
    else:
        # Reject an unrelated directory, stale overlays and local changes.
        # Replacing files via rename also avoids following destination links.
        if destination.is_symlink() or (destination / "lib").is_symlink() or not (destination / "lib/meson.build").is_file():
            sys.exit("Unexpected staging directory; use a fresh build stage")
        system = destination / "lib/system"
        if not system.exists() and not system.is_symlink():
            (root / "lib/system").rename(system)
        for path in (root / "lib").rglob("*"):
            target = destination / path.relative_to(root)
            if target.is_symlink() or not target.exists() or path.is_file() != target.is_file():
                sys.exit(f"Unexpected {target}; use a fresh build stage")
            if path.is_file() and path.read_bytes() != target.read_bytes():
                if path.relative_to(root).as_posix() not in ("lib/ui/controls/input.cpp", "lib/ui/controls/input.h"):
                    sys.exit(f"Modified {target}; use a fresh build stage")
                path.replace(target)

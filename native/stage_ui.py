"""Prepare a private Noctalia tree. Never patch either source checkout."""
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


def stage_tracked(upstream: Path, root: Path, paths: list[str]) -> None:
    # Avoid `git archive` triggering a promisor fetch of excluded blobs on
    # blobless sparse checkouts when all needed tracked files are clean on disk.
    dirty = subprocess.check_output(["git", "-C", upstream, "status", "--porcelain", "--", *paths])
    if not dirty:
        raw = subprocess.check_output(["git", "-C", upstream, "ls-tree", "-r", "--name-only", "-z", "HEAD", "--", *paths])
        tracked = [p for p in raw.decode().split("\0") if p]
        if tracked and all((upstream / p).exists() and not (upstream / p).is_symlink() for p in tracked):
            for rel in tracked:
                dst = root / rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(upstream / rel, dst)
            return
    archive = subprocess.check_output(["git", "-C", upstream, "archive", "HEAD", *paths])
    subprocess.run(["tar", "-xC", root], input=archive, check=True)


upstream = Path(sys.argv[1])
destination = Path("noctalia")
with TemporaryDirectory(dir=".") as tmp:
    root = Path(tmp)
    # The XDG theme resolver lives beside, rather than inside, the UI lib.
    # Stage just its translation units under the library's include root.
    resolver = [f"src/system/{name}.{ext}" for name in ("icon_resolver", "freedesktop_key_file")
                for ext in ("h", "cpp")]
    stage_tracked(upstream, root, ["lib", *resolver])
    (root / "src/system").rename(root / "lib/system")
    (root / "src").rmdir()
    # Permit upgrading an existing build only from the pinned, unmodified
    # text renderer. Never replace a local edit with the new overlay.
    originals = {p: (root / p).read_bytes() for p in (
        "lib/render/render_context.h", "lib/render/render_context.cpp",
        "lib/render/text/cairo_text_renderer.cpp",
        "lib/render/core/render_styles.h", "lib/render/programs/rect_program.cpp")}
    for name in ("noctalia-input.patch", "noctalia-text.patch", "noctalia-glow.patch"):
        patch = Path(__file__).with_name(name)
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
                rel = path.relative_to(root).as_posix()
                if rel not in ("lib/ui/controls/input.cpp", "lib/ui/controls/input.h") and originals.get(rel) != target.read_bytes():
                    sys.exit(f"Modified {target}; use a fresh build stage")
                path.replace(target)

"""Build an immutable, relocatable launcher directory, never a live install."""
import argparse
from hashlib import sha256
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
RESOURCES = ("modules/bar/icons", "modules/lazerbar/icons", "scripts/niri_config_dump.py", "scripts/theming",
             "scripts/netease_web_lyrics_bridge.py", "scripts/semantic_blank_region.py", "Assets/ColorScheme",
             "assets/pam.d")
NOTICE = "docs/native-launcher/NOTICE.txt"


def git(repo, *args):
    return subprocess.check_output(["git", "-C", repo, *args], text=True).strip()


def revision(repo, *paths):
    if git(repo, "status", "--porcelain", "--untracked-files=all", "--", *paths):
        raise SystemExit(f"Release requires clean inputs: {repo}")
    return git(repo, "rev-parse", "HEAD")


def copy_tracked(repo, dest, *paths, relative_to="."):
    for name in git(repo, "ls-files", "-z", "--", *paths).split("\0"):
        if name:
            output = dest / Path(name).relative_to(relative_to)
            output.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(repo / name, output)


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def validate_pam_config(path):
    if not path.is_file() or path.is_symlink():
        raise SystemExit(f"Missing bundled PAM configuration: {path}")
    stacks = set()
    for raw in path.read_text().splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        token = line.split(None, 1)[0].lstrip("-")
        stacks.add(token)
    missing = [name for name in ("auth", "account") if name not in stacks]
    if missing:
        raise SystemExit(
            f"Bundled PAM config {path} missing required stack(s): {', '.join(missing)} "
            "(omitting 'account' falls back to /etc/pam.d/other pam_deny.so)"
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("noctalia", type=Path)
    parser.add_argument("stage", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    dest = args.destination.absolute()
    if dest.exists() or dest.is_symlink():
        parser.error(f"release already exists: {dest}")
    upstream = args.noctalia.resolve(strict=True)

    def versions():
        app = revision(ROOT, "native", "services/launcher/LauncherCategories.js", NOTICE, *RESOURCES)
        library = revision(upstream, "lib", "protocols", "src/system/icon_resolver.*",
                           "src/system/freedesktop_key_file.*")
        return f"afloat={app}\nnoctalia={library}\n"

    stamp = versions()
    subprocess.run([ROOT / "native/build.sh", upstream, args.stage], check=True)
    # Same filesystem: a failed build or copy never exposes a partial release.
    with TemporaryDirectory(dir=dest.parent, prefix=".afloat-release-") as tmp:
        bundle = Path(tmp) / "payload"
        bundle.mkdir()
        binary = bundle / "afloat-native"
        shutil.copy(args.stage / "build/afloat-native", binary)
        shutil.copy(args.stage / "build/afloat-native-lock", bundle)
        shutil.copy(args.stage / "build/afloat-native-ipc", bundle)
        shutil.copy(args.stage / "build/afloat-native-pam", bundle)
        copy_tracked(ROOT, bundle, *RESOURCES)
        validate_pam_config(bundle / "assets/pam.d/passwd")
        copy_tracked(upstream, bundle / "noctalia-assets", "lib/assets", relative_to="lib/assets")
        shutil.copyfile(ROOT / NOTICE, bundle / "NOTICE.txt")
        if stamp != versions():
            raise SystemExit("Source revision changed during build")
        (bundle / "VERSION").write_text(stamp)
        for program in (binary, bundle / "afloat-native-lock", bundle / "afloat-native-ipc", bundle / "afloat-native-pam"):
            dynamic = subprocess.check_output(["readelf", "-d", program], text=True)
            needed = re.findall(r"\(NEEDED\).*?\[(.*?)\]", dynamic)
            if not needed:
                raise SystemExit(f"Cannot identify ELF dependencies of {program.name}")
            (bundle / f"{program.name}.NEEDED").write_text("\n".join(needed) + "\n")
        manifest = "".join(f"{digest(p)}  {p.relative_to(bundle)}\n"
                           for p in sorted(bundle.rglob("*")) if p.is_file())
        (bundle / "SHA256SUMS").write_text(manifest)
        bundle.rename(dest)
    print(f"Release: {dest}\n{stamp}binary={digest(dest / 'afloat-native')}\n"
          f"manifest={digest(dest / 'SHA256SUMS')}")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Manage immutable Afloat Native releases and explicit session mode pointers.

The deployment root is always supplied by the operator. This tool never edits
configuration files, never deletes old release directories and never removes
configuration backups: it only installs verified release bundles, probes
readability with the target binary, and atomically flips mode/current/previous.
"""
import argparse
from hashlib import md5, sha256
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def fail(message, code=1):
    print(f"deploy: {message}", file=sys.stderr)
    return code


def fsync_dir(path):
    try:
        fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    except OSError:
        return
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def file_digest(path):
    digest = sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def parse_manifest(bundle):
    manifest = bundle / "SHA256SUMS"
    if not manifest.is_file() or manifest.is_symlink():
        raise ValueError("missing SHA256SUMS")
    entries = {}
    for number, raw in enumerate(manifest.read_text().splitlines(), 1):
        if not raw.strip():
            continue
        parts = raw.split("  ", 1)
        if len(parts) != 2 or len(parts[0]) != 64:
            raise ValueError(f"malformed SHA256SUMS line {number}")
        digest, relative = parts
        try:
            int(digest, 16)
        except ValueError:
            raise ValueError(f"malformed digest on line {number}")
        rel = Path(relative)
        if rel.is_absolute() or ".." in rel.parts or not rel.parts:
            raise ValueError(f"unsafe manifest path on line {number}")
        if relative in entries:
            raise ValueError(f"duplicate manifest entry: {relative}")
        entries[relative] = digest.lower()
    if "afloat-native" not in entries or "afloat-native-ipc" not in entries or "VERSION" not in entries:
        raise ValueError("manifest lacks required release files")
    return entries


def validate_pam_config(path):
    if path.is_symlink() or not path.is_file():
        raise ValueError("missing or non-regular PAM config: assets/pam.d/passwd")
    stacks = set()
    for raw in path.read_text().splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        token = line.split(None, 1)[0].lstrip("-")
        stacks.add(token)
    missing = [name for name in ("auth", "account") if name not in stacks]
    if missing:
        raise ValueError(f"assets/pam.d/passwd missing required PAM stack(s): {', '.join(missing)}")


def verify_bundle(bundle):
    if bundle.is_symlink() or not bundle.is_dir():
        raise ValueError(f"release bundle is not a directory: {bundle}")
    entries = parse_manifest(bundle)
    for relative, expected in entries.items():
        path = bundle / relative
        if path.is_symlink() or not path.is_file():
            raise ValueError(f"missing or non-regular release file: {relative}")
        actual = file_digest(path)
        if actual != expected:
            raise ValueError(f"checksum mismatch: {relative}")
    for path in bundle.rglob("*"):
        if path.is_dir() and not path.is_symlink():
            continue
        rel = path.relative_to(bundle).as_posix()
        if path.is_symlink():
            raise ValueError(f"symlink inside release bundle: {rel}")
        if rel != "SHA256SUMS" and rel not in entries:
            raise ValueError(f"unlisted file in release bundle: {rel}")
    version = {}
    for line in (bundle / "VERSION").read_text().splitlines():
        if "=" in line:
            key, value = line.split("=", 1)
            version[key.strip()] = value.strip()
    if not version.get("afloat") or not version.get("noctalia"):
        raise ValueError("VERSION lacks afloat/noctalia revisions")
    rev = version["afloat"]
    if len(rev) < 8 or any(c not in "0123456789abcdef" for c in rev):
        raise ValueError("VERSION has an invalid afloat revision")
    binary_digest = file_digest(bundle / "afloat-native")
    release_id = f"{rev[:8]}-{binary_digest[:8]}"
    return {
        "id": release_id,
        "version": version,
        "binary": binary_digest,
        "manifest": entries,
    }


def config_directory():
    override = os.environ.get("AFLOAT_STATE_DIR")
    if override:
        return Path(override)
    config_home = Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config"))
    state_home = Path(os.environ.get("XDG_STATE_HOME") or (Path.home() / ".local/state"))
    entry = config_home / "quickshell/afloat/shell.qml"
    key = md5(str(entry).encode()).hexdigest()
    return state_home / "quickshell/by-shell" / key


def probe_config(binary, config_dir):
    if not binary.is_file() or not os.access(binary, os.X_OK):
        return False, "binary unavailable"
    env = os.environ.copy()
    env["AFLOAT_STATE_DIR"] = str(config_dir)
    try:
        result = subprocess.run(
            [str(binary), "--inspect-config"],
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=15,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        return False, f"probe failed: {error}"
    if result.returncode != 0:
        detail = (result.stderr.strip() or result.stdout.strip() or f"exit {result.returncode}")
        return False, detail.replace("\n", " ")[:240]
    return True, "ok"


def read_link(root, name):
    link = root / name
    if not link.is_symlink():
        return None
    target = os.readlink(link)
    prefix = "releases/"
    if not target.startswith(prefix) or "/" in target[len(prefix):]:
        return None
    release_id = target[len(prefix):]
    if not (root / "releases" / release_id).is_dir():
        return None
    return release_id


def set_link(root, name, release_id):
    link = root / name
    temp = root / f".{name}.tmp-{os.getpid()}"
    try:
        temp.unlink()
    except FileNotFoundError:
        pass
    os.symlink(f"releases/{release_id}", temp)
    os.replace(temp, link)
    fsync_dir(root)


def read_mode(root):
    try:
        value = (root / "mode").read_text().strip()
    except OSError:
        return "quick"
    return value if value in ("quick", "native") else "quick"


def write_mode(root, mode):
    temp = root / f".mode.tmp-{os.getpid()}"
    with open(temp, "w") as handle:
        handle.write(mode + "\n")
        handle.flush()
        os.fsync(handle.fileno())
    os.replace(temp, root / "mode")
    fsync_dir(root)


def release_info(root, release_id):
    bundle = root / "releases" / release_id
    info = {"id": release_id, "valid": False, "version": None, "binary": None}
    try:
        verified = verify_bundle(bundle)
    except (ValueError, OSError) as error:
        info["error"] = str(error)
        return info
    info.update(valid=True, version=verified["version"], binary=verified["binary"], manifest=len(verified["manifest"]))
    return info


def copy_release(root, bundle, verified):
    releases = root / "releases"
    releases.mkdir(parents=True, exist_ok=True)
    destination = releases / verified["id"]
    if destination.exists() or destination.is_symlink():
        try:
            existing = verify_bundle(destination)
        except (ValueError, OSError) as error:
            return None, f"release {verified['id']} already exists but is invalid: {error}"
        if existing["binary"] != verified["binary"] or existing["version"] != verified["version"]:
            return None, f"release {verified['id']} already exists with different contents"
        return destination, ""
    staging = Path(tempfile.mkdtemp(prefix=".tmp-", dir=releases))
    try:
        payload = staging / "payload"
        shutil.copytree(bundle, payload, copy_function=shutil.copy2)
        copied = verify_bundle(payload)
        if copied["binary"] != verified["binary"] or copied["version"] != verified["version"]:
            raise ValueError("copied release does not match source bundle")
        os.rename(payload, destination)
        fsync_dir(releases)
        return destination, ""
    except (OSError, ValueError) as error:
        return None, f"install failed: {error}"
    finally:
        shutil.rmtree(staging, ignore_errors=True)


def switch_to(root, target_id, config_dir):
    bundle = root / "releases" / target_id
    try:
        verify_bundle(bundle)
    except (ValueError, OSError) as error:
        return fail(f"release {target_id} failed verification: {error}")
    ok, detail = probe_config(bundle / "afloat-native", config_dir)
    if not ok:
        current = read_link(root, "current")
        return fail(
            f"refused {target_id}: configuration is not readable by target binary ({detail}); "
            f"keeping current={current or 'none'}, mode={read_mode(root)}"
        )
    current = read_link(root, "current")
    if current and current != target_id:
        set_link(root, "previous", current)
    set_link(root, "current", target_id)
    write_mode(root, "native")
    print(f"active: current={target_id} previous={read_link(root, 'previous') or 'none'} mode=native")
    return 0


def command_status(root, args):
    current = read_link(root, "current")
    previous = read_link(root, "previous")
    releases = []
    directory = root / "releases"
    if directory.is_dir():
        for entry in sorted(directory.iterdir()):
            if entry.name.startswith(".") or not entry.is_dir() or entry.is_symlink():
                continue
            releases.append(release_info(root, entry.name))
    state = {
        "root": str(root),
        "mode": read_mode(root),
        "current": current,
        "previous": previous,
        "releases": releases,
    }
    if args.json:
        print(json.dumps(state, sort_keys=True))
    else:
        print(f"root={state['root']} mode={state['mode']} current={current or 'none'} previous={previous or 'none'}")
        for item in releases:
            if item["valid"]:
                print(f"release {item['id']} valid files={item['manifest']} binary={item['binary']}")
            else:
                print(f"release {item['id']} invalid error={item.get('error', '')}")
    return 0


def command_install(root, args):
    bundle = args.bundle.resolve()
    try:
        verified = verify_bundle(bundle)
        if "afloat-native-pam" in verified["manifest"]:
            validate_pam_config(bundle / "assets/pam.d/passwd")
    except (ValueError, OSError) as error:
        return fail(f"invalid release bundle: {error}")
    destination, error = copy_release(root, bundle, verified)
    if error:
        return fail(error)
    config = config_directory()
    ok, detail = probe_config(destination / "afloat-native", config)
    if not ok:
        current = read_link(root, "current")
        return fail(
            f"installed {verified['id']} but refused to activate: configuration unreadable "
            f"({detail}); keeping current={current or 'none'}, mode={read_mode(root)}"
        )
    current = read_link(root, "current")
    if current and current != verified["id"]:
        set_link(root, "previous", current)
    set_link(root, "current", verified["id"])
    write_mode(root, "native")
    print(f"active: current={verified['id']} previous={read_link(root, 'previous') or 'none'} mode=native")
    return 0


def command_use(root, args):
    if not (root / "releases" / args.id).is_dir():
        return fail(f"release not installed: {args.id}")
    return switch_to(root, args.id, config_directory())


def command_rollback_native(root, args):
    previous = read_link(root, "previous")
    if not previous:
        return fail("no previous native release recorded")
    current = read_link(root, "current")
    if previous == current:
        return fail(f"previous release equals current ({current}); nothing to roll back to")
    config = config_directory()
    # switch_to stores the old current into previous before flipping current.
    return switch_to(root, previous, config)


def command_rollback_quick(root, args):
    write_mode(root, "quick")
    print(
        f"mode=quick current={read_link(root, 'current') or 'none'} "
        f"previous={read_link(root, 'previous') or 'none'} (releases and configuration retained)"
    )
    return 0


def command_probe(root, args):
    target = root / "releases" / (args.release or read_link(root, "current") or "")
    binary = target / "afloat-native"
    ok, detail = probe_config(binary, config_directory())
    print(json.dumps({"release": target.name, "readable": ok, "detail": detail}, sort_keys=True))
    return 0 if ok else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True, help="explicit deployment root directory")
    sub = parser.add_subparsers(dest="command", required=True)
    status = sub.add_parser("status")
    status.add_argument("--json", action="store_true")
    install = sub.add_parser("install")
    install.add_argument("bundle", type=Path)
    use = sub.add_parser("use")
    use.add_argument("id")
    sub.add_parser("rollback-native")
    sub.add_parser("rollback-quick")
    probe = sub.add_parser("probe")
    probe.add_argument("release", nargs="?")
    args = parser.parse_args()
    root = args.root
    if root.is_symlink() or not root.is_dir():
        return fail(f"deployment root must be an existing directory: {root}")
    if args.command == "status":
        return command_status(root, args)
    if args.command == "install":
        return command_install(root, args)
    if args.command == "use":
        return command_use(root, args)
    if args.command == "rollback-native":
        return command_rollback_native(root, args)
    if args.command == "rollback-quick":
        return command_rollback_quick(root, args)
    if args.command == "probe":
        return command_probe(root, args)
    return 2


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Archive this Git checkout's tracked source files with reproducible metadata."""
import argparse
import gzip
from pathlib import Path
import subprocess
import tarfile

ROOT = Path(__file__).resolve().parents[2]


def tracked_files():
    # Refuse a parent checkout when invoked from an extracted archive.
    if not (ROOT / ".git").exists():
        raise ValueError("source packaging requires this repository's Git checkout")
    entries = subprocess.check_output(
        ["git", "ls-files", "--stage", "-z"], cwd=ROOT).decode("utf-8").split("\0")
    files = []
    seen = set()
    for entry in entries:
        if not entry:
            continue
        meta, _, name = entry.partition("\t")
        if not name or name in seen:
            continue
        seen.add(name)
        git_mode = meta.split(" ", 1)[0]
        mode = 0o755 if git_mode == "100755" else 0o644
        path = ROOT / name
        if (path.is_symlink() or not path.is_file()
                or not path.resolve().is_relative_to(ROOT)):
            raise ValueError(f"tracked source is missing or not a regular file: {name}")
        if (set(Path(name).parts) & {".git", "build", ".core-build", "__pycache__", ".pytest_cache", "dist", "test-results"}
                or name == "scripts/config/site-values.txt"
                or path.suffix in {".so", ".o", ".a", ".d", ".pyc"}):
            raise ValueError(f"generated or private file must not be tracked: {name}")
        files.append((name, path, mode))
    return sorted(files, key=lambda item: item[0])


def main():
    version = (ROOT / "net-sircl" / "VERSION").read_text(encoding="utf-8").strip()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path, help="output .tar.gz source archive")
    parser.add_argument("--prefix", default=f"net-sircl-{version}",
                        help=f"top-level directory inside archive (default net-sircl-{version})")
    args = parser.parse_args()
    try:
        members = tracked_files()
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        parser.error(str(exc))
    if args.output.resolve() in {path.resolve() for _, path, _ in members}:
        parser.error("output must not overwrite a tracked source file")
    prefix = args.prefix.strip("/")
    if not prefix or "/" in prefix or prefix in (".", ".."):
        parser.error("prefix must be a single clean directory name")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("wb") as raw, gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0) as compressed:
        with tarfile.open(fileobj=compressed, mode="w") as archive:
            for name, path, mode in members:
                info = archive.gettarinfo(str(path), f"{prefix}/{name}")
                info.uid = info.gid = 0
                info.uname = info.gname = ""
                info.mtime = 0
                info.mode = mode
                with path.open("rb") as source:
                    archive.addfile(info, source)
    print(args.output)


if __name__ == "__main__":
    main()

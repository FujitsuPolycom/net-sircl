"""Local relay restoration at boot and after link or marker loss.

``install-boot`` writes the unit ``fabric-table.service``, copies the topology
file and the facts document to ``/etc/fabric-table/``, enables the unit and
installs the table now; ``remove-boot`` disables and removes both. The unit
runs ``apply --boot --execute`` at startup and reload. A timer requests reload
every 15 seconds after the preceding check finishes. Restore semantics add
missing objects, replace a planned object that differs and remove nothing the
plan does not name. Reload retains the service's marker
processes; restarting the service on each check would kill healthy markers.
``install-boot`` starts the timer whenever it installed the units, also when
its own immediate apply failed, so that failure is retried.
"""

from __future__ import annotations

import dataclasses
import os
import posixpath
import secrets
import shutil
import stat
import subprocess
import tempfile
import time
from pathlib import Path

from . import commands, model
from .model import FabricError

UNIT_NAME = "fabric-table.service"
RECOVERY_SERVICE = "fabric-table-reconcile.service"
RECOVERY_TIMER = "fabric-table-reconcile.timer"
INPUT_DIR = "/etc/fabric-table"
TOPOLOGY_INPUT = f"{INPUT_DIR}/topology"
FACTS_INPUT = f"{INPUT_DIR}/facts.json"
LIB_DIR = "/usr/local/lib/fabric-tool"
BIN_PATH = "/usr/local/bin/fabric-tool"
DEFAULT_TOOL = BIN_PATH


def validate_tool_path(tool: str) -> str:
    """Apply the same normalized, non-shared-writable path policy to ``--tool`` as to markers."""
    if not commands._PATH.fullmatch(tool) or "/../" in f"{tool}/":
        raise FabricError(f"tool path {tool!r} must be an absolute path of letters, digits and _./+-")
    if tool != posixpath.normpath(tool) or tool.startswith("//"):
        raise FabricError(f"tool path {tool!r} must be a normalized absolute path")
    for directory in commands.SHARED_WRITABLE_DIRS:
        if tool == directory or tool.startswith(directory + "/"):
            raise FabricError(f"tool path {tool!r} is under {directory}, which every local user can "
                              "write; the boot unit runs as root, so --tool must be a root-owned "
                              f"location such as the default {DEFAULT_TOOL}")
    return tool


def check_root_owned_path(path: str, *, existing_only: bool = False) -> None:
    """Verify ``path`` and every parent directory up to ``/`` are root-owned and not group/other writable."""
    checked: list[str] = []
    current = posixpath.normpath(path)
    while current != "/":
        checked.append(current)
        current = posixpath.dirname(current)
    checked.append("/")
    for entry in checked:
        try:
            info = os.lstat(entry)
        except FileNotFoundError:
            if existing_only:
                continue
            raise FabricError(f"refusing to install boot unit: {entry} must exist, be owned by root "
                              "and not be writable by group or others") from None
        if stat.S_ISLNK(info.st_mode):
            raise FabricError(f"refusing to install boot unit: {entry} must not be a symbolic link")
        if info.st_uid != 0 or (info.st_mode & 0o022):
            raise FabricError(f"refusing to install boot unit: {entry} must be owned by root "
                              "and not be writable by group or others")


def _atomic_write(path: Path, content: str, *, mode: int = 0o644) -> None:
    """Write ``content`` to ``path`` atomically with ``O_NOFOLLOW``, explicit mode and ``root:root``."""
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_symlink():
        raise FabricError(f"refusing to write {path}: target is a symbolic link")
    tmp = path.parent / f".{path.name}.tmp.{secrets.token_hex(8)}"
    flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL
    if hasattr(os, "O_NOFOLLOW"):
        flags |= os.O_NOFOLLOW
    fd = os.open(str(tmp), flags, mode)
    try:
        data = content.encode("utf-8")
        view = memoryview(data)
        while view:
            written = os.write(fd, view)
            view = view[written:]
        os.fchmod(fd, mode)
        if hasattr(os, "geteuid") and os.geteuid() == 0:
            os.fchown(fd, 0, 0)
        os.fsync(fd)
    except BaseException:
        os.close(fd)
        try:
            os.unlink(str(tmp))
        except OSError:
            pass
        raise
    os.close(fd)
    os.replace(str(tmp), str(path))


def install_package(source: Path, *, root: str = "/") -> tuple[Path, Path]:
    """Stage only ``fabric_tool/*.py`` and ``mesh_marker.c`` into ``LIB_DIR`` atomically with 0755/0644 and root:root."""
    target = Path(root) / LIB_DIR.lstrip("/")
    wrapper = Path(root) / BIN_PATH.lstrip("/")
    pkg_src = source / "fabric_tool"
    marker_src = source / "mesh_marker.c"
    if not pkg_src.is_dir() or not marker_src.is_file() or marker_src.is_symlink():
        raise FabricError(f"cannot install fabric-tool from {source}: missing fabric_tool/ package or mesh_marker.c")
    if root == "/":
        check_root_owned_path(LIB_DIR, existing_only=True)
        check_root_owned_path(BIN_PATH, existing_only=True)
    if target.is_symlink():
        raise FabricError(f"refusing to install to {target}: target is a symbolic link")
    target.parent.mkdir(parents=True, exist_ok=True)
    is_root = hasattr(os, "geteuid") and os.geteuid() == 0
    if target.resolve() != source.resolve():
        staging = Path(tempfile.mkdtemp(prefix=".fabric-tool.stage.", dir=str(target.parent)))
        backup: Path | None = None
        try:
            os.chmod(staging, 0o755)
            pkg_dst = staging / "fabric_tool"
            pkg_dst.mkdir(mode=0o755)
            os.chmod(pkg_dst, 0o755)
            py_files = sorted(p for p in pkg_src.iterdir()
                              if p.suffix == ".py" and p.is_file() and not p.is_symlink())
            if not py_files:
                raise FabricError(f"cannot install fabric-tool from {source}: no Python modules in {pkg_src}")
            for py_file in py_files:
                dst = pkg_dst / py_file.name
                _atomic_write(dst, py_file.read_text(encoding="utf-8"), mode=0o644)
            _atomic_write(staging / "mesh_marker.c", marker_src.read_text(encoding="utf-8"), mode=0o644)
            for optional in ("README.md", "VERSION", "LICENSE", "NOTICE"):
                opt_src = source / optional
                if opt_src.is_file() and not opt_src.is_symlink():
                    _atomic_write(staging / optional, opt_src.read_text(encoding="utf-8"), mode=0o644)
            if is_root:
                os.chown(staging, 0, 0)
                os.chown(pkg_dst, 0, 0)
            if target.exists():
                backup = target.parent / f".fabric-tool.old.{secrets.token_hex(8)}"
                os.replace(str(target), str(backup))
            try:
                os.replace(str(staging), str(target))
            except BaseException:
                if backup is not None and backup.exists() and not target.exists():
                    os.replace(str(backup), str(target))
                raise
            if backup is not None and backup.exists():
                shutil.rmtree(backup)
        except BaseException:
            if staging.exists():
                shutil.rmtree(staging, ignore_errors=True)
            raise
    _atomic_write(wrapper, wrapper_text(), mode=0o755)
    return target, wrapper


@dataclasses.dataclass(frozen=True)
class RestoreInvocation:
    """Behavior persisted by the boot unit and used by immediate restoration."""

    tool: str = DEFAULT_TOOL
    marker: str = commands.DEFAULT_MARKER
    max_relays: int = model.DEFAULT_MAX_RELAYS
    host: str | None = None
    skip_hostname_check: bool = False

    def __post_init__(self) -> None:
        validate_tool_path(self.tool)
        commands.MarkerConfig(self.marker)

    def argv(self) -> tuple[str, ...]:
        args = (self.tool, "apply", "--boot", "--execute", "--topology", TOPOLOGY_INPUT,
                "--facts", FACTS_INPUT, "--marker", self.marker, "--max-relays", str(self.max_relays))
        if self.host:
            args += ("--host", self.host)
        if self.skip_hostname_check:
            args += ("--skip-hostname-check",)
        return args


def systemd_arg(value: str) -> str:
    """Quote one ExecStart argument, including systemd specifier and variable expansion."""
    if any(ord(c) < 32 for c in value):
        raise ValueError("service arguments must not contain control characters")
    return '"' + value.replace('\\', '\\\\').replace('"', '\\"').replace('%', '%%').replace('$', '$$') + '"'


def unit_text(tool: str = DEFAULT_TOOL, *, invocation: RestoreInvocation | None = None) -> str:
    """The unit file of ``fabric-table.service``."""
    invocation = invocation or RestoreInvocation(tool=tool)
    return "\n".join([
        "[Unit]",
        "Description=Fabric relay table of directly cabled DGX Sparks (fabric-tool)",
        "Documentation=file:///usr/local/lib/fabric-tool/README.md",
        "After=network-online.target",
        "Wants=network-online.target",
        "",
        "[Service]",
        "Type=oneshot",
        "ExecStart=" + " ".join(systemd_arg(arg) for arg in invocation.argv()),
        "ExecReload=" + " ".join(systemd_arg(arg) for arg in invocation.argv()),
        "RemainAfterExit=yes",
        "TimeoutStartSec=300",
        "",
        "[Install]",
        "WantedBy=multi-user.target",
        "",
    ])


def recovery_service_text() -> str:
    """Run checks in the retained service's cgroup so markers survive each check."""
    return ("[Unit]\nDescription=Reconcile missing local fabric relay state\n\n"
            "[Service]\nType=oneshot\n"
            f"ExecStart=/usr/bin/systemctl reload-or-restart {UNIT_NAME}\n"
            "TimeoutStartSec=330\n")


def recovery_timer_text() -> str:
    """Retry incomplete restoration without overlapping local reconciliation jobs."""
    return ("[Unit]\nDescription=Check local fabric relay state periodically\n\n"
            "[Timer]\nOnActiveSec=15s\nOnUnitInactiveSec=15s\nAccuracySec=1s\n"
            f"Unit={RECOVERY_SERVICE}\n\n[Install]\nWantedBy=timers.target\n")


def wrapper_text() -> str:
    """The ``fabric-tool`` entry point the unit runs: the package copied to ``LIB_DIR``."""
    return ("#!/usr/bin/env python3\n"
            "import sys\n"
            f"sys.path.insert(0, {LIB_DIR!r})\n"
            "from fabric_tool.cli import main\n"
            "sys.exit(main())\n")


@dataclasses.dataclass(frozen=True)
class BootPlan:
    """The files ``install-boot`` writes and the commands it runs."""

    topology_path: str
    facts_path: str
    unit: str
    files: tuple[tuple[str, str], ...]     # (destination, content)

    @property
    def commands(self) -> tuple[str, ...]:
        return ("systemctl daemon-reload", f"systemctl enable {UNIT_NAME} {RECOVERY_TIMER}")


def plan(topology_path: str, facts_path: str, tool: str = DEFAULT_TOOL, *,
         invocation: RestoreInvocation | None = None, topology_text: str | None = None,
         facts_text: str | None = None) -> BootPlan:
    """The unit and input files of an ``install-boot`` (the caller passes validated inputs)."""
    topology = topology_text if topology_text is not None else Path(topology_path).read_text(encoding="utf-8")
    facts = facts_text if facts_text is not None else Path(facts_path).read_text(encoding="utf-8")
    return BootPlan(topology_path, facts_path, UNIT_NAME,
                    ((TOPOLOGY_INPUT, topology), (FACTS_INPUT, facts), (f"/etc/systemd/system/{UNIT_NAME}",
                                                                       unit_text(tool, invocation=invocation)),
                     (f"/etc/systemd/system/{RECOVERY_SERVICE}", recovery_service_text()),
                     (f"/etc/systemd/system/{RECOVERY_TIMER}", recovery_timer_text())))


def install(spec: BootPlan, *, root: str = "/", execute: bool) -> list[str]:
    """Write the unit and inputs atomically; with ``root`` (tests) under that directory, else enable the unit."""
    written = []
    for destination, content in spec.files:
        path = Path(root) / destination.lstrip("/")
        _atomic_write(path, content, mode=0o644)
        written.append(str(path))
    if root != "/":
        return written
    if execute:
        for command in spec.commands:
            subprocess.run(command.split(), check=True)
    return written


def _wait_for_restoration() -> None:
    """A stopped systemctl client can leave its manager-side reload job running."""
    deadline = time.monotonic() + 330
    while True:
        result = subprocess.run(["systemctl", "show", UNIT_NAME, "--property=ActiveState", "--property=Job"],
                                check=True, capture_output=True, text=True, timeout=10)
        state = dict(line.split("=", 1) for line in result.stdout.splitlines() if "=" in line)
        if state.get("ActiveState") not in ("activating", "reloading") and state.get("Job") in ("", "0"):
            return
        if time.monotonic() >= deadline:
            raise TimeoutError("fabric restoration is still running; boot inputs were retained")
        time.sleep(0.1)


def stop_reconciliation() -> None:
    """Stop scheduling and wait for restoration before changing its code or inputs."""
    if Path(f"/etc/systemd/system/{RECOVERY_TIMER}").exists():
        subprocess.run(["systemctl", "stop", RECOVERY_TIMER], check=True)
    if Path(f"/etc/systemd/system/{RECOVERY_SERVICE}").exists():
        subprocess.run(["systemctl", "stop", RECOVERY_SERVICE], check=True)
    _wait_for_restoration()


def remove(*, root: str = "/", execute: bool) -> list[str]:
    """Remove the unit and the copied inputs; with ``root`` (tests) under that directory."""
    removed = []
    if root == "/" and execute:
        stop_reconciliation()
        # `systemctl disable` fails for a unit file that does not exist; a second removal must not.
        for unit in (RECOVERY_TIMER, UNIT_NAME):
            if Path(f"/etc/systemd/system/{unit}").exists():
                subprocess.run(["systemctl", "disable", unit], check=True)
    for destination in (f"/etc/systemd/system/{UNIT_NAME}", f"/etc/systemd/system/{RECOVERY_SERVICE}",
                        f"/etc/systemd/system/{RECOVERY_TIMER}", TOPOLOGY_INPUT, FACTS_INPUT):
        path = Path(root) / destination.lstrip("/")
        if path.exists():
            path.unlink()
            removed.append(str(path))
    _rmdir_if_empty(Path(root) / INPUT_DIR.lstrip("/"))
    if root == "/" and execute:
        subprocess.run(["systemctl", "daemon-reload"], check=True)
    return removed


def _rmdir_if_empty(directory: Path) -> None:
    try:
        directory.rmdir()
    except OSError:
        pass


def copy_inputs(topology_path: str, facts_path: str, *, root: str = "/") -> list[str]:
    """Copy validated inputs to ``/etc/fabric-table/`` atomically (used by ``install-boot`` before the unit runs)."""
    written = []
    for source, destination in ((topology_path, TOPOLOGY_INPUT), (facts_path, FACTS_INPUT)):
        target = Path(root) / destination.lstrip("/")
        _atomic_write(target, Path(source).read_text(encoding="utf-8"), mode=0o644)
        written.append(str(target))
    return written


def marker_of(record: dict | None) -> str | None:
    """The marker path a boot record names, for status output."""
    return str(record.get("marker")) if record and record.get("marker") else commands.DEFAULT_MARKER

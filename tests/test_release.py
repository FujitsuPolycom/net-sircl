"""Standalone release contracts: sources, examples, identities and distributable bytes."""
import ctypes
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ReleaseTests(unittest.TestCase):
    def test_release_transport_source_bytes_match_manifest(self):
        manifest = json.loads((ROOT / "SOURCE.json").read_text())
        excluded = {".git", "build", ".core-build", "dist", "test-results", ".codegraph"}
        sources = {path.relative_to(ROOT).as_posix() for path in ROOT.rglob("*")
                   if path.is_file() and path.suffix in {".c", ".h", ".cc", ".cpp", ".cxx", ".hpp"}
                   and not set(path.relative_to(ROOT).parts) & excluded}
        self.assertEqual(set(manifest["source_sha256"]), sources)
        for name, expected in manifest["source_sha256"].items():
            with self.subTest(path=name):
                self.assertEqual(hashlib.sha256((ROOT / name).read_bytes()).hexdigest(), expected)

    @unittest.skipUnless((ROOT / ".git").exists(), "source archive has no Git index; packaging requires a checkout")
    def test_archive_reproducible_and_complete(self):
        with tempfile.TemporaryDirectory() as tmp:
            archives = [Path(tmp) / name for name in ("first.tar.gz", "second.tar.gz")]
            # An untracked file inside a shipped directory must never enter the archive.
            with tempfile.NamedTemporaryFile(dir=ROOT / "docs", suffix=".md"):
                for path in archives:
                    subprocess.run([sys.executable, str(ROOT / "transport-core/tools/package.py"),
                                    "--output", str(path)], check=True)
            self.assertEqual(archives[0].read_bytes(), archives[1].read_bytes())
            version = (ROOT / "net-sircl/VERSION").read_text().strip()
            prefix = f"net-sircl-{version}/"
            with tarfile.open(archives[0]) as archive:
                members = archive.getmembers()
                raw_names = {m.name for m in members}
                self.assertEqual(len(raw_names), len(members))
                for member in members:
                    self.assertTrue(member.name.startswith(prefix), f"missing versioned root dir: {member.name}")
                names = {m.name[len(prefix):] for m in members}
                tracked = set(filter(None, subprocess.check_output(
                    ["git", "ls-files", "-z"], cwd=ROOT).decode().split("\0")))
                self.assertEqual(names, tracked)
                for required in ("README.md", "LICENSE", "NOTICE", "Makefile", "SOURCE.json",
                                 "examples/pair.topology", "examples/ring4-two-hca.topology",
                                 ".github/workflows/ci.yml",
                                 "net-sircl/nccl/LICENSE.txt", "docs/transport-core.md",
                                 "RELEASE_NOTES-0.1.1.md", "RELEASE_NOTES-0.1.2.md", "RELEASE_NOTES-0.1.3.md",
                                 "net-sircl/ROUTE-ALLOWANCE.md", "net-sircl/net_sircl.map",
                                 "net-sircl/net_sircl_tuner.h", "net-sircl/nccl/tuner_v4.h",
                                 "examples/torch_teardown.py", "scripts/check_teardown.py",
                                 "scripts/check_channels.py", "scripts/check_compat.py",
                                 "net-sircl/PROFILING.md", "net-sircl/net_sircl_plan.h",
                                 "net-sircl/net_sircl_plan.c", "net-sircl/net_sircl_admission.h",
                                 "net-sircl/net_sircl_profile.h", "net-sircl/net_sircl_compat.h",
                                 "fabric-tool/LICENSE", "fabric-tool/NOTICE", "fabric-tool/VERSION",
                                 "fabric-tool/mesh_marker.c", "fabric-tool/fabric_tool/cli.py",
                                 "fabric-tool/fabric-tool", "fabric-tool/tests/test_plan.py"):
                    self.assertIn(required, names)
                modes = {m.name[len(prefix):]: m.mode for m in members}
                self.assertEqual(modes["fabric-tool/fabric-tool"], 0o755)
                self.assertEqual(modes["README.md"], 0o644)
                for member in members:
                    rel = member.name[len(prefix):]
                    self.assertTrue(member.isfile())
                    self.assertNotIn("..", Path(member.name).parts)
                    self.assertFalse(set(Path(rel).parts) & {".git", "build", ".core-build", "dist", "test-results"})
                    self.assertEqual(archive.extractfile(member).read(), (ROOT / rel).read_bytes())
                    self.assertEqual(member.mtime, 0)

    def test_version_strings_agree(self):
        # One version per component, stated in several places: none may drift from its VERSION file.
        plugin = (ROOT / "net-sircl/VERSION").read_text().strip()
        core = (ROOT / "transport-core/VERSION").read_text().strip()
        fabric = (ROOT / "fabric-tool/VERSION").read_text().strip()
        manifest = json.loads((ROOT / "SOURCE.json").read_text())
        self.assertEqual(manifest["plugin_version"], plugin)
        self.assertEqual(manifest["core_version"], core)
        self.assertEqual(manifest["fabric_tool"]["version"], fabric)
        header = (ROOT / "transport-core/include/sircl_core/core.h").read_text()
        self.assertIn(f'#define SIRCL_CORE_VERSION "{core}"', header)
        self.assertIn(f"#define SIRCL_CORE_ABI {manifest['core_abi']}u", header)
        self.assertIn(f"#define NET_SIRCL_VERSION {manifest['plugin_wire_version']} ",
                      (ROOT / "net-sircl/net_sircl.h").read_text())
        self.assertIn(f"Version **{plugin}**", (ROOT / "README.md").read_text())
        self.assertIn(f"Version **{fabric}**", (ROOT / "fabric-tool/README.md").read_text())
        self.assertIn(f"Version {core}, ABI", (ROOT / "transport-core/README.md").read_text())
        self.assertTrue((ROOT / f"RELEASE_NOTES-{plugin}.md").is_file())
        ci_text = (ROOT / ".github/workflows/ci.yml").read_text()
        self.assertIn('VERSION="$(cat net-sircl/VERSION)"', ci_text)
        self.assertIn('dist/net-sircl-${VERSION}.tar.gz', ci_text)

    def test_release_identity_is_built_in(self):
        subprocess.run(["make", "-C", str(ROOT / "net-sircl"), "emu"], check=True)
        library = ctypes.CDLL(str(ROOT / "net-sircl/libnccl-net-sircl-emu.so"))
        version = (ROOT / "net-sircl/VERSION").read_text().strip()
        self.assertEqual(ctypes.c_char_p(ctypes.addressof(
            ctypes.c_char.in_dll(library, "net_sircl_release"))).value.decode(), version)
        identity = subprocess.check_output([sys.executable, str(ROOT / "transport-core/tools/identity.py")]).strip()
        self.assertTrue(identity in (ROOT / "net-sircl/libnccl-net-sircl-emu.so").read_bytes(),
                        "compiled emulator lacks the expected transport source identity; rebuild it from this source tree")

    def test_all_example_routes_parse(self):
        subprocess.run(["make", "-C", str(ROOT / "net-sircl"), "emu"], check=True)
        library = ctypes.CDLL(str(ROOT / "net-sircl/libnccl-net-sircl-emu.so"))
        routes = library.net_sircl_topology_routes
        routes.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_size_t]
        for name, size in (("pair", 2), ("ring4", 4), ("ring4-two-hca", 4), ("ring8", 8), ("path4", 4)):
            for position in range(size):
                output = ctypes.create_string_buffer(4096)
                self.assertEqual(routes(str(ROOT / f"examples/{name}.topology").encode(), position,
                                        output, len(output)), 0, output.value)
                self.assertEqual(len(output.value.decode().strip(";").split(";")), size - 1)


if __name__ == "__main__":
    unittest.main()

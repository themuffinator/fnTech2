#!/usr/bin/env python3
"""Release packaging, auditing, PE/ELF verification, and workflow contract tests."""

from __future__ import annotations

import struct
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import check_elf_glibc
import package_release
import render_packaging_manifests
import verify_release_layout
import windows_pe


def _make_minimal_pe(machine: int, *, dll_imports: list[str] | None = None) -> bytes:
    """Build a tiny, syntactically valid PE image with optional import table for unit tests."""
    is_64 = machine == windows_pe.PE_AMD64
    opt_magic = 0x20B if is_64 else 0x10B
    opt_size = 240 if is_64 else 224
    pe_ofs = 0x80
    sec_ofs = pe_ofs + 24 + opt_size
    raw_ofs = 0x400
    rva_base = 0x1000

    rdata = bytearray()
    import_rva = 0
    import_size = 0
    if dll_imports:
        import_rva = rva_base
        num_desc = len(dll_imports) + 1
        desc_table_size = num_desc * 20
        import_size = desc_table_size
        rdata.extend(b"\x00" * desc_table_size)
        for idx, dll_name in enumerate(dll_imports):
            name_rva = rva_base + len(rdata)
            rdata.extend(dll_name.encode("ascii") + b"\x00")
            struct.pack_into("<IIIII", rdata, idx * 20, 0, 0, 0, name_rva, 0)

    raw_size = max(0x200, ((len(rdata) + 0x1FF) // 0x200) * 0x200)
    buf = bytearray(raw_ofs + raw_size)
    buf[0:2] = b"MZ"
    struct.pack_into("<I", buf, 60, pe_ofs)
    buf[pe_ofs : pe_ofs + 4] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", buf, pe_ofs + 4, machine, 1, 0, 0, 0, opt_size, 0x0002)

    opt = pe_ofs + 24
    struct.pack_into("<H", buf, opt, opt_magic)
    dir_count_ofs = opt + (108 if is_64 else 92)
    dir_ofs = opt + (112 if is_64 else 96)
    struct.pack_into("<I", buf, dir_count_ofs, 16)
    struct.pack_into("<II", buf, dir_ofs + 8, import_rva, import_size)

    buf[sec_ofs : sec_ofs + 6] = b".rdata"
    struct.pack_into("<IIII", buf, sec_ofs + 8, max(len(rdata), 16), rva_base, raw_size, raw_ofs)
    buf[raw_ofs : raw_ofs + len(rdata)] = rdata
    return bytes(buf)


class PackageReleaseTests(unittest.TestCase):
    def test_unified_windows_and_single_tarball_layout_and_audit(self) -> None:
        with tempfile.TemporaryDirectory(prefix="fntech2_pkg_unit_") as tmp:
            tmp_path = Path(tmp)
            win64 = tmp_path / "win64_in"
            win32 = tmp_path / "win32_in"
            linux = tmp_path / "linux_in"
            win64.mkdir()
            win32.mkdir()
            linux.mkdir()

            pe64 = _make_minimal_pe(windows_pe.PE_AMD64, dll_imports=["KERNEL32.dll", "USER32.dll"])
            pe32 = _make_minimal_pe(windows_pe.PE_I386, dll_imports=["KERNEL32.dll", "USER32.dll"])
            for name in ("fntech2.exe", "fntech2.ded.exe", "fntech2-launcher.exe"):
                (win64 / name).write_bytes(pe64)
            for name in ("fntech2.exe", "fntech2.ded.exe"):
                (win32 / name).write_bytes(pe32)
            for name in ("fntech2", "fntech2.ded", "fntech2-launcher"):
                (linux / name).write_bytes(b"\x7fELF-placeholder")

            win_zip = tmp_path / "fntech2-0.1.0-windows-unified.zip"
            package_release.build_unified_windows(
                win64, win32, win_zip, prefix="fntech2-0.1.0-windows-unified"
            )
            summary_win = verify_release_layout.verify_release_layout(win_zip)
            self.assertIn("release zip ok", summary_win)

            lin_tgz = tmp_path / "fntech2-0.1.0-linux-x86_64.tar.gz"
            package_release.build_single_archive(
                linux, lin_tgz, prefix="fntech2-0.1.0-linux-x86_64"
            )
            summary_lin = verify_release_layout.verify_release_layout(lin_tgz)
            self.assertIn("release tarball ok", summary_lin)

            # Corrupt bundled fntech2-pkg.fnz inside a zip must fail audit
            bad_zip = tmp_path / "tampered.zip"
            with zipfile.ZipFile(bad_zip, "w") as zf:
                zf.writestr("fntech2-pkg.fnz", b"not-a-valid-zip")
            self.assertTrue(package_release.audit_archive(bad_zip))

    def test_windows_pe_dependency_validator(self) -> None:
        good_pe = _make_minimal_pe(windows_pe.PE_AMD64, dll_imports=["KERNEL32.dll", "VCRUNTIME140.dll"])
        info = windows_pe.validate_windows_runtime_dependencies(good_pe, name="good.exe", allow_msvc_crt=True)
        self.assertIsNotNone(info)
        with self.assertRaises(ValueError):
            windows_pe.validate_windows_runtime_dependencies(good_pe, name="good.exe", allow_msvc_crt=False)

        bad_pe = _make_minimal_pe(windows_pe.PE_AMD64, dll_imports=["KERNEL32.dll", "libstdc++-6.dll"])
        with self.assertRaises(ValueError):
            windows_pe.validate_windows_runtime_dependencies(bad_pe, name="bad.exe", allow_msvc_crt=True)

        steam_pe = _make_minimal_pe(windows_pe.PE_AMD64, dll_imports=["KERNEL32.dll", "steam_api64.dll"])
        with self.assertRaises(ValueError):
            windows_pe.validate_windows_runtime_dependencies(steam_pe, name="steam.exe", allow_msvc_crt=True)

    def test_glibc_version_comparison(self) -> None:
        self.assertTrue(check_elf_glibc.version_greater("2.39", "2.38"))
        self.assertTrue(check_elf_glibc.version_greater("2.34.1", "2.34"))
        self.assertFalse(check_elf_glibc.version_greater("2.31", "2.39"))
        self.assertFalse(check_elf_glibc.version_greater("2.39", "2.39"))

    def test_packaging_manifests_render_and_validate(self) -> None:
        with tempfile.TemporaryDirectory(prefix="fntech2_manifests_") as tmp:
            written = render_packaging_manifests.render_manifests(
                Path(tmp),
                version="0.1.0",
                win_sha256="a" * 64,
                macos_sha256="b" * 64,
            )
            self.assertEqual(len(written), 4)

    def test_release_workflow_enforces_ordinary_draft_and_engine_only_policy(self) -> None:
        wf = (ROOT / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
        self.assertIn("-Dbuild-game=false", wf)
        self.assertIn("-Dbuild-rerelease-game=false", wf)
        self.assertIn("draft: true", wf)
        self.assertIn("prerelease: false", wf)
        self.assertNotIn("prerelease: true", wf)
        self.assertIn("verify_release_layout.py", wf)
        self.assertIn("check_windows_runtime_deps.py", wf)
        self.assertIn("check_elf_glibc.py", wf)
        self.assertIn("render_packaging_manifests.py", wf)

    def test_single_targz_preserves_elf_exec_bit_and_is_deterministic(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            stage = Path(tmp) / "stage"
            stage.mkdir()
            (stage / "fntech2").write_bytes(b"\x7fELF\x02\x01\x01\x00dummy-client")
            (stage / "fntech2.ded").write_bytes(b"\x7fELF\x02\x01\x01\x00dummy-ded")
            tar_a = Path(tmp) / "a.tar.gz"
            tar_b = Path(tmp) / "b.tar.gz"
            package_release.build_single_archive(stage, tar_a, prefix="fntech2-test")
            package_release.build_single_archive(stage, tar_b, prefix="fntech2-test")
            self.assertEqual(tar_a.read_bytes(), tar_b.read_bytes())
            with tarfile.open(tar_a, "r:gz") as tf:
                by_name = {m.name: m for m in tf.getmembers()}
                self.assertEqual(by_name["fntech2-test/fntech2"].mode, 0o755)
                self.assertEqual(by_name["fntech2-test/fntech2.ded"].mode, 0o755)
                self.assertEqual(by_name["fntech2-test/fntech2-pkg.fnz"].mode, 0o644)
                self.assertEqual(by_name["fntech2-test/manual/index.html"].mode, 0o644)


if __name__ == "__main__":
    unittest.main()

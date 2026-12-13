from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def test_msvc_toolset_guard_template_enforces_version_arch_and_detect_mismatch() -> None:
    guard = (ROOT / "inc" / "common" / "msvc_toolset_guard.h.in").read_text(encoding="utf-8")
    assert "#if _MSC_VER != @FNTECH2_CONFIGURED_MSC_VER@" in guard
    assert "#if !defined(@FNTECH2_CONFIGURED_MSC_ARCH_MACRO@)" in guard
    assert '#pragma detect_mismatch("fntech2_msc_ver", "@FNTECH2_CONFIGURED_MSC_VER@")' in guard
    assert '#pragma detect_mismatch("fntech2_msc_arch", "@FNTECH2_CONFIGURED_MSC_ARCH@")' in guard
    assert "meson setup --wipe" in guard


def test_meson_build_wires_msvc_toolset_guard_for_c_and_cpp() -> None:
    meson_build = (ROOT / "meson.build").read_text(encoding="utf-8")
    assert "inc/common/msvc_toolset_guard.h.in" in meson_build
    assert "output: 'msvc_toolset_guard.h'" in meson_build
    assert "msvc_guard_arg = '/FI' + (meson.current_build_dir() / 'msvc_toolset_guard.h')" in meson_build
    assert "add_project_arguments(msvc_guard_arg, language: 'c')" in meson_build
    assert "add_project_arguments(msvc_guard_arg, language: 'cpp')" in meson_build
    assert "MSVC C/C++ compiler mismatch:" in meson_build
    assert "MSVC toolset mismatch: this build directory was configured with MSVC" in meson_build


def test_build_release_ps1_hardens_vs_selection_isolation_and_wipe_args() -> None:
    script = (ROOT / ".vscode" / "build-release.ps1").read_text(encoding="utf-8")
    assert "[string]$Toolset =" in script
    assert "function Get-ConfiguredMsvcInfo" in script
    assert "function Resolve-VisualStudioInstallation" in script
    assert "function Clear-InheritedVisualStudioEnvironment" in script
    assert "function Get-ActiveMsvcInfo" in script
    # Wipe fallback must preserve $buildPath ($setupArgs[1]) rather than slicing from [2..].
    assert "$setupArgs[2..($setupArgs.Count - 1)]" not in script
    assert "@('setup', '--wipe') + $setupArgs[1..($setupArgs.Count - 1)]" in script
    # Fresh selection must prefer stable VS over prerelease.
    assert "latest stable Visual Studio" in script
    assert "matched configured build directory MSVC" in script


def test_build_md_documents_msvc_toolset_consistency() -> None:
    build_md = (ROOT / "BUILD.md").read_text(encoding="utf-8")
    assert "Keep one MSVC toolset per build directory" in build_md
    assert "__std_unique_4" in build_md
    assert "meson setup --wipe" in build_md
    assert "msvc_toolset_guard.h" in build_md


def test_build_release_ps1_syntax_and_toolset_resolver() -> None:
    shell = shutil.which("pwsh") or shutil.which("powershell")
    if not shell or sys.platform != "win32":
        return

    script_path = str(ROOT / ".vscode" / "build-release.ps1")
    ps_code = f"""
$ErrorActionPreference = 'Stop'
$tokens = $null
$errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile('{script_path}', [ref]$tokens, [ref]$errors)
if ($errors -and $errors.Count -gt 0) {{
    throw ('PowerShell parse errors: ' + (($errors | ForEach-Object {{ $_.Message }}) -join '; '))
}}

# Load helper functions directly from AST without executing the script body.
foreach ($fn in $ast.FindAll({{ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] }}, $false)) {{
    Invoke-Expression $fn.Extent.Text
}}

$installs = @(
    [pscustomobject]@{{
        InstallationPath = 'C:\\VS\\18\\Insiders'
        DisplayName = 'Visual Studio Community 2026'
        InstallationVersion = '18.4.11506.43'
        ParsedVersion = [version]'18.4.11506.43'
        ProductLineVersion = '18'
        IsPrerelease = $true
        VcToolsVersion = '14.50.35717'
        MsvcMajorMinor = '19.50'
    }},
    [pscustomobject]@{{
        InstallationPath = 'C:\\VS\\2022\\Community'
        DisplayName = 'Visual Studio Community 2022'
        InstallationVersion = '17.14.36811.4'
        ParsedVersion = [version]'17.14.36811.4'
        ProductLineVersion = '2022'
        IsPrerelease = $false
        VcToolsVersion = '14.44.35207'
        MsvcMajorMinor = '19.44'
    }}
)

# 1. Fresh directory in auto mode prefers stable VS 2022 over VS 2026 Insiders.
$fresh = Resolve-VisualStudioInstallation -Installations $installs -RequestedToolset 'auto' -ConfiguredMsvc $null -PreferFreshSelection $true
if ($fresh.Installation.MsvcMajorMinor -ne '19.44') {{ throw "Expected 19.44 for fresh auto, got $($fresh.Installation.MsvcMajorMinor)" }}

# 2. Existing directory configured with VS 2026 (19.50) in auto mode matches VS 2026.
$cfg2026 = [pscustomobject]@{{ Id = 'msvc'; Version = '19.50.35724'; MajorMinor = '19.50'; Arch = 'x64' }}
$matched = Resolve-VisualStudioInstallation -Installations $installs -RequestedToolset 'auto' -ConfiguredMsvc $cfg2026 -PreferFreshSelection $false
if ($matched.Installation.MsvcMajorMinor -ne '19.50') {{ throw "Expected 19.50 match, got $($matched.Installation.MsvcMajorMinor)" }}

# 3. Existing directory with -Reconfigure in auto mode returns to latest stable VS 2022.
$reconf = Resolve-VisualStudioInstallation -Installations $installs -RequestedToolset 'auto' -ConfiguredMsvc $cfg2026 -PreferFreshSelection $true
if ($reconf.Installation.MsvcMajorMinor -ne '19.44') {{ throw "Expected 19.44 on reconfigure, got $($reconf.Installation.MsvcMajorMinor)" }}

# 4. Explicit toolset overrides work for year, major, and MSVC version.
$vs2022 = Resolve-VisualStudioInstallation -Installations $installs -RequestedToolset '2022' -ConfiguredMsvc $cfg2026 -PreferFreshSelection $false
if ($vs2022.Installation.MsvcMajorMinor -ne '19.44') {{ throw 'Expected 2022 -> 19.44' }}
$vs2026 = Resolve-VisualStudioInstallation -Installations $installs -RequestedToolset '19.50' -ConfiguredMsvc $null -PreferFreshSelection $true
if ($vs2026.Installation.MsvcMajorMinor -ne '19.50') {{ throw 'Expected 19.50 -> 19.50' }}
$prerelease = Resolve-VisualStudioInstallation -Installations $installs -RequestedToolset 'prerelease' -ConfiguredMsvc $null -PreferFreshSelection $true
if ($prerelease.Installation.MsvcMajorMinor -ne '19.50') {{ throw 'Expected prerelease -> 19.50' }}

# 5. If only prerelease VS exists, fresh auto falls back to prerelease.
$onlyInsiders = @($installs[0])
$fallback = Resolve-VisualStudioInstallation -Installations $onlyInsiders -RequestedToolset 'auto' -ConfiguredMsvc $null -PreferFreshSelection $true
if ($fallback.Installation.MsvcMajorMinor -ne '19.50') {{ throw 'Expected fallback to 19.50' }}
"""
    proc = subprocess.run(
        [shell, "-NoProfile", "-Command", ps_code],
        capture_output=True,
        text=True,
        check=False,
    )
    assert proc.returncode == 0, f"PowerShell check failed:\nSTDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}"

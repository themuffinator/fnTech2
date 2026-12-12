[CmdletBinding()]
param(
	[ValidateSet('Debug', 'Release', 'RelWithDebInfo')]
	[string]$Configuration = 'RelWithDebInfo',

	[ValidateSet('x64', 'Win32')]
	[string]$Platform = 'x64',

	[ValidateSet('client', 'dedicated', 'launcher', 'both', 'all')]
	[string]$Target = 'all',

	[string]$BuildDir = '',

	[switch]$SetupOnly,
	[switch]$Reconfigure,
	[switch]$RunTests,
	[switch]$RunPytest,
	[switch]$WithCurl,
	[switch]$BuildGame,
	[switch]$BuildRereleaseGame,
	[switch]$StrictWarnings,

	[ValidateSet('auto', 'enabled', 'disabled')]
	[string]$Vulkan = 'auto',

	[ValidateSet('auto', 'enabled', 'disabled')]
	[string]$RmlUi = 'auto',

	[ValidateSet('auto', 'enabled', 'disabled')]
	[string]$Launcher = 'auto',

	[switch]$Install,
	[string]$DestDir = $(if ($env:FNTECH2_MESON_DESTDIR) { $env:FNTECH2_MESON_DESTDIR } else { '' })
)

$ErrorActionPreference = 'Stop'

function Convert-BuildType {
	param([string]$SelectedConfiguration)

	switch ($SelectedConfiguration) {
		'Debug' { return 'debug' }
		'RelWithDebInfo' { return 'debugoptimized' }
		default { return 'release' }
	}
}

function Resolve-CommandPath {
	param(
		[string]$Name,
		[string]$Override
	)

	if ($Override) {
		if (Test-Path $Override) {
			return (Resolve-Path $Override).Path
		}
		throw "$Name path does not exist: $Override"
	}

	$cmd = Get-Command $Name -ErrorAction SilentlyContinue
	if ($cmd) {
		return $cmd.Source
	}

	throw "Unable to locate $Name. Install Meson/Ninja or add them to PATH."
}

function Import-MsvcEnvironment {
	param([string]$SelectedPlatform)

	if ($env:OS -ne 'Windows_NT') {
		return
	}

	$arch = if ($SelectedPlatform -eq 'Win32') { 'x86' } else { 'amd64' }

	$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
	if (-not (Test-Path $vswhere)) {
		if (Get-Command cl.exe -ErrorAction SilentlyContinue) {
			return
		}
		throw 'Visual Studio discovery tool was not found and no MSVC environment is active.'
	}

	$installation = & $vswhere -latest -prerelease -products * `
		-requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
	if (-not $installation) {
		$installation = & $vswhere -latest -products * `
			-requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
	}
	if (-not $installation) {
		throw 'A Visual Studio installation with the MSVC x86/x64 tools was not found.'
	}

	$devCmd = Join-Path $installation 'Common7\Tools\VsDevCmd.bat'
	$environmentCommand = "`"$devCmd`" -no_logo -arch=$arch -host_arch=amd64 >nul && set"
	$environmentLines = & cmd.exe /d /s /c $environmentCommand
	if ($LASTEXITCODE -ne 0) {
		throw "Visual Studio environment setup failed for $SelectedPlatform."
	}

	foreach ($line in $environmentLines) {
		if ($line -match '^([^=]+)=(.*)$') {
			Set-Item -Path "Env:$($matches[1])" -Value $matches[2]
		}
	}
}

function Repair-EmptySubprojectDirectories {
	param([string]$WorkspaceRoot)

	$subprojectsDir = Join-Path $WorkspaceRoot 'subprojects'
	if (-not (Test-Path -LiteralPath $subprojectsDir)) {
		return
	}

	# Keep tracked packagefiles, the optional rerelease-game submodule mount,
	# and Meson's wrap download cache. Any other empty directory under
	# subprojects/ causes Meson to abort with "Subproject exists but has no
	# meson.build file" instead of unpacking the corresponding .wrap file.
	$protected = @('packagefiles', 'rerelease-game', 'packagecache')
	$emptyDirs = @(Get-ChildItem -LiteralPath $subprojectsDir -Directory -ErrorAction SilentlyContinue | Where-Object {
		$_.Name -notin $protected -and (Get-ChildItem -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue).Count -eq 0
	})

	foreach ($dir in $emptyDirs) {
		Write-Host "Removing empty stale subproject directory: subprojects/$($dir.Name)"
		Remove-Item -LiteralPath $dir.FullName -Force
	}
}

function Resolve-DefaultBuildDir {
	param(
		[string]$SelectedPlatform,
		[string]$SelectedConfiguration
	)

	$archSlug = if ($SelectedPlatform -eq 'Win32') { 'win32' } else { 'win64' }
	switch ($SelectedConfiguration) {
		'Debug' { return "meson\build\$archSlug-debug" }
		'Release' { return "meson\build\$archSlug-release" }
		default { return "meson\build\$archSlug-dev" }
	}
}

function Resolve-BuildPath {
	param(
		[string]$WorkspaceRoot,
		[string]$SelectedBuildDir
	)

	if ([System.IO.Path]::IsPathRooted($SelectedBuildDir)) {
		return $SelectedBuildDir
	}
	return (Join-Path $WorkspaceRoot $SelectedBuildDir)
}

function Get-ConfiguredTargetNames {
	param(
		[string]$MesonPath,
		[string]$BuildPath
	)

	$names = New-Object System.Collections.Generic.HashSet[string]([System.StringComparer]::OrdinalIgnoreCase)
	try {
		$raw = & $MesonPath introspect --targets $BuildPath 2>$null
		if ($LASTEXITCODE -eq 0 -and $raw) {
			$parsed = $raw | ConvertFrom-Json
			foreach ($item in $parsed) {
				if ($item.name) {
					[void]$names.Add([string]$item.name)
				}
			}
		}
	} catch {
		# Fall back to building the default target set if introspection fails.
	}
	return $names
}

function Assert-WindowsOutputs {
	param(
		[string]$BuildPath,
		[string]$SelectedTarget,
		[System.Collections.Generic.HashSet[string]]$ConfiguredTargets
	)

	if ($env:OS -ne 'Windows_NT') {
		return
	}

	if ($SelectedTarget -in @('client', 'both', 'all')) {
		$clientExe = Join-Path $BuildPath 'fntech2.exe'
		if (-not (Test-Path -LiteralPath $clientExe)) {
			throw "Client executable was not produced: $clientExe"
		}
	}

	if ($SelectedTarget -in @('dedicated', 'both', 'all')) {
		$dedicatedExe = Join-Path $BuildPath 'fntech2.ded.exe'
		if (-not (Test-Path -LiteralPath $dedicatedExe)) {
			throw "Dedicated server executable was not produced: $dedicatedExe"
		}
	}

	if ($SelectedTarget -in @('launcher', 'all') -and $ConfiguredTargets.Contains('fntech2-launcher')) {
		$launcherExe = Join-Path $BuildPath 'fntech2-launcher.exe'
		if (-not (Test-Path -LiteralPath $launcherExe)) {
			throw "Launcher executable was not produced: $launcherExe"
		}
	}
}

function Invoke-MesonInstall {
	param(
		[string]$MesonPath,
		[string]$BuildPath,
		[string]$SelectedDestDir
	)

	$installArgs = @('install', '-C', $BuildPath, '--no-rebuild')
	if ($SelectedDestDir) {
		$installArgs += @('--destdir', $SelectedDestDir)
	}
	Write-Host "==> $MesonPath $($installArgs -join ' ')"
	& $MesonPath @installArgs
	if ($LASTEXITCODE -ne 0) {
		throw 'Meson install failed.'
	}
}

$workspaceRoot = Split-Path -Parent $PSScriptRoot
if (-not $BuildDir) {
	if ($env:FNTECH2_MESON_BUILD_DIR) {
		$BuildDir = $env:FNTECH2_MESON_BUILD_DIR
	} else {
		$BuildDir = Resolve-DefaultBuildDir -SelectedPlatform $Platform -SelectedConfiguration $Configuration
	}
}
$buildPath = Resolve-BuildPath -WorkspaceRoot $workspaceRoot -SelectedBuildDir $BuildDir
$buildType = Convert-BuildType -SelectedConfiguration $Configuration
$mesonOverride = if ($env:FNTECH2_MESON) { $env:FNTECH2_MESON } else { '' }

Import-MsvcEnvironment -SelectedPlatform $Platform
Repair-EmptySubprojectDirectories -WorkspaceRoot $workspaceRoot
$mesonPath = Resolve-CommandPath -Name 'meson' -Override $mesonOverride

Write-Host "Meson: $mesonPath"
Write-Host "Configuration: $Configuration ($buildType)"
Write-Host "Platform: $Platform"
Write-Host "Target: $Target"
Write-Host "Build directory: $buildPath"
Write-Host "Vulkan: $Vulkan | RmlUi: $RmlUi | Launcher: $Launcher"

$coreDataPath = Join-Path $buildPath 'meson-private\coredata.dat'
$buildNinjaPath = Join-Path $buildPath 'build.ninja'
$buildClient = ($Target -in @('client', 'both', 'all')).ToString().ToLowerInvariant()
$buildServer = ($Target -in @('dedicated', 'both', 'all')).ToString().ToLowerInvariant()
$launcherOpt = if ($Target -eq 'launcher') { 'enabled' } elseif ($Target -in @('client', 'dedicated', 'both')) { 'disabled' } else { $Launcher }
$curlOpt = if ($WithCurl) { 'auto' } else { 'disabled' }

$setupArgs = @(
	'setup',
	$buildPath,
	"--buildtype=$buildType",
	'--wrap-mode=forcefallback',
	"-Dbuild-client=$buildClient",
	"-Dbuild-server=$buildServer",
	"-Dlauncher=$launcherOpt",
	"-Dvulkan=$Vulkan",
	"-Drmlui=$RmlUi",
	"-Dlibcurl=$curlOpt",
	"-Dbuild-game=$($BuildGame.IsPresent.ToString().ToLowerInvariant())",
	"-Dbuild-rerelease-game=$($BuildRereleaseGame.IsPresent.ToString().ToLowerInvariant())",
	"-Dwerror=$($StrictWarnings.IsPresent.ToString().ToLowerInvariant())",
	'-Dsdl3:default_library=static',
	'-Dsdl3:werror=false',
	'-Dfmt:default_library=static',
	'-Dfmt:werror=false',
	'-Dffmpeg:werror=false',
	'-Dopenal-soft:werror=false',
	'-Dlibpng:werror=false',
	'-Dimgui:werror=false',
	'-Dffmpeg:roq_decoder=enabled',
	'-Dffmpeg:roq_dpcm_decoder=enabled',
	'-Dffmpeg:roq_demuxer=enabled'
)

$isConfigured = (Test-Path -LiteralPath $coreDataPath) -and (Test-Path -LiteralPath $buildNinjaPath)
$needsSetup = $SetupOnly -or $Reconfigure -or (-not $isConfigured)

if ($needsSetup) {
	$isReconfigure = Test-Path -LiteralPath $coreDataPath
	$activeSetupArgs = if ($isReconfigure) {
		@('setup', '--reconfigure') + $setupArgs[1..($setupArgs.Count - 1)]
	} else {
		$setupArgs
	}

	Write-Host "==> $mesonPath $($activeSetupArgs -join ' ')"
	& $mesonPath @activeSetupArgs
	if ($LASTEXITCODE -ne 0) {
		if (-not $isReconfigure) {
			throw 'Meson setup failed.'
		}
		# Reconfigure fails when coredata holds a stale option or compiler identity;
		# retry with --wipe after clearing any empty subproject directories.
		Repair-EmptySubprojectDirectories -WorkspaceRoot $workspaceRoot
		$wipeArgs = @('setup', '--wipe') + $setupArgs[2..($setupArgs.Count - 1)]
		Write-Host 'Meson reconfigure failed; retrying with a clean configuration (--wipe).'
		Write-Host "==> $mesonPath $($wipeArgs -join ' ')"
		& $mesonPath @wipeArgs
		if ($LASTEXITCODE -ne 0) {
			throw 'Meson setup failed.'
		}
	}
}

if ($SetupOnly) {
	Write-Host 'Meson setup completed.'
	exit 0
}

$configuredTargets = Get-ConfiguredTargetNames -MesonPath $mesonPath -BuildPath $buildPath
$compileArgs = @('compile', '-C', $buildPath)
if (-not $RunTests -and $configuredTargets.Count -gt 0) {
	# Build runtime products quickly; native unit tests are built by -RunTests.
	$compileTargets = New-Object System.Collections.Generic.List[string]
	if ($Target -in @('client', 'both', 'all') -and $configuredTargets.Contains('fntech2')) {
		$compileTargets.Add('fntech2')
	}
	if ($Target -in @('dedicated', 'both', 'all') -and $configuredTargets.Contains('fntech2.ded')) {
		$compileTargets.Add('fntech2.ded')
	}
	if ($Target -in @('launcher', 'all') -and $configuredTargets.Contains('fntech2-launcher')) {
		$compileTargets.Add('fntech2-launcher')
	}
	if ($compileTargets.Count -gt 0) {
		$compileArgs += $compileTargets
	}
}

Write-Host "==> $mesonPath $($compileArgs -join ' ')"
& $mesonPath @compileArgs
if ($LASTEXITCODE -ne 0) {
	throw 'Meson compile failed.'
}

Assert-WindowsOutputs -BuildPath $buildPath -SelectedTarget $Target -ConfiguredTargets $configuredTargets

if ($RunTests) {
	$testArgs = @('test', '-C', $buildPath, '--print-errorlogs')
	Write-Host "==> $mesonPath $($testArgs -join ' ')"
	& $mesonPath @testArgs
	if ($LASTEXITCODE -ne 0) {
		throw 'Meson tests failed.'
	}
}

if ($RunPytest) {
	Write-Host '==> python -m pytest'
	& python -m pytest
	if ($LASTEXITCODE -ne 0) {
		throw 'Python tests failed.'
	}
}

if ($Install) {
	Invoke-MesonInstall -MesonPath $mesonPath -BuildPath $buildPath -SelectedDestDir $DestDir
}

Write-Host 'Meson build completed.'

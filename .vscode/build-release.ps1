[CmdletBinding()]
param(
	[ValidateSet('Debug', 'Release', 'RelWithDebInfo')]
	[string]$Configuration = 'RelWithDebInfo',

	[ValidateSet('x64', 'Win32')]
	[string]$Platform = 'x64',

	[ValidateSet('client', 'dedicated', 'launcher', 'both', 'all')]
	[string]$Target = 'all',

	[string]$BuildDir = '',

	[string]$Toolset = $(if ($env:FNTECH2_MSVC_TOOLSET) { $env:FNTECH2_MSVC_TOOLSET } else { 'auto' }),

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

function Get-MsvcMajorMinor {
	param([string]$VersionString)

	if ($VersionString -and ($VersionString -match '(\d+)\.(\d+)')) {
		return "$($matches[1]).$($matches[2])"
	}
	return ''
}

function Convert-VcToolsToMsvcMajorMinor {
	param([string]$VcToolsVersion)

	if ($VcToolsVersion -and ($VcToolsVersion -match '^14\.(\d+)')) {
		return "19.$($matches[1])"
	}
	return ''
}

function Normalize-MsvcArch {
	param([string]$RawArch)

	if (-not $RawArch) {
		return ''
	}
	switch ($RawArch.Trim().ToLowerInvariant()) {
		'x64' { return 'x64' }
		'amd64' { return 'x64' }
		'x86_64' { return 'x64' }
		'x86' { return 'x86' }
		'win32' { return 'x86' }
		'arm64' { return 'arm64' }
		'aarch64' { return 'arm64' }
		'arm' { return 'arm' }
		default { return $RawArch.Trim().ToLowerInvariant() }
	}
}

function Get-ConfiguredMsvcInfo {
	param([string]$BuildPath)

	$compilersPath = Join-Path $BuildPath 'meson-info\intro-compilers.json'
	if (-not (Test-Path -LiteralPath $compilersPath)) {
		return $null
	}

	try {
		$data = Get-Content -LiteralPath $compilersPath -Raw | ConvertFrom-Json
		$hostCompilers = $data.host
		if (-not $hostCompilers) {
			return $null
		}
		$compiler = if ($hostCompilers.cpp) { $hostCompilers.cpp } elseif ($hostCompilers.c) { $hostCompilers.c } else { $null }
		if (-not $compiler -or [string]$compiler.id -ne 'msvc') {
			return $null
		}
		$version = [string]$compiler.version
		$fullVersion = [string]$compiler.full_version
		$arch = ''
		if ($fullVersion -match 'for\s+([A-Za-z0-9_]+)') {
			$arch = Normalize-MsvcArch -RawArch $matches[1]
		}
		return [pscustomobject]@{
			Id          = 'msvc'
			Version     = $version
			MajorMinor  = Get-MsvcMajorMinor -VersionString $version
			Arch        = $arch
			FullVersion = $fullVersion
		}
	} catch {
		return $null
	}
}

function Get-VisualStudioInstallations {
	param([string]$VsWherePath)

	$raw = & $VsWherePath -all -prerelease -products * `
		-requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
		-utf8 -format json
	if ($LASTEXITCODE -ne 0 -or -not $raw) {
		return @()
	}

	$parsedObj = ($raw -join "`n") | ConvertFrom-Json
	$parsed = if ($parsedObj -is [System.Array]) { $parsedObj } elseif ($null -ne $parsedObj) { @($parsedObj) } else { @() }
	$results = New-Object System.Collections.Generic.List[object]
	foreach ($entry in $parsed) {
		$path = [string]$entry.installationPath
		if (-not $path) {
			continue
		}
		$devCmd = Join-Path $path 'Common7\Tools\VsDevCmd.bat'
		if (-not (Test-Path -LiteralPath $devCmd)) {
			continue
		}

		$vcToolsVersion = ''
		$vcToolsFile = Join-Path $path 'VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt'
		if (Test-Path -LiteralPath $vcToolsFile) {
			$vcToolsVersion = (Get-Content -LiteralPath $vcToolsFile -TotalCount 1 -ErrorAction SilentlyContinue).Trim()
		}

		$parsedVersion = [version]'0.0.0.0'
		if ($entry.installationVersion) {
			[void][version]::TryParse([string]$entry.installationVersion, [ref]$parsedVersion)
		}

		$productLineVersion = ''
		if ($entry.catalog -and $entry.catalog.productLineVersion) {
			$productLineVersion = [string]$entry.catalog.productLineVersion
		}

		$results.Add([pscustomobject]@{
			InstallationPath    = $path
			DisplayName         = [string]$entry.displayName
			InstallationVersion = [string]$entry.installationVersion
			ParsedVersion       = $parsedVersion
			ProductLineVersion  = $productLineVersion
			IsPrerelease        = [bool]$entry.isPrerelease
			VcToolsVersion      = $vcToolsVersion
			MsvcMajorMinor      = Convert-VcToolsToMsvcMajorMinor -VcToolsVersion $vcToolsVersion
		})
	}

	return ,$results.ToArray()
}

function Resolve-VisualStudioInstallation {
	param(
		[object[]]$Installations,
		[string]$RequestedToolset,
		[object]$ConfiguredMsvc,
		[bool]$PreferFreshSelection
	)

	if (-not $Installations -or $Installations.Count -eq 0) {
		throw 'A Visual Studio installation with the MSVC x86/x64 tools was not found.'
	}

	if ($RequestedToolset -and (Test-Path -LiteralPath $RequestedToolset)) {
		$resolvedPath = (Resolve-Path -LiteralPath $RequestedToolset).Path
		$devCmd = Join-Path $resolvedPath 'Common7\Tools\VsDevCmd.bat'
		if (-not (Test-Path -LiteralPath $devCmd)) {
			throw "Visual Studio path does not contain Common7\Tools\VsDevCmd.bat: $resolvedPath"
		}
		$vcToolsFile = Join-Path $resolvedPath 'VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt'
		$vcToolsVersion = if (Test-Path -LiteralPath $vcToolsFile) {
			(Get-Content -LiteralPath $vcToolsFile -TotalCount 1 -ErrorAction SilentlyContinue).Trim()
		} else {
			''
		}
		return [pscustomobject]@{
			Installation = [pscustomobject]@{
				InstallationPath    = $resolvedPath
				DisplayName         = "Custom Visual Studio ($resolvedPath)"
				InstallationVersion = ''
				ParsedVersion       = [version]'0.0.0.0'
				ProductLineVersion  = ''
				IsPrerelease        = $false
				VcToolsVersion      = $vcToolsVersion
				MsvcMajorMinor      = Convert-VcToolsToMsvcMajorMinor -VcToolsVersion $vcToolsVersion
			}
			Reason = "explicit path ($RequestedToolset)"
		}
	}

	$token = if ($RequestedToolset) { $RequestedToolset.Trim().ToLowerInvariant() } else { 'auto' }
	$stableSorted = @($Installations | Where-Object { -not $_.IsPrerelease } | Sort-Object ParsedVersion -Descending)
	$allSorted = @($Installations | Sort-Object ParsedVersion -Descending)

	if ($token -eq '' -or $token -eq 'auto') {
		if (-not $PreferFreshSelection -and $ConfiguredMsvc -and $ConfiguredMsvc.Id -eq 'msvc' -and $ConfiguredMsvc.MajorMinor) {
			$matched = @($Installations | Where-Object { $_.MsvcMajorMinor -eq $ConfiguredMsvc.MajorMinor } | Sort-Object @{ Expression = { $_.IsPrerelease }; Ascending = $true }, @{ Expression = { $_.ParsedVersion }; Descending = $true })
			if ($matched.Count -gt 0) {
				return [pscustomobject]@{
					Installation = $matched[0]
					Reason       = "matched configured build directory MSVC $($ConfiguredMsvc.Version)"
				}
			}
		}

		if ($stableSorted.Count -gt 0) {
			return [pscustomobject]@{
				Installation = $stableSorted[0]
				Reason       = 'latest stable Visual Studio'
			}
		}

		return [pscustomobject]@{
			Installation = $allSorted[0]
			Reason       = 'latest prerelease Visual Studio (no stable Visual Studio installed)'
		}
	}

	if ($token -in @('release', 'stable')) {
		if ($stableSorted.Count -eq 0) {
			throw 'No stable (non-prerelease) Visual Studio installation with MSVC tools was found.'
		}
		return [pscustomobject]@{
			Installation = $stableSorted[0]
			Reason       = "requested -Toolset $RequestedToolset"
		}
	}

	if ($token -in @('prerelease', 'insiders', 'preview', 'latest')) {
		return [pscustomobject]@{
			Installation = $allSorted[0]
			Reason       = "requested -Toolset $RequestedToolset"
		}
	}

	$targetMsvcMajorMinor = ''
	if ($token -match '^19\.(\d+)') {
		$targetMsvcMajorMinor = "19.$($matches[1])"
	} elseif ($token -match '^14\.(\d+)') {
		$targetMsvcMajorMinor = "19.$($matches[1])"
	}

	$matchedByToken = @($Installations | Where-Object {
		($targetMsvcMajorMinor -and $_.MsvcMajorMinor -eq $targetMsvcMajorMinor) -or
		($_.ParsedVersion.Major.ToString() -eq $token) -or
		($_.ProductLineVersion.ToLowerInvariant() -eq $token) -or
		($_.DisplayName.ToLowerInvariant().Contains($token))
	} | Sort-Object @{ Expression = { $_.IsPrerelease }; Ascending = $true }, @{ Expression = { $_.ParsedVersion }; Descending = $true })

	if ($matchedByToken.Count -eq 0) {
		$available = ($allSorted | ForEach-Object { "$($_.DisplayName) [$($_.InstallationVersion), MSVC $($_.MsvcMajorMinor)]" }) -join '; '
		throw "No Visual Studio installation matched -Toolset '$RequestedToolset'. Available: $available"
	}

	return [pscustomobject]@{
		Installation = $matchedByToken[0]
		Reason       = "requested -Toolset $RequestedToolset"
	}
}

function Clear-InheritedVisualStudioEnvironment {
	$basePath = if ($env:__VSCMD_PREINIT_PATH) { $env:__VSCMD_PREINIT_PATH } else { $env:PATH }
	if ($basePath) {
		$filteredPath = @($basePath -split ';' | Where-Object {
			$_ -and
			($_ -notmatch '(?i)\\Microsoft Visual Studio\\') -and
			($_ -notmatch '(?i)\\Windows Kits\\') -and
			($_ -notmatch '(?i)\\Microsoft SDKs\\')
		})
		$env:PATH = $filteredPath -join ';'
	}

	$exactVars = @(
		'VSINSTALLDIR', 'VCINSTALLDIR', 'VCToolsInstallDir', 'VCToolsRedistDir', 'VCToolsVersion',
		'VisualStudioVersion', 'DevEnvDir', 'CommandPromptType', 'Platform', 'PreferredToolArchitecture',
		'UniversalCRTSdkDir', 'UCRTVersion', 'WindowsSdkDir', 'WindowsSDKVersion',
		'WindowsSdkBinPath', 'WindowsSdkVerBinPath', 'WindowsLibPath', 'WindowsSDKLibVersion',
		'INCLUDE', 'LIB', 'LIBPATH', 'EXTERNAL_INCLUDE', 'FSHARPINSTALLDIR',
		'FrameworkDir', 'FrameworkDir32', 'FrameworkDir64', 'FrameworkVersion',
		'FrameworkVersion32', 'FrameworkVersion64', 'NETFXSDKDir', 'ExtensionSdkDir'
	)
	foreach ($name in $exactVars) {
		Remove-Item -Path "Env:$name" -ErrorAction SilentlyContinue
	}

	foreach ($item in @(Get-ChildItem Env:)) {
		if ($item.Name -match '^(VSCMD_|__VSCMD_|__DOTNET_|VS\d+COMNTOOLS$)') {
			Remove-Item -Path "Env:$($item.Name)" -ErrorAction SilentlyContinue
		}
	}
}

function Get-ActiveMsvcInfo {
	$clCmd = Get-Command cl.exe -ErrorAction SilentlyContinue
	if (-not $clCmd) {
		return $null
	}

	$prevPref = $ErrorActionPreference
	$ErrorActionPreference = 'Continue'
	try {
		$bannerLines = @(& $clCmd.Source 2>&1 | ForEach-Object { [string]$_ })
	} finally {
		$ErrorActionPreference = $prevPref
	}

	$bannerText = $bannerLines -join "`n"
	$version = ''
	$arch = ''
	if ($bannerText -match '(\d+\.\d+\.\d+(?:\.\d+)?)') {
		$version = $matches[1]
	}
	if ($bannerText -match 'for\s+([A-Za-z0-9_]+)') {
		$arch = Normalize-MsvcArch -RawArch $matches[1]
	}

	return [pscustomobject]@{
		Path       = $clCmd.Source
		Version    = $version
		MajorMinor = Get-MsvcMajorMinor -VersionString $version
		Arch       = $arch
	}
}

function Import-MsvcEnvironment {
	param(
		[string]$SelectedPlatform,
		[string]$RequestedToolset,
		[object]$ConfiguredMsvc,
		[bool]$PreferFreshSelection
	)

	if ($env:OS -ne 'Windows_NT') {
		return $null
	}

	$arch = if ($SelectedPlatform -eq 'Win32') { 'x86' } else { 'amd64' }

	$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
	if (-not (Test-Path $vswhere)) {
		if (Get-Command cl.exe -ErrorAction SilentlyContinue) {
			return [pscustomobject]@{
				DisplayName         = 'Active MSVC environment'
				InstallationVersion = ''
				InstallationPath    = ''
				Reason              = 'vswhere.exe not found; using inherited cl.exe'
			}
		}
		throw 'Visual Studio discovery tool was not found and no MSVC environment is active.'
	}

	$installations = Get-VisualStudioInstallations -VsWherePath $vswhere
	$selection = Resolve-VisualStudioInstallation `
		-Installations $installations `
		-RequestedToolset $RequestedToolset `
		-ConfiguredMsvc $ConfiguredMsvc `
		-PreferFreshSelection $PreferFreshSelection
	$chosen = $selection.Installation

	# Clear any inherited Visual Studio environment variables before running
	# VsDevCmd.bat; nested VsDevCmd invocations otherwise retain the outer
	# toolset's PATH/INCLUDE/LIB and silently mix VS 2022 and VS 2026 toolsets.
	Clear-InheritedVisualStudioEnvironment

	$devCmd = Join-Path $chosen.InstallationPath 'Common7\Tools\VsDevCmd.bat'
	$environmentCommand = "`"$devCmd`" -no_logo -arch=$arch -host_arch=amd64 >nul && set"
	$environmentLines = & cmd.exe /d /s /c $environmentCommand
	if ($LASTEXITCODE -ne 0) {
		throw "Visual Studio environment setup failed for $SelectedPlatform ($($chosen.InstallationPath))."
	}

	foreach ($line in $environmentLines) {
		if ($line -match '^([^=]+)=(.*)$') {
			Set-Item -Path "Env:$($matches[1])" -Value $matches[2]
		}
	}

	return [pscustomobject]@{
		DisplayName         = $chosen.DisplayName
		InstallationVersion = $chosen.InstallationVersion
		InstallationPath    = $chosen.InstallationPath
		Reason              = $selection.Reason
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

$coreDataPath = Join-Path $buildPath 'meson-private\coredata.dat'
$buildNinjaPath = Join-Path $buildPath 'build.ninja'
$isConfigured = (Test-Path -LiteralPath $coreDataPath) -and (Test-Path -LiteralPath $buildNinjaPath)
$configuredMsvc = if ($isConfigured) { Get-ConfiguredMsvcInfo -BuildPath $buildPath } else { $null }

$vsSelection = Import-MsvcEnvironment `
	-SelectedPlatform $Platform `
	-RequestedToolset $Toolset `
	-ConfiguredMsvc $configuredMsvc `
	-PreferFreshSelection ($Reconfigure.IsPresent -or (-not $isConfigured))
$activeMsvc = if ($env:OS -eq 'Windows_NT') { Get-ActiveMsvcInfo } else { $null }

Repair-EmptySubprojectDirectories -WorkspaceRoot $workspaceRoot
$mesonPath = Resolve-CommandPath -Name 'meson' -Override $mesonOverride

Write-Host "Meson: $mesonPath"
if ($vsSelection) {
	$vsVerSuffix = if ($vsSelection.InstallationVersion) { " $($vsSelection.InstallationVersion)" } else { '' }
	Write-Host "Visual Studio: $($vsSelection.DisplayName)$vsVerSuffix ($($vsSelection.Reason))"
}
if ($activeMsvc -and $activeMsvc.Version) {
	Write-Host "MSVC compiler: $($activeMsvc.Version) ($($activeMsvc.Arch))"
}
Write-Host "Configuration: $Configuration ($buildType)"
Write-Host "Platform: $Platform"
Write-Host "Target: $Target"
Write-Host "Build directory: $buildPath"
Write-Host "Vulkan: $Vulkan | RmlUi: $RmlUi | Launcher: $Launcher"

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
	'-Dlibjpeg-turbo:werror=false',
	'-Dzlib-ng:werror=false',
	'-Dimgui:werror=false',
	'-Dfreetype2:werror=false',
	'-Drmlui:werror=false',
	'-Drecastnavigation:werror=false',
	'-Dffmpeg:mpegaudio_parser=enabled',
	'-Dffmpeg:mp3_decoder=enabled',
	'-Dffmpeg:mp3float_decoder=enabled',
	'-Dffmpeg:mp3_demuxer=enabled',
	'-Dffmpeg:roq_decoder=enabled',
	'-Dffmpeg:roq_dpcm_decoder=enabled',
	'-Dffmpeg:roq_demuxer=enabled',
	'-Dffmpeg:smacker_decoder=enabled',
	'-Dffmpeg:smackaud_decoder=enabled',
	'-Dffmpeg:smacker_demuxer=enabled'
)

$forceWipe = $false
if ($isConfigured -and $configuredMsvc -and $activeMsvc) {
	if ($configuredMsvc.MajorMinor -and $activeMsvc.MajorMinor -and ($configuredMsvc.MajorMinor -ne $activeMsvc.MajorMinor)) {
		Write-Host "MSVC toolset mismatch detected for ${buildPath}: configured $($configuredMsvc.Version) vs active $($activeMsvc.Version). Performing clean reconfiguration (--wipe) to prevent MSVC STL ABI mismatches."
		$forceWipe = $true
	} elseif ($configuredMsvc.Arch -and $activeMsvc.Arch -and ($configuredMsvc.Arch -ne $activeMsvc.Arch)) {
		Write-Host "MSVC architecture mismatch detected for ${buildPath}: configured $($configuredMsvc.Arch) vs active $($activeMsvc.Arch). Performing clean reconfiguration (--wipe)."
		$forceWipe = $true
	}
}

$needsSetup = $SetupOnly -or $Reconfigure -or $forceWipe -or (-not $isConfigured)

if ($needsSetup) {
	$isReconfigure = Test-Path -LiteralPath $coreDataPath
	if ($forceWipe -and $isReconfigure) {
		$wipeArgs = @('setup', '--wipe') + $setupArgs[1..($setupArgs.Count - 1)]
		Write-Host "==> $mesonPath $($wipeArgs -join ' ')"
		& $mesonPath @wipeArgs
		if ($LASTEXITCODE -ne 0) {
			throw 'Meson setup (--wipe) failed.'
		}
	} else {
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
			$wipeArgs = @('setup', '--wipe') + $setupArgs[1..($setupArgs.Count - 1)]
			Write-Host 'Meson reconfigure failed; retrying with a clean configuration (--wipe).'
			Write-Host "==> $mesonPath $($wipeArgs -join ' ')"
			& $mesonPath @wipeArgs
			if ($LASTEXITCODE -ne 0) {
				throw 'Meson setup failed.'
			}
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

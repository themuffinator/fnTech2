[CmdletBinding()]
param(
	[ValidateSet('auto', 'q2re', 'q2', 'q2-demo', 'q2-test', 'q1', 'q1re', 'gravitybone', 'tfol', 'aqtion', 'dday', 'paintball2')]
	[string]$Profile = 'q2re',

	[ValidateSet('', 'x64', 'Win32')]
	[string]$Platform = '',

	[ValidateSet('opengl', 'vulkan')]
	[string]$Renderer = 'opengl',

	[ValidateSet('classic', 'modern')]
	[string]$UiBackend = 'classic',

	[ValidateSet('client', 'dedicated', 'launcher')]
	[string]$Target = 'client',

	[string]$BaseDir = '',
	[string]$HomeDir = '',
	[string]$Game = '',
	[string]$Map = '',
	[string]$BuildDir = ''
)

$ErrorActionPreference = 'Stop'

if (-not $Platform) {
	if ($Profile -in @('q2', 'q2-demo', 'q2-test', 'gravitybone', 'paintball2')) {
		$Platform = 'Win32'
	} else {
		$Platform = 'x64'
	}
}

$workspaceRoot = Split-Path -Parent $PSScriptRoot
if (-not $BuildDir) {
	if ($env:FNTECH2_MESON_BUILD_DIR) {
		$BuildDir = $env:FNTECH2_MESON_BUILD_DIR
	} elseif ($Platform -eq 'Win32') {
		$BuildDir = 'meson\build\win32-dev'
	} else {
		$BuildDir = 'meson\build\win64-dev'
	}
}

$buildRoot = if ([System.IO.Path]::IsPathRooted($BuildDir)) {
	$BuildDir
} else {
	Join-Path $workspaceRoot $BuildDir
}

$executableName = switch ($Target) {
	'dedicated' { 'fntech2.ded.exe' }
	'launcher'  { 'fntech2-launcher.exe' }
	default     { 'fntech2.exe' }
}
$executablePath = Join-Path $buildRoot $executableName

if (-not (Test-Path -LiteralPath $executablePath)) {
	throw "Executable not found: $executablePath"
}

Set-Location $buildRoot

if ($Target -eq 'launcher') {
	$settingsPath = Join-Path $workspaceRoot '.tmp\vscode\launcher\settings.json'
	& $executablePath '--settings' $settingsPath
	exit $LASTEXITCODE
}

$launchArgs = New-Object System.Collections.Generic.List[string]
$launchArgs.Add('+set'); $launchArgs.Add('com_gameProfile'); $launchArgs.Add($Profile)

if ($BaseDir) {
	$launchArgs.Add('+set'); $launchArgs.Add('basedir'); $launchArgs.Add($BaseDir)
}

if (-not $HomeDir) {
	$sub = if ($Target -eq 'dedicated') { 'dedicated' } elseif ($Renderer -eq 'vulkan') { 'vk' } else { 'gl' }
	$HomeDir = (Join-Path $workspaceRoot ".tmp\vscode\$Profile\$sub") -replace '\\', '/'
}
$launchArgs.Add('+set'); $launchArgs.Add('homedir'); $launchArgs.Add($HomeDir)

if ($Game) {
	$launchArgs.Add('+set'); $launchArgs.Add('game'); $launchArgs.Add($Game)
}

if ($Target -eq 'dedicated') {
	$launchArgs.Add('+set'); $launchArgs.Add('net_ip'); $launchArgs.Add('127.0.0.1')
} else {
	$launchArgs.Add('+set'); $launchArgs.Add('dedicated'); $launchArgs.Add('0')
	$launchArgs.Add('+set'); $launchArgs.Add('vid_fullscreen'); $launchArgs.Add('0')
	$launchArgs.Add('+set'); $launchArgs.Add('r_renderer'); $launchArgs.Add($Renderer)
	$launchArgs.Add('+set'); $launchArgs.Add('ui_backend'); $launchArgs.Add($UiBackend)
}

if ($Map) {
	$launchArgs.Add('+map'); $launchArgs.Add($Map)
}

& $executablePath @launchArgs
exit $LASTEXITCODE

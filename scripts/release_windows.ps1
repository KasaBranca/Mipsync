param(
  # Public Editor/Hub version, for example 1.0.0f1 (a=alpha, b=beta, f=final).
  [Parameter(Mandatory = $true)]
  [string]$Version,

  # Build and stage the release without publishing it. This lets CI or a
  # maintainer push the matching source commit before creating the GitHub tag.
  [switch]$SkipPublish,

  # Calendar-style version advertised to calendar-era Hubs, for example
  # 2026.11.11. Those Hubs only parse YYYY.M.D, so the first formal release
  # needs a date-shaped feed version while the Hub asset still downloads from
  # this release's tag. Omit for normal releases.
  [string]$HubManifestVersion
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

# Retain both formal releases and the previous calendar-era install history.
function Test-IsSupportedVersion {
  param([string]$Ver)
  $clean = $Ver -replace '^v', ''
  if ($clean -notmatch '^[0-9]+\.[0-9]+\.[0-9]+([abf][1-9][0-9]*)?$') { return $false }
  $parts = $clean -split '\.'
  return [int]$parts[0] -ge 1
}

function Get-ReleaseSortKey {
  param([string]$Ver)
  $m = [regex]::Match(($Ver -replace '^[vV]', ''), '^(\d+)\.(\d+)\.(\d+)(?:([abf])([1-9]\d*))?$')
  if (!$m.Success) { return '' }
  $major = [long]$m.Groups[1].Value
  $era = if ($major -ge 2000) { 1 } elseif ($major -ge 1) { 2 } else { 0 }
  $stage = switch ($m.Groups[4].Value) { 'a' { 0 } 'b' { 1 } default { 2 } }
  $build = if ($m.Groups[5].Success) { [long]$m.Groups[5].Value } else { 0 }
  return ('{0}:{1:D10}:{2:D10}:{3:D10}:{4}:{5:D10}' -f $era, $major, [long]$m.Groups[2].Value, [long]$m.Groups[3].Value, $stage, $build)
}

function Get-HubInstaller {
  param([string]$Directory, [string]$PackageVersion)
  $installer = Join-Path $Directory "Mipsync Hub_${PackageVersion}_x64-setup.exe"
  if (!(Test-Path -LiteralPath $installer -PathType Leaf)) {
    throw "Hub NSIS installer for $PackageVersion not found: $installer"
  }
  return $installer
}

$tag = "v$Version"
$hubManifestTag = $tag
if ($HubManifestVersion) {
  $bridge = $HubManifestVersion.Trim().TrimStart('v', 'V')
  if ($bridge -notmatch '^\d{4}\.\d{1,2}\.\d{1,2}$') {
    throw "Hub manifest version must use the calendar scheme YYYY.M.D: $HubManifestVersion"
  }
  $hubManifestTag = "v$bridge"
}
$repository = "MipsyncLabs/Mipsync"
if ($Version -notmatch '^(?<major>[1-9][0-9]*)\.(?<minor>0|[1-9][0-9]*)\.(?<patch>0|[1-9][0-9]*)(?<channel>[abf])(?<build>[1-9][0-9]*)$' -or [int]$Matches.major -ge 2000) {
  throw "Release version must use MAJOR.MINOR.PATCH[abf]BUILD, for example 1.0.0f1: $Version"
}
$numericVersion = "$($Matches.major).$($Matches.minor).$($Matches.patch)"
$channel = $Matches.channel
$packageVersion = "$numericVersion+$channel.$($Matches.build)"

$root = (Resolve-Path "$PSScriptRoot\\..").Path
$outDir = Join-Path $root "release"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
[IO.File]::WriteAllText((Join-Path $outDir 'version.txt'), $Version + "`n", [Text.UTF8Encoding]::new($false))
foreach ($notice in @("LICENSE", "THIRD_PARTY_NOTICES.md", "third_party/licenses")) {
  if (!(Test-Path -LiteralPath (Join-Path $root $notice))) {
    throw "Required release notices are missing: $notice"
  }
}

$cmakeRoot = Join-Path $root "CMakeLists.txt"
if (Test-Path $cmakeRoot) {
  $t = Get-Content -Raw -Path $cmakeRoot
  $t2 = $t -replace '(?m)^project\(MipsyncEngine\s+VERSION\s+[0-9]+\.[0-9]+\.[0-9]+\s+LANGUAGES\s+CXX\s+C\)\s*$',
                  ("project(MipsyncEngine VERSION $numericVersion LANGUAGES CXX C)")
  if ($t2 -ne $t) {
    [IO.File]::WriteAllText($cmakeRoot, $t2.TrimEnd() + [Environment]::NewLine, [Text.UTF8Encoding]::new($false))
    Write-Host "Updated CMake project version to $Version"
  }
}

# Build engine so the embedded version string matches this release.
Write-Host "Building Engine (cmake build)..."
& cmake --build (Join-Path $root "build") --config Release | Out-Host
if ($LASTEXITCODE -ne 0) { throw "Engine build failed ($LASTEXITCODE)." }

$engineExe = Join-Path $root "build\\src\\MipsyncEngine.exe"
$cliExe = Join-Path $root "build\\src\\mipsync.exe"
if (!(Test-Path $engineExe)) { throw "Engine exe not found after build: $engineExe" }
if (!(Test-Path $cliExe)) { throw "Mipsync CLI not found after build: $cliExe" }

$hubExe = Join-Path $root "hub-tauri\\src-tauri\\target\\release\\MipsyncHub.exe"
$hubUpdaterExe = Join-Path $root "hub-tauri\\src-tauri\\target\\release\\MipsyncHubUpdater.exe"

Write-Host "Building Hub (tauri build)..."
Push-Location (Join-Path $root "hub-tauri")
try {
  # Keep Hub's embedded version in sync with the release tag.
  function Set-HubPackageVersion {
    param([string]$Path, [string]$Ver)
    $inPackage = $false
    $out = foreach ($line in (Get-Content $Path)) {
      if ($line -match '^\[package\]') { $inPackage = $true; $line }
      elseif ($line -match '^\[') { $inPackage = $false; $line }
      elseif ($inPackage -and $line -match '^\s*version\s*=') { "version = `"$Ver`""; Write-Host "Updated Hub Cargo.toml version to $Ver" }
      else { $line }
    }
    $out | Set-Content -Path $Path -Encoding UTF8
  }
  $cargoToml = Join-Path $root "hub-tauri\\src-tauri\\Cargo.toml"
  if (Test-Path $cargoToml) { Set-HubPackageVersion -Path $cargoToml -Ver $packageVersion }
  $tauriConf = Join-Path $root "hub-tauri\\src-tauri\\tauri.conf.json"
  if (Test-Path $tauriConf) {
    $conf = Get-Content $tauriConf -Raw | ConvertFrom-Json
    $conf.version = $packageVersion
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($tauriConf, ($conf | ConvertTo-Json -Depth 20), $utf8NoBom)
  }
  # The updater must exist before bundling so the NSIS installer embeds it.
  Push-Location (Join-Path $root "hub-tauri\\src-tauri")
  try {
    cargo build --release --locked --bin MipsyncHubUpdater | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "Hub updater build failed ($LASTEXITCODE)." }
  } finally { Pop-Location }
  # Build the Hub plus the NSIS installer used for website downloads.
  npm run tauri build | Out-Host
  if ($LASTEXITCODE -ne 0) { throw "Hub build failed ($LASTEXITCODE)." }
} finally {
  Pop-Location
}

if (!(Test-Path $hubExe)) { throw "Hub exe not found: $hubExe" }
if (!(Test-Path $hubUpdaterExe)) { throw "Hub updater exe not found: $hubUpdaterExe" }

# Require this release's installer; an older bundle must never be republished.
$hubInstallerDir = Join-Path $root "hub-tauri\\src-tauri\\target\\release\\bundle\\nsis"
$hubInstallerSource = Get-HubInstaller $hubInstallerDir $packageVersion

function Assert-ReleasePath([string]$Path) {
  $absolute = [IO.Path]::GetFullPath($Path)
  $prefix = [IO.Path]::GetFullPath($outDir).TrimEnd('\') + '\'
  if (-not $absolute.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Release output is outside the release directory: $absolute"
  }
}

Write-Host "Staging Engine zip..."
$engineStage = Join-Path $outDir "engine-$Version"
$engineZip = Join-Path $outDir "MipsyncEngine_Windows_x64.zip"
Assert-ReleasePath $engineStage
Assert-ReleasePath $engineZip

if (Test-Path $engineStage) { Remove-Item $engineStage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $engineStage | Out-Null
Copy-Item $engineExe $engineStage -Force
Copy-Item $cliExe $engineStage -Force
foreach ($notice in @("LICENSE", "THIRD_PARTY_NOTICES.md")) {
  $noticePath = Join-Path $root $notice
  if (Test-Path $noticePath) { Copy-Item $noticePath $engineStage -Force }
}
if (Test-Path (Join-Path $root "third_party\licenses")) {
  New-Item -ItemType Directory -Force -Path (Join-Path $engineStage "third_party") | Out-Null
  Copy-Item (Join-Path $root "third_party\licenses") (Join-Path $engineStage "third_party\licenses") -Recurse -Force
}

New-Item -ItemType Directory -Force -Path (Join-Path $engineStage "resources\\icons") | Out-Null
Copy-Item (Join-Path $root "resources\\icons\\app_icon.png") (Join-Path $engineStage "resources\\icons\\app_icon.png") -Force
Copy-Item (Join-Path $root "resources\\icons\\project") (Join-Path $engineStage "resources\\icons\\project") -Recurse -Force
Copy-Item (Join-Path $root "resources\\fonts") (Join-Path $engineStage "resources\\fonts") -Recurse -Force
Copy-Item (Join-Path $root "resources\\builtin") (Join-Path $engineStage "resources\\builtin") -Recurse -Force
if (Test-Path (Join-Path $root "resources\\licenses")) {
  Copy-Item (Join-Path $root "resources\\licenses") (Join-Path $engineStage "resources\\licenses") -Recurse -Force
}

# Editor integrations and language tooling built alongside the engine.
$builtTools = Join-Path $root "build\\src\\tools"
if (Test-Path $builtTools) {
  New-Item -ItemType Directory -Force -Path (Join-Path $engineStage "tools") | Out-Null
  foreach ($toolName in @("vscode-mips", "mips-language-server")) {
    $toolSource = Join-Path $builtTools $toolName
    if (Test-Path $toolSource) {
      Copy-Item $toolSource (Join-Path $engineStage "tools") -Recurse -Force
    }
  }
}

# Agent Skills matching this editor and CLI protocol.
$agentSkills = Join-Path $root "skills"
if (Test-Path $agentSkills) {
  Copy-Item $agentSkills (Join-Path $engineStage "skills") -Recurse -Force
}

# PS1 build templates (PSn00bSDK starter project).
$ps1Templates = Join-Path $root "templates\\ps1"
if (Test-Path $ps1Templates) {
  New-Item -ItemType Directory -Force -Path (Join-Path $engineStage "templates") | Out-Null
  Copy-Item $ps1Templates (Join-Path $engineStage "templates\\ps1") -Recurse -Force
}

# Bundled PS1 runtime: PCSX-Redux emulator + built-in OpenBIOS + helper tools.
$ps1RuntimeStaged = Join-Path $root "third_party\\ps1_runtime"
if (-not (Test-Path (Join-Path $ps1RuntimeStaged "emulator\\pcsx-redux.exe"))) {
  Write-Host "[release] Fetching PCSX-Redux PS1 runtime..."
  powershell -ExecutionPolicy Bypass -File (Join-Path $root "scripts\\fetch_ps1_runtime.ps1")
}
if (Test-Path (Join-Path $ps1RuntimeStaged "emulator\\pcsx-redux.exe")) {
  Copy-Item $ps1RuntimeStaged (Join-Path $engineStage "ps1_runtime") -Recurse -Force
} else {
  Write-Warning "PS1 runtime not available; engine zip will ship without bundled emulator."
}

# MinGW runtime DLLs (if present)
$mingwBin = "C:\\msys64\\mingw64\\bin"
$dlls = @("libgcc_s_seh-1.dll","libwinpthread-1.dll","libstdc++-6.dll")
foreach ($dll in $dlls) {
  $p = Join-Path $mingwBin $dll
  if (Test-Path $p) { Copy-Item $p $engineStage -Force }
}

# Ninja build tool (required by PSn00bSDK CMake preset for Build PS1).
$ninjaSrc = Join-Path $root "third_party\\.cache\\ninja\\ninja.exe"
if (Test-Path $ninjaSrc) {
  New-Item -ItemType Directory -Force -Path (Join-Path $engineStage "tools") | Out-Null
  Copy-Item $ninjaSrc (Join-Path $engineStage "tools\\ninja.exe") -Force
  Write-Host "[release] Bundled tools/ninja.exe for PS1 builds"
} else {
  Write-Warning "third_party/.cache/ninja/ninja.exe not found; PS1 script builds may fail on user machines."
}

if (Test-Path $engineZip) { Remove-Item $engineZip -Force }
Compress-Archive -Path "$engineStage\\*" -DestinationPath $engineZip

Write-Host "Staging Hub zip..."
$hubStage = Join-Path $outDir "hub-$Version"
$hubZip = Join-Path $outDir "MipsyncHub_Windows_x64.zip"
Assert-ReleasePath $hubStage
Assert-ReleasePath $hubZip
if (Test-Path $hubStage) { Remove-Item $hubStage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $hubStage | Out-Null
Copy-Item $hubExe (Join-Path $hubStage "MipsyncHub.exe") -Force
Copy-Item $hubUpdaterExe (Join-Path $hubStage "MipsyncHubUpdater.exe") -Force
foreach ($notice in @("LICENSE", "THIRD_PARTY_NOTICES.md")) {
  $noticePath = Join-Path $root $notice
  if (Test-Path $noticePath) { Copy-Item $noticePath $hubStage -Force }
}
if (Test-Path (Join-Path $root "third_party\licenses")) {
  New-Item -ItemType Directory -Force -Path (Join-Path $hubStage "third_party") | Out-Null
  Copy-Item (Join-Path $root "third_party\licenses") (Join-Path $hubStage "third_party\licenses") -Recurse -Force
}
if (Test-Path $hubZip) { Remove-Item $hubZip -Force }
Compress-Archive -Path "$hubStage\\*" -DestinationPath $hubZip

Write-Host "Staging Hub installer..."
$hubInstaller = Join-Path $outDir "MipsyncHub_Setup_x64.exe"
Assert-ReleasePath $hubInstaller
Copy-Item $hubInstallerSource $hubInstaller -Force

# Generate/merge manifest.json for Hub. Preserve the checked-out/local feed if
# GitHub is temporarily unavailable so a release never erases install history.
$manifestPath = Join-Path $outDir "manifest.json"
$manifestUrl = "https://github.com/$repository/releases/latest/download/manifest.json"
$existing = $null
if (Test-Path $manifestPath) {
  try {
    $existing = Get-Content -Raw -Path $manifestPath | ConvertFrom-Json
  } catch {
    Write-Warning "Local release manifest could not be parsed: $($_.Exception.Message)"
  }
}
try {
  $remoteContent = (Invoke-WebRequest -UseBasicParsing -Uri $manifestUrl -TimeoutSec 10).Content
  if ($remoteContent -is [byte[]]) {
    $remoteContent = [System.Text.Encoding]::UTF8.GetString($remoteContent)
  }
  $remoteManifest = $remoteContent | ConvertFrom-Json
  if ($null -ne $remoteManifest) { $existing = $remoteManifest }
} catch {
  Write-Warning "Published manifest could not be fetched; preserving the local release history. $($_.Exception.Message)"
}

$engineAsset = "MipsyncEngine_Windows_x64.zip"
$hubAsset = "MipsyncHub_Windows_x64.zip"
$downloadBase = "https://github.com/$repository/releases/download/$tag"

$newEntry = [PSCustomObject]@{
  version = $tag
  title = "Mipsync Engine $Version"
  downloadUrl = "$downloadBase/$engineAsset"
  publishedAt = (Get-Date).ToString("o")
}

# Preserve released calendar builds and formal versions; omit 0.x scaffolding.
$prevReleases = @()
try {
  $prev = ($existing | ConvertTo-Json -Depth 6) | ConvertFrom-Json
  if ($null -ne $prev -and $null -ne $prev.editor -and $null -ne $prev.editor.releases) {
    $prevReleases = @(
      @($prev.editor.releases) |
        Where-Object { $_ -ne $null -and (Test-IsSupportedVersion $_.version) }
    )
  }
} catch {
  $prevReleases = @()
}

$manifest = [PSCustomObject]@{
  schemaVersion = 1
  generatedAt = (Get-Date).ToString("o")
  hub = [PSCustomObject]@{
    version = $hubManifestTag
    assetName = $hubAsset
    downloadUrl = "$downloadBase/$hubAsset"
    releaseNotesUrl = "https://github.com/$repository/releases/tag/$tag"
  }
  editor = [PSCustomObject]@{
    assetName = $engineAsset
    releases = $prevReleases
  }
}

# Do not add editor entries for hyphen tags (e.g. v0.1.1-hubtest)
if ($tag -notmatch "-") {
  $currentReleases = @($manifest.editor.releases | Where-Object { $_.version -ne $tag })
  $manifest.editor.releases = @(
    $currentReleases + @($newEntry) |
      Sort-Object @{ Expression = { Get-ReleaseSortKey $_.version }; Descending = $true }
  )
}

$manifestJson = $manifest | ConvertTo-Json -Depth 6
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText($manifestPath, $manifestJson, $utf8NoBom)

$notes = @"
## Mipsync $Version

Windows x64 release. Mipsync targets real PS1 hardware — the PC executable is
the Editor, while **Build PS1** compiles your startup scene and Mips# scripts
into a real PSX.EXE via PSn00bSDK.

### Highlights (v$Version)
- Native PS1 Mips# script compilation, memory-card saves and expanded platform APIs.
- Project-local PC shaders and PS1 renderer sources, preserved across upgrades.
- Expanded CLI workflows for scene capture, geometry authoring and batch editing.
- PS1 terrain caching and indexed textures contributed by @lfelipe in PR #1.
- Agent-ready ``mipsync`` CLI with structured command discovery, Editor IPC,
  safe scene authoring, undo support, and project-scoped Codex Skills.
- Version-matched CLI binding: projects automatically point agents at the CLI
  shipped beside their exact Editor build.
- Major Editor UX pass across multi-selection, the common Inspector, hierarchy
  and Scene View selection, inline asset creation/renaming, and build progress.
- ProModeler cylinder creation, face deletion, optional mesh subdivision
  previews, collider defaults, and pivot fixes.
- PS1 renderer improvements for depth ordering, fog, frustum/distance culling,
  UV tiling, textures, character rendering, and large planar meshes.
- Mips# runtime and animation improvements, including Has Exit Time parity and
  additional APIs used by project scripts.
- Updated PS1 runtime templates, bundled language tools, and ``tools/ninja.exe``.

### Versioning
- Public releases use ``MAJOR.MINOR.PATCH[abf]BUILD``, beginning with ``1.0.0f1``.
- ``a`` denotes alpha, ``b`` beta and ``f`` final; the trailing number is the build.
- Calendar-era editors remain available in the new Hub's install history.
- Calendar-era Hubs receive the first formal update through a dated bridge feed.

### Assets
- MipsyncEngine_Windows_x64.zip (Editor + CLI + Skills + PS1 runtime/templates)
- MipsyncHub_Windows_x64.zip (portable Hub used by the in-app updater)
- MipsyncHub_Setup_x64.exe (Windows installer used by the website)
"@

$notesFile = Join-Path $outDir "RELEASE_NOTES_$Version.md"
$notes | Out-File -FilePath $notesFile -Encoding utf8

if ($SkipPublish) {
  Write-Host "Release assets are ready. Publishing was skipped."
} else {
  Write-Host "Publishing GitHub Release..."
  $publishOptions = if ($channel -eq 'f') { @('--latest') } else { @('--prerelease', '--latest=false') }
  gh release create "v$Version" -R $repository `
    --title "Mipsync $Version" `
    --notes-file $notesFile `
    $engineZip $hubZip $hubInstaller $manifestPath @publishOptions
  if ($LASTEXITCODE -ne 0) { throw "GitHub release publishing failed ($LASTEXITCODE)." }
}

Write-Host "Done."

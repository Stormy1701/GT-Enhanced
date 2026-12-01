<#
.SYNOPSIS
  Builds a release: a clean Release build, the staged program folder and a
  portable Windows-x64 zip with recomplauncher.json at the top (what
  RecompLauncher installs), and (with -Publish) a GitHub release.

.DESCRIPTION
  The version is the one in CMakeLists.txt (project(gtrecomp VERSION x.y.z));
  bump it there first. Needs CMake, Ninja, clang (as for a normal build), the
  recompiled sources in build/gen (py tools/setup.py <cue>), and for -Publish
  the GitHub CLI (gh), logged in with push access to the repository.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\release.ps1
  powershell -ExecutionPolicy Bypass -File tools\release.ps1 -Publish -Prerelease -Notes notes.md
#>
param(
    [switch]$NoHd,          # leave out the hd artwork folder (included by default, from -HdDir)
    [string]$HdDir = "",    # default: build\bin\hd
    [switch]$Publish,       # create the GitHub release and upload the zip
    [switch]$Draft,         # with -Publish: as a draft
    [switch]$Prerelease,    # with -Publish: a GitHub pre-release (a beta on RecompLauncher)
    [string]$Notes = "",    # release notes file (Markdown); default: generated from commits
    [string]$Repo = ""      # owner/name; default: "repo" in recomplauncher.json
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

function Step($m) { Write-Host "==> $m" -ForegroundColor Cyan }

$cm = Get-Content "$root\CMakeLists.txt" -Raw
$m = [regex]::Match($cm, 'project\(gtrecomp VERSION ([0-9]+\.[0-9]+\.[0-9]+)')
if (-not $m.Success) { throw "No project(gtrecomp VERSION x.y.z) in CMakeLists.txt" }
$ver = $m.Groups[1].Value
$manifest = Get-Content "$root\recomplauncher.json" -Raw | ConvertFrom-Json
if (-not $Repo) { $Repo = $manifest.repo }
if ($Repo -notmatch '^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$') { throw "Repository '$Repo' is not owner/name" }
Write-Host "Gran Turismo Enhanced $ver  ($Repo)"

# ---- build
$bld = "$root\build\release"
Step "Configuring $bld"
cmake -G Ninja -S $root -B $bld -DCMAKE_BUILD_TYPE=Release "-DGT_VERSION_SUFFIX=" | Out-Null
if ($LASTEXITCODE) { throw "cmake failed" }
Step "Building"
ninja -C $bld gtrecomp
if ($LASTEXITCODE) { throw "build failed" }
$exe = "$bld\gtrecomp.exe"

# ---- stage
$stage = "$root\build\stage"
Step "Staging $stage"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory $stage | Out-Null
Copy-Item $exe $stage
Copy-Item "$root\recomplauncher.json" $stage   # RecompLauncher reads it from beside the exe
if (-not $NoHd) {
    if (-not $HdDir) { $HdDir = "$root\build\bin\hd" }
    if (-not (Test-Path "$HdDir\*.png")) { throw "No hd artwork in $HdDir (pass -HdDir, or -NoHd)" }
    New-Item -ItemType Directory "$stage\hd" | Out-Null
    Copy-Item "$HdDir\*" "$stage\hd" -Recurse
    $n = (Get-ChildItem "$stage\hd" -File -Recurse).Count
    Write-Host "  hd artwork: $n files"
}

# ---- portable zip (recomplauncher.json at the top, next to the exe)
$dist = "$root\build\dist"
New-Item -ItemType Directory -Force $dist | Out-Null
$zip = "$dist\gtrecomp-$ver-Windows-x64.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Step "Packing $zip"
# entry by entry, with / in the paths (Compress-Archive in Windows PowerShell writes \)
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$za = [IO.Compression.ZipFile]::Open($zip, 'Create')
try {
    Get-ChildItem $stage -File -Recurse | ForEach-Object {
        $name = $_.FullName.Substring($stage.Length + 1).Replace('\', '/')
        [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($za, $_.FullName, $name, 'Optimal') | Out-Null
    }
} finally { $za.Dispose() }
$hash = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower()
"$hash  gtrecomp-$ver-Windows-x64.zip" | Set-Content -Encoding ascii "$zip.sha256"
$mb = [math]::Round((Get-Item $zip).Length / 1MB, 1)
Write-Host "Zip:       $zip ($mb MB)" -ForegroundColor Green
Write-Host "SHA-256:   $hash"

# ---- publish
$tag = "v$ver"
$ghargs = @("release", "create", $tag, $zip, "$zip.sha256", "--repo", $Repo, "--title", "Gran Turismo Enhanced $ver")
if ($Notes) { $ghargs += @("--notes-file", $Notes) } else { $ghargs += "--generate-notes" }
if ($Draft) { $ghargs += "--draft" }
if ($Prerelease) { $ghargs += "--prerelease" }
if ($Publish) {
    Step "Publishing $tag to github.com/$Repo"
    & gh @ghargs
    if ($LASTEXITCODE) { throw "gh release create failed" }
} else {
    Write-Host ""
    Write-Host "Not published. To publish this build:"
    Write-Host ("  gh " + (($ghargs | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' '))
}

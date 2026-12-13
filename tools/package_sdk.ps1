# tools/package_sdk.ps1 - Package dist/sdk/{include,lib,bin,docs}
param(
  [string]$OutDir = ""
)

$ErrorActionPreference = "Stop"

$repo = Split-Path -Parent $PSScriptRoot
if (-not (Test-Path -LiteralPath (Join-Path $repo "runtime\include\pet\pet.h"))) {
  Write-Output "[sdk] invalid repo root: $repo"
  exit 1
}
if ([string]::IsNullOrEmpty($OutDir)) {
  $OutDir = Join-Path $repo "dist\sdk"
}

Write-Output "[sdk] repo = $repo"
Write-Output "[sdk] out  = $OutDir"

$destDirs = @(
  (Join-Path $OutDir "include\pet"),
  (Join-Path $OutDir "lib"),
  (Join-Path $OutDir "bin"),
  (Join-Path $OutDir "docs"),
  (Join-Path $OutDir "python")
)
foreach ($d in $destDirs) {
  if (-not (Test-Path -LiteralPath $d)) {
    New-Item -ItemType Directory -Path $d -Force | Out-Null
  }
}

$items = @(
  @{ src = "runtime\include\pet\pet.h"; dst = "include\pet\pet.h" },
  @{ src = "build\pet.lib";             dst = "lib\pet.lib" },
  @{ src = "build\pet.dll";             dst = "bin\pet.dll" },
  @{ src = "sdk\pet_embed.md";          dst = "docs\pet_embed.md" },
  @{ src = "sdk\python\pet_sdk.py";     dst = "python\pet_sdk.py" }
)
$copied = 0
$skipped = 0
foreach ($it in $items) {
  $src = Join-Path $repo $it.src
  $dst = Join-Path $OutDir $it.dst
  if (Test-Path -LiteralPath $src -PathType Leaf) {
    Copy-Item -LiteralPath $src -Destination $dst -Force
    $len = (Get-Item -LiteralPath $dst).Length
    Write-Output ("[sdk] COPY {0,-32} -> {1} ({2} bytes)" -f $it.src, $it.dst, $len)
    $copied++
  } else {
    Write-Output ("[sdk] SKIP {0,-32} (missing: {1})" -f $it.src, $src)
    $skipped++
  }
}

$hdr = Join-Path $OutDir "include\pet\pet.h"
Write-Output "[sdk] copied=$copied skipped=$skipped"
if (-not (Test-Path -LiteralPath $hdr)) {
  Write-Output "[sdk] ERROR include\pet\pet.h missing"
  exit 1
}
if (-not (Test-Path -LiteralPath (Join-Path $OutDir "bin\pet.dll"))) {
  Write-Output "[sdk] NOTE bin\pet.dll missing (run build.bat first)"
}
Write-Output "[sdk] done: $OutDir"
exit 0

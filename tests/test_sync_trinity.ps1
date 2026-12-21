param(
    [string]$TrinityRoot = (Split-Path -Parent $PSScriptRoot)
)

$ErrorActionPreference = "Stop"
$TrinityRoot = (Resolve-Path $TrinityRoot).Path
$syncScript = Join-Path $TrinityRoot "integrations/sync-trinity.ps1"
$pwsh = (Get-Process -Id $PID).Path
$fixtureRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("trinity-sync-test-" + [Guid]::NewGuid().ToString("N"))
$failed = 0

$sharedFiles = @(
    "shared/catalog.json",
    "shared/prefixes.json",
    "shared/prefix-core.mjs",
    "ui/trinity-ui.js",
    "ui/trinity.css",
    "assets/brand/trinity.png"
)

function Assert-True([bool]$condition, [string]$message) {
    if ($condition) {
        Write-Host "ok: $message"
    } else {
        Write-Host "FAIL: $message"
        $script:failed++
    }
}

function Copy-Canonical([string]$relative, [string]$destination) {
    $source = Join-Path $TrinityRoot $relative
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "missing canonical fixture source: $source"
    }
    $folder = Split-Path -Parent $destination
    New-Item -ItemType Directory -Force -Path $folder | Out-Null
    Copy-Item -LiteralPath $source -Destination $destination -Force
}

function Invoke-Sync([string[]]$ExtraArguments) {
    if ($null -eq $ExtraArguments) { $ExtraArguments = @() }
    $arguments = @(
        "-NoLogo", "-NoProfile", "-NonInteractive", "-File", $syncScript,
        "-TrinityRoot", $TrinityRoot,
        "-FefwRoot", $fefw,
        "-ObeliskRoot", $obelisk,
        "-EmblemWeaveRoot", $emblem
    ) + $ExtraArguments
    $previous = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $raw = & $pwsh @arguments 2>&1
        $code = $LASTEXITCODE
        $text = ($raw | Out-String).Trim()
    } finally {
        $ErrorActionPreference = $previous
    }
    return @{ ExitCode = $code; Output = $text }
}

function Expect-Sync([string[]]$Arguments, [int]$ExpectedExit, [string]$Label, [string]$Contains = "") {
    $result = Invoke-Sync $Arguments
    Assert-True ($result.ExitCode -eq $ExpectedExit) "$Label exits $ExpectedExit (got $($result.ExitCode))"
    if ($Contains) {
        Assert-True ($result.Output -like "*$Contains*") "$Label output contains '$Contains'"
    }
    if ($result.ExitCode -ne $ExpectedExit) {
        Write-Host $result.Output
    }
    return $result
}

try {
    New-Item -ItemType Directory -Force -Path $fixtureRoot | Out-Null
    $fefw = Join-Path $fixtureRoot "fefw-recomp"
    $obelisk = Join-Path $fixtureRoot "ObeliskChamber"
    $emblem = Join-Path $fixtureRoot "EmblemWeave"
    New-Item -ItemType Directory -Force -Path $fefw, $obelisk, $emblem | Out-Null

    $fefwTrinity = Join-Path $fefw "launcher/src/trinity"
    $fefwPages = Join-Path $fefw "launcher/src/pages"
    $obeliskTrinity = Join-Path $obelisk "launcher/src/trinity"
    $obeliskPages = Join-Path $obelisk "launcher/src/pages"
    $emblemPages = Join-Path $emblem "apps/emblemweave/src/pages"
    $targets = @(
        @{ TrinityFolder = $fefwTrinity; PageFolder = $fefwPages; Adapter = "hosts/launchers/fefw/trinity.js" },
        @{ TrinityFolder = $obeliskTrinity; PageFolder = $obeliskPages; Adapter = "hosts/launchers/obelisk/trinity.js" }
    )
    foreach ($target in $targets) {
        New-Item -ItemType Directory -Force -Path $target.TrinityFolder | Out-Null
        foreach ($relative in $sharedFiles) {
            Copy-Canonical $relative (Join-Path $target.TrinityFolder (Split-Path -Leaf $relative))
        }
        Copy-Canonical $target.Adapter (Join-Path $target.PageFolder "trinity.js")
    }
    $emblemCatalog = Join-Path $emblemPages "trinity_catalog.json"
    $emblemPrefixes = Join-Path $emblemPages "trinity_prefixes.json"
    Copy-Canonical "shared/catalog.json" $emblemCatalog
    Copy-Canonical "shared/prefixes.json" $emblemPrefixes

    $fefwCss = Join-Path $fefwTrinity "trinity.css"
    $fefwAdapter = Join-Path $fefwPages "trinity.js"
    $obeliskPrefixes = Join-Path $obeliskTrinity "prefixes.json"
    $obeliskAdapter = Join-Path $obeliskPages "trinity.js"

    # 1. Aligned working trees pass, and EmblemWeave snapshots are skipped by default.
    $aligned = Expect-Sync @("-Check") 0 "aligned check" "all Trinity mirrors match"
    Assert-True ($aligned.Output -like "*pinned to the stable release*") "aligned check skips pinned EmblemWeave snapshots"
    Expect-Sync @("-Check", "-IncludeEmblemWeave") 0 "aligned included check" "all Trinity mirrors match" | Out-Null

    # 2. Drifting fefw-recomp and ObeliskChamber mirrors fail and name each file.
    Add-Content -LiteralPath $fefwCss -Value "/* fixture drift */"
    Add-Content -LiteralPath $obeliskPrefixes -Value "fixture drift"
    $drift = Expect-Sync @("-Check") 1 "launcher drift check" "drift:"
    Assert-True ($drift.Output -like "*trinity.css*") "launcher drift check names fefw trinity.css"
    Assert-True ($drift.Output -like "*prefixes.json*") "launcher drift check names Obelisk prefixes.json"

    # 3. Restore the launchers, then check that EmblemWeave drift is skipped unless included.
    Copy-Canonical "ui/trinity.css" $fefwCss
    Copy-Canonical "shared/prefixes.json" $obeliskPrefixes
    Set-Content -LiteralPath $emblemCatalog -Value "{}"
    $skip = Expect-Sync @("-Check") 0 "pinned EmblemWeave skip check" "pinned to the stable release"
    Assert-True ($skip.Output -like "*all Trinity mirrors match*") "skip check still passes other mirrors"
    $included = Expect-Sync @("-Check", "-IncludeEmblemWeave") 1 "included EmblemWeave drift check" "trinity_catalog.json"
    Assert-True ($included.Output -like "*drift:*") "included check reports EmblemWeave drift"

    # 4. Sync repair updates drifting mirrors, host adapters and EmblemWeave snapshots.
    Add-Content -LiteralPath $fefwCss -Value "/* fixture drift before repair */"
    Add-Content -LiteralPath $obeliskAdapter -Value "// fixture drift before repair"
    $repair = Expect-Sync @() 0 "repair sync" "synced"
    Assert-True ($repair.Output -like "*trinity_catalog.json*") "repair reports updated EmblemWeave snapshot"
    $recheck = Expect-Sync @("-Check", "-IncludeEmblemWeave") 0 "post-repair check" "all Trinity mirrors match"
    Assert-True ($recheck.Output -like "*trinity.css*") "post-repair check validates fefw trinity.css"
    Assert-True ($recheck.Output -like "*prefixes.json*") "post-repair check validates Obelisk prefixes.json"
    Assert-True ($recheck.Output -like "*launcher/src/pages/trinity.js*") "post-repair check validates host adapters"

    $hashes = @(
        @{ Label = "fefw trinity.css"; Destination = $fefwCss; Source = "ui/trinity.css" },
        @{ Label = "fefw adapter"; Destination = $fefwAdapter; Source = "hosts/launchers/fefw/trinity.js" },
        @{ Label = "Obelisk prefixes"; Destination = $obeliskPrefixes; Source = "shared/prefixes.json" },
        @{ Label = "Obelisk adapter"; Destination = $obeliskAdapter; Source = "hosts/launchers/obelisk/trinity.js" },
        @{ Label = "EmblemWeave catalog"; Destination = $emblemCatalog; Source = "shared/catalog.json" },
        @{ Label = "EmblemWeave prefixes"; Destination = $emblemPrefixes; Source = "shared/prefixes.json" }
    )
    foreach ($check in $hashes) {
        $expected = (Get-FileHash -LiteralPath (Join-Path $TrinityRoot $check.Source) -Algorithm SHA256).Hash
        $actual = (Get-FileHash -LiteralPath $check.Destination -Algorithm SHA256).Hash
        Assert-True ($actual -eq $expected) "repair restores $($check.Label)"
    }
} finally {
    if (Test-Path -LiteralPath $fixtureRoot) {
        Remove-Item -LiteralPath $fixtureRoot -Recurse -Force
    }
}

if ($failed -gt 0) {
    Write-Host "$failed assertion(s) failed"
    exit 1
}
Write-Host "PASS: launcher mirror sync script"
exit 0

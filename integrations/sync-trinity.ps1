param(
    [string]$FefwRoot = "",
    [string]$ObeliskRoot = "",
    [string]$EmblemWeaveRoot = "",
    [string]$TrinityRoot = (Split-Path -Parent $PSScriptRoot),
    [switch]$Check,
    [switch]$IncludeEmblemWeave
)

$ErrorActionPreference = "Stop"
$drift = 0

function Resolve-Checkout([string]$explicit, [string]$name, [string]$parameter) {
    if ($explicit) { return (Resolve-Path $explicit).Path }
    $candidates = @(
        (Join-Path (Split-Path -Parent $TrinityRoot) $name),
        (Join-Path (Split-Path -Parent (Split-Path -Parent $TrinityRoot)) $name)
    )
    foreach ($candidate in $candidates) {
        if (Test-Path (Join-Path $candidate "launcher")) { return (Resolve-Path $candidate).Path }
    }
    throw "Could not find $name. Pass -$parameter with the checkout path."
}

function Resolve-EmblemWeave([string]$explicit) {
    if ($explicit) { return (Resolve-Path $explicit).Path }
    $candidates = @(
        (Join-Path (Split-Path -Parent $TrinityRoot) "EmblemWeave"),
        (Join-Path (Split-Path -Parent (Split-Path -Parent $TrinityRoot)) "EmblemWeave")
    )
    foreach ($candidate in $candidates) {
        if (Test-Path (Join-Path $candidate "apps/emblemweave/src/pages/trinity.rs")) {
            return (Resolve-Path $candidate).Path
        }
    }
    throw "Could not find EmblemWeave. Pass -EmblemWeaveRoot with the checkout path."
}

function Sync-Copy([string]$source, [string]$destination) {
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "missing Trinity source file: $source"
    }
    $same = $false
    if (Test-Path -LiteralPath $destination -PathType Leaf) {
        $same = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -eq (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash
    }
    if ($Check) {
        if (-not $same) {
            Write-Host "drift: $source -> $destination"
            $script:drift++
        } else {
            Write-Host "ok: $destination"
        }
        return
    }
    if (-not $same) {
        $folder = Split-Path -Parent $destination
        New-Item -ItemType Directory -Force -Path $folder | Out-Null
        Copy-Item -LiteralPath $source -Destination $destination -Force
        if (-not ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -eq (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash)) {
            throw "copy verification failed: $destination"
        }
    }
    Write-Host "synced $source -> $destination"
}

$sharedFiles = @(
    "shared/catalog.json",
    "shared/prefixes.json",
    "shared/prefix-core.mjs",
    "ui/trinity-ui.js",
    "ui/trinity.css",
    "assets/brand/trinity.png"
)

$targets = @(
    @{ Root = (Resolve-Checkout $FefwRoot "fefw-recomp" "FefwRoot"); Adapter = "hosts/launchers/fefw/trinity.js" },
    @{ Root = (Resolve-Checkout $ObeliskRoot "ObeliskChamber" "ObeliskRoot"); Adapter = "hosts/launchers/obelisk/trinity.js" }
)

foreach ($target in $targets) {
    $destination = Join-Path $target.Root "launcher/src/trinity"
    foreach ($relative in $sharedFiles) {
        $name = Split-Path -Leaf $relative
        Sync-Copy (Join-Path $TrinityRoot $relative) (Join-Path $destination $name)
    }
    Sync-Copy (Join-Path $TrinityRoot $target.Adapter) (Join-Path $target.Root "launcher/src/pages/trinity.js")
}

$emblemCopies = @(
    @{ Source = "shared/catalog.json"; Destination = "apps/emblemweave/src/pages/trinity_catalog.json" },
    @{ Source = "shared/prefixes.json"; Destination = "apps/emblemweave/src/pages/trinity_prefixes.json" }
)
if ($Check -and -not $IncludeEmblemWeave) {
    Write-Host "note: EmblemWeave snapshots are pinned to the stable release and checked by its tests; pass -IncludeEmblemWeave to compare them with the working tree"
} else {
    $emblemRoot = Resolve-EmblemWeave $EmblemWeaveRoot
    foreach ($copy in $emblemCopies) {
        Sync-Copy (Join-Path $TrinityRoot $copy.Source) (Join-Path $emblemRoot $copy.Destination)
    }
}

if ($Check -and $drift -gt 0) {
    Write-Error "$drift mirrored Trinity file(s) are out of date. Run integrations/sync-trinity.ps1 to update them."
    exit 1
}
if ($Check) {
    Write-Host "all Trinity mirrors match the canonical shared files"
}
exit 0

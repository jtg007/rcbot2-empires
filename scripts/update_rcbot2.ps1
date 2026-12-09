<#
.SYNOPSIS
Safe, idempotent updater for RCBot2-Empires on Windows dedicated servers.

.DESCRIPTION
Downloads and installs RCBot2-Empires releases from GitHub (jtg007/rcbot2-empires)
while preserving server-owner configs, navmeshes, and profiles. Supports SHA-256
verification, Windows DLL file-lock detection, automatic backups, -Rollback,
-Check (dry-run), Windows service stop/start, and custom pre/post commands.

Works on Windows PowerShell 5.1 and PowerShell 7+ with no external tools.

.EXAMPLE
.\update_rcbot2.ps1 C:\servers\empires-ds\empires

.EXAMPLE
.\update_rcbot2.ps1 -Check C:\servers\empires-ds\empires

.EXAMPLE
.\update_rcbot2.ps1 -Quiet -ServiceName EmpiresServer C:\servers\empires-ds\empires

.EXAMPLE
.\update_rcbot2.ps1 -Rollback latest C:\servers\empires-ds\empires
#>

[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [string]$Dir = $env:EMPIRES_DIR,

    [string]$Tag = $(if ($env:RCBOT2_TAG) { $env:RCBOT2_TAG } else { "latest" }),
    [string]$Repo = $(if ($env:RCBOT2_REPO) { $env:RCBOT2_REPO } else { "jtg007/rcbot2-empires" }),
    [string]$FromZip = "",

    [switch]$Check,
    [switch]$Force,
    [switch]$Quiet,

    [ValidateSet("auto", "yes", "no")]
    [string]$SourceMod = "auto",

    [switch]$KeepAllConfigs,
    [switch]$OverwriteConfigs,

    [ValidateRange(0, 100)]
    [int]$KeepBackups = 5,

    [string]$Rollback = "",

    [switch]$OnlyIfStopped,
    [string]$ServiceName = "",
    [string]$PreCmd = "",
    [string]$PostCmd = "",
    [switch]$AllowNewDir
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
} catch {
    # Ignore on runtimes where TLS 1.2+ is managed automatically.
}

$ScriptVersion = "1.0.0"
$AssetName = "rcbot2-empires-windows-x86.zip"
$UserAgent = "rcbot2-empires-updater/$ScriptVersion"

$ProtectedConfigs = @(
    "addons/rcbot2/config/config.ini",
    "addons/rcbot2/config/bot_quota.ini",
    "addons/rcbot2/config/accessclients.ini",
    "addons/metamod/rcbot2.vdf"
)

function Write-Info([string]$Message) {
    if (-not $Quiet) {
        Write-Host "[rcbot2-update] $Message"
    }
}

function Write-Always([string]$Message) {
    Write-Host "[rcbot2-update] $Message"
}

function Write-Warn([string]$Message) {
    Write-Warning "[rcbot2-update] $Message"
}

function Write-Err([string]$Message) {
    [Console]::Error.WriteLine("[rcbot2-update] ERROR: $Message")
}

function Read-StateFile([string]$Path) {
    $map = @{}
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return $map
    }
    foreach ($line in @(Get-Content -LiteralPath $Path -Encoding UTF8)) {
        if ($null -ne $line -and $line -match '^([A-Z0-9_]+)=(.*)$') {
            $map[$Matches[1]] = $Matches[2]
        }
    }
    return $map
}

function Get-FileSha256([string]$Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Test-FilesEqual([string]$PathA, [string]$PathB) {
    $infoA = Get-Item -LiteralPath $PathA
    $infoB = Get-Item -LiteralPath $PathB
    if ($infoA.Length -ne $infoB.Length) {
        return $false
    }
    return (Get-FileSha256 $PathA) -eq (Get-FileSha256 $PathB)
}

function Test-FileLocked([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return $false
    }
    try {
        $stream = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::None)
        $stream.Close()
        $stream.Dispose()
        return $false
    } catch [System.IO.IOException] {
        return $true
    }
}

function Get-LockedBinaries([string]$EmpiresRoot) {
    $candidates = @(
        (Join-Path $EmpiresRoot "addons\rcbot2\bin\RCBot2Meta.dll"),
        (Join-Path $EmpiresRoot "addons\rcbot2\bin\rcbot.2.sdk2013.dll"),
        (Join-Path $EmpiresRoot "addons\sourcemod\plugins\rcbot2_empires.smx")
    )
    $locked = @()
    foreach ($p in $candidates) {
        if (Test-FileLocked $p) {
            $locked += $p
        }
    }
    return $locked
}

function Test-IsProtectedConfig([string]$RelUnix) {
    if ($OverwriteConfigs) {
        return $false
    }
    if ($KeepAllConfigs -and $RelUnix.StartsWith("addons/rcbot2/config/", [System.StringComparison]::OrdinalIgnoreCase)) {
        return $true
    }
    foreach ($p in $ProtectedConfigs) {
        if ($RelUnix.Equals($p, [System.StringComparison]::OrdinalIgnoreCase)) {
            return $true
        }
    }
    return $false
}

function Copy-FileSafe([string]$Src, [string]$Dst) {
    $parent = Split-Path -Parent $Dst
    if ($parent -and -not (Test-Path -LiteralPath $parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    Copy-Item -LiteralPath $Src -Destination $Dst -Force
}

function Invoke-ShellHook([string]$Label, [string]$Command) {
    if ([string]::IsNullOrWhiteSpace($Command)) {
        return
    }
    Write-Always "Running ${Label}: $Command"
    & cmd.exe /c $Command
    if ($LASTEXITCODE -ne 0) {
        throw "$Label failed with exit code $LASTEXITCODE"
    }
}

function Expand-ValidatedZip([string]$ZipPath, [string]$DestDir) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $fullDest = [System.IO.Path]::GetFullPath($DestDir)
    if (-not $fullDest.EndsWith([System.IO.Path]::DirectorySeparatorChar)) {
        $fullDest += [System.IO.Path]::DirectorySeparatorChar
    }

    $archive = [System.IO.Compression.ZipFile]::OpenRead($ZipPath)
    try {
        foreach ($entry in $archive.Entries) {
            $norm = $entry.FullName.Replace('\', '/')
            if ($norm.StartsWith("/") -or ($norm -match '(^|/)\.\.(/|$)')) {
                throw "Refusing unsafe archive entry: $($entry.FullName)"
            }
            if ($norm -ne "addons" -and -not $norm.StartsWith("addons/")) {
                throw "Refusing unexpected archive entry outside addons/: $($entry.FullName)"
            }
            if ($norm.EndsWith("/")) {
                continue
            }
            $targetPath = [System.IO.Path]::GetFullPath((Join-Path $DestDir ($norm -replace '/', '\')))
            if (-not $targetPath.StartsWith($fullDest, [System.StringComparison]::OrdinalIgnoreCase)) {
                throw "Refusing zip-slip archive entry: $($entry.FullName)"
            }
            $parent = Split-Path -Parent $targetPath
            if (-not (Test-Path -LiteralPath $parent)) {
                New-Item -ItemType Directory -Path $parent -Force | Out-Null
            }
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $targetPath, $true)
        }
    } finally {
        $archive.Dispose()
    }
}

function Remove-OldBackups([string]$BackupsRoot, [int]$Keep) {
    if ($Keep -le 0 -or -not (Test-Path -LiteralPath $BackupsRoot)) {
        return
    }
    $dirs = @(Get-ChildItem -LiteralPath $BackupsRoot -Directory | Sort-Object Name -Descending)
    if ($dirs.Count -gt $Keep) {
        $dirs | Select-Object -Skip $Keep | ForEach-Object {
            Remove-Item -LiteralPath $_.FullName -Recurse -Force
        }
    }
}

function Get-HeaderValue($Headers, [string]$Name) {
    if ($null -eq $Headers) { return "" }
    try {
        $val = $Headers[$Name]
        if ($null -eq $val) { return "" }
        if ($val -is [System.Array] -or ($val -is [System.Collections.IEnumerable] -and -not ($val -is [string]))) {
            return (($val | Select-Object -First 1) -as [string])
        }
        return [string]$val
    } catch {
        return ""
    }
}

function Invoke-Rollback([string]$EmpiresRoot, [string]$Target) {
    $backupsRoot = Join-Path $EmpiresRoot "addons\rcbot2\.updater-backups"
    $stateFile = Join-Path $EmpiresRoot "addons\rcbot2\.rcbot2-updater.state"

    if (-not (Test-Path -LiteralPath $backupsRoot -PathType Container)) {
        Write-Err "No backups found in $backupsRoot."
        exit 1
    }

    $available = @(Get-ChildItem -LiteralPath $backupsRoot -Directory | Sort-Object Name -Descending)
    if ($available.Count -eq 0) {
        Write-Err "No backups found in $backupsRoot."
        exit 1
    }

    if ($Target -eq "list") {
        Write-Always "Available backups in ${backupsRoot}:"
        foreach ($d in $available) {
            $metaPath = Join-Path $d.FullName "meta.txt"
            $meta = ""
            if (Test-Path -LiteralPath $metaPath) {
                $meta = " (" + ((Get-Content -LiteralPath $metaPath) -join "; ") + ")"
            }
            Write-Host "  $($d.Name)$meta"
        }
        exit 0
    }

    $chosen = if ($Target -eq "latest") { $available[0].Name } else { $Target }
    $bdir = Join-Path $backupsRoot $chosen
    if (-not (Test-Path -LiteralPath $bdir -PathType Container)) {
        Write-Err "Backup '$chosen' not found in $backupsRoot. Use '-Rollback list' to list backups."
        exit 1
    }

    $serviceStopped = $false
    try {
        if ($ServiceName) {
            $svc = Get-Service -Name $ServiceName -ErrorAction Stop
            if ($svc.Status -eq "Running") {
                if ($OnlyIfStopped) {
                    Write-Always "Service '$ServiceName' is running; skipping rollback due to -OnlyIfStopped."
                    exit 20
                }
                Write-Always "Stopping service '$ServiceName'..."
                Stop-Service -Name $ServiceName -Force
                $serviceStopped = $true
                Start-Sleep -Seconds 2
            }
        }

        Invoke-ShellHook "pre-cmd" $PreCmd

        $locked = @(Get-LockedBinaries $EmpiresRoot)
        if ($locked.Count -gt 0) {
            if ($OnlyIfStopped) {
                Write-Always "Server binaries are currently in use; skipping rollback due to -OnlyIfStopped."
                exit 20
            }
            Write-Err "Cannot restore while srcds.exe holds locks on: $($locked -join ', ')"
            Write-Err "Stop the server first, or pass -ServiceName / -PreCmd and -PostCmd."
            exit 1
        }

        Write-Always "Rolling back to backup $chosen..."
        $restored = 0
        $removed = 0
        $filesRoot = Join-Path $bdir "files"
        if (Test-Path -LiteralPath $filesRoot) {
            $prefixLen = $filesRoot.Length + 1
            foreach ($f in @(Get-ChildItem -LiteralPath $filesRoot -File -Recurse)) {
                if ($null -eq $f) { continue }
                $rel = $f.FullName.Substring($prefixLen)
                Copy-FileSafe $f.FullName (Join-Path $EmpiresRoot $rel)
                $restored++
            }
        }

        $addedList = Join-Path $bdir "added.list"
        if (Test-Path -LiteralPath $addedList) {
            foreach ($rel in @(Get-Content -LiteralPath $addedList -Encoding UTF8)) {
                if ([string]::IsNullOrWhiteSpace($rel)) { continue }
                $p = Join-Path $EmpiresRoot ($rel -replace '/', '\')
                if (Test-Path -LiteralPath $p -PathType Leaf) {
                    Remove-Item -LiteralPath $p -Force
                    $removed++
                }
            }
        }

        $prevState = Join-Path $bdir "state.prev"
        if (Test-Path -LiteralPath $prevState) {
            Copy-FileSafe $prevState $stateFile
        } elseif (Test-Path -LiteralPath $stateFile) {
            Remove-Item -LiteralPath $stateFile -Force
        }

        Write-Always "Rollback complete: restored $restored file(s), removed $removed newly added file(s)."
        Invoke-ShellHook "post-cmd" $PostCmd
    } finally {
        if ($serviceStopped -and $ServiceName) {
            Write-Always "Starting service '$ServiceName'..."
            Start-Service -Name $ServiceName
        }
    }
    exit 0
}

# --- Validate target directory ---
if ([string]::IsNullOrWhiteSpace($Dir)) {
    Write-Err "Missing target directory. Example: .\update_rcbot2.ps1 C:\servers\empires-ds\empires"
    exit 1
}

if (-not (Test-Path -LiteralPath $Dir -PathType Container)) {
    if ($AllowNewDir) {
        New-Item -ItemType Directory -Path $Dir -Force | Out-Null
    } else {
        Write-Err "Directory does not exist: $Dir"
        exit 1
    }
}

if (-not (Test-Path -LiteralPath (Join-Path $Dir "gameinfo.txt")) -and
    (Test-Path -LiteralPath (Join-Path $Dir "empires\gameinfo.txt"))) {
    $Dir = Join-Path $Dir "empires"
    Write-Info "Detected game directory at $Dir"
}

$EmpiresDir = (Resolve-Path -LiteralPath $Dir).Path

if (-not $AllowNewDir -and
    -not (Test-Path -LiteralPath (Join-Path $EmpiresDir "gameinfo.txt")) -and
    -not (Test-Path -LiteralPath (Join-Path $EmpiresDir "addons"))) {
    Write-Err "'$EmpiresDir' does not look like an Empires game directory (no gameinfo.txt or addons\)."
    Write-Err "Pass the 'empires\' folder (or use -AllowNewDir for a fresh staging folder)."
    exit 1
}

# Handle -Rollback immediately.
if (-not [string]::IsNullOrWhiteSpace($Rollback)) {
    Invoke-Rollback $EmpiresDir $Rollback
}

$StateFile = Join-Path $EmpiresDir "addons\rcbot2\.rcbot2-updater.state"
$State = Read-StateFile $StateFile

$InstalledSha256 = $State["ASSET_SHA256"]
$InstalledCommit = $State["RELEASE_COMMIT"]
$InstalledAssetId = $State["ASSET_ID"]
$InstalledEtag = $State["ASSET_ETAG"]
$InstalledTag = $State["TAG"]
$InstalledName = $State["RELEASE_NAME"]

$BinariesPresent = (Test-Path -LiteralPath (Join-Path $EmpiresDir "addons\rcbot2\bin\RCBot2Meta.dll")) -and
                   (Test-Path -LiteralPath (Join-Path $EmpiresDir "addons\rcbot2\bin\rcbot.2.sdk2013.dll"))

$TmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("rcbot2-update-" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $TmpDir -Force | Out-Null

$ServiceStoppedByUs = $false

try {
    $RemoteName = ""
    $RemoteCommit = ""
    $RemotePublished = ""
    $RemoteAssetId = ""
    $RemoteAssetSize = ""
    $RemoteSha256 = ""
    $RemoteEtag = ""
    $DownloadUrl = ""
    $ZipFile = Join-Path $TmpDir $AssetName

    if (-not [string]::IsNullOrWhiteSpace($FromZip)) {
        if (-not (Test-Path -LiteralPath $FromZip -PathType Leaf)) {
            Write-Err "Local zip file not found: $FromZip"
            exit 1
        }
        $RemoteName = "local:" + (Split-Path -Leaf $FromZip)
        $RemoteSha256 = Get-FileSha256 $FromZip
        Copy-Item -LiteralPath $FromZip -Destination $ZipFile -Force
        $Tag = "local"
    } else {
        $ApiUrl = "https://api.github.com/repos/$Repo/releases/tags/$Tag"
        $DirectUrl = "https://github.com/$Repo/releases/download/$Tag/$AssetName"
        $headers = @{
            "User-Agent" = $UserAgent
            "Accept"     = "application/vnd.github+json"
        }
        if ($env:GITHUB_TOKEN) {
            $headers["Authorization"] = "Bearer $($env:GITHUB_TOKEN)"
        }

        $apiOk = $false
        try {
            $release = Invoke-RestMethod -Uri $ApiUrl -Headers $headers -TimeoutSec 30
            $asset = $release.assets | Where-Object { $_.name -eq $AssetName } | Select-Object -First 1
            if ($null -ne $asset) {
                $RemoteName = if ($release.name) { [string]$release.name } else { [string]$release.tag_name }
                $RemoteCommit = [string]$release.target_commitish
                $RemotePublished = [string]$release.published_at
                $RemoteAssetId = [string]$asset.id
                $RemoteAssetSize = [string]$asset.size
                $DownloadUrl = if ($asset.browser_download_url) { [string]$asset.browser_download_url } else { $DirectUrl }
                if ($asset.PSObject.Properties["digest"] -and $asset.digest -and $asset.digest.StartsWith("sha256:", [System.StringComparison]::OrdinalIgnoreCase)) {
                    $RemoteSha256 = $asset.digest.Substring(7).ToLowerInvariant()
                }
                $apiOk = $true
            }
        } catch {
            $apiOk = $false
        }

        if (-not $apiOk) {
            Write-Info "GitHub API unavailable or rate-limited; checking direct release headers instead."
            try {
                $headResp = Invoke-WebRequest -Uri $DirectUrl -Method Head -Headers @{ "User-Agent" = $UserAgent } -UseBasicParsing -TimeoutSec 30
                $DownloadUrl = $DirectUrl
                $RemoteName = $Tag
                $RemoteEtag = Get-HeaderValue $headResp.Headers "ETag"
                $RemotePublished = Get-HeaderValue $headResp.Headers "Last-Modified"
                $RemoteAssetSize = Get-HeaderValue $headResp.Headers "Content-Length"
            } catch {
                Write-Err "Failed to query release '$Tag' from $Repo (both API and direct URL failed): $_"
                exit 1
            }
        }
    }

    $UpToDate = $false
    if (-not $Force -and $BinariesPresent -and $InstalledTag -eq $Tag) {
        if ($RemoteSha256 -and $InstalledSha256 -and $RemoteSha256 -eq $InstalledSha256) { $UpToDate = $true }
        elseif ($RemoteAssetId -and $InstalledAssetId -and $RemoteAssetId -eq $InstalledAssetId) { $UpToDate = $true }
        elseif ($RemoteCommit -and $InstalledCommit -and $RemoteCommit -eq $InstalledCommit) { $UpToDate = $true }
        elseif ($RemoteEtag -and $InstalledEtag -and $RemoteEtag -eq $InstalledEtag) { $UpToDate = $true }
    }

    if ($UpToDate) {
        $shortSha = if ($InstalledSha256 -and $InstalledSha256.Length -ge 12) { $InstalledSha256.Substring(0, 12) } else { "" }
        Write-Info "Already up to date ($(if ($InstalledName) { $InstalledName } else { $Tag }), sha256=$shortSha)."
        exit 0
    }

    if ($Check) {
        $shortRemote = if ($RemoteCommit -and $RemoteCommit.Length -ge 7) { $RemoteCommit.Substring(0, 7) } else { "" }
        if (-not $BinariesPresent) {
            Write-Always "RCBot2 is not installed yet in $EmpiresDir. Available: $RemoteName ($shortRemote)."
        } else {
            $shortInst = if ($InstalledCommit -and $InstalledCommit.Length -ge 7) { $InstalledCommit.Substring(0, 7) } else { "" }
            Write-Always "Update available: $InstalledName ($shortInst) -> $RemoteName ($shortRemote)."
        }
        exit 10
    }

    if (-not (Test-Path -LiteralPath (Join-Path $EmpiresDir "addons\metamod") -PathType Container)) {
        Write-Warn "Metamod:Source folder ($EmpiresDir\addons\metamod) not found. RCBot2 requires Metamod:Source 1.11, 1.12, or 2.0."
    }

    # Download archive first so server downtime (if stopping a Windows service) is minimized.
    if ([string]::IsNullOrWhiteSpace($FromZip)) {
        Write-Always "Downloading $RemoteName ($AssetName)..."
        Invoke-WebRequest -Uri $DownloadUrl -OutFile $ZipFile -Headers @{ "User-Agent" = $UserAgent } -UseBasicParsing -TimeoutSec 300
    }

    $ActualSha256 = Get-FileSha256 $ZipFile
    if ($RemoteSha256 -and $ActualSha256 -ne $RemoteSha256) {
        Write-Err "SHA-256 mismatch! Expected $RemoteSha256, got $ActualSha256. Aborting without modifying server files."
        exit 1
    }
    if ($RemoteSha256) {
        Write-Info "SHA-256 verified ($($ActualSha256.Substring(0, 16))...)."
    }

    if (-not $Force -and $BinariesPresent -and $InstalledTag -eq $Tag -and $ActualSha256 -eq $InstalledSha256) {
        Write-Info "Already up to date ($InstalledName, sha256=$($ActualSha256.Substring(0, 12)))."
        exit 0
    }

    $StageDir = Join-Path $TmpDir "stage"
    New-Item -ItemType Directory -Path $StageDir -Force | Out-Null
    Expand-ValidatedZip $ZipFile $StageDir

    if (-not (Test-Path -LiteralPath (Join-Path $StageDir "addons\rcbot2\bin\RCBot2Meta.dll")) -or
        -not (Test-Path -LiteralPath (Join-Path $StageDir "addons\rcbot2\bin\rcbot.2.sdk2013.dll"))) {
        Write-Err "Archive is missing expected Windows RCBot2 binaries under addons\rcbot2\bin\. Aborting."
        exit 1
    }

    $InstallSM = switch ($SourceMod) {
        "yes"  { $true }
        "no"   { $false }
        "auto" { Test-Path -LiteralPath (Join-Path $EmpiresDir "addons\sourcemod") -PathType Container }
    }

    # On Windows, locked DLLs must be freed BEFORE touching any server file.
    if ($ServiceName) {
        $svc = Get-Service -Name $ServiceName -ErrorAction Stop
        if ($svc.Status -eq "Running") {
            if ($OnlyIfStopped) {
                Write-Always "Service '$ServiceName' is running; skipping update due to -OnlyIfStopped."
                exit 20
            }
            Write-Always "Stopping service '$ServiceName'..."
            Stop-Service -Name $ServiceName -Force
            $ServiceStoppedByUs = $true
            Start-Sleep -Seconds 2
        }
    }

    if ($OnlyIfStopped -and (@(Get-LockedBinaries $EmpiresDir).Count -gt 0)) {
        Write-Always "Server binaries are currently locked by a running process; skipping due to -OnlyIfStopped."
        exit 20
    }

    Invoke-ShellHook "pre-cmd" $PreCmd

    $lockedNow = @(Get-LockedBinaries $EmpiresDir)
    if ($lockedNow.Count -gt 0) {
        Write-Err "Cannot replace locked files while srcds.exe is running: $($lockedNow -join ', ')"
        Write-Err "Stop the server first, or pass -ServiceName / -PreCmd and -PostCmd."
        exit 1
    }

    # Prepare backup directory.
    $BackupsRoot = Join-Path $EmpiresDir "addons\rcbot2\.updater-backups"
    $BackupDir = ""
    $AddedList = New-Object System.Collections.Generic.List[string]
    if ($KeepBackups -gt 0) {
        $backupId = (Get-Date).ToUniversalTime().ToString("yyyyMMdd-HHmmss")
        $BackupDir = Join-Path $BackupsRoot $backupId
        if (Test-Path -LiteralPath $BackupDir) {
            $BackupDir = "$BackupDir-$PID"
        }
        New-Item -ItemType Directory -Path (Join-Path $BackupDir "files") -Force | Out-Null
        if (Test-Path -LiteralPath $StateFile) {
            Copy-FileSafe $StateFile (Join-Path $BackupDir "state.prev")
        }
        @(
            "from=$(if ($InstalledName) { $InstalledName } else { 'none' })",
            "to=$RemoteName",
            "date_utc=$((Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ'))"
        ) | Set-Content -LiteralPath (Join-Path $BackupDir "meta.txt") -Encoding UTF8
    }

    # Ensure standard runtime folders exist.
    foreach ($sub in @(
        "addons\metamod",
        "addons\rcbot2\aux_data",
        "addons\rcbot2\bin",
        "addons\rcbot2\config",
        "addons\rcbot2\profiles",
        "addons\rcbot2\waypoints"
    )) {
        $p = Join-Path $EmpiresDir $sub
        if (-not (Test-Path -LiteralPath $p)) {
            New-Item -ItemType Directory -Path $p -Force | Out-Null
        }
    }

    $UpdatedCount = 0
    $AddedCount = 0
    $PreservedCount = 0
    $DefaultNotes = New-Object System.Collections.Generic.List[string]

    $stageAddons = Join-Path $StageDir "addons"
    $stagePrefixLen = $StageDir.Length + 1
    foreach ($srcFile in @(Get-ChildItem -LiteralPath $stageAddons -File -Recurse | Sort-Object FullName)) {
        if ($null -eq $srcFile) { continue }
        $relWin = $srcFile.FullName.Substring($stagePrefixLen)
        $relUnix = $relWin.Replace('\', '/')

        if ($relUnix.StartsWith("addons/sourcemod/", [System.StringComparison]::OrdinalIgnoreCase) -and -not $InstallSM) {
            continue
        }

        $dstFile = Join-Path $EmpiresDir $relWin

        if (Test-Path -LiteralPath $dstFile -PathType Leaf) {
            if (Test-FilesEqual $srcFile.FullName $dstFile) {
                continue
            }

            if (Test-IsProtectedConfig $relUnix) {
                $PreservedCount++
                $defaultCopy = "$dstFile.default"
                if (-not (Test-Path -LiteralPath $defaultCopy) -or -not (Test-FilesEqual $srcFile.FullName $defaultCopy)) {
                    Copy-FileSafe $srcFile.FullName $defaultCopy
                    $DefaultNotes.Add("$relWin -> new defaults saved to $relWin.default")
                }
                continue
            }

            if ($BackupDir) {
                Copy-FileSafe $dstFile (Join-Path (Join-Path $BackupDir "files") $relWin)
            }
            Copy-FileSafe $srcFile.FullName $dstFile
            $UpdatedCount++
        } else {
            Copy-FileSafe $srcFile.FullName $dstFile
            if ($BackupDir) {
                $AddedList.Add($relUnix)
            }
            $AddedCount++
        }
    }

    if ($BackupDir) {
        $AddedList | Set-Content -LiteralPath (Join-Path $BackupDir "added.list") -Encoding UTF8
        Remove-OldBackups $BackupsRoot $KeepBackups
    }

    # Save updater state.
    @(
        "REPO=$Repo"
        "TAG=$Tag"
        "RELEASE_NAME=$RemoteName"
        "RELEASE_COMMIT=$RemoteCommit"
        "RELEASE_PUBLISHED_AT=$RemotePublished"
        "ASSET_NAME=$AssetName"
        "ASSET_ID=$RemoteAssetId"
        "ASSET_SIZE=$RemoteAssetSize"
        "ASSET_SHA256=$ActualSha256"
        "ASSET_ETAG=$RemoteEtag"
        "SOURCEMOD_INSTALLED=$(if ($InstallSM) { 1 } else { 0 })"
        "UPDATED_AT=$((Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ'))"
    ) | Set-Content -LiteralPath $StateFile -Encoding UTF8

    Write-Always "Updated RCBot2-Empires to $RemoteName ($UpdatedCount replaced, $AddedCount added, $PreservedCount configs preserved)."
    if (-not $InstallSM -and $SourceMod -eq "auto") {
        Write-Info "SourceMod not detected -- skipped addons\sourcemod\ (use -SourceMod yes to install anyway)."
    }
    foreach ($note in $DefaultNotes) {
        Write-Always "Config preserved: $note"
    }
    if ($BackupDir) {
        Write-Info "Backup saved to $BackupDir (undo with: .\update_rcbot2.ps1 -Rollback latest `"$EmpiresDir`")."
    }

    Invoke-ShellHook "post-cmd" $PostCmd
} finally {
    if ($ServiceStoppedByUs -and $ServiceName) {
        Write-Always "Starting service '$ServiceName'..."
        Start-Service -Name $ServiceName
    }
    if (Test-Path -LiteralPath $TmpDir) {
        Remove-Item -LiteralPath $TmpDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

param(
    [Parameter(Mandatory)][string]$Version,
    [switch]$TestMetadata,
    [switch]$TestConflict,
    [switch]$TestLockedUpgrade
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = Join-Path $root 'build/native/Release'
$setup = Join-Path $root "artifacts/FlightViewer-$Version-windows-x64-setup.exe"
$smoke = Join-Path $root ('build/smoke-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $smoke | Out-Null
$sample = Join-Path $smoke 'Test flight.BIN'
$ordinary = Join-Path $smoke 'Ordinary file.BIN'
$tests = Join-Path $build 'FlightTests.exe'
$handler = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.bin'
$clsid = '{73216855-97FB-49D2-A6B6-BE683220BB27}'
$inproc = "HKLM:\SOFTWARE\Classes\CLSID\$clsid\InProcServer32"
$thumbnail = 'HKLM:\SOFTWARE\Classes\.bin\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}'
$lists = 'HKLM:\SOFTWARE\Classes\SystemFileAssociations\.bin'
$verb = 'Software\Classes\SystemFileAssociations\.bin\shell\FlightViewerQuickView'
$choice = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\.bin\UserChoice'
$association = 'Registry::HKEY_CLASSES_ROOT\.bin'
function Get-KeyDefault([string]$Path) {
    $key = Get-Item -LiteralPath $Path -ErrorAction SilentlyContinue
    if ($key) { $key.GetValue('') }
}
$assocBefore = Get-KeyDefault $association
$thumbnailBefore = Get-KeyDefault $thumbnail
$choiceBefore = (Get-ItemProperty -LiteralPath $choice -ErrorAction SilentlyContinue).ProgId

& $tests --generate $sample
if ($LASTEXITCODE -ne 0) { throw 'Synthetic log generation failed' }
[IO.File]::WriteAllBytes($ordinary, [byte[]](0..255))

function Start-Checked {
    param([string]$Path, [string]$Arguments, [int]$ExpectedExitCode = 0)
    $p = Start-Process -FilePath $Path -ArgumentList $Arguments -PassThru -WindowStyle Hidden
    try {
        if (!$p.WaitForExit(45000)) { throw "Timed out running $Path" }
        if ($p.ExitCode -ne $ExpectedExitCode) { throw "$Path exited with code $($p.ExitCode), expected $ExpectedExitCode" }
    } finally {
        if (!$p.HasExited) { Stop-Process -Id $p.Id }
    }
}

function Test-Window {
    param([string]$Path, [string]$Arguments)
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process -FilePath $Path -ArgumentList $Arguments -PassThru
    try {
        do {
            $p.Refresh()
            if ($p.HasExited) { throw 'Viewer exited before showing its window' }
            if ($p.MainWindowHandle -ne 0 -and $p.MainWindowTitle -like '*Test flight.BIN*') { break }
            Start-Sleep -Milliseconds 15
        } while ($timer.ElapsedMilliseconds -lt 8000)
        if ($p.MainWindowTitle -notlike '*Test flight.BIN*') { throw 'Flight window did not become ready' }
        "Ready in $($timer.ElapsedMilliseconds) ms, peak working set $([math]::Round($p.PeakWorkingSet64 / 1MB, 2)) MiB"
        if (!$p.CloseMainWindow() -or !$p.WaitForExit(5000) -or $p.ExitCode -ne 0) { throw 'Viewer did not exit cleanly' }
    } finally {
        if (!$p.HasExited) { Stop-Process -Id $p.Id }
    }
}

function Invoke-InstallCheck {
    param([string]$Mode, [string]$Hive, [bool]$Metadata)
    # Explorer can keep the DLL loaded after uninstall. Each run needs a fresh directory.
    $case = "$Mode-$([guid]::NewGuid().ToString('N'))"
    $install = Join-Path $smoke $case
    $verbPath = "Registry::$Hive\$verb"
    $setupLog = Join-Path $smoke "$case-setup.log"
    $uninstallLog = Join-Path $smoke "$case-uninstall.log"
    try {
        Start-Checked $setup ('/{0} /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /NOICONS /DIR="{1}" /LOG="{2}"' -f $Mode,$install,$setupLog)
        $expected = ('"{0}\FlightViewer.exe" --shell "%1"' -f $install)
        if ((Get-Item "$verbPath\command").GetValue('') -ne $expected) { throw 'Invalid Explorer command' }
        if ((Get-KeyDefault $association) -ne $assocBefore -or
            (Get-ItemProperty -LiteralPath $choice -ErrorAction SilentlyContinue).ProgId -ne $choiceBefore) {
            throw 'The default BIN association changed'
        }
        Test-Window (Join-Path $install 'FlightViewer.exe') ('--shell "{0}"' -f $sample)
        if ($Metadata) {
            if ((Get-Item $handler).GetValue('') -ne $clsid) { throw 'Property Handler registration missing' }
            & $tests --shell-check $sample flight
            if ($LASTEXITCODE -ne 0) { throw 'Shell flight metadata check failed' }
            & $tests --shell-check $ordinary generic
            if ($LASTEXITCODE -ne 0) { throw 'Shell generic BIN check failed' }
            if ($TestLockedUpgrade) {
                $dll = Join-Path $install 'FlightProperties.dll'
                $upgradeLog = Join-Path $smoke "$case-locked-upgrade.log"
                $lock = [IO.File]::Open($dll, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
                try {
                    Start-Checked $setup ('/ALLUSERS /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /RESTARTEXITCODE=23 /NOICONS /DIR="{0}" /LOG="{1}"' -f $install,$upgradeLog) 23
                } catch {
                    Get-Content -LiteralPath $upgradeLog -Tail 35 -ErrorAction SilentlyContinue
                    throw
                } finally {
                    $lock.Dispose()
                }
                'Locked Explorer DLL upgrade completed with a restart required'
            }
        } elseif (Test-Path (Join-Path $install 'FlightProperties.dll')) {
            throw 'Setup installed Explorer metadata when it should skip it'
        }
    } finally {
        $uninstaller = Get-ChildItem $install -Filter 'unins*.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($uninstaller) {
            Start-Checked $uninstaller.FullName ('/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG="{0}"' -f $uninstallLog)
        }
    }
    if (Test-Path $verbPath) { throw 'Explorer command survived uninstall' }
    if (Test-Path (Join-Path $install 'FlightViewer.exe')) { throw 'Viewer survived uninstall' }
    if ($Metadata) {
        if ((Get-KeyDefault $handler) -eq $clsid -or (Test-Path $inproc) -or
            (Get-KeyDefault $thumbnail) -ne $thumbnailBefore -or
            (Get-ItemProperty -LiteralPath $lists -ErrorAction SilentlyContinue).PreviewDetails -like '*FlightViewer.*' -or
            (Get-ItemProperty -LiteralPath $lists -ErrorAction SilentlyContinue).FullDetails -like '*FlightViewer.*') {
            throw 'Explorer metadata registration survived uninstall'
        }
        & $tests --schema-absent
        if ($LASTEXITCODE -ne 0) { throw 'Windows property schema survived uninstall' }
    }
}

Test-Window (Join-Path $build 'FlightViewer.exe') ('"{0}"' -f $sample)
Start-Checked (Join-Path $build 'FlightViewer.exe') ('--shell "{0}"' -f $ordinary)
Invoke-InstallCheck CURRENTUSER HKEY_CURRENT_USER $false
if ($TestMetadata -or $TestConflict) {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    if (!([Security.Principal.WindowsPrincipal]$identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Run the Explorer integration checks in an elevated PowerShell'
    }
    if (Test-Path $handler) { throw 'Use a machine without a pre-existing BIN Property Handler for this test' }
}
if ($TestMetadata) {
    Invoke-InstallCheck ALLUSERS HKEY_LOCAL_MACHINE $true
}
if ($TestConflict) {
    $other = '{3C33C1E3-B73D-443D-871B-F32CA01513D7}'
    New-Item $handler | Out-Null
    try {
        Set-Item -LiteralPath $handler -Value $other
        if ((Get-KeyDefault $handler) -ne $other) { throw 'Could not create the mock BIN Property Handler' }
        Invoke-InstallCheck ALLUSERS HKEY_LOCAL_MACHINE $false
        if ((Get-Item $handler).GetValue('') -ne $other) { throw 'Existing handler changed' }
    } finally {
        if ((Get-KeyDefault $handler) -eq $other) {
            Remove-Item -LiteralPath $handler
        }
    }
}
'Windows startup, installer and uninstall smoke checks passed'

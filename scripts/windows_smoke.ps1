param([Parameter(Mandatory = $true)][string]$Version)
$ErrorActionPreference = 'Stop'
$root = (Get-Location).Path
$diagnostics = Join-Path $root 'artifacts\smoke'
$null = New-Item -ItemType Directory -Force -Path $diagnostics
$log = Join-Path $diagnostics ('Flight space ' + [char]0x822A + [char]0x8DEF + '.BIN')
uv run --locked python -m tests.synthetic $log
if ($LASTEXITCODE -ne 0) { throw 'Synthetic fixture generation failed' }

function Screenshot([string]$Name) {
    try {
        Add-Type -AssemblyName System.Windows.Forms,System.Drawing
        $bounds = [Windows.Forms.Screen]::PrimaryScreen.Bounds
        $bitmap = [Drawing.Bitmap]::new($bounds.Width, $bounds.Height)
        $graphics = [Drawing.Graphics]::FromImage($bitmap)
        try {
            $graphics.CopyFromScreen($bounds.Location, [Drawing.Point]::Empty, $bounds.Size)
            $bitmap.Save((Join-Path $diagnostics "$Name.png"))
        } finally { $graphics.Dispose(); $bitmap.Dispose() }
    } catch { Write-Warning "Desktop screenshot unavailable: $_" }
}

function Test-Viewer([string]$Exe, [string]$Label) {
    $marker = Join-Path $diagnostics "$Label.json"
    $config = Join-Path $diagnostics "$Label-config"
    $arguments = """$log"" --smoke-result ""$marker"" --config-dir ""$config"""
    $timer = [System.Diagnostics.Stopwatch]::StartNew()
    $running = Start-Process -FilePath $Exe -ArgumentList $arguments -PassThru
    try {
        $deadline = (Get-Date).AddSeconds(100)
        while (!(Test-Path $marker) -and (Get-Date) -lt $deadline -and !$running.HasExited) {
            Start-Sleep -Milliseconds 350
            $running.Refresh()
        }
        if (!(Test-Path $marker)) {
            Screenshot $Label
            throw "$Label window did not report a rendered command-line log."
        }
        $out = Get-Content $marker -Raw | ConvertFrom-Json
        if ($out.filename -ne (Split-Path -Leaf $log) -or $out.records -lt 100 -or $out.renderer -notin @('cesium','plan')) {
            throw "$Label did not open the Unicode fixture successfully."
        }
        $timer.Stop()
        $startup = [Math]::Round($timer.Elapsed.TotalSeconds, 2)
        Write-Output "$Label parsed $($out.records) packets and rendered with $($out.renderer) in ${startup}s."
        $out | Add-Member -NotePropertyName startup_seconds -NotePropertyValue $startup
        $out | ConvertTo-Json -Compress | Set-Content $marker -Encoding utf8
    } finally {
        if (!$running.HasExited) {
            if (!$running.CloseMainWindow() -or !$running.WaitForExit(8000)) {
                Stop-Process -Id $running.Id -Force -ErrorAction SilentlyContinue
            }
        }
    }
}

Test-Viewer (Join-Path $root 'dist\FlightViewer\FlightViewer.exe') 'portable'
$installed = Join-Path $diagnostics 'Installed Flight Viewer'
$installer = Join-Path $root "artifacts\FlightViewer-$Version-windows-x64-setup.exe"
$verb = 'HKCU:\Software\Classes\SystemFileAssociations\.bin\shell\ArduPilotFlightViewer'
$binDefault = 'HKCU:\Software\Classes\.bin'
$userChoice = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\.bin\UserChoice'
function Default-State {
    $values = foreach ($key in @($binDefault,$userChoice)) {
        if (Test-Path $key) {
            $registryKey = Get-Item $key
            foreach ($name in ($registryKey.GetValueNames() | Sort-Object)) {
                "$key|${name}|$($registryKey.GetValue($name))"
            }
        } else { "$key|absent" }
    }
    return ($values -join [Environment]::NewLine)
}
$before = Default-State
$setupLog = Join-Path $diagnostics 'install.log'
$process = Start-Process -FilePath $installer -ArgumentList "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /DIR=""$installed"" /LOG=""$setupLog""" -PassThru -Wait
if ($process.ExitCode -ne 0) { throw "Installer exit code $($process.ExitCode)" }
try {
    $exe = Join-Path $installed 'FlightViewer.exe'
    if ((Get-ItemProperty $verb).MUIVerb -ne 'Analyse ArduPilot Flight') { throw 'Explorer label missing' }
    if ((Get-ItemProperty $verb).Icon -ne """$exe"",0") { throw 'Explorer icon differs' }
    if ((Get-ItemProperty $verb).MultiSelectModel -ne 'Single') { throw 'Explorer multi-select behaviour differs' }
    $command = (Get-Item "$verb\command").GetValue('')
    if ($command -ne """$exe"" ""%1""") { throw "Explorer command differs: $command" }
    if ((Default-State) -ne $before) { throw 'Installer changed the BIN default association' }
    Test-Viewer $exe 'installed'
} finally {
    $uninstallLog = Join-Path $diagnostics 'uninstall.log'
    $uninstall = Start-Process -FilePath (Join-Path $installed 'unins000.exe') -ArgumentList "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG=""$uninstallLog""" -Wait -PassThru
    if ($uninstall.ExitCode -ne 0 -or (Test-Path $verb) -or (Test-Path (Join-Path $installed 'FlightViewer.exe'))) {
        throw 'Uninstall failed to remove the app or Explorer verb'
    }
    if ((Default-State) -ne $before) { throw 'Uninstaller changed the BIN default association' }
}

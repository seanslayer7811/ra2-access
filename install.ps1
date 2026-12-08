# Installs Red Alert 2 Access into the CnCNet Yuri's Revenge client.
# Safe to run while the client is open: the mod is read into memory at start, so the
# new version takes effect the next time the client starts.
# Run again after a CnCNet client update (updates can replace the config files).
param(
    [string]$GameDir = "C:\Program Files (x86)\Steam\steamapps\common\Command & Conquer Red Alert II"
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$res = Join-Path $GameDir 'Resources'
if (-not (Test-Path (Join-Path $res 'clientdx.exe'))) { throw "CnCNet client not found in $res" }

function Copy-IfChanged($src, $dst) {
    if ((Test-Path $dst) -and ((Get-FileHash $src).Hash -eq (Get-FileHash $dst).Hash)) { return }
    Copy-Item $src $dst -Force
}

New-Item -ItemType Directory -Force (Join-Path $res 'RA2Access') | Out-Null
Copy-Item (Join-Path $here 'build\RA2Access.dll') (Join-Path $res 'RA2Access\RA2Access.dll') -Force
Copy-IfChanged (Join-Path $here 'build\RA2AccessBoot.dll') (Join-Path $res 'RA2AccessBoot.dll')
Copy-IfChanged (Join-Path $here 'build\0Harmony.dll') (Join-Path $res '0Harmony.dll')
Copy-IfChanged (Join-Path $here 'nvda\nvdaControllerClient.dll') (Join-Path $res 'nvdaControllerClient.dll')
# The in-game part: a Syringe DLL in the game folder, which the client adds to the game's start.
$gameDll = Join-Path $here 'build\game\RA2AccessGame.dll'
if (Test-Path $gameDll) {
    try { Copy-IfChanged $gameDll (Join-Path $GameDir 'RA2AccessGame.dll') }
    catch {
        # the game is running: the client puts this copy in place at the next launch
        Copy-Item $gameDll (Join-Path $GameDir 'RA2AccessGame.new.dll') -Force
        Write-Output "RA2AccessGame.dll is in use: the new one goes in at the next game start"
    }
    Copy-IfChanged (Join-Path $here 'nvda32\nvdaControllerClient.dll') (Join-Path $GameDir 'nvdaControllerClient.dll')
}
# The first version kept the mod here; remove it when nothing holds it.
try { Remove-Item (Join-Path $res 'RA2Access.dll') -ErrorAction Stop } catch { }

$lines = @'
    <appDomainManagerAssembly value="RA2AccessBoot, Version=1.0.0.0, Culture=neutral, PublicKeyToken=null" />
    <appDomainManagerType value="RA2AccessBoot.Boot" />
'@
foreach ($exe in 'clientdx', 'clientogl', 'clientxna') {
    $cfg = Join-Path $res "$exe.exe.config"
    if (-not (Test-Path $cfg)) { continue }
    $text = [IO.File]::ReadAllText($cfg)
    if ($text -match 'appDomainManagerType') {
        $text = [regex]::Replace($text, '\s*<appDomainManagerAssembly[^>]*/>\s*<appDomainManagerType[^>]*/>', '')
    } else {
        Copy-Item $cfg "$cfg.ra2access-backup" -Force
    }
    $text = $text.Replace('<runtime>', "<runtime>`r`n$lines")
    [IO.File]::WriteAllText($cfg, $text)
}
Write-Output "installed to $res"

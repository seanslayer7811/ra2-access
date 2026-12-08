# Removes Red Alert 2 Access from the CnCNet client. Close the client first.
param(
    [string]$GameDir = "C:\Program Files (x86)\Steam\steamapps\common\Command & Conquer Red Alert II"
)
$res = Join-Path $GameDir 'Resources'
foreach ($exe in 'clientdx', 'clientogl', 'clientxna') {
    $cfg = Join-Path $res "$exe.exe.config"
    if (-not (Test-Path $cfg)) { continue }
    $text = [IO.File]::ReadAllText($cfg)
    $text = [regex]::Replace($text, '\s*<appDomainManagerAssembly[^>]*/>\s*<appDomainManagerType[^>]*/>', '')
    [IO.File]::WriteAllText($cfg, $text)
}
Remove-Item (Join-Path $res 'RA2AccessBoot.dll'), (Join-Path $res 'RA2Access.dll') -ErrorAction SilentlyContinue
Remove-Item (Join-Path $res 'RA2Access') -Recurse -ErrorAction SilentlyContinue
Remove-Item (Join-Path $GameDir 'RA2AccessGame.dll') -ErrorAction SilentlyContinue
Write-Output "removed; 0Harmony.dll and nvdaControllerClient.dll are left in $res (harmless)"

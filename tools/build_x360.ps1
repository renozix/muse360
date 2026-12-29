# Compila el programa de mediciones de Xbox 360 dentro de WSL.
#
# Necesita una distribución de WSL con el toolchain de xsdk ya compilado (ver
# docs/X360.md). El resultado queda en local/x360/muse360_probe.
#
#   powershell -ExecutionPolicy Bypass -File tools/build_x360.ps1 [-Distro Debian] [-User <usuario>]
#
# -User indica el usuario de la distribución que tiene xsdk en su carpeta personal;
# sin él se usa el usuario por defecto de la distribución.
param(
    [string]$Distro = "Debian",
    [string]$User = ""
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$script = (Join-Path $repo "tools\build_x360.sh") -replace "\\", "/"

# wslpath traduce la ruta de Windows a la que ve la distribución.
$wsl = @("-d", $Distro)
if ($User) { $wsl += @("-u", $User) }
$linuxScript = (& wsl.exe @wsl --exec wslpath -a $script | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or -not $linuxScript) {
    Write-Error "No se pudo traducir la ruta del repositorio en la distribución '$Distro'."
    exit 1
}
& wsl.exe @wsl --exec bash $linuxScript
exit $LASTEXITCODE

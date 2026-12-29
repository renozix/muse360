# Compila el runtime de PC y corre sus pruebas.
#
#   powershell -File tools/build_runtime.ps1            compila en local/build/Release
#   powershell -File tools/build_runtime.ps1 -Test      compila y corre las pruebas
#   powershell -File tools/build_runtime.ps1 -Config Debug
#
# Usa el compilador, CMake y Ninja que trae Visual Studio; no descarga nada.
param(
    [ValidateSet("Release", "Debug", "RelWithDebInfo", "MinSizeRel")]
    [string]$Config = "Release",
    [switch]$Test
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$build = Join-Path $repo "local\build\$Config"

$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "No se encuentra vswhere.exe. Hace falta Visual Studio con la carga de trabajo de C++."
}
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) {
    throw "Visual Studio no tiene instaladas las herramientas de C++ para x64."
}
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ctest = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"
$ninja = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
foreach ($tool in @($vcvars, $cmake, $ctest, $ninja)) {
    if (-not (Test-Path $tool)) {
        throw "Falta $tool. Instala el componente 'Herramientas de CMake de C++ para Windows'."
    }
}

$steps = @(
    "`"$vcvars`" >nul 2>nul",
    "`"$cmake`" -S `"$repo\runtime`" -B `"$build`" -G Ninja -DCMAKE_BUILD_TYPE=$Config -DCMAKE_MAKE_PROGRAM=`"$ninja`"",
    "`"$cmake`" --build `"$build`" -- -k 0"
)
if ($Test) {
    $steps += "`"$ctest`" --test-dir `"$build`" --output-on-failure"
}
cmd /c ($steps -join " && ")
if ($LASTEXITCODE -ne 0) {
    throw "La compilación o las pruebas fallaron (código $LASTEXITCODE)."
}
Write-Output "Binarios en $build"

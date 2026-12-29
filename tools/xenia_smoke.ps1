# Arranca un XEX en Xenia Canary para ver que no se cuelga, y muestra su registro.
#
# Xenia solo sirve como prueba de humo: sus tiempos y su audio no valen (ver
# docs/X360.md). La ventana se abre minimizada y sin tomar el foco, y el sonido
# va silenciado. Se cierra sola al terminar el programa o al agotar el tiempo.
#
# La ruta de Xenia se da con -Xenia o con MUSE_XENIA, en el entorno o en el archivo .env de la raíz. MUSE_QUIET=1
# abre la ventana minimizada y con prioridad baja, para seguir usando el equipo mientras tanto.
#
#   powershell -ExecutionPolicy Bypass -File tools/xenia_smoke.ps1 -Xenia <carpeta>/xenia_canary.exe
#   powershell -ExecutionPolicy Bypass -File tools/xenia_smoke.ps1 -Xex <ruta.xex> -Seconds 90
#   powershell -ExecutionPolicy Bypass -File tools/xenia_smoke.ps1 -Xex out/x360/muse360/muse360.xex `
#       -GameArgs "demo.mpk --autoplay --batch --expect-perfect"
param(
    [string]$Xex = "",
    [string]$Xenia = "",
    [int]$Seconds = 120,
    [string]$EndMark = "exit: status",
    [string]$ExtraFlags = "",
    # Argumentos del juego: se escriben en muse360.args dentro de la copia de trabajo.
    [string]$GameArgs = "",
    # La ventana se abre sin activar en la pantalla principal. -Minimized la deja
    # minimizada y -SecondScreen la lleva a la segunda pantalla.
    [switch]$Minimized,
    [switch]$SecondScreen,
    # Corre el XEX donde está, sin copiar su carpeta: para programas con muchos datos.
    [switch]$InPlace
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
function Get-Setting([string]$name) {
    $value = [Environment]::GetEnvironmentVariable($name)
    $file = Join-Path $repo ".env"
    if (-not $value -and (Test-Path $file)) {
        $line = Get-Content -Encoding UTF8 $file | Where-Object { $_ -match "^\s*$name\s*=" } | Select-Object -First 1
        if ($line) { $value = ($line -split "=", 2)[1].Trim().Trim('"') }
    }
    return $value
}
if (-not $Xenia) { $Xenia = Get-Setting "MUSE_XENIA" }
if (-not $Xenia) { throw "Indica dónde está Xenia Canary con -Xenia o con MUSE_XENIA en el archivo .env." }
if (-not $Xex) { $Xex = Join-Path $repo "out\x360\muse360_probe\muse360_probe.xex" }
if (-not (Test-Path $Xenia)) { throw "No se encuentra Xenia Canary en $Xenia. Indica su ruta con -Xenia." }
if (-not (Test-Path $Xex)) { throw "No se encuentra $Xex. Compila antes con tools/build_x360.ps1." }

# Se trabaja sobre una copia para no dejar registros junto al programa que va a la consola.
$name = [IO.Path]::GetFileNameWithoutExtension($Xex)
$run = Join-Path $repo "out\xenia_run\$name"
if ($InPlace) { $run = Split-Path -Parent (Resolve-Path $Xex) }
else {
    if (Test-Path $run) { Remove-Item -Recurse -Force $run }
    New-Item -ItemType Directory -Force $run | Out-Null
    Copy-Item (Join-Path (Split-Path -Parent $Xex) "*") $run -Recurse
}
$target = Join-Path $run ([IO.Path]::GetFileName($Xex))
if ($GameArgs) { [IO.File]::WriteAllText((Join-Path $run "muse360.args"), $GameArgs + "`n") }

# Con portable.txt Xenia guarda su configuración y su caché junto al ejecutable.
$xeniaDir = Split-Path -Parent (Resolve-Path $Xenia)
if (-not (Test-Path (Join-Path $xeniaDir "portable.txt"))) {
    throw "Esa copia de Xenia no es portable. Crea un archivo portable.txt vacío junto a xenia_canary.exe, o usa otra copia."
}
# El programa solo puede escribir en cache: (la carpeta del XEX es de solo lectura en Xenia).
$cache = Join-Path $xeniaDir "cache"
$started = Get-Date

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class QuietStart {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct STARTUPINFO {
        public int cb; public string lpReserved; public string lpDesktop; public string lpTitle;
        public int dwX; public int dwY; public int dwXSize; public int dwYSize;
        public int dwXCountChars; public int dwYCountChars; public int dwFillAttribute; public int dwFlags;
        public short wShowWindow; public short cbReserved2;
        public IntPtr lpReserved2; public IntPtr hStdInput; public IntPtr hStdOutput; public IntPtr hStdError;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct PROCESS_INFORMATION { public IntPtr hProcess; public IntPtr hThread; public int dwProcessId; public int dwThreadId; }
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool CreateProcessW(string app, StringBuilder cmd, IntPtr pa, IntPtr ta, bool inherit, int flags,
        IntPtr env, string cwd, ref STARTUPINFO si, out PROCESS_INFORMATION pi);
    [DllImport("kernel32.dll")]
    static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr CreateJobObjectW(IntPtr attributes, string name);
    [DllImport("kernel32.dll")]
    static extern bool SetInformationJobObject(IntPtr job, int infoClass, IntPtr info, int length);
    [DllImport("kernel32.dll")]
    static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    // El trabajo que contiene a Xenia. Windows lo cierra cuando muere este proceso,
    // y con él a Xenia: así no queda abierto aunque maten el script a medias.
    static IntPtr job = IntPtr.Zero;
    public static bool Contained = false;
    static void Contain(IntPtr process) {
        // JOBOBJECT_EXTENDED_LIMIT_INFORMATION (clase 9): LimitFlags está en el byte 16 y
        // 0x2000 es JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE.
        int length = IntPtr.Size == 8 ? 144 : 112;
        IntPtr info = Marshal.AllocHGlobal(length);
        try {
            for (int i = 0; i < length; i++) { Marshal.WriteByte(info, i, 0); }
            Marshal.WriteInt32(info, 16, 0x2000);
            job = CreateJobObjectW(IntPtr.Zero, null);
            Contained = job != IntPtr.Zero && SetInformationJobObject(job, 9, info, length)
                && AssignProcessToJobObject(job, process);
        } finally {
            Marshal.FreeHGlobal(info);
        }
    }
    [DllImport("user32.dll")]
    static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int cx, int cy, uint flags);
    // Mueve una ventana sin activarla ni cambiar su tamaño ni su orden.
    public static void MoveQuietly(IntPtr window, int x, int y) {
        SetWindowPos(window, IntPtr.Zero, x, y, 0, 0, 0x0001 | 0x0004 | 0x0010);
    }
    // STARTF_USESHOWWINDOW: 7 es SW_SHOWMINNOACTIVE y 4 SW_SHOWNOACTIVATE; ninguna activa la ventana.
    public static int Start(string commandLine, string cwd, short show) {
        STARTUPINFO si = new STARTUPINFO();
        si.cb = Marshal.SizeOf(typeof(STARTUPINFO));
        si.dwFlags = 1;
        si.wShowWindow = show;
        PROCESS_INFORMATION pi;
        if (!CreateProcessW(null, new StringBuilder(commandLine), IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero,
                cwd, ref si, out pi)) {
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        }
        Contain(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return pi.dwProcessId;
    }
}
"@

$flags = "--headless=true --mute=true --hid=nop --discord=false --fullscreen=false " +
    "--readback_resolve=full --async_shader_compilation=false"
if ($ExtraFlags) { $flags = "$flags $ExtraFlags" }
$show = 4
$busy = (Get-Setting "MUSE_QUIET") -eq "1"
if ($busy) { $Minimized = $true }
if ($Minimized) { $show = 7 }
$id = 0
$alive = $false
$log = $null
$finished = $false
try {
    $id = [QuietStart]::Start("`"$Xenia`" $flags `"$target`"", $xeniaDir, $show)
    if ($busy) { (Get-Process -Id $id).PriorityClass = "BelowNormal" }
    Write-Output "Xenia en marcha (proceso $id); espera de hasta $Seconds s"
    if (-not [QuietStart]::Contained) {
        Write-Output "Aviso: Xenia no quedó atado a este script; si lo matan a medias, hay que cerrarlo a mano."
    }

    function Find-TitleLog {
        # xsdk deja <programa>.log junto al XEX o, si no puede escribir ahí, en la caché de Xenia.
        $places = @($run, $xeniaDir)
        foreach ($place in $places) {
            $found = Get-ChildItem -Path $place -Recurse -Filter "$name.log" -ErrorAction SilentlyContinue |
                Where-Object { $_.LastWriteTime -ge $started } | Sort-Object LastWriteTime -Descending | Select-Object -First 1
            if ($found) { return $found.FullName }
        }
        return $null
    }

    $second = $null
    if ($SecondScreen) {
        Add-Type -AssemblyName System.Windows.Forms
        $second = [System.Windows.Forms.Screen]::AllScreens | Where-Object { -not $_.Primary } | Select-Object -First 1
    }
    $moved = $false
    $deadline = (Get-Date).AddSeconds($Seconds)
    $log = $null
    $finished = $false
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 250
        $process = Get-Process -Id $id -ErrorAction SilentlyContinue
        if ($process -and $second -and -not $moved -and -not $Minimized -and $process.MainWindowHandle -ne [IntPtr]::Zero) {
            [QuietStart]::MoveQuietly($process.MainWindowHandle, $second.WorkingArea.X + 40, $second.WorkingArea.Y + 40)
            $moved = $true
        }
        $log = Find-TitleLog
        if ($log -and (Select-String -Path $log -SimpleMatch $EndMark -Quiet -ErrorAction SilentlyContinue)) { $finished = $true; break }
        if (-not $process) { break }
    }

} finally {
    # Pase lo que pase, Xenia no se queda abierto.
    if ($id -ne 0) {
        $process = Get-Process -Id $id -ErrorAction SilentlyContinue
        $alive = [bool]$process
        if ($process) { Stop-Process -Id $id -Force }
    }
}

if ($log) {
    Write-Output "Registro del programa: $log"
    Get-Content -Encoding UTF8 $log
} else {
    Write-Output "El programa no dejó registro."
}
$xeniaLog = Join-Path $xeniaDir "xenia.log"
if (Test-Path $xeniaLog) { Write-Output "Registro de Xenia: $xeniaLog" }
if (Test-Path $cache) {
    Get-ChildItem -Path $cache -Filter "*.bmp" -File | Where-Object { $_.LastWriteTime -ge $started } |
        ForEach-Object { Write-Output "Captura: $($_.FullName)" }
}
if ($finished) {
    # Con la marca de fin por defecto, el código de salida es el del programa.
    $status = 0
    $match = Select-String -Path $log -Pattern "exit: status (-?\d+)" -ErrorAction SilentlyContinue | Select-Object -Last 1
    if ($match) { $status = [int]$match.Matches[0].Groups[1].Value }
    Write-Output "Resultado: el programa terminó con estado $status."
    if ($status -ne 0) { exit 1 }
    exit 0
}
if ($alive) { Write-Output "Resultado: tiempo agotado sin la marca de fin '$EndMark'." }
else { Write-Output "Resultado: Xenia se cerró antes de la marca de fin '$EndMark'." }
exit 1

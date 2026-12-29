"""Compila y corre los programas en C# de tools/port/managed, que leen ensamblados con el Mono.Cecil de la instalación de Unity."""
import shutil

from .errors import need


def run(ctx, name, *args, log=None):
    """Corre tools/port/managed/<name>. Lo compilado queda en la carpeta de trabajo, no en el repositorio."""
    need(shutil.which("dotnet"), "falta el SDK de .NET 8 o posterior (la orden dotnet)")
    project, out = ctx.tools / "managed" / name / (name + ".csproj"), ctx.temp / "managed" / name
    ctx.call(["dotnet", "build", project, "-c", "Release", "-nologo", "-v", "q", "-nodeReuse:false", "-p:UseSharedCompilation=false", "-p:UnityData=%s" % ctx.unity.as_posix(),
              "-p:BaseIntermediateOutputPath=%s/obj/" % out.as_posix(), "-p:MSBuildProjectExtensionsPath=%s/obj/" % out.as_posix(), "-o", out / "bin"],
             log="managed_" + name, env={"DOTNET_CLI_TELEMETRY_OPTOUT": 1, "DOTNET_NOLOGO": 1})
    return ctx.call(["dotnet", out / "bin" / (name + ".dll"), *args], log=log).strip()

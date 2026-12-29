# Software de terceros

El repositorio no incluye código de otros proyectos, salvo lo derivado de bdwgc que se detalla más abajo. Estos hacen falta para usarlo o compilarlo, y cada uno conserva su licencia:

| Proyecto | Para qué | Licencia |
|---|---|---|
| [UnityPy](https://github.com/K0lb3/UnityPy) | leer los bundles en el conversor | MIT |
| [Pillow](https://github.com/python-pillow/Pillow) | imágenes en el conversor | MIT-CMU |
| [ffmpeg](https://ffmpeg.org) | audio en el conversor; se llama como programa aparte | LGPL o GPL, según la compilación |
| [lz4](https://github.com/python-lz4/python-lz4), [etcpak](https://github.com/K0lb3/etcpak), [texture2ddecoder](https://github.com/K0lb3/texture2ddecoder), [tpk_ar](https://github.com/K0lb3/tpk_ar) | datos y texturas en las herramientas del port | MIT, y lz4, BSD de 3 cláusulas |
| [fmod_toolkit](https://github.com/K0lb3/fmod_toolkit) y [pyfmodex](https://github.com/tyrylu/pyfmodex) | sonido en las herramientas del port | MIT; el primero trae las bibliotecas de FMOD, que tienen su propia licencia |
| [Mono.Cecil](https://github.com/jbevain/cecil) | leer ensamblados en las herramientas del port; se usa la copia que trae Unity | MIT |
| [xsdk](https://github.com/xenosworks/xsdk) | compilar para Xbox 360 | MIT, con partes de libxenon y Xenia bajo BSD de 3 cláusulas |

Los programas para Xbox 360 enlazan `libxsdk.a`. Quien distribuya un `.xex` compilado tiene que acompañarlo de los avisos que xsdk publica en su `THIRD_PARTY_NOTICES.md`.

## bdwgc

El recolector de basura que usa il2cpp es [bdwgc](https://github.com/ivmai/bdwgc), el de Boehm, Demers y Weiser. Sus fuentes no están aquí: salen de la instalación de Unity de cada uno. Sí hay dos cosas derivadas de ellas, las dos modificadas para la consola:

- `tools/port/runtime/edits/bdwgc_*.json`: cambios a `allchblk.c`, `alloc.c`, `malloc.c`, `mark.c`, `os_dep.c`, `gc_priv.h` y `gcconfig.h`.
- `tools/port/runtime/xenon_gc.c`: `GC_push_all_stacks` sigue a la función del mismo nombre de `pthread_stop_world.c`.

El aviso de bdwgc, que cubre esas partes:

```
Copyright (c) 1988, 1989 Hans-J. Boehm, Alan J. Demers
Copyright (c) 1991-1996 by Xerox Corporation.  All rights reserved.
Copyright (c) 1996-1999 by Silicon Graphics.  All rights reserved.
Copyright (c) 1998 by Fergus Henderson.  All rights reserved.
Copyright (c) 1999-2011 by Hewlett-Packard Development Company.

THIS MATERIAL IS PROVIDED AS IS, WITH ABSOLUTELY NO WARRANTY EXPRESSED
OR IMPLIED.  ANY USE IS AT YOUR OWN RISK.

Permission is hereby granted to use or copy this program
for any purpose,  provided the above notices are retained on all copies.
Permission to modify the code and to distribute modified code is granted,
provided the above notices are retained, and a notice that the code was
modified is included with the above copyright notice.
```

Muse Dash es una marca de sus dueños. Este proyecto no está afiliado a ellos ni cuenta con su respaldo, y no incluye nada del juego.

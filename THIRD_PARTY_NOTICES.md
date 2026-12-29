# Software de terceros

El repositorio no incluye código de otros proyectos. Estos hacen falta para usarlo o compilarlo, y cada uno conserva su licencia:

| Proyecto | Para qué | Licencia |
|---|---|---|
| [UnityPy](https://github.com/K0lb3/UnityPy) | leer los bundles en el conversor | MIT |
| [Pillow](https://github.com/python-pillow/Pillow) | imágenes en el conversor | MIT-CMU |
| [ffmpeg](https://ffmpeg.org) | audio en el conversor; se llama como programa aparte | LGPL o GPL, según la compilación |
| [xsdk](https://github.com/xenosworks/xsdk) | compilar para Xbox 360 | MIT, con partes de libxenon y Xenia bajo BSD de 3 cláusulas |

Los programas para Xbox 360 enlazan `libxsdk.a`. Quien distribuya un `.xex` compilado tiene que acompañarlo de los avisos que xsdk publica en su `THIRD_PARTY_NOTICES.md`.

Muse Dash es una marca de sus dueños. Este proyecto no está afiliado a ellos ni cuenta con su respaldo, y no incluye nada del juego.

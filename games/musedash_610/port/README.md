# Muse Dash 6.10: lo que usan las herramientas del port

La copia es la de macOS, que trae los ensamblados de C#. Los sombreadores salen de una copia de Windows ([docs/PORT_BUILD.md](../../../docs/PORT_BUILD.md), paso 2).

| Archivo | Contenido |
|---|---|
| `game.json` | versión del juego y de Unity, y otros datos fijos |
| `content.py` | qué datos van a la consola, averiguado en la copia de cada uno |
| `preserve.xml` | ensamblados que el recortador de Unity deja enteros, porque crean clases por su nombre |
| `edits/` | cambios al C++ que sale de convertir el juego, un tema por archivo con su motivo en `why` |
| `hooks/` | encabezados propios que incluyen esos cambios, además de [`shortcuts.h`](../shortcuts.h) |

Los archivos de `edits/` no citan el código convertido: guardan la posición de cada cambio, la huella de la función original y solo el texto que ponemos nosotros. El formato está explicado al principio de [`edits.py`](../../../tools/port/muse_port/edits.py). Si una huella no coincide, el paso `convert` se detiene sin tocar nada.

Los cambios que también lleva la versión de 2021 conservan aquí su número y su nombre, pero no sus posiciones ni sus huellas, que son de cada compilación. Los números 12 y 20 faltan porque en la 6.10 no hacen falta, y del 24 en adelante solo existen en esta versión.

## Cambiar el código convertido

Con `MUSE_VERSION=6.10` en `.env` o en el entorno.

Hace falta haber corrido el paso `convert`. Deja el código con los cambios en `cpp/` y los originales de los archivos cambiados en `cpp_original/`, dentro de la carpeta de trabajo (`out/port_610` si no se dice otra).

1. Si el archivo no está en `cpp_original/`, cópialo ahí desde `cpp/` antes de tocarlo.
2. Edita la función en `cpp/`. Fuera de las funciones solo se puede añadir texto al final del archivo; lo demás va en un encabezado de `hooks/`.
3. Escribe el archivo de cambios de ese tema, con todas sus funciones en `--only`. Los nombres van sin las huellas de 40 cifras que añade il2cpp:

   ```powershell
   $env:PYTHONPATH = "tools/port"
   python -m muse_port.edits make out/port_610/cpp_original out/port_610/cpp games/musedash_610/port/edits/30-my-topic.json --why "Qué cambia y por qué." --include shortcuts.h --only Class_Method Class_OtherMethod
   ```

   `--include` es el encabezado propio que necesita el cambio y se repite si hay varios. El `#include` no se escribe a mano: lo pone la herramienta.
4. Abre el resultado y lee cada `put`: tiene que ser texto nuestro. Si un cambio mueve código original de sitio, escríbelo de otra forma.
5. Corre `python tools/port/muse360_port.py build`. No repite la conversión: parte de los originales y aplica todos los cambios.

Antes del paso 5 guarda siempre el archivo de cambios: lo que esté en `cpp/` y no en `edits/` se pierde.

Cada función pertenece a un solo tema. Para cambiar una que ya está en otro archivo, edítala y regenera ese archivo con la misma orden y sus funciones. Para quitar un cambio, borra su archivo o sus entradas y repite el paso 5.

Las comprobaciones de compra, de sesión y de contenido de pago no se tocan.

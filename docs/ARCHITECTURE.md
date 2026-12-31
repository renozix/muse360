# Arquitectura

Fecha: 2026-12-24. El conversor y el runtime en PC están implementados. Lo que este documento dice de la consola es diseño: sus detalles se fijan al implementar cada etapa.

## Piezas

```
copia local del juego          PC                               Xbox 360
(Steam, solo lectura)
        |
        v
  tools/convert  --->  chart.json  --->  pack .mpk  --- FTP --->  runtime
  (Python)             (intermedio)      (big-endian)             (C++)
                                              |
                                              v
                                        runtime en PC
                                        (mismo código, otro backend)
```

## Estructura del repositorio

```
docs/              investigación, decisiones y plan
tools/census/      censo de bundles, sin dependencias (existe)
tools/convert/     conversor de la copia local a packs (existe)
tools/port/        herramientas que construyen el port directo; ver PORT_BUILD.md (existe)
engine/            motor del port directo; ver ENGINE.md (existe)
games/musedash/    lo que el port necesita solo para Muse Dash, versión de 2021 (existe)
games/musedash_610/  lo mismo para la versión 6.10 (existe)
runtime/core/      cargador de packs, reloj, juicio, autoplay, dibujo y partida (existe)
runtime/plat/      interfaz plat.h y sus backends: pc, null, common y x360
runtime/app/       punto de entrada, el mismo para todos los backends
tests/convert/     pruebas del conversor con datos sintéticos
tests/port/        pruebas de las herramientas del port, con datos sintéticos
tests/runtime/     pruebas del runtime: casos en C++ y reglas de código en Python
tools/build_runtime.ps1  compila el runtime con MSVC, CMake y Ninja
out/               salidas de los programas, nunca versionado; incluye el pack de demostración (out/demo)
```

## Conversor

Un módulo por etapa, en `tools/convert/muse_convert/`:

| Módulo | Función |
|---|---|
| `locate` | encuentra la instalación por el registro de Steam y `libraryfolders.vdf` |
| `catalog` | lee `catalog.json` y resuelve cada asset a su bundle |
| `bundles` | lee objetos con UnityPy y comprueba la versión de Unity; es el único que importa UnityPy |
| `source` | canciones, tabla de notas y rutas de audio, portada y chart |
| `odin` | decodifica el binario de Odin a un árbol genérico |
| `chart` | cruza las notas con la tabla y produce el chart normalizado |
| `media` | audio a PCM de 48 kHz con ffmpeg, portada a DXT5 con Pillow |
| `pack` | escribe y lee el `.mpk` |
| `convert` | une las etapas para una canción y valida packs |
| `scan` | recorre todos los charts para comprobar el lector |
| `demo` | chart, audio y portada originales generados por código |
| `cli` | subcomandos |

Si la versión de Unity o la forma de un typetree no es la esperada, el conversor se detiene con un mensaje que dice qué cambió. No intenta adivinar.

## Pack `.mpk`

Todo en big-endian, con secciones alineadas a 2048 bytes y un CRC32 por sección. El formato exacto está en [PACK_FORMAT.md](PACK_FORMAT.md).

| Sección | Contenido |
|---|---|
| Cabecera | magia `MPK1`, versión, tabla de secciones |
| `META` | título, autor, BPM, dificultad, duración, desfase inicial |
| `NOTE` | notas ordenadas por tiempo: instante, duración, carril, tipo, banderas, velocidad, ventanas de acierto |
| `EVNT` | eventos de la canción: jefe, escena, efectos |
| `COVR` | portada DXT5 con el orden de bytes de la consola |
| `PCM0` | audio PCM de 16 bits, 48 kHz, estéreo, al final para leerlo en flujo |

Los tiempos van en enteros de microsegundos: evitan errores de coma flotante distintos entre PC y consola.

## Runtime

Módulos de `runtime/core`:

| Archivo | Contenido |
|---|---|
| `muse_pack` | lee y valida un `.mpk`: cabecera, tabla de secciones, CRC de cada sección que carga (el de `PCM0` solo cuando se pide el audio), tamaños y contadores declarados, orden de notas y eventos, formato de audio y geometría de la portada, entre otras comprobaciones. La lista completa está en [PACK_FORMAT.md](PACK_FORMAT.md), «Qué comprueba el lector». No comprueba el rango de cada campo: uno que no esté en esa lista puede llegar fuera de rango y el código que lo usa tiene que tolerarlo |
| `muse_clock` | tiempo de canción a partir del contador de muestras del dispositivo |
| `muse_judge` | reglas de [GAMEPLAY.md](GAMEPLAY.md) |
| `muse_autoplay` | genera pulsaciones; no toca el juicio |
| `muse_draw` | lista de rectángulos y fuente de 5x7 |
| `muse_game` | estados (inicio, canción, resultados), mezcla de audio, pantallas |
| `muse_bytes`, `muse_crc32`, `muse_text` | lectura big-endian, CRC32 y texto sin biblioteca de C |

- **Reloj**: el dispositivo publica las muestras reproducidas en bloques, así que el contador avanza a saltos. El reloj guarda, de las últimas 64 lecturas en las que el contador cambió, la mayor diferencia entre audio y reloj de pared, y la suaviza (1/32 por lectura). Si el dispositivo se queda sin datos, el contador se para: cuando las 8 últimas lecturas coinciden en que la diferencia bajó más de 20 ms (o más de un bloque y cuarto, con bloques grandes), las anteriores se descartan. El resultado nunca retrocede. En PC el error medido es menor de 1,7 ms con bloques de 256 a 1.024 muestras.
- **Entrada**: cada evento lleva su marca de tiempo del sistema; la partida la convierte a tiempo de canción con el reloj. El juicio no depende del fotograma.
- **Dibujo**: una lista de rectángulos por fotograma sobre un lienzo de 1280x720. La portada es la única textura.
- **Audio**: el backend pide muestras con una función de relleno. Hoy el PCM entero está en memoria; la lectura en flujo queda para el runtime de la consola.
- **Memoria**: todo se reserva al cargar el pack; durante la canción no hay reservas.

## Capa de plataforma

Interfaz mínima, igual en PC y en consola. Está en `runtime/plat/plat.h` y no incluye nada del sistema.

| Módulo | Funciones |
|---|---|
| `plat_gfx` | abrir, crear textura DXT, presentar una lista de rectángulos (espera al vblank), capturar un fotograma |
| `plat_audio` | abrir con una función de relleno, arrancar, consultar muestras reproducidas |
| `plat_input` | eventos de botón lógico con marca de tiempo; guion de pulsaciones para pruebas |
| `plat_fs` | abrir, tamaño, leer por posición, escribir un archivo entero |
| `plat_time` | contador de alta resolución en microsegundos |
| `plat_mem`, `plat_log` | memoria y registro |

Backends:

| Carpeta | Qué es |
|---|---|
| `plat/pc` | Win32, Direct3D 11, XAudio2 y XInput. Solo usa el SDK de Windows |
| `plat/null` | sin ventana ni sonido: reloj y dispositivo de audio simulados, entrada por guion, dibujo por software a BMP. Es el de las pruebas |
| `plat/common` | archivos por `stdio` y descompresor DXT, compartidos |

`muse360.exe` usa `plat/pc`; `muse360_headless.exe` usa `plat/null`. El resto del código es el mismo.

## Reglas de código

- C++ conservador en `runtime/core`, `runtime/app` y `runtime/plat/plat.h`, que es el código que también tendría que compilar el compilador de respaldo: sin `enum class`, sin inicialización con llaves, sin `snprintf`, sin excepciones en el camino de juego. Tampoco biblioteca estándar de C++, plantillas, `new` ni tipos de tamaño variable.
- En ese mismo código tampoco entra el resto de C++11 en adelante: `auto`, `nullptr`, lambdas, `for` de rango, enumeraciones con tipo base, valores iniciales en la declaración de un miembro, referencias `&&`, `final`, `= default`, atributos ni separadores de dígitos. Un `enum` con nombre o un `struct` vacío sí valen: son C++03.
- La regla no cubre el resto de `runtime/plat`: cada backend (`plat/pc`, `plat/x360`) usa su compilador y su SDK.
- Ningún `#ifdef` de plataforma fuera de `runtime/plat`. `runtime/core` y `runtime/app` solo incluyen cabeceras del núcleo, `plat.h`, `stdint.h` y `stddef.h`.
- Las cabeceras de un SDK se quedan en la carpeta de su backend. El código compartido de `runtime/plat` (`plat/common`, `plat/null`) solo incluye archivos del runtime que no sean de un backend, `stdio.h`, `stdlib.h`, `string.h`, `stdint.h` y `stddef.h`.
- Un `#include` escribe el nombre del archivo con sus mayúsculas exactas: Windows no las distingue, pero el toolchain de la consola corre en Linux.
- MSVC no tiene modo C++03, así que estas reglas las comprueba `tests/runtime/test_core_rules.py` leyendo el código. Cada patrón de esa prueba lleva ejemplos que deben caer y ejemplos que no.
- El código se guarda en UTF-8 sin BOM, sin tabuladores y con fin de línea LF. `.gitattributes` fija LF también al extraer en Windows, donde Git trae `core.autocrlf=true`.
- El juicio, el autoplay, el reloj y el cargador trabajan solo con enteros: ni `float`, ni `double`, ni literales de coma flotante.
- Ninguna lectura de memoria sin alinear: en la consola provoca fallo.
- Todo dato de archivo se lee con funciones que fijan el orden de bytes.

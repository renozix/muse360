# muse360

[![CI](https://github.com/RenoZix/muse360/actions/workflows/ci.yml/badge.svg)](https://github.com/RenoZix/muse360/actions/workflows/ci.yml)
[![Port](docs/images/port-badge.svg)](docs/PORT_STATUS.md)

Repositorio de trabajo para jugar en Xbox 360 la copia de Muse Dash que tengas instalada. Hoy contiene el motor de ritmo descrito abajo, el motor del port directo, las herramientas que lo construyen con tu copia y la investigación de ese port ([docs/RESEARCH.md](docs/RESEARCH.md), secciones 9 a 14). El estado del port está en [docs/PORT_STATUS.md](docs/PORT_STATUS.md).

Motor de juego de ritmo 2D para Xbox 360 (RGH/JTAG), con un conversor que prepara en el PC las canciones de la copia de Muse Dash que tengas instalada en Steam.

Estado de este repositorio:

| Pieza | Estado |
|---|---|
| Conversor | terminado: genera packs desde la copia instalada |
| Runtime en PC | terminado: juega esos packs completos |
| Prueba de la consola | hecha en una Xbox 360 con RGH; con sus mediciones se eligió xsdk |
| Runtime en Xbox 360 | juega el pack de demostración en la consola; falta probar un pack convertido y calibrar el desfase del sonido |

## Progreso del port

<a href="docs/PORT_STATUS.md">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/port-progress-dark.svg">
    <img src="docs/images/port-progress-light.svg" alt="Gráfico con el progreso del port directo, parte por parte. Los mismos datos están en la tabla de docs/PORT_STATUS.md.">
  </picture>
</a>

Es el port que ejecuta el código del propio juego, desde la copia de cada usuario. Se construye con la versión de diciembre de 2021, la del gráfico, que ya se ha jugado en una consola, o con la 6.10, que [por ahora solo se ha probado en el emulador](docs/PORT_STATUS.md#versión-610). Su motor está en [`engine/`](engine). Para construirlo con tu copia: [docs/PORT_BUILD.md](docs/PORT_BUILD.md). Para pasar tu partida de PC: [docs/SAVE.md](docs/SAVE.md). Qué falta en cada parte: [docs/PORT_STATUS.md](docs/PORT_STATUS.md).

## Qué es y qué no es

- Es un motor propio, con su nombre, su interfaz y su contenido de prueba originales.
- El conversor lee tu instalación y genera packs que se quedan en tu equipo y en tu consola.
- No contiene archivos de ningún juego comercial: ni arte, ni música, ni charts.
- No recrea los menús, escenarios ni personajes del juego original.
- Necesitas tu propia copia del juego para generar packs.

## Documentos

| Documento | Contenido |
|---|---|
| [docs/RESEARCH.md](docs/RESEARCH.md) | qué hay en la instalación, herramientas, toolchains, fuentes |
| [docs/DECISIONS.md](docs/DECISIONS.md) | qué se eligió y por qué |
| [docs/MVP.md](docs/MVP.md) | etapas, criterios de terminado y riesgos |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | piezas, capa de plataforma, reglas de código |
| [docs/PACK_FORMAT.md](docs/PACK_FORMAT.md) | formato binario del pack `.mpk` |
| [docs/CHART_FORMAT.md](docs/CHART_FORMAT.md) | chart intermedio y cómo se obtiene cada dato |
| [docs/GAMEPLAY.md](docs/GAMEPLAY.md) | reglas de juego, mandos y autoplay |
| [docs/PORT_STATUS.md](docs/PORT_STATUS.md) | qué funciona del port directo y qué falta |
| [docs/PORT_BUILD.md](docs/PORT_BUILD.md) | guía completa: de tu copia del juego a la memoria USB |
| [docs/ENGINE.md](docs/ENGINE.md) | motor del port: carpetas, cómo cambiarlo y cómo probarlo |
| [docs/SAVE.md](docs/SAVE.md) | cómo pasar tu partida de PC al port |
| [docs/X360.md](docs/X360.md) | toolchain de consola, programa de mediciones, backend y resultados |

## Resumen de decisiones

- Runtime propio en C++ más conversor en Python. No un conversor universal de Unity.
- Toolchain principal: [xsdk](https://github.com/xenosworks/xsdk), abierto y probado en consola. XDK como respaldo.
- Lectura de datos con UnityPy; los bundles traen typetree, así que no hacen falta los DLL del juego.
- MVP: una canción completa en consola a 60 fps, con audio PCM y sin animación esquelética.

## Descargas

Las [releases](https://github.com/RenoZix/muse360/releases) traen el runtime para Windows, con un pack de demostración original, y el conversor, que incluye la herramienta para pasar la partida de PC. El programa para Xbox 360 hay que compilarlo ([docs/X360.md](docs/X360.md)). Los cambios de cada versión están en [CHANGELOG.md](CHANGELOG.md).

## Conversor

Lee la copia instalada en solo lectura y escribe en `out/`, que no se versiona.

Preparación, una vez:

```powershell
python -m venv .venv
```

```powershell
.venv\Scripts\python -m pip install -r tools/convert/requirements.txt
```

Uso:

```powershell
.venv\Scripts\python tools/convert/muse360_convert.py songs
```

```powershell
.venv\Scripts\python tools/convert/muse360_convert.py pack <canción> --difficulty 2
```

| Subcomando | Efecto |
|---|---|
| `locate` | muestra la instalación encontrada |
| `songs` | lista las canciones y sus dificultades |
| `chart <canción>` | escribe solo el `chart.json` |
| `pack <canción>` | escribe el `chart.json` y el `.mpk` en `out/packs` |
| `verify <pack> --chart <json>` | valida un pack y lo compara con su chart |
| `scan` | lee todos los charts y cuenta notas y fallos |
| `demo` | genera el pack de demostración original en `out/demo` |

`<canción>` es el uid, el nombre del chart o el título exacto. La instalación se busca en Steam. Para fijarla a mano, usa la variable `MUSE360_GAME_DIR` o la opción `--game <carpeta>`, que va antes del subcomando:

```powershell
.venv\Scripts\python tools/convert/muse360_convert.py --game "<carpeta del juego>" songs
```

Si la carpeta indicada no es una instalación válida, el conversor se detiene; no busca otra copia.

El conversor nunca escribe dentro de la carpeta del juego ni de la biblioteca de Steam. Los `chart.json` y las listas de canciones contienen datos del juego: déjalos en `out/`.

Códigos de salida: 0 correcto; 1 `verify` encontró diferencias o `scan` encontró charts ilegibles; 2 error de datos, de argumentos o de archivos; 3 fallo interno del conversor.

La misma entrada produce el mismo pack byte a byte, siempre que no cambien las versiones de UnityPy, Pillow y ffmpeg.

Pruebas, con datos sintéticos:

```powershell
.venv\Scripts\python -m unittest discover -s tests/convert -t tests/convert
```

## Pasar la partida de PC

Lee tu partida de Muse Dash de PC y escribe `importar.sav`, que el port importa en la consola. Solo necesita Python y la carpeta del port. Sin argumentos abre una ventana:

```powershell
python tools/save/muse360_save.py
```

Pasa el nivel, las canciones desbloqueadas, los récords y los logros; no pasa compras, cuenta ni contenido de pago. Cómo se usa y dónde va el archivo: [docs/SAVE.md](docs/SAVE.md).

## Runtime en PC

Hace falta Visual Studio con la carga de trabajo de C++ (trae CMake y Ninja). No descarga nada.

```powershell
powershell -ExecutionPolicy Bypass -File tools\build_runtime.ps1 -Test
```

Compila en `out\build\Release` y corre las pruebas. Deja dos programas con el mismo código de juego:

| Programa | Uso |
|---|---|
| `muse360.exe` | con ventana, sonido, teclado y mando |
| `muse360_headless.exe` | sin ventana ni sonido, con reloj simulado; para pruebas |

```powershell
.venv\Scripts\python tools\convert\muse360_convert.py demo
out\build\Release\muse360.exe out\demo\demo.mpk
out\build\Release\muse360.exe out\demo\demo.mpk --autoplay
out\build\Release\muse360_headless.exe out\demo\demo.mpk --autoplay --batch --expect-perfect
```

Teclas: F, D o S para el carril BASE; J, K o L para el ALTO; Enter para empezar; Esc para salir; flechas para ajustar los desfases. Las reglas están en [docs/GAMEPLAY.md](docs/GAMEPLAY.md).

- Esc durante la canción la abandona: para la música y muestra los resultados. Alt+F4 o el botón de cerrar salen del programa.
- La canción termina cuando ha sonado todo el audio y la última nota está resuelta. Los desfases no adelantan ni retrasan ese final.
- Alt+Intro no cambia a pantalla completa: la ventana tiene tamaño fijo.
- Si la salida de vídeo deja de funcionar (por ejemplo, se reinicia el controlador de la tarjeta gráfica), el programa lo avisa y se cierra.

| Opción | Efecto |
|---|---|
| `--autoplay` | el programa pulsa las notas |
| `--robot` | las mismas pulsaciones, pero entrando por la capa de plataforma (solo sin ventana) |
| `--batch` | empieza sola, sale al terminar y no lee ni guarda `muse360.cfg`. `muse360_headless.exe` no tiene teclado ni mando: sin `--batch` sale con código 1 |
| `--expect-perfect` | código de salida 2 si alguna nota no es perfecta |
| `--mute` | sin sonido |
| `--audio-offset-ms N`, `--video-offset-ms N` | desfases para esta ejecución. En `muse360.cfg` solo se guarda el desfase que se ajuste con las flechas durante la partida; el otro conserva el valor guardado |
| `--display N`, `--background` | pantalla en la que se abre y abrir sin tomar el foco |
| `--shot ARCHIVO --shot-at-ms N`, `--shot-ready`, `--shot-results` | guarda fotogramas en BMP (sin ventana y en Xbox 360). Si un archivo no se puede escribir, lo avisa y sigue |
| `--list-misses`, `--frame-log` | diagnóstico: notas no perfectas y fotogramas lentos |

Pruebas de reglas de código:

```powershell
.venv\Scripts\python -m unittest discover -s tests/runtime -t tests/runtime
```

## Xbox 360

Hace falta Debian en WSL 2 con el toolchain de [xsdk](https://github.com/xenosworks/xsdk) compilado. Los pasos están en [docs/X360.md](docs/X360.md).

```powershell
powershell -ExecutionPolicy Bypass -File tools\build_x360.ps1
```

Deja en `out\x360\` dos carpetas listas para copiar a una memoria USB o al disco de la consola:

| Carpeta | Qué es |
|---|---|
| `muse360` | el juego: `muse360.xex`, el pack de demostración y sus instrucciones |
| `muse360_probe` | el programa de mediciones, con sus instrucciones |

En la consola no hay línea de órdenes: el pack y las opciones se escriben en `muse360.args`, junto al programa. Sin ese archivo se juega `demo.mpk`.

Prueba de humo en Xenia Canary, con una copia portátil (con un archivo `portable.txt` junto a `xenia_canary.exe`):

```powershell
powershell -ExecutionPolicy Bypass -File tools\xenia_smoke.ps1 -Xenia <carpeta>\xenia_canary.exe -Xex out\x360\muse360\muse360.xex -GameArgs "demo.mpk --autoplay --batch --expect-perfect"
```

Xenia no imita la salida de vídeo de xsdk: la ventana queda en negro y el programa dibuja fuera de pantalla. Sirve para ver que no se cuelga; tiempos, memoria y audio se validan en la consola.

## Herramienta de censo

Resume qué contienen los bundles de una instalación. Lee solo metadatos y no extrae contenido. No tiene dependencias fuera de Python 3.8 o posterior.

```powershell
python tools/census/unity_census.py "<Steam>\steamapps\common\Muse Dash\MuseDash_Data\StreamingAssets\aa\StandaloneWindows64"
```

Opciones:

| Opción | Efecto |
|---|---|
| `--per-group N` | bundles muestreados por grupo (0 para todos) |
| `--full` | censo completo |
| `--deep NOMBRE ...` | detalle de formatos del primer bundle cuyo nombre contenga `NOMBRE` |
| `--json RUTA` | guarda el resultado; usa una ruta dentro de `out/` |
| `--top N` | grupos que se listan, de mayor a menor tamaño (45 por defecto; 0 para no listar ninguno) |
| `--workers N` | procesos en paralelo |

## Requisitos

| Para | Hace falta |
|---|---|
| Conversor | Python 3.11, UnityPy y Pillow (`tools/convert/requirements.txt`), ffmpeg en el `PATH` |
| Pasar la partida de PC | Windows y Python 3.11, sin otros paquetes |
| Runtime en PC | Windows 10 o posterior, Visual Studio con C++ (MSVC, CMake y Ninja) |
| Runtime en consola | Debian en WSL 2, toolchain de xsdk, consola RGH/JTAG con Aurora o FreeStyle Dash |
| Port directo | lo de la fila anterior, Unity 2019.4.41f1, el SDK de .NET, ffmpeg y la versión de 2021 o la 6.10 del juego ([docs/PORT_BUILD.md](docs/PORT_BUILD.md)) |

## Contribuir

Las normas, las comprobaciones y lo que no se admite están en [CONTRIBUTING.md](CONTRIBUTING.md).

## Licencia

[MIT](LICENSE). Las dependencias están en [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Muse Dash es una marca de sus dueños. Este proyecto no está afiliado a ellos y no incluye nada del juego: cada quien usa su propia copia.

# Construir el port con tu copia del juego

Esta guía va desde un equipo vacío hasta la carpeta que se copia a la memoria USB. Todo se genera en tu equipo a partir de tu copia de Muse Dash y de tu instalación de Unity.

Se puede construir con dos versiones del juego. Sirve para las dos la misma guía; lo que cambia se dice en cada paso.

| | 2021 | 6.10 |
| --- | --- | --- |
| De dónde sale | compilación para Windows del 17 de diciembre de 2021 | compilación para macOS de la 6.10.0; no hace falta un Mac |
| Probada | en la consola | **solo en el emulador** |
| Se elige | es la predeterminada | `MUSE_VERSION=6.10` (paso 5) |
| Descarga | 1,9 GB | 4,9 GB |
| Carpeta para la consola | 800 MB | 1,9 GB |

Si es tu primera vez, empieza por la de 2021. Pueden convivir en el mismo equipo y en la misma memoria USB. Qué funciona en cada una: [PORT_STATUS.md](PORT_STATUS.md).

Aquí no hay descargas del juego, ni del port ya compilado, y no se atienden peticiones de ninguno de los dos. El resultado contiene el juego: es para tu consola y no se comparte.

## Qué hace falta

| Qué | Para qué |
| --- | --- |
| Muse Dash comprado en Steam e instalado | se comprueba antes de empezar; de esa cuenta sale la versión que se construye. Para la 6.10, la copia instalada da además los sombreadores |
| Windows 10 u 11 de 64 bits | la conversión de C# a C++ usa herramientas de Unity para Windows |
| Python 3.11 o posterior, de 64 bits, y Git | los pasos de la conversión |
| SDK de .NET 8 o posterior (probado con el 10) | programas pequeños que leen los ensamblados |
| ffmpeg con libvorbis, en el `PATH` | sonido |
| Unity 2019.4.41f1 con *Windows Build Support (IL2CPP)* | `UnityLinker`, `il2cpp.exe` y las fuentes de su runtime |
| WSL 2 con Debian y xsdk | el compilador para la consola |
| Xbox 360 con RGH o JTAG, y una memoria USB en FAT32 | ejecutarlo |
| Espacio libre | 8 GB en Windows (11 con la 6.10) y 3 GB en la distribución de WSL, además de Unity, xsdk y la copia del juego. El trabajo ocupa unos 3 GB y 0,6 GB; con la 6.10, 5,5 GB y 0,7 GB |

La primera construcción completa de la versión de 2021 tardó 13 minutos en un equipo de 6 núcleos y 12 hilos, con 8 tareas a la vez; la de la 6.10, que trae más código y más datos, 23 con 5 tareas y otra construcción a la vez. Cuenta con más si tu equipo es más lento. Después solo se repiten los pasos que cambian.

## 1. El repositorio

```
git clone https://github.com/RenoZix/muse360.git
cd muse360
python -m venv .venv
.venv\Scripts\python -m pip install -r tools/port/requirements.txt
```

Las versiones de los paquetes están fijadas porque el resultado depende de ellas. Uno de ellos, `fmod_toolkit`, trae las bibliotecas de FMOD, con su propia licencia: solo se usan en tu equipo.

## 2. La versión del juego

El port necesita una compilación con Mono, que trae los ensamblados de C#. En Windows la última es la del 17 de diciembre de 2021; las posteriores usan IL2CPP y con ellas no se puede construir. La de macOS sigue siendo de Mono, y de ahí sale la 6.10. Por qué, en [RESEARCH.md](RESEARCH.md), secciones 9 a 14.

Las entrega el propio cliente de Steam a la cuenta que tiene el juego:

1. Instala Muse Dash de forma normal y déjalo instalado.
2. Con Steam abierto, pulsa Windows + R y escribe `steam://open/console`. En Steam aparece la pestaña «Consola».
3. Escribe en ella, para la versión de 2021:

   ```
   download_depot 774171 774172 7103897433097618707
   ```

   O, para la 6.10:

   ```
   download_depot 774171 774173 4207262776728149566
   ```

   Son el juego, su contenido para Windows o para macOS y la versión. Steam no enseña el avance; al terminar escribe `Depot download complete` y la carpeta.
4. Comprueba lo que ocupa: 1,9 GB la de 2021 (1 898 697 019 bytes) y 4,9 GB la 6.10 (4 919 853 508 bytes). Queda en `steamapps\content\app_774171`, dentro de la carpeta de Steam, en `depot_774172` o en `depot_774173`, y el port la encuentra ahí. No toca el juego instalado.

Si la mueves a otro sitio, indica la carpeta en `MUSE_GAME` (paso 5). El port solo la lee. Tiene que ser esa versión exacta: el primer paso cuenta los archivos y los bytes, y los cambios al código comprueban cada función.

Si Steam responde que no hay acceso, la cuenta abierta no es la que tiene el juego.

### Solo para la 6.10: guardar los sombreadores de Windows

La copia de macOS trae los sombreadores para Metal, y la consola necesita los de Direct3D 11. Se toman de la copia de Windows que tienes instalada. Está comprobado con la 6.9.0; con otra versión funciona mientras sus sombreadores sean los mismos, y si alguno cambió, el paso `shaders` se detiene y dice cuál.

Steam puede actualizar esa copia en cualquier momento. Cuando tengas el equipo preparado (pasos 3 a 5), guarda lo que se usa, que son unos 8 MB:

```
$env:MUSE_VERSION = "6.10"
$env:PYTHONPATH = "tools/port"
.venv\Scripts\python -m muse_port.shaders.donor <carpeta>
```

Después indica esa carpeta en `MUSE_GAME_WINDOWS`. Lleva programas del juego: no se comparte.

## 3. Unity 2019.4.41f1

Se instala con Unity Hub y una licencia personal: en *Installs*, *Install Editor*, *Archive*, elige la versión `2019.4.41f1` y marca el módulo *Windows Build Support (IL2CPP)*. Tiene que ser esa versión exacta: los cambios al runtime comprueban la huella de cada archivo y se detienen si no es el esperado.

No hace falta abrir el editor ni crear un proyecto.

## 4. El compilador de la consola

En PowerShell, `wsl --install Debian`. Después, dentro de Debian, los pasos de [X360.md](X360.md), «Toolchain». El compilador tarda en construirse, y solo se hace una vez. Usa la revisión de xsdk que indica ese documento.

Si ya tenías WSL con otra distribución predeterminada, por ejemplo la de Docker Desktop, indica la buena en `MUSE_WSL` (paso 5).

## 5. Ajustes

Si todo está en su sitio habitual no hay nada que ajustar. Para cambiar algo, crea un archivo `.env` en la raíz del repositorio (no se versiona):

| Ajuste | Qué es | Si no se indica |
| --- | --- | --- |
| `MUSE_VERSION` | versión del juego: `2021` o `6.10` | `2021` |
| `MUSE_GAME` | carpeta de esa versión: la que contiene `*_Data` o, en la 6.10, la aplicación de macOS | se busca en las bibliotecas de Steam |
| `MUSE_GAME_WINDOWS` | solo para la 6.10: copia de Windows de donde salen los sombreadores, o la carpeta donde los guardaste (paso 2) | la que Steam tiene instalada |
| `MUSE_UNITY` | carpeta `Editor\Data` de Unity | la de Unity Hub |
| `MUSE_WORK` | dónde se trabaja en Windows | `out\port`; con la 6.10, `out\port_610` |
| `MUSE_WSL` | distribución de WSL | la predeterminada |
| `MUSE_LINUX_WORK` | dónde se trabaja en Linux; cada copia del repositorio necesita la suya | `~/muse_port`; con la 6.10, `~/muse_port_610` |
| `XSDK_ROOT`, `XSDK_TOOLCHAIN` | xsdk y su compilador | `~/xsdk` y `~/xsdk-gcc` |
| `JOBS` | tareas a la vez | los procesadores lógicos menos dos |

Para construir la 6.10 pon `MUSE_VERSION=6.10` en `.env`, o `$env:MUSE_VERSION = "6.10"` en la ventana de PowerShell. Vale para todas las órdenes de esta guía. Si fijas `MUSE_WORK` o `MUSE_LINUX_WORK` a mano y construyes las dos versiones, cambia también esas carpetas: cada versión necesita las suyas. Si no lo haces, `build` y `usb` se detienen antes de mezclar nada.

Comprueba el equipo:

```
.venv\Scripts\python tools/port/muse360_port.py doctor
```

Dice qué falta. Sigue cuando termine con «Todo listo».

## 6. Construir

```
.venv\Scripts\python tools/port/muse360_port.py build
```

| Paso | Qué hace |
| --- | --- |
| `copy` | comprueba que la copia es la de la versión elegida, entera, y que Steam tiene el juego instalado |
| `bake` | convierte escenas, texturas, animaciones y sonido a los formatos del motor ([FORMAT.md](../engine/data/FORMAT.md)) |
| `content` | elige lo que va a la consola: la música y las cartas de las canciones de pago se quedan fuera (en la de 2021, salvo unas pocas cartas que comparten archivo con el tutorial); sus portadas y muestras se quedan, bloqueadas |
| `link` | quita de los ensamblados lo que no se usa |
| `convert` | pasa los ensamblados a C++ y aplica los cambios de `games/musedash/port/edits` o, con la 6.10, los de `games/musedash_610/port/edits` |
| `boundary` | genera las declaraciones que unen ese C++ con el motor |
| `metadata` | pasa los metadatos al orden de bytes de la consola |
| `shaders` | traduce los sombreadores a la GPU de la consola |
| `runtime` | copia el runtime de tu Unity, aplica los cambios de `tools/port/runtime/edits` y lo compila |
| `compile` | compila el C++ del juego |
| `engine` | compila el motor |
| `fold` | enlaza, junta las funciones idénticas y comprueba el resultado |
| `package` | prepara la carpeta para la consola |

Si se corta, repite la misma orden: los pasos terminados se saltan. `build --only <paso>` repite uno, `build --from <paso>` repite ese y todos los que siguen, y `status` dice cuáles están al día. La salida completa de cada programa queda en `logs`, dentro de la carpeta de trabajo.

El resultado está en `out\port\run` (`out\port_610\run` con la 6.10): `default.xex` y las carpetas `Data` y `datos`.

### Los sombreadores

Se traducen desde los programas de Direct3D 11. La versión de 2021 los trae. En la 6.10, que solo los trae de Metal, cada sombreador toma los del mismo sombreador de una copia de Windows (paso 2). Tienen que coincidir las propiedades, los pases, el estado, las palabras clave de cada variante y las constantes y texturas que lee; si no, el paso se detiene y dice cuál cambió. La única falta que admite es `Hidden/VideoDecodeOSX`, que Unity solo pone en macOS.

No van todas las variantes. Se quita la que pide una palabra clave que nadie puede activar, si existe la misma variante sin esa palabra: el motor nunca elegiría la primera. Una palabra se puede activar si la pone el motor, la lleva algún material o aparece como texto en los ensamblados del juego. `temp\shaders\refused.json` dice qué programas no se pudieron traducir, qué sombreadores los usan y cuáles se quedan sin programas.

## 7. Copiar a la USB

Con la memoria en, por ejemplo, la unidad `F`:

```
.venv\Scripts\python tools/port/muse360_port.py usb F
```

Ocupa unos 800 MB, o 1,9 GB la 6.10. Escribe solo en `F:\muse360` (`F:\muse360_610` con la 6.10), comprueba cada archivo y no borra las partidas ni el registro. La próxima vez copia solo lo que haya cambiado.

En la consola, abre `muse360\default.xex`, o `muse360_610\default.xex`, desde Aurora u otro lanzador. La primera carga es larga y la pantalla puede quedarse quieta unos segundos.

Cada versión tiene su propio identificador de título (`4D553336` y `4D553631`), así que sus partidas son independientes: ninguna ve ni cambia la de la otra.

Para seguir con tu partida de PC, mira [SAVE.md](SAVE.md).

## Si algo falla

| Mensaje | Causa habitual |
| --- | --- |
| no encuentro la versión … del juego | la descarga no terminó, está en otra carpeta (`MUSE_GAME`) o elegiste otra versión (`MUSE_VERSION`) |
| la copia tiene … archivos y … bytes | la descarga está a medias: bórrala y repítela |
| el sombreador … de la copia de Windows no es el de esta versión | Steam actualizó la copia instalada: hace falta una carpeta guardada antes (`MUSE_GAME_WINDOWS`, paso 2) |
| no es el archivo para el que se hizo el cambio | la versión de Unity no es `2019.4.41f1` |
| funciones del C++ generado no son las esperadas | la copia del juego o la de Unity es otra versión |
| WSL no responde | la distribución no arranca, o la predeterminada es otra: `MUSE_WSL` |
| falta un paquete de Python, o tiene otra versión | repite el `pip install` del paso 1 |
| la consola vuelve al lanzador | mira `default.log`, en la carpeta del port de la memoria. Si trae líneas `pila:`, `muse360_port.py symbols <default.log>` las traduce a funciones |

Para informar de un fallo, abre una incidencia con la versión del juego, el paso, el mensaje y las últimas líneas de su registro. No adjuntes archivos del juego, C++ generado ni el `.xex`.

## Cambiar algo

- El motor: [ENGINE.md](ENGINE.md), «Cambiar el motor». Después, `build`: recompila solo lo que cambió.
- El código convertido del juego: [`games/musedash/port/README.md`](../games/musedash/port/README.md) y, para la 6.10, [`games/musedash_610/port/README.md`](../games/musedash_610/port/README.md).
- Qué funciona y qué falta: [PORT_STATUS.md](PORT_STATUS.md).

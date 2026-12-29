# Construir el port con tu copia del juego

Esta guía va desde un equipo vacío hasta la carpeta que se copia a la memoria USB. Todo se genera en tu equipo a partir de tu copia de Muse Dash y de tu instalación de Unity.

Aquí no hay descargas del juego, ni del port ya compilado, y no se atienden peticiones de ninguno de los dos. El resultado contiene el juego: es para tu consola y no se comparte.

## Qué hace falta

| Qué | Para qué |
| --- | --- |
| Muse Dash comprado en Steam e instalado | se comprueba antes de empezar; de esa cuenta sale la versión de 2021 |
| Windows 10 u 11 de 64 bits | la conversión de C# a C++ usa herramientas de Unity para Windows |
| Python 3.11 o posterior, de 64 bits, y Git | los pasos de la conversión |
| SDK de .NET 8 o posterior (probado con el 10) | programas pequeños que leen los ensamblados |
| ffmpeg con libvorbis, en el `PATH` | sonido |
| Unity 2019.4.41f1 con *Windows Build Support (IL2CPP)* | `UnityLinker`, `il2cpp.exe` y las fuentes de su runtime |
| WSL 2 con Debian y xsdk | el compilador para la consola |
| Xbox 360 con RGH o JTAG, y una memoria USB en FAT32 | ejecutarlo |
| Espacio libre | 8 GB en Windows y 3 GB en la distribución de WSL, además de Unity, xsdk y la copia del juego. El trabajo ocupa unos 3 GB y 0,6 GB |

La primera construcción completa tardó 13 minutos en un equipo de 6 núcleos y 12 hilos, con 8 tareas a la vez; cuenta con más si el tuyo es más lento. Después solo se repiten los pasos que cambian.

## 1. El repositorio

```
git clone https://github.com/RenoZix/muse360.git
cd muse360
python -m venv .venv
.venv\Scripts\python -m pip install -r tools/port/requirements.txt
```

Las versiones de los paquetes están fijadas porque el resultado depende de ellas. Uno de ellos, `fmod_toolkit`, trae las bibliotecas de FMOD, con su propia licencia: solo se usan en tu equipo.

## 2. La versión de 2021 del juego

El port usa la compilación del 17 de diciembre de 2021, la última publicada con Mono. Las posteriores usan IL2CPP y no traen los ensamblados de C#: con ellas no se puede construir. Por qué, en [RESEARCH.md](RESEARCH.md), secciones 9 a 13.

La entrega el propio cliente de Steam a la cuenta que tiene el juego:

1. Instala Muse Dash de forma normal y déjalo instalado.
2. Con Steam abierto, pulsa Windows + R y escribe `steam://open/console`. En Steam aparece la pestaña «Consola».
3. Escribe en ella:

   ```
   download_depot 774171 774172 7103897433097618707
   ```

   Son el juego, su contenido para Windows y la versión. Steam no enseña el avance; al terminar escribe `Depot download complete` y la carpeta.
4. Comprueba que ocupa unos 1,9 GB. Queda en `steamapps\content\app_774171\depot_774172`, dentro de la carpeta de Steam, y el port la encuentra ahí. No toca el juego instalado.

Si la mueves a otro sitio, indica la carpeta en `MUSE_GAME` (paso 5). El port solo la lee.

Si Steam responde que no hay acceso, la cuenta abierta no es la que tiene el juego.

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
| `MUSE_GAME` | carpeta de la versión de 2021, la que contiene `*_Data` | se busca en las bibliotecas de Steam |
| `MUSE_UNITY` | carpeta `Editor\Data` de Unity | la de Unity Hub |
| `MUSE_WORK` | dónde se trabaja en Windows | `out\port` |
| `MUSE_WSL` | distribución de WSL | la predeterminada |
| `MUSE_LINUX_WORK` | dónde se trabaja en Linux; cada copia del repositorio necesita la suya | `~/muse_port` |
| `XSDK_ROOT`, `XSDK_TOOLCHAIN` | xsdk y su compilador | `~/xsdk` y `~/xsdk-gcc` |
| `JOBS` | tareas a la vez | los procesadores lógicos menos dos |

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
| `copy` | comprueba que la copia es la de 2021 y que Steam tiene el juego instalado |
| `bake` | convierte escenas, texturas, animaciones y sonido a los formatos del motor ([FORMAT.md](../engine/data/FORMAT.md)) |
| `content` | elige lo que va a la consola: la música y las cartas de las canciones de pago se quedan fuera, salvo unas pocas cartas que comparten archivo con el tutorial; sus portadas y muestras se quedan, bloqueadas |
| `link` | quita de los ensamblados lo que no se usa |
| `convert` | pasa los ensamblados a C++ y aplica los cambios de `games/musedash/port/edits` |
| `boundary` | genera las declaraciones que unen ese C++ con el motor |
| `metadata` | pasa los metadatos al orden de bytes de la consola |
| `shaders` | traduce los sombreadores a la GPU de la consola |
| `runtime` | copia el runtime de tu Unity, aplica los cambios de `tools/port/runtime/edits` y lo compila |
| `compile` | compila el C++ del juego |
| `engine` | compila el motor |
| `fold` | enlaza, junta las funciones idénticas y comprueba el resultado |
| `package` | prepara la carpeta para la consola |

Si se corta, repite la misma orden: los pasos terminados se saltan. `build --only <paso>` repite uno, `build --from <paso>` repite ese y todos los que siguen, y `status` dice cuáles están al día. La salida completa de cada programa queda en `logs`, dentro de la carpeta de trabajo.

El resultado está en `out\port\run`: `default.xex` y las carpetas `Data` y `datos`.

## 7. Copiar a la USB

Con la memoria en, por ejemplo, la unidad `F`:

```
.venv\Scripts\python tools/port/muse360_port.py usb F
```

Ocupa unos 800 MB. Escribe solo en `F:\muse360`, comprueba cada archivo y no borra las partidas ni el registro. La próxima vez copia solo lo que haya cambiado.

En la consola, abre `muse360\default.xex` desde Aurora u otro lanzador. La primera carga es larga y la pantalla puede quedarse quieta unos segundos.

Para seguir con tu partida de PC, mira [SAVE.md](SAVE.md).

## Si algo falla

| Mensaje | Causa habitual |
| --- | --- |
| no encuentro la compilación de 2021 | la descarga no terminó, o está en otra carpeta: `MUSE_GAME` |
| no es el archivo para el que se hizo el cambio | la versión de Unity no es `2019.4.41f1` |
| funciones del C++ generado no son las esperadas | la copia del juego o la de Unity es otra versión |
| WSL no responde | la distribución no arranca, o la predeterminada es otra: `MUSE_WSL` |
| falta un paquete de Python, o tiene otra versión | repite el `pip install` del paso 1 |
| la consola vuelve al lanzador | mira `muse360\default.log` en la memoria. Si trae líneas `pila:`, `muse360_port.py symbols <default.log>` las traduce a funciones |

Para informar de un fallo, abre una incidencia con el paso, el mensaje y las últimas líneas de su registro. No adjuntes archivos del juego, C++ generado ni el `.xex`.

## Cambiar algo

- El motor: [ENGINE.md](ENGINE.md), «Cambiar el motor». Después, `build`: recompila solo lo que cambió.
- El código convertido del juego: [`games/musedash/port/README.md`](../games/musedash/port/README.md).
- Qué funciona y qué falta: [PORT_STATUS.md](PORT_STATUS.md).

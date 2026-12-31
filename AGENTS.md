# Instrucciones para agentes

## Proyecto

El repositorio, el motor, sus programas y sus archivos se llaman `muse360` (`muse360.xex`, `muse360_convert.py`). En el código el prefijo es `muse_`, `Muse` o `MUSE_`; el paquete del conversor es `muse_convert`; los packs llevan la magia `MPK1` y la extensión `.mpk`. El repositorio contiene además la investigación de un port directo (ver `docs/RESEARCH.md`, secciones 9 a 14).

Muse360: motor de ritmo 2D para Xbox 360 (RGH/JTAG) más un conversor en PC que genera packs desde la copia de Muse Dash instalada por el usuario. El plan y su evidencia están en `docs/`. Léelos antes de proponer cambios de rumbo:

- `docs/RESEARCH.md`: datos medidos y fuentes.
- `docs/DECISIONS.md`: decisiones tomadas y abiertas.
- `docs/PORT_STATUS.md`: qué funciona del port directo y qué falta.
- `docs/PORT_BUILD.md`: cómo se construye el port, paso a paso.
- `docs/ENGINE.md`: motor del port directo (`engine/`, `games/musedash/` y `games/musedash_610/`).
- `docs/MVP.md`: etapas y criterios de terminado. Cada etapa se cita por su nombre, sin códigos ni números.
- `docs/ARCHITECTURE.md`: piezas, capa de plataforma, reglas de código.
- `docs/PACK_FORMAT.md`: formato binario del pack.
- `docs/CHART_FORMAT.md`: chart intermedio y origen de cada dato.
- `docs/GAMEPLAY.md`: reglas de juego, mandos y autoplay.
- `docs/SAVE.md`: herramienta que pasa la partida de PC al port (`tools/save`).
- `docs/X360.md`: toolchain de consola, programa de mediciones, backend de Xbox 360 y resultados.

## Reglas obligatorias

### Contenido ajeno

- Nunca añadas al repositorio archivos de un juego comercial ni derivados: arte, audio, charts, textos, capturas, packs generados o código descompilado.
- Las salidas de los programas van a `out/`, que no se versiona.
- El contenido de prueba del repositorio es original: charts propios, audio generado y formas geométricas.
- No recrees menús, escenarios, personajes ni la interfaz del juego original.
- En los documentos y en el código no hables de carpetas, registros o herramientas que no estén en el repositorio, ni de tu equipo: quien lee no los tiene.
- Nunca incluyas ni enlaces a descargas de SDK propietarios, juegos o claves.
- Las pruebas usan datos sintéticos, nunca archivos reales del juego.

### Tu equipo

- Pide permiso antes de instalar o descargar algo (paquetes de Python, distribuciones de WSL, toolchains).
- La instalación del juego es de solo lectura. No escribas dentro de la carpeta de Steam.
- No fijes rutas absolutas del equipo en el código: la instalación se localiza en tiempo de ejecución.
- La IP de la consola y otras rutas de tu equipo van en un archivo `.env` sin versionar.

## Flujo de trabajo

Cada tarea va de principio a fin sin esperar una aprobación: rama, cambio, pruebas, pull request, integración continua y *merge*. El dueño del repositorio lo autorizó el 2026-12-29 para los pull requests propios. `main` está protegida y solo cambia así.

1. **Entender.** Lee la tarea y los documentos de `docs/` que toca. Si falta un dato menor, elige la opción más sencilla y anótala en el pull request.
2. **Rama.** Parte de `main` al día, una rama por tarea, con el nombre `tipo/tema-corto` (`feat/`, `fix/`, `docs/`, `test/`, `refactor/`, `ci/`):
   ```
   git fetch origin
   git switch -c fix/tema-corto origin/main
   ```
   Si hay otro trabajo en curso en la misma carpeta, usa un árbol aparte: `git worktree add ../muse360-tema-corto -b fix/tema-corto origin/main`. No toques cambios sin confirmar que no sean tuyos.
3. **Cambio.** Solo lo que pide la tarea, con su prueba si cambia el comportamiento y con los documentos al día.
4. **Comprobar en el equipo.** `python tools/ci/check_repo.py` y lo que pida la sección "Verificación" para lo que has tocado. No sigas con una prueba en rojo ni la desactives para que pase.
5. **Commit.** Mensaje convencional en español (`fix: ...`). Añade los archivos por su nombre y revisa `git diff --cached` antes.
6. **Pull request.** El título es un commit convencional: decide la versión siguiente ([CONTRIBUTING.md](CONTRIBUTING.md), "Versiones"). Sube la rama y ábrelo con la plantilla rellena, incluido lo que no pudiste probar:
   ```
   git push -u origin HEAD
   gh pr create --base main --title "fix: ..." --body-file <archivo>
   ```
7. **Revisar.** Lee el resultado entero con `gh pr diff` como si fuera de otra persona. Corrige lo que encuentres y resuelve las conversaciones abiertas.
8. **Integración continua.** Espera con `gh pr checks --watch`. Si falla, busca la causa, corrígela en la misma rama y repite. Si la rama se quedó atrás, `gh pr update-branch`.
9. **Merge.** Con todo en verde, `gh pr merge --squash --delete-branch`.
10. **Cerrar.** Vuelve a `main`, tráela con `git pull --ff-only`, comprueba que su integración continua pasa y borra el árbol aparte si lo usaste. Si `main` queda en rojo, arreglarlo va antes que nada, con otro pull request.
11. **Informar.** Qué cambió, el enlace del pull request, qué se probó y qué no.

Solo se para a preguntar al dueño en estos casos:

- Hay que cambiar la licencia, la visibilidad, los permisos, los secretos o las protecciones del repositorio.
- Hay que borrar datos, reescribir el historial o instalar o descargar algo.
- No está claro si un archivo se puede publicar (ver "Contenido ajeno").
- La tarea contradice `docs/DECISIONS.md` o abre una decisión de rumbo.
- La integración continua falla tres veces por la misma causa.

Nunca: subir directo a `main`, `git push --force` sobre una rama ajena, saltarse una comprobación, usar permisos de administrador para entrar sin ella, ni hacer *merge* de un pull request de otra persona. Los de colaboradores los decide el dueño, y también cuándo se integra el pull request de versión (`chore: publicar la versión ...`), que mantiene un flujo: no lo edites ni lo integres sin que lo pida.

## Convenciones

- Documentación y comentarios en español. Identificadores en inglés.
- Python 3.11, sin dependencias en `tools/census` ni en `tools/save`.
- `runtime/core`, `runtime/app` y `runtime/plat/plat.h` usan C++ conservador: sin `enum class`, sin inicialización con llaves, sin `snprintf`, sin excepciones en el camino de juego.
- Ningún `#ifdef` de plataforma fuera de `runtime/plat`.
- `engine/` no nombra ningún juego: lo propio de uno va en `games/<juego>/` a través de `MuseGame`. Lo que se genera a partir del juego o de Unity no se versiona.
- Los packs son big-endian. Todo dato de archivo se lee con funciones que fijan el orden de bytes.
- Tiempos de canción en enteros de microsegundos.
- El conversor falla con un mensaje claro ante una versión de Unity o un typetree inesperado. No adivina.

## Comandos

Censo de bundles (solo metadatos):

```
python tools/census/unity_census.py "<carpeta StandaloneWindows64>" --json out/census.json
```

Detalle de un bundle:

```
python tools/census/unity_census.py "<carpeta StandaloneWindows64>" --per-group 1 --top 0 --deep music_
```

Conversor (usa el entorno `.venv` del repositorio; UnityPy solo se importa en `bundles.py`):

```
.venv/Scripts/python tools/convert/muse360_convert.py pack <canción> --difficulty 2
.venv/Scripts/python tools/convert/muse360_convert.py verify out/packs/<nombre>.mpk --chart out/packs/<nombre>.chart.json
.venv/Scripts/python tools/convert/muse360_convert.py scan --json out/scan.json
```

Pruebas del conversor:

```
.venv/Scripts/python -m unittest discover -s tests/convert -t tests/convert
```

Partida de PC al port (sin argumentos abre la ventana) y sus pruebas:

```
python tools/save/muse360_save.py --port "<carpeta del port>" --dry-run
python -m unittest discover -s tests/save -t tests/save
```

Runtime en PC (compila en `out/build/Release` y corre las pruebas en C++):

```
powershell -ExecutionPolicy Bypass -File tools/build_runtime.ps1 -Test
.venv/Scripts/python -m unittest discover -s tests/runtime -t tests/runtime
out/build/Release/muse360_headless.exe out/demo/demo.mpk --autoplay --batch --mute --expect-perfect
out/build/Release/muse360_headless.exe out/demo/demo.mpk --robot --batch --mute --expect-perfect
```

Xbox 360 (compila en WSL el juego y el programa de mediciones, y los deja en `out/x360`):

```
powershell -ExecutionPolicy Bypass -File tools/build_x360.ps1
powershell -ExecutionPolicy Bypass -File tools/xenia_smoke.ps1 -Xenia <xenia_canary.exe>
powershell -ExecutionPolicy Bypass -File tools/xenia_smoke.ps1 -Xenia <xenia_canary.exe> -Xex out/x360/muse360/muse360.xex -GameArgs "demo.mpk --autoplay --batch --expect-perfect"
```

Port directo (guía en `docs/PORT_BUILD.md`; la salida va a `out/port`, o a `out/port_610` con la 6.10). `MUSE_VERSION` elige la versión del juego: `2021`, la predeterminada, o `6.10`; se pone en el entorno o en `.env`:

```
.venv/Scripts/python tools/port/muse360_port.py doctor
.venv/Scripts/python tools/port/muse360_port.py build
.venv/Scripts/python -m unittest discover -s tests/port -t tests/port
```

Desde Windows, llama a `wsl.exe` desde PowerShell y no desde Git Bash, que reescribe las rutas absolutas.

## Verificación

- Un cambio en el conversor se da por bueno con pruebas sobre datos sintéticos y con dos ejecuciones que producen el mismo pack.
- Un cambio en el runtime se da por bueno cuando el autoplay obtiene 100 % de perfectos en PC, con `--autoplay` y con `--robot`, y pasan las pruebas de `tests/runtime`.
- Un cambio en el juicio o en el autoplay se prueba además contra todos los charts instalados, con packs solo de notas escritos en `out/`.
- Un cambio en `runtime/core`, `runtime/app` o `runtime/plat/x360` se compila además con `tools/build_x360.ps1`, y el juego y el programa de mediciones se pasan por `tools/xenia_smoke.ps1`.
- Un cambio en `tools/port` o `games/*/port` se da por bueno cuando pasan las pruebas de `tests/port` y los pasos que toca dejan lo mismo que antes, o la diferencia está explicada.
- Los cambios sobre código del juego o de Unity se escriben con `muse_port.edits`, que guarda posiciones y huellas. Nunca se cita ese código, tampoco en un comentario.
- Un cambio en `engine/` o en `games/` se comprueba con lo que dice `docs/ENGINE.md`, "Compilar y probar".
- Las mediciones de fotogramas de la versión con ventana solo valen con el equipo en reposo.
- Xenia solo detecta cuelgues. Tiempos, memoria y audio se validan en consola.
- Informa de lo que no pudiste probar. No des por verificado algo que solo corrió en PC.

## Estado

El estado del port está en `docs/PORT_STATUS.md`.

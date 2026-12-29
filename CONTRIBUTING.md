# Cómo contribuir

Gracias por el interés. Antes de escribir código, lee [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) y [docs/DECISIONS.md](docs/DECISIONS.md): explican cómo está dividido el proyecto y por qué. El estado del port y lo que falta están en [docs/PORT_STATUS.md](docs/PORT_STATUS.md).

## Lo que nunca entra en el repositorio

Un cambio con cualquiera de estas cosas no se acepta, y hay que retirarlo también del historial:

- Archivos de un juego comercial o derivados de ellos: arte, audio, charts, textos, capturas, packs generados, sombreadores convertidos o código descompilado.
- Código de Unity (`libil2cpp` incluido) o de cualquier SDK propietario, ni enlaces para descargarlos.
- Claves, credenciales, partidas, identificadores de consola o rutas de tu equipo.
- Código que finja una compra, un DLC o una cuenta, o que abra contenido de pago.
- Código copiado de un proyecto sin licencia. Leerlo para entenderlo está bien; copiarlo, no.

Las salidas de los programas van a `local/`, que no se versiona. Las pruebas usan datos sintéticos.

## Preparar el entorno

| Parte | Hace falta |
|---|---|
| Conversor | Python 3.11 y ffmpeg en el `PATH` |
| Runtime en PC | Windows 10 o posterior y Visual Studio con C++ (MSVC, CMake y Ninja) |
| Runtime en consola | Debian en WSL 2 con el toolchain de xsdk ([docs/X360.md](docs/X360.md)) |

```powershell
python -m venv .venv
.venv\Scripts\python -m pip install -r tools/convert/requirements.txt
```

Para la mayoría de los cambios no hacen falta ni el juego ni una consola: el subcomando `demo` genera un pack de prueba original.

El motor del port está en otro repositorio y se enlaza como submódulo en `engine/`. Para trabajar en el port o correr todas las comprobaciones, tráelo:

```powershell
git submodule update --init
```

## Comprobaciones

Las mismas que corre la integración continua:

```powershell
python tools/ci/check_repo.py
python -m unittest discover -s tests/ci -t tests/ci
.venv\Scripts\python -m unittest discover -s tests/convert -t tests/convert
python -m unittest discover -s tests/save -t tests/save
powershell -ExecutionPolicy Bypass -File tools\build_runtime.ps1 -Test
.venv\Scripts\python -m unittest discover -s tests/runtime -t tests/runtime
.venv\Scripts\python tools\convert\muse360_convert.py demo
local\build\Release\muse360_headless.exe local\demo\demo.mpk --autoplay --batch --mute --expect-perfect
local\build\Release\muse360_headless.exe local\demo\demo.mpk --robot --batch --mute --expect-perfect
```

Un cambio en `runtime/core`, `runtime/app` o `runtime/plat/x360` se compila además para la consola con `tools\build_x360.ps1`. La integración continua no lo hace, porque necesita el toolchain: di en el pull request si pudiste hacerlo.

Xenia solo sirve para detectar cuelgues. Los tiempos, la memoria y el audio se miden en una consola. Escribe siempre qué probaste y qué no.

## Estilo

- Documentación, comentarios y mensajes al usuario en español; identificadores en inglés. Las incidencias y los pull requests pueden ir en español o en inglés.
- `runtime/core`, `runtime/app` y `runtime/plat/plat.h` usan C++ conservador: sin `enum class`, sin inicialización con llaves, sin `snprintf` y sin excepciones. Lo vigila `tests/runtime/test_core_rules.py`.
- Ningún `#ifdef` de plataforma fuera de `runtime/plat`.
- Los packs son big-endian y los tiempos de canción, enteros de microsegundos.
- El conversor se detiene con un mensaje claro ante un dato que no entiende. No adivina.

## Pull requests

El orden completo, paso a paso, está en la sección "Flujo de trabajo" de [AGENTS.md](AGENTS.md). Los pull requests de fuera los revisa y los integra quien mantiene el proyecto.

1. Para un cambio grande, abre antes una incidencia y acuerda el enfoque. Un cambio en el motor del port va primero a [muse360-engine](https://github.com/RenoZix/muse360-engine) y, cuando ya esté en su `main`, otro pull request mueve aquí el submódulo ([docs/ENGINE.md](docs/ENGINE.md), "Cambiar el motor").
2. Trabaja en una rama de tu fork y haz un pull request por tema.
3. Pon al pull request un título convencional, como `fix: arreglar algo`. De él salen la versión y el registro de cambios, y la integración continua lo comprueba. Tipos: `feat`, `fix`, `perf`, `docs`, `test`, `refactor`, `ci`, `build`, `chore` y `revert`; con `!` si el cambio es incompatible (`feat!:`).
4. Añade una prueba si cambias el comportamiento.
5. La integración continua tiene que pasar y las conversaciones quedar resueltas. Los cambios entran con *squash*.

Los commits se atribuyen solo a personas: sin firmas, insignias ni coautorías de herramientas.

## Versiones

Hay un solo número para todo el proyecto, en `VERSION`. No lo cambies a mano, ni tampoco `CHANGELOG.md`: lo hace el flujo `Versiones`.

- `fix:` y `perf:` suben la última cifra (0.1.0 a 0.1.1) y `feat:` la segunda (0.1.0 a 0.2.0). Un cambio incompatible sube la primera, o la segunda mientras la primera sea 0. Los demás tipos no publican nada.
- Mientras haya cambios por publicar, un pull request titulado `chore: publicar la versión X.Y.Z` se mantiene al día solo. Quien mantiene el proyecto pulsa en él «Approve workflows to run», para que corran las comprobaciones, y lo integra cuando quiere sacar la versión. Si se queda atrás, no uses «Update branch»: lanza otra vez el flujo `Versiones`.
- Al integrarlo se crean el tag `vX.Y.Z` y la release, con el runtime de Windows, el conversor y sus sumas SHA-256.

El programa para Xbox 360 no va en las releases: la integración continua no tiene su toolchain. El juego lleva el mismo número cuando se compila en local; el programa de mediciones tiene el suyo, porque sus resultados se citan por versión.

## Licencia de lo que aportas

Lo que envías queda bajo la licencia del proyecto ([LICENSE](LICENSE)). Al abrir un pull request confirmas que lo escribiste tú o que tienes derecho a aportarlo.

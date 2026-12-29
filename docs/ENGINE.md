# Motor del port

Fecha: 2026-12-29. El motor nativo del port directo está en [`engine/`](../engine). Cómo está hecho y sus reglas se explican en [engine/README.md](../engine/README.md). No tiene relación con `runtime/`, el motor de ritmo propio, que está en [ARCHITECTURE.md](ARCHITECTURE.md).

| Carpeta | Contenido |
|---|---|
| `engine/` | el motor. No nombra ningún juego ni usa nada de fuera de su carpeta: lo comprueba `tests/ci/test_engine.py`. Para usarlo en otro proyecto basta con copiarla |
| `games/musedash/` | lo que solo vale para Muse Dash: programa principal, pantalla de bienvenida, recorrido automático de pruebas y atajos. Se une al motor por la tabla `MuseGame` (`engine/include/muse_game.h`) |

Con lo publicado todavía no se puede compilar el port: faltan las herramientas que convierten la copia de cada usuario.

El port no empieza en la escena 0 de los datos, sino en la segunda; el motivo está en [DECISIONS.md](DECISIONS.md), sección 10.

## Cambiar el motor

Sigue el flujo normal, y un mismo pull request puede tocar `engine/` y `games/`. Lo que solo haga falta para un juego va en `games/<juego>/`, detrás de una función de `MuseGame`. Si cambias una cabecera de `engine/include`, vuelve a generar los huecos: `python engine/tools/gaps.py <carpeta de los archivos generados>`.

## Compilar y probar

Se compila con las mismas herramientas que el runtime de consola ([X360.md](X360.md)). Un cambio en `engine/` o en `games/` se da por bueno cuando compila sin avisos, pasan las pruebas de `tests/` de las carpetas tocadas y una canción entera corre en Xenia sin excepciones. Quien no tenga las herramientas de conversión tiene que decirlo en el pull request: el dueño del repositorio lo compila y lo prueba.

Los tiempos, la memoria y el sonido solo valen medidos en la consola.

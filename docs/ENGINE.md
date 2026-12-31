# Motor del port

Fecha: 2026-12-29. El motor nativo del port directo está en [`engine/`](../engine). Cómo está hecho y sus reglas se explican en [engine/README.md](../engine/README.md). No tiene relación con `runtime/`, el motor de ritmo propio, que está en [ARCHITECTURE.md](ARCHITECTURE.md).

| Carpeta | Contenido |
|---|---|
| `engine/` | el motor. No nombra ningún juego ni usa nada de fuera de su carpeta: lo comprueba `tests/ci/test_engine.py`. Para usarlo en otro proyecto basta con copiarla |
| `games/musedash/` | lo que solo vale para Muse Dash: programa principal, pantalla de bienvenida, recorrido automático de pruebas y atajos. Se une al motor por la tabla `MuseGame` (`engine/include/muse_game.h`) |
| `games/musedash/port/` | ajustes y cambios de Muse Dash que usan las herramientas: versión, ensamblados que se conservan, cambios al código convertido y reglas de contenido |
| `games/musedash_610/` | lo mismo para la versión 6.10 del juego, con su propio `port/` |
| `tools/port/` | herramientas generales que convierten la copia de cada usuario, compilan y empaquetan |

Para construir el port con tu copia del juego, sigue [PORT_BUILD.md](PORT_BUILD.md).

`MUSE_VERSION` elige qué carpeta de `games/` se compila con el motor: `2021`, la predeterminada, o `6.10`.

El port no empieza en la escena 0 de los datos, sino en la segunda; el motivo está en [DECISIONS.md](DECISIONS.md), sección 10.

## Cambiar el motor

Sigue el flujo normal, y un mismo pull request puede tocar `engine/` y `games/`. Lo que solo haga falta para un juego va en `games/<juego>/`, detrás de una función de `MuseGame`. Si añades una función a `MuseGame`, ponla en las tablas de las dos versiones, aunque en una sea `NULL`.

Si cambias la firma de una función de `include/`, repite el paso `boundary`: `build` lo hace solo, `build --only engine` no. El motor es el mismo para las dos versiones y el recorte quita de cada una llamadas distintas: `boundary` declara también las quitadas, para que implementar una que solo usa un juego no impida compilar el otro.

## Compilar y probar

Con el port ya construido una vez ([PORT_BUILD.md](PORT_BUILD.md)), `python tools/port/muse360_port.py build` recompila solo lo que cambia. Un cambio en `engine/` o en `games/` se da por bueno cuando compila sin avisos, pasan las pruebas de `tests/` de las carpetas tocadas y una canción entera corre en Xenia sin excepciones, en las dos versiones si puedes construirlas. Quien no pueda construir el port tiene que decirlo en el pull request: el dueño del repositorio lo compila y lo prueba.

Las pruebas de `engine/*/tests` son programas para la consola con su propio `main`. Todavía no hay una orden que las enlace: si no pudiste correrlas, dilo también.

Para ver una canción entera sin jugarla, crea `muse360.txt` junto a `default.xex`, en `out/port/run` (`out/port_610/run` con la 6.10), y lanza el programa en Xenia:

```
solo=1
rastro=1
tope=285
recorre=0-10:2
```

```
powershell -ExecutionPolicy Bypass -File tools/xenia_smoke.ps1 -Xenia <xenia_canary.exe> -Xex out/port/run/default.xex -InPlace -Seconds 280 -EndMark "fin con codigo"
```

El registro tiene que terminar con `excepciones=0` y `fin con codigo 0`. Borra `muse360.txt` antes de copiar a la memoria USB. Las demás opciones están al principio del `main.cpp` de cada versión. Haz las pruebas largas en tandas de menos de 35 minutos: hacia los 40, Xenia agota la memoria gráfica del PC y deja de dibujar.

Los tiempos, la memoria y el sonido solo valen medidos en la consola.

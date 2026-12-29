# Motor del port

Fecha: 2026-12-29. El motor nativo del port directo vive en su propio repositorio, [muse360-engine](https://github.com/RenoZix/muse360-engine), y aquí se enlaza como submódulo de Git en `engine/`. Cómo está hecho, sus reglas y qué falta para compilarlo se explica allí: [docs/ENGINE.md de muse360-engine](https://github.com/RenoZix/muse360-engine/blob/main/docs/ENGINE.md).

No tiene relación con `runtime/`, el motor de ritmo propio, que está en [ARCHITECTURE.md](ARCHITECTURE.md).

| Carpeta | Contenido |
|---|---|
| `engine/` | el motor, en el commit exacto con el que se ha probado el port. No nombra ningún juego |
| `games/musedash/` | lo que solo vale para Muse Dash: programa principal, pantalla de bienvenida, recorrido automático de pruebas y atajos. Se une al motor por la tabla `MuseGame` (`engine/include/muse_game.h`) |

Con lo publicado todavía no se puede compilar el port: faltan las herramientas que convierten la copia de cada usuario.

El port no empieza en la escena 0 de los datos, sino en la segunda; el motivo está en [DECISIONS.md](DECISIONS.md), sección 10.

## Traer el motor

Al clonar:

```
git clone --recurse-submodules https://github.com/RenoZix/muse360.git
```

En un clon que ya existe, si `engine/` está vacía o después de un `git pull` que mueva el motor:

```
git submodule update --init
```

Solo lo necesita quien trabaje en el port. El conversor y el runtime en PC no usan `engine/`. El ZIP que ofrece GitHub no trae los submódulos.

## Cambiar el motor

Van dos pull requests, siempre en este orden:

1. **En muse360-engine**, con el cambio. `engine/` es un repositorio completo, así que se puede trabajar dentro de ella: `git -C engine fetch origin` y `git -C engine switch -c fix/tema-corto origin/main`.
2. **En muse360**, cuando el primero ya esté en su `main`, para mover el submódulo a ese commit:

   ```
   git -C engine fetch origin
   git -C engine switch --detach origin/main
   git add engine
   ```

   Si el cambio obliga a tocar `games/musedash/`, va en este mismo pull request.

El submódulo apunta siempre a un commit de la `main` del motor. El de una rama puede desaparecer al integrarla, porque los cambios entran con *squash*, y dejaría los clones nuevos sin motor.

## Compilar y probar

Se compila con las mismas herramientas que el runtime de consola ([X360.md](X360.md)). Un cambio en `games/`, o un submódulo movido, se da por bueno cuando compila sin avisos, pasan las pruebas de `tests/` de las carpetas del motor que cambian y una canción entera corre en Xenia sin excepciones. Quien no tenga las herramientas de conversión tiene que decirlo en el pull request: el dueño del repositorio lo compila y lo prueba.

Los tiempos, la memoria y el sonido solo valen medidos en la consola.

# Muse Dash 6.10

Lo que el port necesita solo para la versión 6.10 del juego. Se construye con `MUSE_VERSION=6.10`; la predeterminada es la de 2021, en [`games/musedash/`](../musedash). Por ahora solo se ha probado en el emulador ([docs/PORT_STATUS.md](../../docs/PORT_STATUS.md#versión-610)). El motor general está en [`engine/`](../../engine) y su descripción, en [docs/ENGINE.md](../../docs/ENGINE.md).

| Archivo | Contenido |
|---|---|
| `main.cpp` | programa principal y opciones de `muse360.txt` |
| `game.cpp` | la tabla `muse_game`: qué clases del juego hay que atender |
| `welcome.cpp` | pasar la bienvenida con el mando y pedir perfil y lugar de guardado |
| `listeners.cpp` | al soltar una escena, quita de los gestores de sucesos del juego a los oyentes ya destruidos, que retenían unos 3 MB por canción |
| `tour.cpp` | pruebas sin nadie delante: tocar una lista de canciones, o seguir un guion que visita paneles |
| `shortcuts.h` | atajos para trabajo que el juego repite en los menús |

Aquí solo hay código propio y nombres de clases del juego. No incluye ni descarga archivos de Muse Dash: hace falta la copia de cada usuario.

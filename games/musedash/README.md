# Muse Dash

Lo que el port necesita solo para este juego. El motor general está en [muse360-engine](https://github.com/RenoZix/muse360-engine), enlazado como submódulo en `engine/`; cómo traerlo y cambiarlo está en [docs/ENGINE.md](../../docs/ENGINE.md).

| Archivo | Contenido |
|---|---|
| `main.cpp` | programa principal y opciones de `muse360.txt` |
| `game.cpp` | la tabla `muse_game`: qué clases del juego hay que atender |
| `welcome.cpp` | pasar la bienvenida con el mando y pedir perfil y lugar de guardado |
| `tour.cpp` | prueba que toca una lista de canciones sin nadie delante |
| `shortcuts.h` | atajos para trabajo que el juego repite en los menús |

Aquí solo hay código propio y nombres de clases del juego. No incluye ni descarga archivos de Muse Dash: hace falta la copia de cada usuario.

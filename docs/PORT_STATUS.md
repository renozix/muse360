# Estado del port directo

Actualizado el 2026-12-29. El método y las mediciones están en [RESEARCH.md](RESEARCH.md), secciones 9 a 13, y las decisiones en [DECISIONS.md](DECISIONS.md), sección 10.

El port ejecuta en la Xbox 360 el código de una compilación del juego de diciembre de 2021, a partir de la copia de cada usuario, sobre un motor nativo escrito de nuevo. El motor está en [muse360-engine](https://github.com/RenoZix/muse360-engine), enlazado como submódulo en `engine/`, y lo propio de Muse Dash en [`games/musedash/`](../games/musedash); los describe [ENGINE.md](ENGINE.md). **Las herramientas de conversión todavía no están en este repositorio**, así que con lo publicado aún no se puede compilar el port.

Los porcentajes son una estimación del trabajo hecho en cada parte, no una medición. De esta tabla sale el gráfico del README: después de cambiarla, corre `python tools/ci/progress.py`.

| Parte | Hecho | Qué falta |
|---|---|---|
| Código del juego convertido a PowerPC | 98 % | nada conocido que impida jugar |
| Motor: objetos, escenas, guiones y memoria | 95 % | pausas del recolector durante las cargas |
| Dibujo, animación, partículas e interfaz | 92 % | recorrer en la consola todas las pantallas y escenarios |
| Sonido | 90 % | calibrar el desfase entre audio e imagen |
| Mandos, perfil y partidas | 90 % | desconexión del perfil a mitad de una partida |
| Canciones gratuitas | 84 % | 27 de los 172 charts están en dos álbumes que el juego entrega por red |
| Fluidez | 87 % | confirmar en la consola el arreglo de los tirones al abrir menús |
| Pruebas en la consola | 70 % | recorrer todas las canciones y sesiones más largas |
| Tiempos de carga | 65 % | en la consola, entrar a una canción tarda unos 5 s y volver a la lista, unos 4,5 |

En conjunto, alrededor del 87 %.

Medido en una consola con RGH el 2026-12-29: la lista de canciones va a 60 fotogramas por segundo (antes, a 30) y las canciones a 59, y el registro no tiene fallos. La sesión más larga hasta ahora, del 2026-12-26, fue de unos 50 minutos y once partidas.

En esa misma prueba, abrir algunos menús paraba el juego: de la pantalla inicial a la lista, 0,8 s; el filtro de canciones, 2,9 s la primera vez y 0,9 las siguientes; la colección, unos 0,25 s en cada entrada. El arreglo solo se ha visto en el emulador, donde esas paradas bajan entre un 25 y un 60 %:

| Menú | Antes | Ahora |
|---|---|---|
| De la pantalla inicial a la lista | 316 ms | 162 ms |
| Filtro de canciones, primera vez | 944 ms | 623 ms |
| Filtro de canciones, siguientes | 318 ms | 130 ms |
| Colección, primera vez | 206 ms | 156 ms |
| Colección, siguientes | 77 a 91 ms | 49 ms |

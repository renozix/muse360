# Estado del port directo

Actualizado el 2026-12-29. El método y las mediciones están en [RESEARCH.md](RESEARCH.md), secciones 9 a 13, y las decisiones en [DECISIONS.md](DECISIONS.md), sección 10.

El port ejecuta en la Xbox 360 el código de una compilación del juego de diciembre de 2021, a partir de la copia de cada usuario, sobre un motor nativo escrito de nuevo. El motor está en [muse360-engine](https://github.com/RenoZix/muse360-engine), enlazado como submódulo en `engine/`, y lo propio de Muse Dash en [`games/musedash/`](../games/musedash); los describe [ENGINE.md](ENGINE.md). **Las herramientas de conversión todavía no están en este repositorio**, así que con lo publicado aún no se puede compilar el port.

Los porcentajes son una estimación del trabajo hecho en cada parte, no una medición. De esta tabla sale el gráfico del README: después de cambiarla, corre `python tools/ci/progress.py`.

| Parte | Hecho | Qué falta |
|---|---|---|
| Código del juego convertido a PowerPC | 98 % | nada conocido que impida jugar |
| Motor: objetos, escenas, guiones y memoria | 95 % | pausas del recolector durante las cargas |
| Dibujo, animación, partículas e interfaz | 90 % | confirmar en la consola los últimos arreglos |
| Sonido | 90 % | calibrar el desfase entre audio e imagen |
| Mandos, perfil y partidas | 90 % | desconexión del perfil a mitad de una partida |
| Canciones gratuitas | 84 % | 27 de los 172 charts están en dos álbumes que el juego entrega por red |
| Fluidez | 80 % | confirmar en la consola la lista de canciones a 60 fps |
| Pruebas en la consola | 65 % | recorrer todas las canciones y sesiones más largas |
| Tiempos de carga | 60 % | en la consola, entrar a una canción tarda de 2 a 7 s y volver a la lista, unos 6 s; hay una mejora sin confirmar en ella |

En conjunto, alrededor del 85 %.

Medido en una consola con RGH el 2026-12-26: unos 50 minutos de juego, once partidas a 59 fotogramas por segundo y ningún cierre. La lista de canciones iba a 30; el arreglo solo se ha visto en el emulador, que no permite medirlo.

Al volver a la lista, la primera de las dos paradas baja un 40 % en el emulador (de 1055 a 645 ms). Un tercio de esa parada se iba en buscar los recursos de una carpeta entre todos los del juego, una vez por cada disco, y una cuarta parte en preparar unas cien veces el mismo objeto antes de copiarlo.

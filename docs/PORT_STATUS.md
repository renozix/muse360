# Estado del port directo

Actualizado el 2026-12-29. El método y las mediciones están en [RESEARCH.md](RESEARCH.md), secciones 9 a 14, y las decisiones en [DECISIONS.md](DECISIONS.md), sección 10.

El port ejecuta en la Xbox 360 el código del propio juego, a partir de la copia de cada usuario, sobre un motor nativo escrito de nuevo. El motor está en [`engine/`](../engine) y lo propio de Muse Dash en [`games/`](../games); los describe [ENGINE.md](ENGINE.md). Cómo construirlo con tu copia: [PORT_BUILD.md](PORT_BUILD.md).

Hay dos versiones del juego:

- **2021**, la predeterminada: la compilación de diciembre de ese año. Es la que se ha jugado en una consola.
- **6.10**: la 6.10.0, de 2026. **Solo se ha probado en el emulador; nunca ha corrido en una consola.** Su estado está [al final](#versión-610).

## Versión de 2021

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

## Versión 6.10

Al 2027-01-02 solo se ha probado en Xenia, con la memoria limitada para imitar la de la consola. Xenia no sirve para dar por buenos los tiempos, la memoria ni el sonido: eso queda pendiente de una consola.

| Parte | Qué se sabe y qué falta | Hecho |
|---|---|---|
| Código del juego convertido a PowerPC | compila y enlaza entero | 100 % |
| Datos y canciones gratuitas (74) | convertidos y comprobados | 98 % |
| Menús | recorridos en el emulador, también la búsqueda de canciones; el teclado de la consola falta verlo en una | 96 % |
| Canciones | 70 de las 74 tocadas enteras en el emulador; las otras cuatro no salen en la lista | 95 % |
| Efectos y sonido | falta compararlos en todos los escenarios | 86 % |
| Memoria y rendimiento en la consola | sin probar | 60 % |

Sumado todo, cerca del 87 %. También son estimaciones; el gráfico del README es el de la versión de 2021.

Lo comprobado en el emulador entre el 2026-12-30 y el 2027-01-02:

- 16 partidas seguidas en modo automático, todas al 100 % y sin cierres, con la memoria limitada a 360 MiB. Al final quedaban 47 MB libres.
- 70 canciones gratuitas, cada una hasta los resultados, en una dificultad y en tandas de hasta 12 seguidas. Las otras cuatro (0-53, 0-55, 0-57 y 0-59) están en los datos, pero el juego no las enseña en la lista y no se conoce el motivo.
- Buscar una canción: A abre el teclado de la consola, la lista se filtra y X borra lo escrito. Xenia acepta el texto sin enseñar la ventana.
- 40 veces seguidas entrar en una canción y salir por el menú de pausa, con diez canciones, sin excepciones.
- El tutorial se aprueba con pulsaciones de mando simuladas.
- La partida de PC se importa y sigue ahí al volver a arrancar.

Fallos conocidos:

- Las texturas grandes se cargan de una vez y pueden dar tirones cortos.
- Una vez, al volver a la lista de canciones, no se pudo crear una casilla de la tienda. No se ha repetido y no se conoce la causa.
- Al volver a la lista, alguna textura puede no caber en memoria en el primer intento y se pide otra vez en el fotograma siguiente.
- En Xenia, a los 40 minutos la imagen se queda congelada: el emulador agota la memoria gráfica del PC. El juego sigue por debajo.

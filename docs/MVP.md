# Plan del MVP

Fecha: 2026-12-23.

## Objetivo

Una canción jugable de principio a fin en una Xbox 360 RGH, a 60 fps y en sincronía, cargada desde un pack que el conversor genera en el PC.

El MVP queda cumplido con dos packs: el de demostración original, que el conversor genera por código con el subcomando `demo`, y uno generado desde la copia local del usuario.

## Fuera del MVP

- Animación esquelética, personajes y enemigos animados.
- Escenarios, jefes, modo fever y efectos de pantalla.
- Menú de selección con catálogo, guardado de puntuaciones y perfiles.
- Audio comprimido.

Las notas largas, las ráfagas, los obstáculos y los objetos estaban fuera del MVP. Entraron en M1 porque el pack ya las trae y el criterio de M1 pide un pack con todos los tipos.

## Hitos

### M0. Conversor: una canción a un pack

Corre en el PC, en Python.

1. Localizar la instalación de Steam (registro y `libraryfolders.vdf`).
2. Leer `catalog.json` y resolver una canción a sus bundles.
3. Extraer el `StageInfo` de una dificultad y leer el binario de Odin.
4. Cruzar cada nota con `notedata.json`.
5. Escribir `chart.json` intermedio.
6. Convertir el audio a PCM de 48 kHz y la portada a DXT5.
7. Empaquetar en un `.mpk` big-endian.

Hecho cuando:

- El conversor produce el mismo pack en dos ejecuciones seguidas.
- El número de notas y sus tiempos coinciden con una segunda lectura independiente.
- Las pruebas unitarias pasan con datos sintéticos.
- Una actualización del juego que cambie hashes no rompe la resolución por catálogo.

Estado: terminado el 2026-12-23. El resultado y lo que queda sin probar están en [RESEARCH.md](RESEARCH.md), sección 8. El pack lleva todas las clases de nota; el runtime las juega todas desde M1.

Cómo se cumplió la segunda lectura independiente: dos lectores escritos solo a partir de la documentación, sin ver el código del conversor. Uno leyó el bloque de Odin y aplicó las reglas de `CHART_FORMAT.md`; el otro leyó el `.mpk` con `PACK_FORMAT.md`. Los dos dieron las mismas notas y los mismos tiempos que el conversor. Además, `tools/census` y UnityPy entregan los mismos bytes de Odin.

### M1. Runtime en PC

1. Capa `plat_*` con backend de PC.
2. Cargador de `.mpk`.
3. Reloj de canción ligado a las muestras de audio reproducidas, no al reloj del sistema.
4. Dos carriles, notas que se desplazan según su tiempo, juicio perfecto/bien/fallo.
5. Puntuación, combo y pantalla de resultados con interfaz propia.
6. Ajuste de desfase de audio y de imagen.
7. Modo autoplay.

Hecho cuando:

- El autoplay obtiene 100 % de perfectos en los dos packs.
- Mantiene 60 fps sin saltos durante una canción completa.
- El mismo `.mpk` que irá a la consola se carga en PC.

Estado: terminado en PC el 2026-12-24. Las reglas de juego están en [GAMEPLAY.md](GAMEPLAY.md).

Resultado medido en el equipo de desarrollo:

| Prueba | Resultado |
|---|---|
| Autoplay, pack de demostración (65 notas, todos los tipos) | 65 perfectos, desvío 0 |
| Autoplay, pack convertido (239 notas) | 239 perfectos, desvío 0 |
| Las mismas pulsaciones por la capa de plataforma (`--robot`) | 100 % de perfectos en los dos, desvío máximo 0,65 ms |
| Autoplay y `--robot` sobre los 2.417 charts instalados, packs solo con notas | 1.190.198 notas, todas perfectas en los dos modos |
| Versión con ventana, pack de demostración (34 s) | 2.042 fotogramas, ninguno de más de 25 ms, máximo 19 ms |
| Versión con ventana, pack convertido (106 s) | 6.363 fotogramas, uno de 34 ms, media 16,66 ms |
| Pruebas del runtime | 85 casos en C++ y 32 de reglas de código |

Sin verificar:

- Audio real por los altavoces y sincronía percibida: las pasadas se hicieron con `--mute`. El reloj sí corre sobre el dispositivo de audio.
- Juego con teclado o mando por una persona. Las ventanas y márgenes son valores iniciales.
- Nada de esto ha corrido en consola ni en Xenia.
- El criterio de 60 fps sin saltos se cumple en el pack de demostración. En el convertido hubo un fotograma de 34 ms en 106 s, con el equipo haciendo otras tareas; con el equipo cargado (compilando) aparecen fotogramas de hasta 113 ms. El juicio no depende del fotograma, pero el dibujo salta.

### M2. Prueba de plataforma en Xbox 360

Puede avanzar en paralelo con M1. Es el mayor riesgo, así que conviene hacerlo pronto.

1. Instalar Debian en WSL y compilar el toolchain de xsdk.
2. Compilar un ejemplo de xsdk y ejecutarlo en la consola desde Aurora.
3. Medir en consola:
   - latencia desde que se envía audio hasta que suena;
   - frecuencia y retardo de lectura del mando;
   - velocidad de lectura desde USB y disco duro;
   - estabilidad del ritmo por vblank.
4. Probar el mismo ejemplo en Xenia Canary.

Hecho cuando:

- Un XEX propio arranca en la consola y deja su registro por FTP.
- Las cuatro mediciones están anotadas en `docs/`.
- Queda decidido si se sigue con xsdk o se escribe el backend de XDK.

Estado al 2026-12-24, con el detalle en [X360.md](X360.md):

| Criterio | Estado |
|---|---|
| XEX propio arranca en la consola y deja su registro | hecho. El registro se recoge de la memoria USB, no por FTP |
| Latencia de audio | medida: de la cola al sistema, y sonido frente a imagen con pulsaciones |
| Estabilidad del ritmo por vblank | medida: 0 refrescos perdidos, con y sin carga |
| Lectura del mando | medida: lectura cada 2 ms; el estado del mando cambia cada 16,7 ms |
| Lectura desde USB y disco duro | medida desde USB: 18 MiB/s. Desde el disco duro no se midió |
| xsdk o XDK | decidido: xsdk |
| Xenia Canary | hecho: sirve para detectar cuelgues, no imita la salida de vídeo |

### M3. MVP en consola

1. Backend `plat_*` para Xbox 360.
2. Texturas DXT y sprites en lotes.
3. Audio PCM en flujo desde archivo, en un hilo propio.
4. Calibración de desfase en la consola.

Hecho cuando:

- Los dos packs se juegan completos en la consola.
- Menos del 1 % de los fotogramas llega tarde.
- El desfase entre audio y notas se mantiene dentro de 10 ms tras calibrar.
- Salir con Back vuelve al dashboard sin colgar la consola.

## Después del MVP

| Hito | Contenido |
|---|---|
| M4 | Lista de packs, selección de canción, guardado de puntuaciones |
| M5 | Eventos del chart (jefe, escena, efectos) y tipos de nota 51 a 54 |
| M6 | Audio Vorbis decodificado por software |
| M7 | Animación esquelética con lector y formato propios |
| M8 | Documentar el conversor como toolkit para otros juegos 2D de Unity 2019 |

## Riesgos

| Riesgo | Probabilidad | Impacto | Respuesta |
|---|---|---|---|
| El binario de Odin es más complejo de lo previsto | resuelto en M0 | alto | el lector propio lee los 2.417 charts sin fallos |
| xsdk falla o le falta algo en consola | media | alto | M2 antes de invertir en el backend; XDK como respaldo |
| Desincronía de audio en consola | media | alto | reloj por muestras, medición en M2, calibración por el usuario |
| Una actualización del juego cambia formatos | media | medio | resolución por catálogo, versión de Unity verificada al abrir cada bundle, errores claros |
| Xenia no muestra gráficos de xsdk | alta | bajo | Xenia solo detecta cuelgues; la consola decide |
| No hay consola disponible para probar | por confirmar | alto | el proyecto se detiene tras M1 hasta tenerla |
| El pack PCM ocupa demasiado | baja | bajo | M6 lo reduce a tamaño de PC |

## Orden recomendado

M0 y M1 están terminados. Queda:

1. M2: un XEX en la consola y las cuatro mediciones. Valida el punto más incierto de la plataforma.
2. M3.

Sin consola disponible el proyecto no puede avanzar más allá de M1.

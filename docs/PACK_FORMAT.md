# Formato de pack MPK1

Versión 1.0. Implementación de referencia: `tools/convert/muse_convert/pack.py`.

Un pack contiene una canción en una dificultad: chart, portada y audio. El nombre del archivo va en minúsculas, solo con `a-z`, `0-9`, `_` y `-`, y mide 42 caracteres como máximo con la extensión `.mpk`, que es el límite de FATX.

## Reglas generales

- Todos los enteros son big-endian.
- Cada sección empieza en un múltiplo de 2048 bytes. El relleno es cero.
- Después de la última sección también hay relleno hasta un múltiplo de 2048. El tamaño total de la cabecera lo incluye, así que el archivo siempre mide un múltiplo de 2048.
- Las cinco secciones están siempre presentes, aunque no haya notas, eventos o portada.
- Los campos de 64 bits caen siempre en offsets múltiplos de 8, y los de 32 bits en múltiplos de 4. Un cargador puede leerlos sin accesos sin alinear.
- El archivo no guarda fechas ni rutas: la misma entrada produce los mismos bytes.
- Los tiempos del chart (el `time_us` de notas y eventos) van en microsegundos con signo (`i32`): no pasan de 2 147 483 647 µs, que son 35 min 47 s. Las notas acaban un poco antes y el audio puede durar más, hasta 71 min 34 s: ver "Límites".
- El tiempo 0 del chart corresponde a la primera muestra de audio más `audio_offset_us`.

### Límites

Un pack que pasa alguno de estos límites no es válido: el escritor no lo escribe y ningún lector lo carga.

| Qué | Límite | Motivo |
|---|---|---|
| Tamaño del archivo entero | 2 147 483 647 bytes (2 GiB menos un byte) | Todo offset y todo tamaño del archivo caben en un entero de 32 bits con signo, que es con lo que trabajan muchas funciones de archivo. En la consola, además, FATX no guarda archivos de 4 GiB o más |
| Entradas de la tabla de secciones | 64 | Un lector la lee de una vez. Vale también para versiones menores posteriores |
| Tamaño de `META`, `NOTE`, `EVNT` y `COVR` | 16 MiB (16 777 216 bytes) cada una | Se cargan enteras en memoria. En `NOTE` son 699 050 registros de 24 bytes y en `EVNT` 1 048 575 de 16 |
| Duración del audio | 206 158 430 frames: 4 294 967 291 µs (71 min 34 s) y un `PCM0` de 824 633 720 bytes | La duración de `META` es un `u32` en microsegundos y tiene que salir de los frames. Con un frame más ya no cabe |
| `audio_offset_us` | de −600 000 000 a 600 000 000 | El silencio inicial del juego compensa hasta 600 s |
| Inicio de una nota | `time_us + audio_offset_us` ≥ −600 000 000 | Una nota anterior ya habría pasado cuando empieza la canción |
| Final de una nota | `time_us + duration_us` ≤ 2 139 000 000 (35 min 39 s) | Deja sitio antes del máximo de `i32` para la ventana tardía más larga (6,5535 s) y un margen de 1 s. Sin él la nota no llega a resolverse |

Los límites de las notas valen para todos los registros de `NOTE`, también para los de un tipo que el lector no conoce. Los eventos no tienen más límite que el de sus campos.

El límite del archivo se mide sobre su tamaño real, que es también el que declara la cabecera. Como el archivo mide un múltiplo de 2048, el mayor que sale del escritor mide 2 147 481 600 bytes. Con las cinco secciones en su máximo no se llega ni a la mitad, así que en la práctica el límite lo alcanzan las secciones de etiqueta desconocida.

Una sección con una etiqueta desconocida no tiene un límite propio. Cabe dentro del archivo, como todas, así que el límite del archivo es también el suyo.

### Duración del audio y tiempo de las notas

El audio y las notas tienen topes distintos, y el del audio es el mayor:

- El audio dura lo que dice `META`, hasta 71 min 34 s.
- Una nota acaba como muy tarde en 2 139 000 000 µs (35 min 39 s). Un evento puede llevar cualquier `time_us` de `i32`, hasta 35 min 47 s.
- El juego mide el tiempo de canción en `i32`. Al llegar a 2 147 483 647 µs (35 min 47 s) lo deja fijo en ese valor, y el audio sigue sonando hasta su final: la canción termina cuando se ha reproducido todo el audio y la última nota está resuelta, no cuando el tiempo de canción llega a un valor.

Un pack con más de 35 min 47 s de audio es válido. Los topes de las notas son de tiempo de canción, no de posición en el audio: con `audio_offset_us` positivo una nota suena más tarde en el audio que su `time_us` (con el desfase máximo, la última puede sonar a los 45 min 39 s). El audio que queda después de la última nota suena sin notas.

### Qué comprueba el escritor

El escritor no convierte ni recorta valores. Rechaza el chart, sin escribir nada, en estos casos:

- Un campo entero que llega como decimal, texto o booleano. Un `time_us` de 1,9 no se trunca a 1.
- Un valor que no cabe en su campo: tiempos fuera de `i32`, duraciones fuera de `u32`, ventanas por encima de 6,5535 s, código de origen, puntos o argumento fuera de 16 bits.
- Un valor fuera del rango de este documento: ranura mayor que 5, carriles distintos de 2, velocidad mayor que 3, carril mayor que 2.
- Un chart que pasa los límites de la sección anterior: `audio_offset_us`, inicio o final de una nota, o más notas o eventos de los que caben en su sección.
- Un pack cuyo archivo mediría más de 2 147 483 647 bytes. El tamaño se calcula antes de crear el archivo.
- Una cadena de `META` que no es texto, que no se puede escribir en UTF-8 o que pasa de 65 535 bytes. Una cadena que falta se escribe vacía.
- Un tipo de nota, una bandera o una clase de evento que no está en las tablas.
- Audio que no sea de 48 000 Hz, 2 canales y 16 bits, o que pase de 206 158 430 frames.

Las reglas de duración, de ventanas y de portada que aparecen más abajo también las comprueba el escritor.

### Qué comprueba el lector

Hay dos lectores: el del conversor (`pack.py`, que usa `verify`) y el cargador del runtime (`runtime/core/muse_pack.cpp`). Los dos rechazan lo mismo, que es esta lista. Un pack que no la cumple no se lee.

- Tamaño del archivo: no pasa de 2 147 483 647 bytes. Se mira antes de leer nada, y un archivo mayor no se lee.
- Cabecera: magia, versión mayor, tamaño declarado igual al real, 64 secciones como máximo, y que la tabla quepa en el archivo y empiece en un offset múltiplo de 8 no menor que 32.
- CRC de la tabla.
- Cada entrada de la tabla, sea de una etiqueta conocida o no: offset múltiplo de 2048, sección dentro del archivo y etiqueta sin repetir.
- Que estén las cinco secciones y que `META`, `NOTE`, `EVNT` y `COVR` no pasen de 16 MiB cada una.
- CRC de las cinco secciones.
- `META`: al menos 40 bytes; cadenas completas y en UTF-8 válido; 48 000 Hz, 2 canales, 16 bits y 2 carriles; duración igual a la que dan los frames; `audio_offset_us` dentro de su límite.
- `NOTE` y `EVNT`: contador igual al de `META`, tamaño de registro no menor que el de esta versión, sección del tamaño exacto que resulta, registros ordenados por `time_us` y, en `NOTE`, los límites de inicio y final de cada nota.
- `COVR`: al menos 16 bytes. Si el tamaño de los datos es 0 no hay portada y el resto de la cabecera no se mira. Si no es 0: formato 1 o 3, lados múltiplos de 4 entre 4 y 512, un nivel de mipmap, tamaño de los datos igual al de la fórmula y datos completos.
- `PCM0`: mide frames × 4 bytes.

Lo que sigue no impide leer el pack. El runtime lo tolera y `verify` lo cuenta como problema, así que un pack con alguno de estos casos no sale como correcto:

- Una nota con un tipo o un carril que el lector no conoce. El runtime se salta esa nota y avisa.
- Un bit de bandera desconocido en una nota o en la portada, o una clase de evento desconocida.
- Una sección de etiqueta desconocida con el CRC mal. Un lector no está obligado a leer lo que no conoce, y el runtime no lo lee.

El lector no comprueba el rango de los demás campos (ranura, velocidad, ventanas, puntos, duración según el tipo): eso lo garantiza el escritor.

El runtime puede cargar un pack sin su audio, por ejemplo para leer solo los metadatos. En ese caso no lee `PCM0` y no comprueba su CRC; sí comprueba su tamaño.

## Cabecera (32 bytes, offset 0)

| Offset | Tipo | Campo |
|---|---|---|
| 0 | 4 bytes | magia `MPK1` |
| 4 | u16 | versión mayor (1) |
| 6 | u16 | versión menor (0) |
| 8 | u32 | número de secciones (64 como máximo) |
| 12 | u32 | offset de la tabla de secciones (32) |
| 16 | u64 | tamaño total del archivo (2 147 483 647 como máximo) |
| 24 | u32 | banderas (0) |
| 28 | u32 | CRC32 de la tabla de secciones |

Un lector rechaza una versión mayor distinta y acepta versiones menores superiores. También rechaza un archivo cuyo tamaño real no coincide con el declarado, o cuya tabla no cabe en él.

El CRC de la tabla cubre exactamente sus entradas: 32 bytes por el número de secciones, desde el offset de la tabla. No cubre la cabecera ni el relleno.

## Tabla de secciones (32 bytes por entrada)

| Offset | Tipo | Campo |
|---|---|---|
| 0 | 4 bytes | etiqueta |
| 4 | u32 | banderas (0) |
| 8 | u64 | offset desde el inicio del archivo |
| 16 | u64 | tamaño en bytes, sin relleno |
| 24 | u32 | CRC32 de los datos, sin relleno |
| 28 | u32 | reservado (0) |

Orden de escritura: `META`, `NOTE`, `EVNT`, `COVR`, `PCM0`. El audio va al final para leerlo en flujo. Un lector ignora el contenido de las secciones con una etiqueta que no conoce, pero comprueba su entrada como las demás: alineada y dentro del archivo. Una etiqueta no se repite, sea conocida o no: un pack con dos secciones iguales se rechaza.

CRC32 es el de zlib (polinomio 0xEDB88320, valor inicial y final invertidos).

## META

Parte fija de 40 bytes:

| Offset | Tipo | Campo |
|---|---|---|
| 0 | u32 | BPM multiplicado por 1000, redondeado al entero más cercano (los empates, al par) |
| 4 | i32 | `audio_offset_us`: instante de audio = tiempo del chart + `audio_offset_us`. De −600 000 000 a 600 000 000 |
| 8 | u32 | duración del audio en microsegundos: frames × 1 000 000 / frecuencia, truncado. Un lector rechaza otro valor |
| 12 | u32 | frecuencia de muestreo (48000) |
| 16 | u32 | número de frames de audio |
| 20 | u16 | canales (2) |
| 22 | u16 | bits por muestra (16) |
| 24 | u16 | ranura de dificultad (1 a 5; 0 si no aplica) |
| 26 | u16 | número de carriles físicos (2). El carril 2 de una nota significa "cualquiera" y no cuenta |
| 28 | u32 | número de notas |
| 32 | u32 | número de eventos |
| 36 | u16 | número de cadenas |
| 38 | u16 | reservado (0) |

Después van las cadenas, en este orden: título, artista, autor del chart, nivel, identificador de origen, escena, MD5 de origen. En el chart son `title`, `artist`, `charter`, `level`, `source_id`, `scene` y `source_md5`.

Cada cadena es un `u16` con la longitud en bytes, los bytes UTF-8 sin terminador y relleno de ceros hasta que el conjunto (los 2 bytes de longitud más el texto) mida un múltiplo de 4. Una cadena vacía ocupa 4 bytes. Una de 2 bytes ocupa 4 y no lleva relleno. La sección termina tras la última cadena.

Un lector que encuentre más cadenas de las que conoce ignora las sobrantes.

## NOTE

Cabecera de 8 bytes: `u32` número de registros y `u32` tamaño de registro (24). Un lector avanza por el tamaño declarado, no por el que conoce, y rechaza un tamaño menor que 24. La sección mide exactamente 8 más registros por tamaño.

Registro de 24 bytes, ordenados por `time_us` ascendente. Las notas con el mismo `time_us` van por carril ascendente y, a igual carril, en el orden del chart. El escritor solo exige el orden por tiempo.

| Offset | Tipo | Campo |
|---|---|---|
| 0 | i32 | `time_us`: instante de acierto. Con `audio_offset_us` sumado no baja de −600 000 000 |
| 4 | u32 | `duration_us`: 0 salvo notas largas. `time_us + duration_us` no pasa de 2 139 000 000 |
| 8 | u8 | carril: 0 suelo, 1 aire, 2 cualquiera |
| 9 | u8 | tipo |
| 10 | u8 | banderas: suma de las máscaras de la tabla de abajo |
| 11 | u8 | velocidad de aproximación: 1 a 3; 0 si no aplica |
| 12 | u16 | ventana perfecto, anticipado |
| 14 | u16 | ventana perfecto, tardío |
| 16 | u16 | ventana bien, anticipado |
| 18 | u16 | ventana bien, tardío |
| 20 | u16 | código de origen (informativo; sirve para variar el aspecto) |
| 22 | u16 | puntos base |

Las ventanas van en unidades de 100 microsegundos y se miden desde `time_us`. El valor del chart debe ser un entero múltiplo de 100 µs; el escritor rechaza cualquier otro en lugar de redondearlo. "Bien" incluye a "perfecto": un golpe cuenta si llega entre `time_us` menos la ventana anticipada de bien y `time_us` más la tardía. Por eso el escritor rechaza una ventana de bien menor que la de perfecto del mismo lado.

`duration_us` solo es distinto de 0 en `HOLD` y `MASH`. Un `HOLD` siempre tiene duración; un `MASH` puede tener 0. El escritor rechaza lo contrario.

El código de origen es `src_type` en el chart y los puntos base son `value`.

| Tipo | Nombre | Qué es |
|---|---|---|
| 1 | `TAP` | Nota puntual en su carril |
| 2 | `HOLD` | Nota larga: dura `duration_us` |
| 3 | `MASH` | Ráfaga: dura `duration_us`, que puede ser 0 |
| 4 | `AVOID` | Obstáculo en su carril |
| 5 | `PICKUP` | Objeto en su carril |

| Máscara | Bandera | Significado |
|---|---|---|
| 1 | `DOUBLE` | Forma pareja con otra nota del mismo instante en el otro carril. La bandera viene del origen: el pack no garantiza que la pareja exista ni que una nota del carril 2 pueda serlo |
| 2 | `BOSS` | La lanza el jefe |
| 4 | `HIDDEN` | Poco visible |
| 8 | `HEART` | Lleva una vida extra |

El pack dice qué es cada nota, no cómo se juega. Qué botón pide cada tipo, qué cuenta como acierto o fallo y qué efecto tiene cada bandera en el runtime está en [GAMEPLAY.md](GAMEPLAY.md). En particular, un `PICKUP` pide una pulsación dentro de su ventana, como una nota, y un `AVOID` se salta o se deja pasar según su carril.

## EVNT

Misma cabecera de 8 bytes, con tamaño de registro 16 y las mismas reglas. Los registros van ordenados por `time_us` ascendente; los empates conservan el orden del chart.

| Offset | Tipo | Campo |
|---|---|---|
| 0 | i32 | `time_us` |
| 4 | u32 | `duration_us` |
| 8 | u16 | clase: 0 `OTHER`, 1 `BOSS` (jefe), 2 `SCENE` (escena), 3 `EFFECT` (efecto), 4 `BPM` |
| 10 | i16 | argumento (`arg` en el chart): tipo de origen |
| 12 | u16 | código de origen (`src_type` en el chart) |
| 14 | u16 | reservado (0) |

## COVR

Cabecera de 16 bytes y luego los datos. Si no hay portada, la sección mide 16 bytes y todos los campos son 0.

| Offset | Tipo | Campo |
|---|---|---|
| 0 | u16 | ancho, múltiplo de 4 |
| 2 | u16 | alto, múltiplo de 4 |
| 4 | u16 | formato: 1 DXT1, 3 DXT5 |
| 6 | u16 | niveles de mipmap (1) |
| 8 | u32 | tamaño de los datos: (ancho / 4) × (alto / 4) × 16 en DXT5, × 8 en DXT1 |
| 12 | u32 | banderas: bit 0, palabras de 16 bits invertidas |

Los datos son bloques DXT en orden lineal, por filas de arriba abajo y, dentro de cada fila, de izquierda a derecha. No hay mosaico (tiling) ni mipmaps adicionales. Si la GPU de la consola necesita la textura en mosaico, la reordena el runtime al cargarla; se decide con las pruebas en la consola.

Con el bit 0 activo, los datos son los de un archivo DDS con cada par de bytes adyacentes intercambiado (bytes 0 y 1, 2 y 3, y así hasta el final). Es el orden que espera la GPU de la consola. Para obtener los bloques DXT estándar, como hace la versión de PC al cargar, se vuelve a intercambiar cada par.

La portada conserva el tamaño de origen si es múltiplo de 4 y no supera 512 por lado. No se fuerza a potencia de 2. Una imagen mayor se reduce hasta que su lado largo mida 512, y un lado que no es múltiplo de 4 se amplía al siguiente múltiplo; en los dos casos el conversor reescala la imagen.

El escritor rechaza una portada con un lado menor que 4, mayor que 512 o que no sea múltiplo de 4, con un número de niveles de mipmap distinto de 1, con banderas distintas del bit 0 o cuyos datos no midan lo que da la fórmula. Un lector rechaza lo mismo salvo las banderas: un bit que no conoce no impide leer la portada.

## PCM0

Solo muestras: PCM lineal de 16 bits con signo, big-endian, canales intercalados (izquierdo, derecho). Los parámetros están en `META`. La sección empieza en un múltiplo de 2048, así que se puede leer por sectores.

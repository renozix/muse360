# Reglas de juego

Fecha: 2026-12-24.

Muse360 es un motor propio. Estas reglas son suyas: no copian las de ningún juego. Están hechas para que los datos de un pack (`PACK_FORMAT.md`) se puedan jugar con dos botones, y para que el autoplay las pruebe sin atajos.

El código es `runtime/core/muse_judge.cpp`. Cada regla de juicio de este documento tiene su caso en `tests/runtime/test_judge.cpp`; las del autoplay se prueban en `tests/runtime/test_autoplay.cpp`.

## Pantalla y mandos

Dos columnas verticales, BASE (carril 0) y ALTO (carril 1). Las notas bajan hacia una línea de golpeo. Las notas de "cualquier carril" ocupan las dos columnas. Todo se dibuja con rectángulos y una fuente de 5x7 propia.

| Acción | Teclado | Mando |
|---|---|---|
| Carril BASE | F, D, S | A, X, LB |
| Carril ALTO | J, K, L | B, Y, RB |
| Confirmar | Enter, Espacio | Start |
| Salir | Esc | Back |
| Desfase de audio, ±5 ms | Izquierda, Derecha | cruceta |
| Desfase de imagen, ±5 ms | Arriba, Abajo | cruceta |

Hay un botón lógico por carril. Varias teclas del mismo carril equivalen a un solo botón que se puede pulsar más rápido.

Los desfases se limitan a ±500 ms y se guardan en `muse360.cfg`, en la carpeta desde la que se ejecuta.

## Tiempo

- El tiempo de canción sale de las muestras de audio reproducidas. Antes de la canción hay 2 s de silencio, o más si la primera nota llega antes.
- Tiempo de canción = audio reproducido − silencio inicial − desfase del pack − desfase de audio del usuario.
- El dibujo usa el tiempo de canción más el desfase de imagen. El juicio no lo usa.
- Cada pulsación lleva su propia marca de tiempo. El juicio compara esa marca con la nota, no con el fotograma.
- Lo que se resuelve sin pulsación (el fallo de una nota que pasa su ventana, un obstáculo que se deja pasar, una nota cubierta, el final de una nota larga) se aplica en el orden de sus instantes, no en el orden del chart. Con las mismas pulsaciones, el combo y la puntuación son los mismos caiga donde caiga el fotograma.

## Qué botón pide cada nota

| Tipo | Carril 0 | Carril 1 | Cualquier carril (2) |
|---|---|---|---|
| TAP, HOLD, PICKUP | BASE | ALTO | cualquiera de los dos |
| MASH | cualquiera de los dos | cualquiera de los dos | cualquiera de los dos |
| AVOID | se salta: botón ALTO | se deja pasar: no pulsar ALTO | no pulsar ninguno |

## Ventanas

Cada nota trae cuatro ventanas: perfecto anticipado y tardío, bien anticipado y tardío.

- Las cuatro a cero: 50 ms para perfecto y 130 ms para bien.
- Una ventana anticipada a cero toma el valor de la tardía. Así se golpea con un botón lo que en el pack solo tiene ventana tardía.
- La ventana de bien nunca es menor que la de perfecto.

Con `d` = instante de la pulsación − instante de la nota: PERFECTO si `−perfecto_anticipado ≤ d ≤ perfecto_tardío`; BIEN si cae en la ventana de bien; fuera de ella la pulsación no toca la nota. Una nota sin resolver se falla cuando pasa su ventana tardía de bien.

## Pulsaciones

1. Una pulsación resuelve la nota puntual pendiente más cercana que acepte ese botón y la tenga dentro de su ventana. La cabeza de una nota larga cuenta como nota puntual.
2. La misma pulsación resuelve las demás notas puntuales que acepten el botón y estén a 2 ms o menos de la primera. Dos notas tan juntas no se pueden pulsar por separado; en los charts convertidos aparecen a 1 µs por redondeo.
3. Si la nota que recibe la pulsación empieza dentro de una nota larga pendiente que acepta ese botón, y la pulsación cae también en la ventana de su cabeza, la misma pulsación golpea además esa cabeza y el botón pasa a sostenerla. Así, llegar algo tarde a una nota larga no hace perderla porque otra nota quedara más cerca. Junto a una ráfaga la cabeza se recoge con el mismo límite que cualquier otra nota: hasta su margen tardío de perfecto.
4. Una pulsación que no resuelve nada es una pulsación en falso. Solo tiene efecto sobre los obstáculos que se dejan pasar (ver AVOID).

## Notas largas (HOLD)

- La cabeza se juzga como una nota puntual y queda ligada al botón que la pulsó.
- Se completa si el botón sigue pulsado al final. Soltar hasta 130 ms antes del final también la completa.
- Soltar antes la falla y rompe el combo, aunque la cabeza fuera perfecta. Vale también cuando la cabeza se pulsó con antelación y el botón se suelta antes de que la nota empiece. Si la nota lleva la marca HIDDEN, se falla sin romper el combo.
- Una nota larga de cualquier carril que pierde su botón antes de tiempo pasa al otro si está pulsado, en lugar de fallarse.
- Completarla suma su valor una vez más.

**Cobertura.** Mientras un botón sostiene una nota larga no puede pulsar otra cosa, así que las notas de ese botón que caen dentro se resuelven solas como PERFECTO:

- Cuenta desde el instante de la cabeza (o desde la pulsación, si fue anticipada) hasta el final de la nota larga. El final queda fuera: una nota en el instante exacto del final pide su pulsación.
- Si el botón ya tenía cobertura y se lleva la cabeza de otra nota larga, la cobertura va desde la cabeza más temprana hasta el final más tardío. Pasa, por ejemplo, cuando una sola pulsación algo tardía se lleva dos cabezas: las notas que caen entre una y otra quedan cubiertas.
- Una nota de cualquier carril solo queda cubierta si los dos botones sostienen notas largas. Si uno está libre, hay que pulsarlo.
- Si la nota larga se suelta dentro del margen de 130 ms, la cobertura sigue hasta su final.
- Otra nota larga que empiece dentro de la cobertura la alarga si el botón la sostiene en ese instante sin haberse soltado: su cabeza se da por pulsada. Si el botón ya se soltó dentro del margen, la cobertura que queda no pulsa esa cabeza, aunque el botón se vuelva a pulsar para otra nota o para una ráfaga: la nota larga pide su propia pulsación. El botón vuelve a sostener cuando una pulsación suya se lleva la cabeza de una nota larga, y solo desde el instante de esa cabeza (o desde la pulsación, si fue anticipada). Si la nota acepta los dos botones, queda ligada al que la sostenga así.

## Ráfagas (MASH con duración)

- El primer golpe la juzga. Dentro de su duración cualquier golpe es perfecto; antes del inicio o después del final se mide la distancia al extremo más cercano.
- Cada golpe extra suma un cuarto de su valor, hasta `1 + duración / 50 ms` golpes.
- Termina cuando pasa su final más su ventana tardía de bien. Sin ningún golpe, se falla.
- Si los dos botones sostienen notas largas cuando empieza, se resuelve sola como PERFECTO.

Una ráfaga no compite con las notas puntuales que tiene dentro:

- Toda pulsación dentro de la duración de la ráfaga es un golpe de ráfaga. Si hay varias ráfagas a la vez, cada pulsación golpea una sola: la primera del chart que sigue sin ningún golpe.
- Esa misma pulsación recoge además la nota puntual más cercana que acepte el botón, siempre que la nota ya haya llegado (hasta su margen tardío de perfecto) o llegue en 20 ms. Las que vienen más lejos no se tocan: aporrear no adelanta notas.
- En el margen de la ráfaga, fuera de su duración, la nota puntual que cumple esa condición se queda la pulsación. Si no hay ninguna, se la lleva lo que esté más cerca.

Un MASH sin duración es una nota puntual que acepta los dos botones.

## Obstáculos (AVOID)

- **En el carril BASE**: se salta pulsando ALTO dentro de su ventana. Mantener ALTO en una nota larga también lo salta.
- **En el carril ALTO o en cualquier carril**: se deja pasar. Es PERFECTO cuando pasa su margen tardío de perfecto, salvo que una pulsación en falso del botón bloqueado caiga dentro de su ventana de perfecto; entonces es FALLO. Una pulsación que resuelve otra nota no choca.

## Objetos (PICKUP) y notas ocultas

- Un objeto recogido siempre es PERFECTO, suma su valor fijo y no cuenta para el combo.
- Fallar un objeto o una nota con la marca HIDDEN no rompe el combo.

Las marcas DOUBLE, BOSS y HEART solo cambian el dibujo.

## Puntuación

| Combo | Multiplicador |
|---|---|
| menos de 10 | x1 |
| 10 a 29 | x1,5 |
| 30 a 59 | x2 |
| 60 o más | x3 |

- PERFECTO suma `valor × multiplicador`; BIEN suma la mitad.
- El combo sube con cada PERFECTO o BIEN y vuelve a cero con un FALLO que no sea de objeto ni de nota oculta.
- Como el multiplicador depende del combo, la puntuación máxima de un chart depende del orden de sus notas.

## Autoplay

`runtime/core/muse_autoplay.cpp` genera pulsaciones como las de un jugador y el juicio las trata igual que las de un mando. No marca notas como resueltas.

- Pulsa cada nota en su instante exacto y suelta a los 30 ms, o al final si es una nota larga.
- No pulsa lo que una nota larga ya cubre ni lo que ya resolvió otra pulsación: las notas del mismo botón a 2 ms o menos, siempre que esa pulsación caiga en la ventana de cada una. Si no cae, la nota recibe su propia pulsación.
- Si una pulsación golpea de paso la cabeza de una nota larga, el botón la sostiene desde esa pulsación, igual que cuenta la cobertura en el juicio.
- En una ráfaga golpea cada 80 ms alternando botones. No usa un botón si faltan menos de 25 ms para una nota suya, para no adelantarla.
- Sigue cada ráfaga por separado, hasta 8 solapadas. Para saber si a una ráfaga le va a llegar un golpe, juega por delante las notas que vienen y cuenta las pulsaciones que de verdad van a pedir, con los botones que para entonces estén sosteniendo notas largas: una nota que va a quedar cubierta no pulsa.
- Una ráfaga sin ningún golpe, a la que tampoco va a llegar la pulsación de una nota antes de su final, se golpea sin esperar a los 80 ms en dos casos: cuando a ese ritmo no le tocaría su golpe a tiempo, y cuando en el golpe siguiente los dos botones van a estar sosteniendo notas largas. Se golpea con el otro botón en el mismo instante, adelantando una nota o un microsegundo después; el orden entre estos recursos no está fijado y en algún caso adelanta la nota habiendo hueco.
- El desvío de sus pulsaciones es 0, salvo en notas del mismo botón a menos de 2 ms (comparten pulsación) y en ráfagas sin hueco para un golpe limpio.

El modo `--robot` envía esas mismas pulsaciones por la capa de plataforma según la posición del audio. Llegan con hasta 0,65 ms de error, como las de un mando. Solo existe en el backend sin ventana.

## Límites conocidos

- Las reglas se han probado con autoplay y con pulsaciones generadas, no con jugadores. Las ventanas y los márgenes (130 ms de soltar, 20 ms dentro de ráfagas, 2 ms de mismo instante) son valores iniciales.
- Dos notas del mismo botón separadas entre 1 y 3 ms dependen de a qué lado del margen de 2 ms caiga la pulsación. En los 2.417 charts medidos el autoplay comparte pulsación entre notas separadas hasta 1,454 ms.
- Una pulsación compartida se juzga con la ventana de cada nota. Si la separación entre las dos notas supera la suma del margen tardío de perfecto de la primera y el temprano de la segunda, ninguna pulsación única da perfecto en las dos y la segunda queda en BIEN. Si la separación es menor que esa suma, existe un instante intermedio que da perfecto en las dos y el autoplay no lo busca: pulsa en el instante de la primera. Con las ventanas por defecto no ocurre.
- Dos ráfagas solapadas piden dos pulsaciones. Si en ese tramo solo cabe una, porque un botón sostiene una nota larga y la única pulsación posible del otro empieza otra, una de las dos ráfagas se falla.
- El autoplay sigue 8 ráfagas solapadas. La novena se junta con la octava y entre las dos reciben un solo golpe. Si duran lo bastante, a la otra le llega uno de los golpes siguientes del ritmo de 80 ms. Si acaban antes, la novena se falla.
- El autoplay no busca la mejor colocación de las pulsaciones. Mira por delante solo para contar pulsaciones y botones ocupados: no retrasa la pulsación de una nota ni golpea una ráfaga fuera de su duración para dejar hueco. Con tres o más ráfagas solapadas y notas largas que acaban ocupando los dos botones puede fallar una ráfaga. Con cinco ráfagas a la vez y un solo botón libre puede fallar además una nota larga y las notas que la siguen en ese botón: el autoplay recuerda solo sus tres últimas pulsaciones adelantadas y con más las olvida. No se ha comprobado si en esos casos existe una secuencia de pulsaciones que lo dé todo perfecto. La frecuencia depende de cómo se generen los charts: entre menos de 1 y unos 7 de cada 1.000 charts al azar de 40 notas con ráfagas y notas largas amontonadas, y en unos pocos de cada 30.000 el resultado es peor que con la versión anterior del autoplay. En los 2.417 charts medidos no ocurre.
- El final de una nota (inicio más duración) que no cabe en 2^31 µs se recorta a ese máximo en el juicio y en el autoplay, para que no quede antes que el inicio.

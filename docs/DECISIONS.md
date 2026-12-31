# Decisiones

Fecha: 2026-12-23. La evidencia de cada punto está en [RESEARCH.md](RESEARCH.md).

## 1. Toolkit genérico o port directo

**Decisión: runtime propio más conversor, con un solo juego como caso de prueba. No un conversor universal de Unity.**

| Opción | Fiabilidad | Motivo |
|---|---|---|
| Conversor universal Unity a Xbox 360 | baja | cada juego cambia de versión, shaders, scripts y plugins; los escenarios de este juego son prefabs con `Animator`, partículas y 850 scripts por escena |
| Recompilar el binario del juego | muy baja | es IL2CPP x64 con `UnityPlayer.dll` y D3D11; no hay camino a PowerPC |
| Reimplementar el juego completo 1:1 | baja | menús UGUI, 32 escenarios y 180 personajes; además copiaría la obra original |
| **Runtime propio + conversor de datos** | **alta** | charts, audio y portadas son datos planos y legibles; el gameplay es acotado |

El resultado se organiza como toolkit desde el primer día: el conversor y el runtime son piezas separadas, y lo que sirva para otros juegos 2D de Unity 2019 se documenta al final, no antes.

## 2. Identidad y contenido

Muse360 es un motor de ritmo propio, con su nombre, su interfaz y su contenido de prueba originales.

- El repositorio no contiene archivos de ningún juego comercial: ni arte, ni música, ni charts.
- El pack de demostración es original (chart propio, pista de metrónomo generada, formas geométricas) y no se versiona como binario: lo genera el subcomando `demo` del conversor, siempre con los mismos bytes.
- El conversor genera packs a partir de la copia que el usuario tiene instalada. Esos packs se quedan en su equipo y en su consola.
- No se recrean los menús, escenarios ni personajes del juego original dentro del repositorio.

## 3. Toolchain de Xbox 360

**Decisión: xsdk como vía principal. XDK como respaldo detrás de una capa de plataforma.** Confirmada el 2026-12-24 con la primera pasada en consola: ver [X360.md](X360.md), «Decisión: xsdk o XDK».

Motivos:

- Es la única vía abierta con un XEX probado en consola real de principio a fin.
- No depende de software propietario que no se puede redistribuir ni conseguir de forma oficial.
- Solo pide WSL, Python y git.
- Permite C++ moderno; el XDK obliga al compilador de 2010.

Riesgos aceptados:

- El proyecto es joven (creado en octubre de 2026) y tiene incidencias abiertas.
- No tiene XMA: el audio se transmite como PCM o se decodifica por software.
- Xenia puede no mostrar sus gráficos; la consola decide.

Mitigación: todo acceso a gráficos, audio, entrada, archivos y tiempo pasa por `plat_*`. Si xsdk falla en la prueba de la consola, se escribe un backend para XDK sin tocar el gameplay. Para no cerrar esa puerta, el núcleo usa un C++ conservador (sin `enum class`, sin inicialización con llaves, sin `snprintf`).

libxenon queda descartado: sin XAM ni guardado, y los ports recientes lo abandonaron.

## 4. Extracción de datos

**Decisión: UnityPy como lector principal; `tools/census` como verificación independiente.**

- Los typetree vienen en los bundles, así que no hacen falta los DLL del juego.
- Las canciones se resuelven siempre por `catalog.json`.
- La lista de notas se lee con un lector propio del binario de Odin Serializer (`odin.py`). Exige consumir el bloque entero y se detiene ante cualquier byte que no entienda.
- La clase de cada nota sale del campo `type` de la tabla de notas, medido sobre todos los charts. Un tipo fuera de la tabla detiene la conversión. Ver [CHART_FORMAT.md](CHART_FORMAT.md).
- El conversor escribe primero un JSON intermedio legible y después el pack binario. Así los fallos se ven.

## 5. Audio

**Decisión para el MVP: PCM de 16 bits a 48 kHz, preparado en el PC.**

- Evita decodificar en consola y elimina una fuente de desincronización.
- Cuesta unos 11,5 MB por minuto: aceptable para una o pocas canciones.
- Después del MVP: Ogg Vorbis con decodificación por software, para que el catálogo completo ocupe lo mismo que en PC (2,4 GB en vez de unos 20 GB; medido: 20,1 GB con una dificultad por canción).

## 6. Formato de pack

**Decisión: un archivo por canción, big-endian, preparado por completo en el PC.**

- La consola no descomprime bundles ni interpreta JSON.
- La versión de PC lee los mismos archivos e intercambia bytes al cargar. Así se prueba el formato real sin consola.
- Texturas en DXT1/DXT5, ya con el orden de bytes de la consola.
- El pack guarda todas las clases de nota (también largas, de machacar, obstáculos y objetos). El runtime las juega todas, con las reglas de [GAMEPLAY.md](GAMEPLAY.md); un tipo de nota que no conoce no impide leer el pack.
- El detalle está en [PACK_FORMAT.md](PACK_FORMAT.md).

## 7. Animación esquelética

**Decisión: fuera del MVP. Después, lector propio del formato de datos y formato intermedio propio.**

- El runtime oficial de Spine tiene una licencia que no encaja con un proyecto abierto.
- El MVP usa sprites y formas propias.
- Antes de implementar, el conversor hará un censo de funciones usadas por los esqueletos.

## 8. Pruebas

Orden de confianza, de menor a mayor:

1. Pruebas unitarias del conversor con datos sintéticos (sin archivos de juego en el repositorio).
2. Runtime en PC con autoplay: debe dar 100 % de aciertos perfectos. También con las mismas pulsaciones entrando por la capa de plataforma y con hasta 1 ms de error.
3. Xenia Canary sin ventana, con registro a archivo: solo detecta cuelgues.
4. Consola por FTP con registro junto al XEX: es la única prueba válida de tiempos, memoria y audio.

## 9. Runtime en PC

Tomadas al escribir el runtime de PC:

- **Backend de PC con Win32, Direct3D 11, XAudio2 y XInput.** Todo viene en el SDK de Windows: no hay que descargar SDL3 ni mantener otra dependencia. El backend de consola será otro archivo detrás de la misma `plat.h`.
- **Un segundo backend sin ventana (`plat/null`).** Simula el reloj y el dispositivo de audio, así que una canción entera se juzga en 0,2 s y el resultado no depende del equipo. Las pruebas y las pasadas sobre todos los charts usan este.
- **Reglas de juego propias**, en [GAMEPLAY.md](GAMEPLAY.md). Un obstáculo del carril base se salta con el botón alto, los objetos piden pulsación y una nota larga cubre las notas de su botón.
- **El autoplay pulsa botones.** Pasa por el mismo juicio que un mando, así que prueba las reglas en lugar de saltárselas.
- **PCM entero en memoria en el PC.** Unos 23 MB por cada 2 minutos. La lectura en flujo se hace en la consola, donde importa.
- **Compilación con CMake y Ninja de Visual Studio**, localizados con `vswhere`. `tools/build_runtime.ps1` lo hace todo y deja la salida en `out/build`.
- **Pruebas del runtime en `tests/runtime`**, con un escritor de packs en C++ independiente del conversor: si el conversor y el cargador se equivocan igual, este tercero lo delata.

### Cerradas con la primera pasada en consola (2026-12-24)

- Debian en WSL con el toolchain de xsdk: instalado. El acceso a la consola es por memoria USB.
- Audio entero en memoria, sin flujo desde el archivo: la memoria USB lee a 18 MiB/s y el pack mayor (67,5 MB) carga en unos 4 s; la consola deja 472 MB libres. El flujo queda para después del MVP, si hiciera falta.
- Portada de 440x440 sin potencia de 2: la consola muestrea bien DXT1 y DXT5 de ese tamaño, en mosaico y lineal, con 0 bloques mal. El conversor no la lleva a 512x512.

## 10. Vía del port directo

Tomada el 2026-12-25, con la evidencia de `RESEARCH.md`, sección 13:

- **Se parte de la compilación del juego de diciembre de 2021**, la última con Mono para Windows, con su código y sus datos juntos. El contenido posterior queda fuera. Desde el 2026-12-30 se admite además la 6.10; ver el último punto de esta sección.
- **IL a C++ con `il2cpp.exe` y C++ a PowerPC con el GCC de xsdk.** Se descartan el IL recuperado con Cpp2IL y la recompilación del binario x64.
- **El motor nativo de Unity se escribe de nuevo**, a partir de la firma pública de cada llamada interna.
- Nada de esa copia ni de su C++ entra en el repositorio.
- **El motor empieza en la segunda escena.** Decisión del 2026-12-25. La primera escena solo comprueba Steam, que no existe en la consola: sin él, el juego se cierra ahí.
  - La copia se comprueba en el PC: la conversión se niega si Steam no tiene el juego instalado en el equipo (`locate.require_steam_copy`). Es una comprobación de instalación, no de licencia.
  - Las bibliotecas de tienda faltan y ninguna se sustituye por otra que conteste.
  - La consulta de DLC responde siempre "no instalado" (decisión del mismo día). Sin Steam lanzaba una excepción que impedía abrir hasta las canciones base. Es una constante falsa, así que también quedan bloqueados los DLC comprados.
  - El guardado usa la rama sin Steam que el juego ya trae: solo cambia dónde se guarda, no qué está comprado.
  - La tienda y los DLC salen como no disponibles y el contenido de pago sigue bloqueado. Si algo de pago quedara abierto por faltar la biblioteca, se deja fuera de los datos que van a la consola.
- **La partida va al sistema de partidas de la consola** (2026-12-25): un paquete por perfil, que el panel lista en Almacenamiento. Lleva dos copias alternas con suma, para que un corte de corriente deje siempre una entera. Perfil y lugar se preguntan siempre, en la primera pantalla de START, y no durante la carga (2026-12-25). Sin perfil conectado se guarda sin dueño. Se prefiere el disco duro y, si no hay, una memoria preparada por la consola. El programa usa el identificador propio `4D553336`: xsdk da el mismo a todos los suyos y las partidas se separan por él. Probado en Xenia con reinicios. En la consola, con perfil y en el disco duro (el programa aún no anotaba el dispositivo), la primera pasada dio 12 de 12 (2026-12-25) y la partida, leída después en el PC, conserva sus dos copias con la suma correcta; la primera escritura tardó 1,3 s, en un hilo aparte. Otra pasada, con el mismo perfil, releyó y amplió la copia que estaba en una memoria USB (7 de 7).
- **Pasar la partida de PC a la consola** (2026-12-25; hecho el 2026-12-26). Un conversor en PC lee una copia de la partida y escribe `importar.sav`, que va junto al programa. El juego lo mezcla una sola vez con la partida del perfil para el que se hizo, después de elegir perfil y lugar, y guarda aparte lo que había. Solo pasa el progreso: ni compras, ni cuenta, ni nombres. Se deja fuera lo que la versión del port no conoce y lo que es de pago. Una primera versión funcionó en la consola. La actual (2026-12-29) es `tools/save` ([SAVE.md](SAVE.md)): lee qué canciones y artículos son gratuitos de la carpeta del port de cada usuario, para no traer esa lista en el repositorio, y omite las claves de cuenta y compra en vez de copiarlas de una partida del port, porque el juego carga la partida sobre sus valores iniciales. Probado en Xenia; falta la consola.
- **El juego pide perfil y lugar de guardado** (2026-12-25), con las ventanas de la consola y sobre la pantalla de carga del menú inicial, no al abrirse. El perfil solo se pide si no hay ninguno conectado: primero sale la ventana de perfiles y solo si se cierra se avisa y se puede seguir sin él. En la consola, la primera ventana pedida nada más arrancar se cierra sola, sin que nadie pulse nada: la de perfil a los 2,7 s y la de lugar a 1,2 s (causa no aclarada). Por eso se espera un segundo antes de pedir ninguna, y la que dure menos de 5 s se abre una vez más antes de avisar. En la consola funcionan perfil, lugar y relectura (2026-12-25); el arreglo de la ventana de lugar solo se ha probado en Xenia. Falta conectarlo al juego. cuphead360 no sirve de ejemplo: guarda en una carpeta junto al programa y no pide nada.
- **Fallos del propio juego que se corrigen en la conversión** (2026-12-25, `games/musedash/port/edits/`). Dos avisos se quedaban apuntados como abiertos al cerrarse y el menú dejaba de oír el mando; en el original los tapa un aviso que solo llega con respuesta de su servidor. Al golpear una nota doble se miraba la animación de la pareja aunque aún no tuviera ninguna. Un recurso pedido dos veces no se soltaba nunca, y la lista de lo preparado para una canción vivía hasta la siguiente: en un PC no se nota y en la consola acababa con la memoria (2026-12-26). La ventana de cuentas solo se cerraba con el ratón: B la cierra. Ninguno toca cuentas, compras ni DLC.
- **En la consola el port se llama "Muse Dash 360"** (2026-12-25): nombre del programa y de la partida. El repositorio, los archivos y el código siguen siendo `muse360`. El programa del port se llama `default.xex` dentro de su carpeta `muse360` (2026-12-26).
- **El juego ya no pide iniciar sesión** (2026-12-25, `games/musedash/port/edits/`): se quitan la ventana de cuentas y el cartel que la anuncia. No se simula ninguna cuenta y las comprobaciones de sesión, compras y DLC quedan como estaban.
- **El motor del port vive en este repositorio, en `engine/`** (2026-12-29). Lo de Muse Dash va en `games/musedash/`. Para reutilizar el motor basta con copiar su carpeta, que no depende de nada de fuera. Durante unas horas estuvo en un repositorio aparte, enlazado como submódulo: cada cambio pedía dos pull requests, y se deshizo. Los commits de ese intervalo (del pull request 11 al 13) no traen el motor.
- **Las herramientas de conversión son públicas** (2026-12-29), en `tools/port/` lo general y en `games/musedash/port/` lo de este juego. Los cambios sobre código del juego o de Unity no lo citan: guardan la posición, la huella de lo que tenía que haber y solo el texto nuestro, y se detienen si la huella no coincide. Lo que depende del contenido (qué es de pago, qué paneles se apagan, en qué escena se empieza) se calcula en el equipo de cada uno. No se publica ningún resultado: ni C++ generado, ni datos, ni el programa compilado.
- **Se admiten dos versiones del juego: la de 2021 y la 6.10** (2026-12-30). La 6.10 sale de la compilación para macOS, que sigue siendo de Mono ([RESEARCH.md](RESEARCH.md), sección 14). Se elige con `MUSE_VERSION`.
  - **La predeterminada es la de 2021**, porque es la única que se ha jugado en una consola. Se revisará cuando la 6.10 pase esa prueba.
  - **Cada versión tiene su carpeta**, `games/musedash/` y `games/musedash_610/`, con su código, sus ajustes y sus cambios. Las posiciones y las huellas de los cambios son de una compilación concreta, y las clases del juego que usa el código propio no son las mismas. A cambio, un arreglo que valga para las dos hay que hacerlo en las dos. El motor y las herramientas son comunes.
  - Cada una lleva su identificador de título, `4D553336` y `4D553631`: con el mismo compartirían partida y la 6.10 reescribiría la de 2021.
  - El contenido de pago sigue fuera en las dos, con la misma regla: ante la duda, una canción es de pago. En la 6.10 no se queda dentro ninguna carta de pago.

## 11. Decisiones abiertas

| Tema | Quién decide | Cuándo |
|---|---|---|
| Modelo de consola y televisor, para anotarlos junto a las mediciones | mantenedor | con la segunda pasada del programa de mediciones |
| Varias dificultades en un mismo pack, para no repetir el audio | se decide con la lista de packs | hoy cada dificultad es un pack con su copia del PCM |
| Qué hacen los tipos de nota 51 a 54 (38 entradas en todo el juego) | se decide con los eventos del chart | hoy son eventos `EFFECT` |

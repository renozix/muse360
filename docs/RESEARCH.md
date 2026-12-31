# Investigación

Fecha: 2026-12-23. Cada dato indica de dónde sale: **[local]** medido en la instalación de Steam con `tools/census`, **[fuente]** leído en el repositorio o documento enlazado, **[sin verificar]** pendiente de comprobar.

## 1. Qué hay en la instalación de Muse Dash

Medido con `tools/census/unity_census.py` (solo lee metadatos, no extrae contenido).

| Dato | Valor | Origen |
|---|---|---|
| Motor | Unity 2019.4.41f1, IL2CPP x64 | [local] |
| Datos | `MuseDash_Data/StreamingAssets/aa/`, 5 267 bundles, 4,59 GB | [local] |
| Índice | Addressables: `aa/catalog.json` (13 MB) | [local] |
| Contenedor | UnityFS formato 7, bloques LZ4HC, sin cifrado | [local] |
| Archivo serializado | versión 21, plataforma 19 (Windows x64) | [local] |
| Typetree embebido | sí, en los 2 218 bundles muestreados | [local] |

El typetree embebido es el dato más importante: permite leer cualquier `MonoBehaviour` sin los DLL del juego y sin pasar por Il2CppDumper o Cpp2IL.

### Tamaño por familia de bundles

| Familia | Bundles | Tamaño | Contenido |
|---|---|---|---|
| `music_*` | 758 | 2 381 MB | audio completo y charts de cada canción |
| `pnl*` | 24 | 483 MB | menús (UGUI) |
| `loadinginterlude` | 262 | 399 MB | ilustraciones de carga |
| `song_*` | 757 | 369 MB | portada y audio de vista previa |
| `welcome*` | 95 | 269 MB | pantallas de título |
| `char_*` | 182 | 193 MB | personajes |
| `char_*_audio` | 1 149 | 121 MB | voces |
| `fonts` | 1 | 116 MB | fuentes |
| `gamescene_*` | 32 | 58 MB | escenarios y enemigos |
| `config_*` | 807 | 2 MB | JSON de álbumes, notas, jefes |

### Formatos encontrados en bundles de muestra

| Recurso | Formato | Origen |
|---|---|---|
| Música | AudioClip FSB5 Vorbis, 44 100 Hz estéreo; 104 s ocupan 2,85 MB (unos 219 kbps) | [local] |
| Vista previa | Vorbis 44 100 Hz estéreo, 22,6 s | [local] |
| Efectos | Vorbis o PCM, a 48 000, 44 100 y 26 118 Hz | [local] |
| Chart | `MonoBehaviour` `StageInfo` dentro del bundle `music_*`, uno por dificultad; campos `mapName`, `music`, `scene`, `difficulty`, `md5`, `bpm`, `sceneEvents` y `serializationData` (binario de Odin Serializer) | [local] |
| Definición de notas | TextAsset JSON `notedata` de 1,23 MB | [local] |
| Álbumes, jefes | TextAsset JSON en `config_others_*` | [local] |
| Portada | Texture2D 440x440 DXT5 | [local] |
| Texturas | DXT1, DXT5, DXT5 Crunched, BC7 y RGBA32 | [local] |
| Animación | Spine 3.8.99: `.skel` binario y `.atlas` como TextAsset | [local] |
| Personaje (muestra) | atlas 2048x2048 RGBA32 (16,8 MB sin comprimir), esqueleto de 2,6 MB | [local] |
| Escenario (muestra) | 6,3 MB en disco, 39,7 MB descomprimido, 5 019 objetos, 850 `MonoBehaviour` | [local] |

Los escenarios son prefabs de Unity con `Animator`, sistemas de partículas y scripts propios del juego. No son datos planos: reproducirlos exige simular parte de Unity.

## 2. Cómo se interpretan esos datos

CloneDash (MIT, C#) carga los datos del juego real, así que su código documenta los formatos. [fuente: https://github.com/marchc1/CloneDash]

- Localiza la instalación con el registro de Steam, `libraryfolders.vdf` y `appmanifest`.
- Resuelve canción a bundle con `catalog.json`. Los hashes de los nombres cambian con cada actualización, así que no se deben adivinar nombres.
- La lista de notas está en `serializationData.SerializedBytes`, en binario de Odin, como lista de `MusicData`. Los tiempos son segundos decimales y hay un BPM por stage.
- Cada nota se cruza con `notedata.json` por `note_uid`: tipo, carril (suelo o aire), velocidad, puntuación y ventanas de acierto.
- Ventanas por defecto: 0,05 s perfecto y 0,08 s bien.
- El audio pasa de FSB5 a Ogg Vorbis con una tabla de cabeceras de 836 KB.
- Las animaciones usan un lector propio del formato binario de Spine 3.8, no el runtime oficial.
- Tamaño estimado: unas 9 000 líneas de gameplay y 7 500 de runtime esquelético. La simulación de escenas de Unity ocupa unos 265 KB de C# y es la parte más frágil.

Otras fuentes de la comunidad:

- No hay especificación escrita del formato de charts. La referencia práctica es el código de CustomAlbums (MIT). [fuente: https://github.com/MDMods/CustomAlbums]
- `musedash-ripper` y `md2switch` abren estos bundles con UnityPy sin clave. [fuente: https://github.com/lauhayden/musedash-ripper, https://github.com/valeskini/md2switch]
- El juego se actualiza cada mes aproximadamente; el conversor debe tolerar cambios. [fuente: https://store.steampowered.com/news/app/774171]

## 3. Herramientas de extracción

| Herramienta | Estado | Uso previsto |
|---|---|---|
| UnityPy 1.25.4 (MIT) | activa, Python 3.8+ | lector principal del conversor [fuente: https://github.com/K0lb3/UnityPy] |
| `tools/census` (este repo) | propia, sin dependencias | censo y verificación cruzada |
| AssetStudioMod, AssetRipper | activas, orientadas a GUI | consulta manual |
| Il2CppDumper, Cpp2IL | innecesarias aquí | los typetree ya vienen en los bundles |
| ffmpeg (instalado) | decodifica y codifica Vorbis, PCM | conversión de audio |

FFmpeg decodifica XMA pero no lo codifica; el codificador XMA2 solo existe en el XDK. [fuente: https://ffmpeg.org/general.html]

## 4. Xbox 360: toolchains

| | xsdk | XDK 2.0.21256 | libxenon |
|---|---|---|---|
| Licencia | MIT, sin material de Microsoft | propietario, no redistribuible | abierta |
| Salida | XEX sin firmar para dashboard RGH/JTAG | XEX | ELF vía XeLL |
| Compilador | GCC 15.3, C17 y C++23 | MSVC 2010 PPC | GCC |
| Gráficos | capa propia sobre Xenos, DXT, shaders GLSL/HLSL | D3D9 | driver Xenos básico |
| Audio | 48 kHz, 6 canales; sin XMA | XAudio2, XMA | driver básico |
| Guardado, Guide | sí (XAM) | sí | no |
| Prueba en consola | dos juegos completos jugados de principio a fin en diciembre de 2026 | la vía con más ports | pocos proyectos recientes |
| Se construye en | Debian o WSL 2 | Windows, o Wine | Linux o Docker |

Fuentes: https://github.com/xenosworks/xsdk (README, `docs/PARITY.md`, `docs/GETTING_STARTED.md`), https://github.com/Free60Project/libxenon, y la documentación de cuatro proyectos de la comunidad que portan juegos a la consola: `gow-collection-x360`, `bt3xbx` (`docs/x360/`), `FNAF1-Recomp-proj` y `JetSetRadioFuture-X360`. Estos cuatro se citan por nombre y sin enlace, porque sus páginas pueden ofrecer descargas de contenido ajeno.

Límites de plataforma relevantes:

- La consola deja al título unos 480 MB de RAM. [fuente: xsdk `docs/HARDWARE.md`]
- Las texturas DXT necesitan intercambio de bytes y disposición en mosaico. El intercambio se hace en el PC; el mosaico, si hace falta, lo hace el runtime al cargar (ver `docs/PACK_FORMAT.md`, sección COVR).
- El sistema de archivos FATX admite nombres de hasta 42 caracteres y archivos de hasta 4 GB.
- `Sleep(1)` tarda unos 2 ms: el ritmo debe venir del vblank.
- En consola no se ve `printf`: los registros van a un archivo junto al XEX o por red.
- Xenia sirve como prueba de humo. No reproduce tiempos, memoria ni fallos de alineación de la consola.

## 5. Licencia de Spine

El runtime oficial de Spine exige que cada usuario tenga licencia del editor de Spine. [fuente: https://esotericsoftware.com/spine-runtimes-license] No se encontró un cargador de Spine 3.x en C o C++ con licencia permisiva. La salida es un lector propio del formato de datos, como hace CloneDash.

## 6. Entorno de desarrollo

- Windows 11, Python 3.11, git, ffmpeg y Visual Studio 2022.
- En el entorno `.venv` del repositorio: UnityPy 1.25.4 y Pillow 13.0.0.
- Sin XDK de Xbox 360.

## 7. Sin verificar

- Que Xenia Canary de escritorio muestre los gráficos de un título hecho con xsdk.
- Latencia real de audio y de entrada en la consola.
- Velocidad de lectura desde USB y disco duro.
- Qué funciones de Spine usan los esqueletos (mallas con pesos, recorte, restricciones).
- Madurez de SDL3 sobre xsdk.
- Modelo y dashboard de la consola de destino.
- Que el reloj de la consola y el audio mantengan la alineación que el chart tiene con el archivo de audio.
- Que una portada DXT5 de 440x440 se muestre bien en la consola. xsdk acepta tamaños que no son potencia de 2, pero solo los probó sin compresión.

## 8. Resultado del conversor

Medido el 2026-12-23 con el conversor sobre la copia instalada.

### Formatos confirmados

- El catálogo es Addressables 1.x en JSON: 34.866 ubicaciones y 51.570 claves, todas cadenas. Cada asset declara sus dependencias y la primera es el bundle que lo contiene. De 22.892 rutas de asset con bundle, todas resuelven a un archivo que existe.
- El bloque de Odin trae tres campos raíz: `musicDatas`, `delay` y `dialogEvents`. Las cadenas van en UTF-16. No hay referencias internas entre entradas ni referencias a objetos de Unity.
- Un `System.Decimal` de Odin son 16 bytes en el orden de memoria: banderas, parte alta, parte baja, parte media. El orden de `GetBits` da valores sin sentido.
- La tabla de notas tiene 2.363 filas y 2.053 `uid`. El campo `type` va de 0 a 54, más amplio que la enumeración de CloneDash.
- Las entradas no traen la fila de la tabla incrustada: hay que cruzarlas por `note_uid`.
- `sceneEvents` solo conserva un identificador por elemento; su instante es un decimal que Unity no serializa.
- Hay 762 canciones en 105 álbumes. Todas resuelven su pista y su portada por el catálogo. Dos archivos de álbum traen comentarios `//` o comas finales.
- La pista se decodifica a 44,1 kHz estéreo y se remuestrea a 48 kHz. Hay 739 portadas de 440x440, 22 de 512x512 y 1 de 436x440.

### Comprobaciones

| Comprobación | Resultado |
|---|---|
| Lectura de todos los charts | 2.417 charts en 759 bundles, 0 fallos, 29 s |
| Notas y eventos | 1.190.198 notas y 65.888 eventos; 640.717 tramos de nota larga descartados |
| Determinismo | dos ejecuciones seguidas dan el mismo `.mpk` y el mismo `chart.json` |
| Segunda lectura de bytes | el lector de `tools/census` y UnityPy entregan el mismo bloque de Odin en 116 charts de 41 bundles |
| Segunda lectura del chart | un lector de Odin escrito solo con la especificación y las reglas de `CHART_FORMAT.md` dio los mismos campos en las 1.158 notas comparadas; la única diferencia (el `arg` de 2 eventos) era una regla que faltaba en el documento y ya está escrita |
| Segunda lectura del pack | un lector de `.mpk` escrito solo con `PACK_FORMAT.md` coincidió en 2 packs: 3.547 campos comparados, 0 diferencias |
| Ventanas de acierto | las 2.363 filas de la tabla dan ventanas múltiplo exacto de 100 µs, la unidad del pack; ninguna ventana de bien es menor que la de perfecto; la velocidad va de 1 a 3 y los puntos no pasan de 500 |
| Alineación con el audio | en la canción convertida, los ataques del audio coinciden con los instantes de las notas con un desfase de 2 ms; el paso de medida era de 2 ms |
| Conversión de todas las canciones | 762 de 762, una dificultad de cada una; cada pack se validó contra su chart y se borró; 131 s |
| Tamaño | 20,1 GB para las 762 canciones (28,8 h de audio); el pack mayor mide 67,5 MB |
| Pruebas con datos sintéticos | 178 pruebas pasan; fijan el formato del pack byte a byte e incluyen un catálogo al que se le cambian los hashes |

La alineación se midió sobre el PCM del pack: fuerza de ataque del audio en los instantes de las notas, para desfases de -400 a +400 ms. El máximo queda 3,9 veces por encima de la media de la pista; la mediana de los demás desfases es 1,06.

## 9. Port directo: cuánto código se recupera de IL2CPP

Medido el 2026-12-24 sobre la copia instalada y solo en lectura. Aquí van cuentas, no código.

Motivo: existen ports directos a Xbox 360 de juegos de Unity que ejecutan el código original del juego. El de referencia es [cuphead360](https://github.com/dougieprishpreed/cuphead360): toma los ensamblados .NET de la copia del usuario (`Assembly-CSharp.dll`), reescribe el motor de Unity en C# y lo compila todo a nativo con NativeAOT-LLVM, WebAssembly, w2c2 y xsdk. Ese método necesita el código del juego en IL. Esta copia es IL2CPP y no lo trae, así que la pregunta es cuánto se puede reconstruir.

Herramienta: Cpp2IL `2022.1.0-pre-release.21` (versión oficial de su repositorio, SHA-256 `663fb432…e04c`).

| Qué | Resultado |
|---|---|
| Metadatos (`global-metadata.dat`, versión 24.5) | se leen enteros, sin cifrado ni ofuscación: 127 ensamblados, 132 602 métodos con nombre, tipo y firma |
| Métodos con código nativo localizado en `GameAssembly.dll` | 128 053 (96,6 %); el resto son abstractos o de interfaz |
| IL recuperado (`--output-as dll_il_recovery`) | **0 de 118 838** cuerpos: todos salen como `throw null`. En esta versión ese formato es un relleno (ver secciones 10 y 11) |
| Volcado intermedio (`--output-as isil`) | 7 134 425 instrucciones x86 llevadas a ISIL; 14 781 sin traducir (0,2 %), repartidas en 8 556 métodos (6,7 %) |

Reparto del código nativo:

| Grupo | Ensamblados | Métodos | Instrucciones x86 |
|---|---|---|---|
| Juego (`Assembly-CSharp` y `-firstpass`) | 2 | 32 288 | 1 664 078 |
| Parte gestionada de Unity (`UnityEngine.*`, `Unity.*`) | 43 | 19 586 | 890 372 |
| Biblioteca de .NET | 14 | 34 533 | 2 098 700 |
| Bibliotecas de terceros | 54 | 46 195 | 2 481 275 |

Entre las de terceros hay entrada de mandos, serialización, animación esquelética, interpolaciones, un navegador embebido, redes, analítica y las API de las tiendas.

Qué significa:

- **El camino de cuphead360 no tiene entrada con esta versión de la herramienta.** La versión publicada no da ni un método en IL; la rama de desarrollo sí genera IL, pero medida sobre esta copia no da código que se pueda compilar (sección 11). ISIL no lo sustituye: es una traducción instrucción a instrucción del x86, con registros y pila, no código .NET con tipos que NativeAOT pueda compilar. El autor de Cpp2IL describe el IL recuperado como desordenado y la rama como trabajo en curso.
- **Lo que queda es recompilar el código máquina**: traducir 7,1 millones de instrucciones x86-64 a PowerPC, con el runtime de IL2CPP dentro. Hay que resolver el orden de bytes en cada acceso a memoria (el código es little-endian y la consola big-endian) y meterlo en 512 MB. `GameAssembly.dll` ocupa 67,7 MB solo de entrada; cuphead360 necesitó paginar el código con un juego mucho menor.
- **Y falta el motor nativo**: `UnityPlayer.dll` (26,2 MB, sin símbolos) no se porta. Habría que reescribir cada función del motor a la que llama el código, para Unity 2019.4. Son entre 1 153 y 2 380 puntos de entrada (sección 10).
- No se midió nada en ejecución: solo análisis estático.

Conclusión: con las herramientas de hoy, el port directo de esta copia no es un trabajo de adaptación como el de cuphead360, sino un proyecto de recompilación estática más la reescritura del motor. Cambiaría si Cpp2IL llegara a producir IL compilable, o si existiera una compilación del juego con Mono. La rama de desarrollo de Cpp2IL todavía no lo produce (sección 11).

## 10. Port directo: vías y tamaño medido

Investigado el 2026-12-24 con cinco líneas en paralelo, cada una revisada por un segundo lector. Las mediciones locales son de solo lectura sobre la copia instalada; aquí van cuentas y nombres de API de Unity, nada del juego.

### De dónde puede salir el código

| Vía | Estado | Qué falta para decidir |
|---|---|---|
| Compilación antigua del juego con Mono | existió en Steam: la actualización del 17 de diciembre de 2021 usaba Unity 2019.4 con la carpeta `Managed`; el paso a IL2CPP fue entre el 20 de diciembre de 2021 y el 18 de enero de 2022 (fuentes: repositorios de mods de la época) | que Steam siga entregando a la cuenta dueña esa compilación. No hay rama pública antigua: la caché local de Steam solo lista `public`. Queda pedir el manifiesto antiguo desde la consola del cliente de Steam, y solo el dueño puede ver si sigue disponible |
| IL recuperado de IL2CPP | la versión publicada de Cpp2IL (`.21`) es un relleno. La rama de desarrollo genera IL desde el 2026-06-07 | medida en la sección 11: el 45,8 % de los cuerpos del juego sale sin avisos de la herramienta, y es el 6,4 % del código. No hay regiones `try/catch/finally`, llamadas virtuales ni conversiones de tipo. No sirve como fuente de código a corto plazo |
| Recompilar el x86-64 a PowerPC | sin precedente. El único port por recompilación estática encontrado (isaac360) parte de un ejecutable x86 de 32 bits sin runtime gestionado | arrastra la biblioteca de .NET, el recolector y el runtime de IL2CPP, con punteros de 64 bits sobre una consola de 32 |

La compilación Mono daría un port fiel de la versión de diciembre de 2021, no de la actual: faltan cinco años de contenido, y su código no se puede combinar con los datos de hoy. Para la actual hay otra vía, que se encontró después: la compilación para macOS (sección 14).

### Cómo están hechos los ports existentes

- cuphead360, clover360 y spire360 parten de ensamblados con IL. Ninguno parte de IL2CPP. No se encontró ningún port casero a Xbox 360 de un juego IL2CPP.
- cuphead360 sustituye solo la frontera nativa del motor: el C# de `UnityEngine*.dll`, la interfaz y el texto corren como IL del propio juego. Su motor son 39 archivos y 19 823 líneas de C# para Unity 2017.4, sin Spine ni Addressables. clover360 necesitó 2,5 veces más para Unity 6.
- Cifras de su autor: XEX de unos 100 MB con 57 MB de código, unos 220 MB de memoria del juego en un nivel, 256 MB de presupuesto de texturas, paginación de código por cobertura, y niveles bloqueados a 30 fotogramas por segundo.
- Licencias: xsdk, vulkan4xenon, w2c2, NativeAOT-LLVM y todo spire360 son MIT. cuphead360, clover360 e isaac360 no traen licencia: se pueden leer, no copiar.

### Cuánto motor usa el código

Leído del binario: el patrón con que IL2CPP resuelve por nombre cada llamada interna del motor.

| Qué | Cuenta |
|---|---|
| Llamadas internas distintas al motor | 2 380, de 186 clases y 30 módulos |
| Alcanzadas por llamada directa desde el código del juego | 770 |
| Sumando bibliotecas de terceros | 979 |
| Sumando los paquetes gestionados de Unity | 1 153 |
| Las mismas tres sin Android, realidad virtual, cámara web, IMGUI ni red | 618, 799 y 954 |
| Métodos P/Invoke | 6 036; 5 695 son de tiendas |
| Clases `MonoBehaviour` del juego | 1 011 |
| Corrutinas, máquinas `async`, lambdas | 148, 91 y 1 756 |
| Código ejecutable de `GameAssembly.dll` | 44,6 MB |

Son alcance estático, no uso: el análisis no ve las llamadas virtuales, por interfaz ni por delegado, y parte de todo el código del juego, vivo o muerto. Lo que toca una partida no está medido. Tampoco miden el trabajo: detrás de unas pocas funciones de `Animator`, `ParticleSystem`, `Canvas` o `AudioSource` hay subsistemas enteros que el motor ejecuta sin que el código los llame. `UnityPlayer.dll` ofrece 7 731 nombres y este build pide 2 372. Las clases con más llamadas son `Camera` (159), `Animator` (144), `Mesh` (80), `AudioSource` (70), `Material` (69) y `Shader` (55). De 54 bibliotecas de terceros, 25 (11 394 métodos) no reciben ninguna llamada directa del juego.

### Qué piden los datos

Recorridos los 5 267 bundles y los 8 archivos de datos: 320 258 objetos de 69 clases, sin errores.

| Qué | Cuenta |
|---|---|
| `MonoBehaviour` | 78 283; el 52 % son de la interfaz de Unity (`UnityEngine.UI`) |
| `RectTransform`, `CanvasRenderer`, `Canvas` | 38 718, 31 175 y 1 233 |
| Textos con fuente dinámica (`UI.Text`) | 12 484, con 150,7 MB de fuentes; solo 386 de TextMeshPro |
| Componentes de Spine | 7 601 |
| `SpriteRenderer`, `ParticleSystem`, `Animator` | 16 788, 3 406 y 3 012 |
| Shaders con algún material | 58 nombres; solo vienen compilados para D3D11 |
| Texturas | 7 418, 5 464 MB en GPU; BC7 y RGBA32 suman 5 086 MB |
| Audio | 3 022 clips, 2 664 MB, casi todo Vorbis |
| Sin uso en los datos | vídeo, Timeline, física 2D, Tilemap, `SpriteAtlas`, `LineRenderer` |

**Corregido en la sección 13:** estas cuentas de memoria sumaban la precarga de otras escenas. Memoria de una partida, deducida por referencias entre objetos: 414 MB de texturas tal cual (mediana), más fuentes, efectos y canción: unos 485 a 505 MB antes de código, contra 472 MB libres medidos en la consola. Recomprimido a un byte por píxel quedan unos 320 a 340 MB. No se midió la memoria real del juego en PC.

### Puertas de decisión

1. Comprobar si Steam aún entrega la compilación de diciembre de 2021. **Resultado (sección 13): pasa.** Steam la entregó completa y trae el IL real. Si sí, la vía es la de cuphead360 con un motor nuevo para Unity 2019.4, y el resultado es la versión de 2021.
2. Medir la rama de desarrollo de Cpp2IL sobre los dos ensamblados del juego (32 288 métodos): cuerpos reales, métodos con diagnóstico y métodos que pasan un verificador de IL. Con menos de la mitad limpios, esa vía no sirve a corto plazo. **Resultado (sección 11): no pasa.** Salen sin avisos 11 229 de 24 531 cuerpos (45,8 %), que son el 6,4 % del IL, y un verificador acepta 7 799 (2,6 % del IL).
3. Si las dos fallan, queda la recompilación estática, que no tiene precedente.

En las tres hay que escribir el motor (entre 1 153 y 2 380 puntos de entrada, la interfaz, el texto, las partículas, el animador y 58 shaders) y recomprimir las texturas para que quepan.

## 11. Port directo: el IL que recupera la rama de desarrollo de Cpp2IL

Medido el 2026-12-24 sobre la copia instalada y solo en lectura. Seis líneas de medición independientes; cada cifra la repitió un segundo lector con un programa distinto. Aquí van cuentas, nombres de instrucciones y mensajes de la herramienta, nada del juego.

Herramienta: Cpp2IL `2022.1.0-development.1790` (commit `5dceb92` de la rama `development`, compilación del CI de su repositorio, SHA-256 `16f24f71…3081`), con `--output-as dll_il_recovery`. Tarda 33 s y da 127 ensamblados. Dos ejecuciones dan los mismos cuerpos; los archivos solo difieren en el identificador de módulo. Ninguno de los seis procesadores de la herramienta sube las cifras de abajo.

### Qué sale del código del juego

Los dos ensamblados del juego suman 32 288 métodos.

| Qué | Métodos | Bytes de IL |
|---|---|---|
| Sin cuerpo: abstractos, delegados y 4 749 declaraciones P/Invoke | 7 185 | |
| Cuerpo vacío o de una instrucción | 571 | |
| Análisis fallido | 1 | |
| Cuerpo real | 24 531 | 8 086 404 |
| Cuerpo real con algún aviso de la herramienta | 13 302 (54,2 %) | 7 572 017 (93,6 %) |
| Cuerpo real sin ningún aviso | 11 229 (45,8 %) | 514 387 (6,4 %) |
| Sin aviso y aceptado por un verificador de IL | 7 799 (31,8 %) | 206 795 (2,6 %) |

Los cuerpos sin aviso son los pequeños: su mediana es de 6 instrucciones, 7 814 tienen 10 o menos y solo 467 pasan de 50. De los 297 `MoveNext` (corrutinas y máquinas `async`), 30 salen sin aviso y el verificador no acepta ninguno.

Un aviso es una llamada que la herramienta deja en el cuerpo donde no supo traducir. Hay 73 493:

| Aviso | Apariciones | Qué queda en el IL |
|---|---|---|
| `Unmanaged memory load` | 46 822 | un puntero nulo en lugar del valor leído; el código sigue calculando con él |
| `Method not found` | 15 066 | la llamada desaparece |
| `Indirect call` | 6 252 | la llamada desaparece. Así acaban las llamadas virtuales y de interfaz |
| Avisos de análisis, puestos tras la última instrucción | 3 970 | nada |
| Otros | 1 383 | el efecto de la instrucción se pierde |

Una primera cuenta dio 12 130 cuerpos sin aviso. Sobraban 901: solo miraba el código alcanzable, y los avisos de análisis van después del último `ret`.

### Lo que falta aunque no haya aviso

- **Excepciones.** Ningún cuerpo trae regiones `try/catch/finally`. Las tablas de desenrollado del binario dicen que 1 265 métodos del juego las tenían (cuenta `using`, `lock`, `foreach` y `async`); la señal acierta entre el 97 y el 99 % en bibliotecas de control. Ninguno de esos 1 265 está entre los 11 229 sin aviso. La herramienta no tiene cómo representarlas y la petición lleva abierta desde 2021.
- **Despacho virtual.** Hay 579 `callvirt` y todos van a `Object.GetType`. En C# compilado, entre el 8 y el 20 % de las llamadas son virtuales o de interfaz. Un método con una llamada virtual nunca sale sin aviso.
- **Conversiones y direcciones.** Cero apariciones de `castclass`, `isinst`, `unbox`, `ldflda`, `constrained.`, `initobj`, `switch` y `dup`.
- **Cabeceras.** 24 150 cuerpos declaran una pila máxima de 0. Con eso ningún runtime los ejecuta: una prueba sintética falla igual en .NET 10, .NET Framework 4.8 y Mono. Se repara reescribiendo la cabecera.
- **Fidelidad.** Sin aviso no significa fiel. Newtonsoft.Json está entre las bibliotecas del juego y existe su compilación oficial (versión 13 frente a la 12 recuperada). En 731 métodos sin aviso emparejados faltan 131 de las 147 escrituras en campos de tipo referencia, y el 10 % de los métodos tiene menos llamadas que el original. El código del juego muestra la misma huella: el 6,6 % de sus escrituras de campo en métodos sin aviso son a referencias, contra cerca del 30 % en C# compilado. La causa no se determinó.

### Verificador

PEVerify, sobre la salida tal cual, rechaza casi todo con dos mensajes. Los dos son defectos de escritura de la herramienta y no del código: el tipo auxiliar de los avisos se emite sin tipo base, y la pila máxima es 0. Por lo demás la estructura es correcta: de 420 513 referencias a tipos, métodos y campos no queda ninguna sin resolver contra los ensamblados recuperados, y no hay índices de variable ni de argumento fuera de rango.

Con los dos defectos reparados en una copia, sin tocar ninguna instrucción, el verificador acepta 7 799 de los 11 229 cuerpos sin aviso. El 53,5 % son tres formas: leer un campo y devolverlo, escribir un campo y volver, o llamar y volver. Con más de 20 instrucciones quedan 562 cuerpos, el 1,08 % del IL.

Límites: PEVerify resuelve la biblioteca base con la de .NET Framework y no con la recuperada, así que parte de los 3 430 rechazos puede ser del entorno. Y que un cuerpo se verifique no dice que haga lo mismo que el original.

### Cuánto subiría arreglando la herramienta

Simulación contable: supone que resolver un punto no destapa otros.

| Si la herramienta resolviera | Cuerpos sin aviso |
|---|---|
| lo de hoy | 11 229 (45,8 %) |
| además todas las llamadas no encontradas | 12 136 (49,5 %) |
| además las lecturas de memoria | 17 874 (72,9 %) |
| además las llamadas indirectas | 20 011 (81,6 %) |

Los avisos se concentran. Las llamadas no encontradas van a 368 direcciones, y las 10 más frecuentes cubren el 67,5 %; dos tercios son funciones del runtime de IL2CPP que la herramienta no reconoce. El 47 % de las lecturas de memoria son un solo patrón, la comprobación de constructor estático de una clase, y el 72 % de las llamadas indirectas son llamadas por tabla virtual. Las dos cosas apuntan a que los desplazamientos de la estructura de clase que la herramienta lleva fijos no son los de los metadatos 24.5. Es una deducción por los desplazamientos observados; no se comprobó contra las cabeceras de IL2CPP.

Aun con todo eso resuelto seguirían faltando las excepciones, las conversiones y la fidelidad.

Los autores describen la herramienta como trabajo en curso y esta salida como código desordenado para leer en un decompilador. No se encontró ninguna afirmación de que esté pensada para ejecutarse o recompilarse.

### Conclusión

La segunda puerta de la sección 10 no pasa. Sale sin aviso menos de la mitad de los cuerpos, y esa mitad es el código trivial: el 6,4 % del IL, o el 2,6 % si se exige que un verificador lo acepte. No se recupera ningún método con `try`, con llamadas virtuales ni con conversiones de tipo. Hoy es una ayuda para leer el binario, no una fuente de código para un port. Llevarla a serlo es desarrollar el decompilador, un proyecto aparte y sin garantía.

Sin hacer:

- No se ejecutó ningún cuerpo recuperado.
- No se verificó contra la biblioteca base recuperada; hace falta otro verificador.
- No hay verdad de terreno del código del juego: la única comparación método a método es la de Newtonsoft.Json, con versiones distintas.
- No se identificaron por nombre las funciones del runtime que la herramienta no reconoce.

Con Unity 2019.4.41f1 instalado se podrían cerrar tres de estos puntos: compilar con el mismo IL2CPP un proyecto de C# conocido y comparar lo recuperado con su IL original, comprobar los desplazamientos contra las cabeceras del runtime, y tomar de la instalación el IL real de la parte gestionada de Unity y de .NET (54 119 métodos que no habría que recuperar).

## 12. Port directo: lo que da la instalación de Unity 2019.4.41f1

Medido el 2026-12-24 con el editor instalado (versión `2019.4.41f1_fb553f8fdd6c`, 4,41 GB, con el módulo IL2CPP de Windows). El editor no se abrió: todo lo que sigue usa sus archivos y sus herramientas de línea de órdenes. Cada cifra la repitió un segundo lector con otro programa. Nada de la instalación entra en el repositorio.

### El motor del juego es el de la instalación

- `UnityPlayer.dll` (26 194 352 bytes), `UnityCrashHandler64.exe` y `unity default resources` del juego son idénticos por SHA-256 a los de la variante `win64_nondevelopment_il2cpp`. El lanzador solo difiere en la sección de recursos (icono y versión).
- La instalación trae el PDB del reproductor y casa con el del juego (mismo GUID y edad). Es un PDB recortado: 107 304 símbolos públicos, sin tipos ni líneas.
- Los módulos de `UnityEngine` del reproductor declaran 7 733 llamadas internas, y los 7 733 símbolos de enlace del PDB se emparejan con ellas uno a uno. En el juego sobreviven al recorte 2 379, de 185 clases y 29 módulos; las tres mediciones independientes dan esa cifra, así que la de 2 380 de la sección 10 sobraba en uno. Todas tienen símbolo con nombre en el PDB. Las de .NET que implementa el runtime son 434.

| Módulo | Llamadas internas en la instalación | Supervivientes en el juego |
|---|---|---|
| `UnityEngine.CoreModule` | 2 764 | 1 354 |
| `UnityEngine.AnimationModule` | 644 | 237 |
| `UnityEngine.IMGUIModule` | 207 | 136 |
| `UnityEngine.ParticleSystemModule` | 782 | 133 |
| `UnityEngine.AudioModule` | 297 | 110 |
| `UnityEngine.UIModule` | 85 | 85 |
| `UnityEngine.AndroidJNIModule` | 154 | 75 |
| `UnityEngine.InputLegacyModule` | 71 | 38 |
| `UnityEngine.UnityWebRequestModule` | 60 | 36 |
| `UnityEngine.PhysicsModule` | 352 | 32 |
| Otros 19 módulos | | 143 |

Los supervivientes son una cota superior estática: no dicen qué llamadas se ejecutan en una partida.

### IL real de Unity y de .NET

De los 127 ensamblados recuperados, 58 están en la instalación con IL real. Por método, de 132 602:

| Grupo | Métodos | Con IL real en la instalación |
|---|---|---|
| Unity y .NET | 54 119 | 42 047; otros 5 121 no llevan IL por naturaleza (abstractos, delegados, llamadas internas) y 6 946 solo vienen como código fuente C# |
| Propios del juego (15 ensamblados) | 37 566 | 0 |
| Terceros (38 ensamblados ausentes) | 34 104 | 0 |
| Terceros presentes (4 ensamblados) | 6 813 | 6 560 |

- El perfil que casa es `unityaot` para .NET y `Variations\il2cpp\Managed` para `UnityEngine`: los 36 módulos casan 7 864 de 7 864 métodos y `mscorlib` 13 292 de 13 294. En los 48 ensamblados de confianza alta, los 23 315 campos de los tipos recuperados están en el real y en el mismo orden.
- Solo en fuente y en otra versión: `Unity.InputSystem` (el juego usa la 1.2.0; la instalación trae 1.0.2 y 1.3.0), `Unity.Addressables` y `Unity.ResourceManager`.
- `UnityEngine.UI`, `Unity.TextMeshPro` y los dos ensamblados de URP vienen compilados para el editor en las plantillas de proyecto, y no son la compilación del juego: URP es de otra versión de paquete.
- Con identidad fiable quedan 42 994 pares de método recuperado y método real.

La frase final de la sección 11 queda corregida así: de los 54 119 métodos de Unity y .NET, la instalación da el IL de 42 047, que es el 86,2 % de los que lo necesitan.

### Fidelidad de Cpp2IL contra original exacto

`dll_il_recovery` no analiza los módulos de Unity ni de .NET: los rellena desde los metadatos. Para medir se pasó una copia de la herramienta sin ese filtro (cinco operandos cambiados), que en los tres ensamblados ya analizados da el mismo IL que la original.

De 44 370 pares, 15 832 (35,7 %) salen sin aviso; contienen el 11,7 % de las instrucciones originales y su mediana es de 5 instrucciones.

| Tamaño del original | Métodos sin aviso | Conservan todas las llamadas | Todas las escrituras de campo | Ambas |
|---|---|---|---|---|
| Todos | 15 832 | 78,7 % | 88,5 % | 68,8 % |
| Hasta 10 instrucciones | 12 826 | 82,8 % | 90,6 % | 74,1 % |
| 11 a 50 | 2 801 | 62,5 % | 79,7 % | 46,8 % |
| Más de 50 | 205 | 41,0 % | 81,0 % | 32,7 % |

- **Escrituras en campos de referencia.** Se conservan 420 de 2 768 (15,2 %), frente a 3 280 de 3 933 en campos de tipo valor. La causa está demostrada para la mayoría: el juego se compiló con recolector incremental (`gc-max-time-slice=3` en su `boot.config`), que añade una barrera de escritura. El compilador escribe entonces por puntero (`lea`, `mov [registro]`, llamada a la barrera) y la herramienta solo emite `stfld` cuando ve `[objeto+desplazamiento]`. Con un ensamblado de prueba propio, sin barreras se recuperan 33 de 33 escrituras de referencia y con barreras 3 de 33. En todo el binario hay 78 717 llamadas a la barrera, 53 619 de ellas fuera de la muestra. Queda sin explicar el 16,5 % de las escrituras perdidas.
- **Excepciones, despacho y conversiones.** En toda la muestra recuperada hay 0 regiones de excepción, 0 `castclass`, 0 `isinst` y 0 `unbox`. De los métodos originales con `try` sale sin aviso 1 de 2 253; con llamadas virtuales, 6 de 8 352; con llamadas de interfaz, 0 de 1 915.
- **Diferencias que no son error.** El compilador de C++ expande llamadas en línea: el 75,3 % de las llamadas que faltan va a métodos de 10 instrucciones o menos.

Con un ensamblado de prueba propio de 131 métodos, compilado con el mismo IL2CPP y las opciones del juego: 67 correctos por lectura, 41 con aviso, 20 erróneos sin aviso y 3 sin cuerpo. Ejecutando cada método recuperado contra el original con 8 juegos de entradas, se comportan igual 63 de 128 (49,2 %). Fallan en silencio los structs devueltos o construidos, el boxing de argumentos, los iteradores y las capturas de lambda. Además el IL recuperado accede a miembros privados de otras clases cuando el compilador insertó la llamada en línea, así que un runtime con comprobación de acceso lo rechaza.

### Desplazamientos de `Il2CppClass`

La inferencia de la sección 11 se confirma a medias. Con las cabeceras reales compiladas con MSVC x64, y contrastadas con 37 lectores de campo que exporta `GameAssembly.dll`:

- Cpp2IL lleva dos constantes equivocadas para esta versión: la tabla virtual (usa 0x138; es 0x130) y el byte del indicador de clase inicializada (usa 0x132; es 0x12E).
- Las 22 057 lecturas en +0x12F no son un desplazamiento equivocado: son `has_cctor`, la primera mitad de la comprobación de constructor estático de esta versión, para la que la herramienta no tiene patrón.

Con las dos constantes corregidas en una copia (medido, no estimado): avisos 73 493 a 67 516, cuerpos sin aviso 11 229 (45,8 %) a 11 787 (48,0 %), IL sin aviso 6,4 % a 7,4 %. El despacho virtual no vuelve: las llamadas resueltas se emiten como llamada directa al método del tipo estático, no como `callvirt`, y 23 cuerpos sin aviso llaman a un método abstracto. Añadir el patrón de `has_cctor` llevaría la cuenta a unos 15 775 (64,3 %); esto último es estimación. La subversión 24.5 no está declarada en ningún archivo: es la etiqueta que la herramienta asigna por versión de Unity; el archivo de metadatos dice 24.

Esta medición deja abierta una vía para probar cambios en la herramienta sin recompilarla: sus ensamblados, sacados del ejecutable, corren con el runtime de .NET instalado y dan la misma salida (132 602 de 132 602 cuerpos).

### `il2cpp.exe` sin el editor

El compilador IL2CPP de la instalación funciona por línea de órdenes, sin abrir el editor y sin pedir licencia.

- Pasa un ensamblado propio más `mscorlib` a C++ en 12,2 s (89 archivos, 164 MB).
- Con las opciones del editor para Windows x64 produce `GameAssembly.dll` y `global-metadata.dat` en 64,7 s. Los metadatos son de la misma versión que los del juego y el binario tiene las mismas 240 exportaciones. `UnityLinker.exe` también corre solo.
- Genera solo C++ si no se le pide compilar. Declara 16 plataformas y 5 arquitecturas; ninguna es PowerPC.
- El C++ generado no usa C++11, pero incluye las cabeceras de libil2cpp, que sí lo piden. Usa excepciones de C++ (1 895 `try` en `mscorlib`), `alloca` y `goto`.
- libil2cpp (888 archivos, 133 022 líneas, con bdwgc y xxHash) fija el orden de bytes a little-endian sin condición; solo 6 archivos lo consultan y el cargador de metadatos no. Trae capas de sistema para Windows, Posix y otras, ninguna para Xbox 360. Contempla 32 bits.
- La compilación completa lanza la telemetría de MSVC (`vctip.exe`), que abre una conexión de red. Generar solo C++ no lanza el compilador.

El binario generado no se cargó en ningún reproductor: solo consta que compila, enlaza y que Cpp2IL lo lee.

### Otros

- Sombreadores integrados: la instalación solo trae `CGIncludes` (51 archivos). Los integrados vienen compilados; los de los paquetes sí traen fuente (URP 7.7.1, 43).
- La instalación trae el código C# de los paquetes `ugui` y TextMeshPro.

### Qué cambia

- La parte gestionada de Unity y de .NET deja de ser un problema de recuperación: su IL real está en la instalación y el mismo compilador que usó el juego la pasa a C++.
- El código propio del juego y el de 38 bibliotecas de terceros (71 670 métodos) sigue sin fuente en esta versión del juego; la de diciembre de 2021 sí la da (sección 13). Arreglar la herramienta sube el recuento sin aviso, pero no la fidelidad: lo que sale sin aviso se comporta como el original en la mitad de los casos medidos.
- La frontera con el motor queda delimitada: 2 379 llamadas internas, todas con nombre.

Sin hacer:

- No se compiló nada para PowerPC ni con el toolchain de la consola.
- No se midió nada del código propio del juego contra un original, porque no lo hay.
- No se probó otra versión del compilador de C++; el juego se enlazó con MSVC 14.38 y estas pruebas, con 14.51.
- No se recompiló Cpp2IL con el generador corregido para la barrera de escritura.

## 13. Port directo: la compilación de 2021 con Mono arranca en Xenia y en la consola

Hecho el 2026-12-25. La copia, el C++ generado y los programas no se publican; las herramientas, sí: [PORT_BUILD.md](PORT_BUILD.md).

### La copia

- Compilación del 17 de diciembre de 2021: 2 922 archivos y 1 898 697 019 bytes, con Unity 2019.4.32f1. La actualización del 24 de diciembre pasó a IL2CPP. Lo entrega el propio cliente de Steam a la cuenta dueña del juego.
- Los dos ensamblados del juego tienen 16 913 métodos con cuerpo real y 1 139 544 bytes de IL. En las 140 bibliotecas son 163 346 cuerpos; todos se decodifican y su pila cuadra.
- Código y datos tienen que salir de esta misma copia. No se mezclan con los de la versión instalada, y el contenido es el de diciembre de 2021.

### De IL a PowerPC

| Paso | Resultado |
|---|---|
| `UnityLinker` e `il2cpp.exe`, sin abrir el editor | 595 archivos, 1 GB de C++, 0 errores, unos 130 s |
| C++ del juego con el GCC de xsdk, `-Os` | 571 de 571 archivos, unos 10 minutos con 4 procesos |
| Runtime `libil2cpp` con parches | 461 de 461 archivos |
| Enlace | 0 símbolos sin definir; 45,1 MB de código, 9,4 MB de tablas de excepciones, XEX de 64,6 MB |

- Un archivo hace fallar por dentro a GCC 15.3 (lectura de 8 bytes alineada a 4). Compila con `-mstrict-align`.
- 104 funciones de gRPC, que es red, se sustituyen por funciones que anotan el uso y devuelven 0.
- La conversión lleva `--enable-divide-by-zero-check`: PowerPC no avisa al dividir por cero, y sin esa opción el resultado era 0 en vez de la excepción.

### Diferencias por el orden de bytes

- `global-metadata.dat` se convierte en el PC. La anchura de los 370 bloques de datos en línea sale del IL; el único que no se resolvía solo son 12 bytes que se leen como tres enteros.
- Tres tablas de `CharUnicodeInfo` mezclan anchuras y se convierten aparte.
- `Monitor` guardaba el hilo dueño en 64 bits y lo escribía como puntero de 32. Fallaban todos los `lock` que se soltaban. Corregido.
- `Decimal.GetHashCode` enmascaraba la mitad equivocada del número. Corregido; no se ha ejecutado aún en esta cadena.

### Qué corre en Xenia

El programa de arranque inicia el runtime con los metadatos del juego y pasa 6 de 6 comprobaciones:

- Prepara los 16 708 tipos de 103 ensamblados, con 117 844 métodos.
- `Newtonsoft.Json`, tal como la lleva el juego, lee y vuelve a escribir un JSON sin diferencias.
- Terminan 231 de los 235 constructores estáticos del juego. De los otros 4, dos piden `rail_api64`, una biblioteca de Windows de otra tienda; los otros dos dan `ApplicationException` y `NullReferenceException` y están sin investigar.
- Para eso bastaron tres funciones nativas de Unity: `Shader.PropertyToID`, `Application.streamingAssetsPath` y el registro de mensajes.
- Con 4 hilos reservando memoria y recolectando a la vez se pierden 0 de 5 120 cadenas.

El juego **no** arranca todavía como juego: no carga escenas, no dibuja y no suena.

### Qué corre en la consola

El mismo programa corrió el 2026-12-25 en una consola con RGH, lanzado desde Aurora y desde una memoria USB. Seis pasadas sin congelarse, según quien lo ejecutó. De la primera y la sexta hay registro: 6 de 6 comprobaciones y `exit: status 0`, con tiempos casi iguales (`il2cpp_init` 1,876 y 1,874 s). La tabla es de la primera. La pantalla queda en negro porque el programa no abre el vídeo.

| Qué | Consola | Xenia |
|---|---|---|
| `il2cpp_init`, con la lectura de los metadatos | 1,88 s | 0,47 s |
| Preparar los 16 708 tipos | 1,63 s | 0,60 s |
| 235 constructores estáticos del juego | 0,19 s | 0,22 s |
| Una recolección con 1 MiB en uso | 6,6 ms | 4,8 ms |
| Memoria de `malloc` al final | 22 470 KiB | 22 469 KiB |
| Cadenas perdidas con 4 hilos | 0 de 5 120 | 0 de 5 120 |

Terminan los mismos 231 constructores y fallan los mismos 4, con las mismas excepciones. La recolección de 6,6 ms es con el montón casi vacío: con el juego cargado tardará más y habrá que medirla contra los 16,7 ms de un fotograma.

### Defecto abierto

El recolector detiene a los demás hilos con `NtSuspendThread`. En Xenia, una de cuatro pasadas seguidas se quedó congelada. La sospecha es que el emulador se bloquea si el hilo detenido estaba dentro de una llamada al kernel: se congelaba siempre al detener al hilo principal durante `pthread_create`, y dejó de ser constante al evitarlo. No está demostrado. En la consola no apareció en seis pasadas; las dos con registro suman 765 detenciones de hilo y 0 errores. Apunta a que es cosa del emulador, pero no lo prueba: un fallo que saliera una de cada cuatro veces pasaría inadvertido en seis pasadas el 18 % de las veces. Tampoco se leen los registros de los hilos detenidos.

### Memoria

La verificación encontró un error en las cuentas anteriores: sumaban a cada escena la precarga de otras escenas. Corregido, y medido en las dos versiones con el mismo programa:

| Escena más cargada | Versión instalada | Diciembre de 2021 |
|---|---|---|
| Texturas en formato de PC | 346,2 MiB | 116,6 MiB |
| Fuentes incrustadas | 79,4 MiB | 28,7 MiB |

En la versión de 2021 se midieron así 8 de las 10 escenas; las otras dos, con el método que cuenta de más, no pasan de 11,9 MiB. El programa enlazado ocupa 71,5 MiB, los metadatos 15,6 y las estructuras del runtime con todos los tipos preparados 22. No está medido cuántas escenas conviven ni lo que ocuparán el motor y los objetos.

### Cuánto motor falta

En la versión instalada, 1 180 de las 2 379 funciones nativas se alcanzan por llamadas directas; sin lo que no aplica a la consola quedan 1 031, y sin IMGUI, 918. Es alcance estático, no uso. El juego no usa URP: el recorte, el orden y el dibujo de cada fotograma los hacía el motor nativo y hay que escribirlos. La interfaz, TextMeshPro y Spine corren en C#. Falta repetir la cuenta con el IL de 2021.

### Vía elegida

Compilación de 2021, IL a C++ con `il2cpp.exe` y C++ a PowerPC. Recompilar el binario x64 queda descartado: pide de 131 a 235 MiB solo de código y datos, y nadie ha resuelto sus 10 204 funciones con excepciones.

### Qué pasa sin tienda al empezar en la segunda escena

Leído en el IL y en los datos de la compilación de 2021 por dos vías, con un contraste aparte. Nada de esto se ha ejecutado.

- **Contenido de pago.** Con la biblioteca ausente y una partida nueva no se abre ninguna canción de pago: la consulta lanza una excepción antes de escribir nada, y las marcas de compra nacen en falso. De 329 canciones, 268 son de pago.
- **Huecos que hay que cerrar desde la conversión.** Un panel de depuración activo en los datos entrega artículos de pago, y un álbum sin su configuración cuenta como comprado. Se deja inactivo el primero, se exige que estén todas las configuraciones y no se llevan a la consola las cartas ni la música de pago (1 099 bundles, 863 MB).
- **Arranque.** El guardado pide el identificador de Steam para dar nombre a su archivo. La excepción se traga en silencio y los datos no se cargan, así que el gestor principal se corta al principio y el botón de entrada no hace nada. El juego ya trae la rama sin ese sincronizador.
- **Jugar.** El botón de una canción consulta un DLC antes de mirar cuál es, sin capturar la excepción: sin biblioteca no se abre ninguna canción, tampoco las gratuitas.
- **Plataforma.** Con el valor de Xbox 360 en `Application.platform` el juego no crea mando.

## 14. Port directo: la 6.10 para macOS también es de Mono

Hecho del 2026-12-29 al 2026-12-30. Todo lo que aquí corre, corre en Xenia: nada de esta versión se ha ejecutado en una consola.

### La copia

- En Windows el juego pasó a IL2CPP en diciembre de 2021 (sección 10). La compilación para macOS no: la 6.10.0 trae la carpeta `Managed` con los ensamblados de C#, sin cifrar. No hace falta recuperar código.
- Son 5 635 archivos y 4 919 853 508 bytes, de Unity 2019.4.41f1, la misma versión del editor que ya usaban las herramientas. La entrega el cliente de Steam a la cuenta dueña del juego, como la de 2021.
- Sus sombreadores son de Metal. Los de Direct3D 11 se toman de la copia de Windows instalada, que era la 6.9.0. Se comparan propiedades, pases, estado, variantes, constantes y texturas, y coinciden en todos; solo falta uno que Unity pone únicamente en macOS.

### Qué cambia respecto a la de 2021

| | 2021 | 6.10 |
|---|---|---|
| Archivos `.cpp` generados, con los recortes de hoy | 476 | 585 |
| `default.xex` | 70,4 MB | 90,3 MB |
| Carpeta para la consola | 0,8 GB | 1,84 GB |
| Canciones gratuitas | 61 | 74 |

Los cambios al código se vuelven a hacer para cada compilación, porque guardan posiciones y huellas. Dos de los de 2021 sobran en la 6.10, y hay seis nuevos: sin Steam, sin apagar el recolector, sin archivos de registro, plataforma de la biblioteca de mandos, elegir portada en las pruebas y esperas de red.

### Memoria

Al principio cada canción dejaba unos 3 MB que no volvían, y la memoria se agotaba tras unas trece. Eran cuatro causas: paneles destruidos que seguían apuntados a los gestores de sucesos del juego, esperas por datos de red que no llegan, recursos pedidos varias veces y devueltos una, y entradas muertas en la lista de recursos cargados. Con todas tapadas, tras 16 partidas seguidas con un límite de 360 MiB quedan 47 MB libres; antes quedaban 11. Ese límite se calculó con registros de la consola de la versión de 2021, y falta confirmarlo con esta.

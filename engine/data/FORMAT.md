# Datos de Unity para la consola: formatos `.mub` y `.mue`

El port directo no lee en la consola los archivos de Unity (UnityFS y SerializedFile). El paso `bake` los convierte en el PC a dos formatos propios:

- `d/<X>/<16 cifras hexadecimales>.mub`: un archivo por cada bundle o archivo de datos original.
- `tipos.mue`: la descripción de campos de todos los tipos. Se carga entera al arrancar.
- `indice.json`: qué original (`origen`) dio cada `.mub` (`salida`). Es para el PC; la consola no lo necesita.

Los escribe `tools/port/muse_port/data/` y los lee el motor con `engine/include/mub.h`. `muse_port/data/reader.py` es un lector aparte, hecho solo con este documento, y se usa para comprobar cada archivo recién escrito.

## Por qué no leer los originales

| | Leer UnityFS en la consola | Convertir en el PC (elegido) |
|---|---|---|
| Orden de bytes | invertir cada objeto campo a campo en cada carga | se lee tal cual |
| Descripción de campos | un typetree repetido en cada bundle, y los archivos sueltos no lo traen | un solo archivo, una vez |
| Texturas | BC7, BC6H y RGBA32, que la GPU no lee o no caben | DXT1, DXT5 y formatos de 32, 16 y 8 bits |
| Audio | FSB5, sin las cabeceras de Vorbis | Vorbis con sus cabeceras, o PCM |
| Identidades | las del original | las mismas: nombre de serie, pathID, externos, contenedor y precarga |

El contenido de cada objeto conserva la disposición del original: mismos campos, mismo orden y mismo relleno. Solo cambian el orden de bytes y los campos pesados, que salen a recursos aparte.

## Reglas comunes

- Todo entero y flotante es big-endian. `i64` es con signo.
- Las posiciones son bytes desde el principio del archivo, salvo que se diga otra cosa.
- Una cadena es un `u32`: su posición dentro de la tabla de cadenas del archivo. Es UTF-8 y acaba en un byte 0. La posición 0 es la cadena vacía.
- CRC-32 es el de zlib.
- Lo que un lector no conozca (versión, formato, códec) es un error.

## Nombre del archivo

1. Ruta relativa a la carpeta de datos del juego, con `/` y en minúsculas. Un bundle empieza por `streamingassets/aa/`.
2. FNV-1a de 64 bits de esos bytes UTF-8 (inicio `cbf29ce484222325`, primo `100000001b3`).
3. 16 cifras hexadecimales en minúsculas: `d/<primera cifra>/<16 cifras>.mub`.

Son 20 caracteres, por debajo de los 42 de FATX. El conversor comprueba que no haya dos rutas con el mismo resultado. `AssetBundle.LoadFromFile` obtiene así el archivo sin buscar en un índice.

## `.mub`

Orden: cabecera, tablas, bloques de datos y recursos. Los primeros `tam_meta` bytes contienen la cabecera y todas las tablas, y se leen de una vez. Cada tabla empieza en múltiplo de 8.

### Cabecera (96 bytes)

| Desp. | Tipo | Campo |
|---|---|---|
| 0 | 4 bytes | `MUB1` |
| 4 | u32 | versión: 1 |
| 8 | u32 | tamaño del archivo |
| 12 | u32 | `tam_meta` |
| 16 | u32 | CRC-32 de los primeros `tam_meta` bytes con este campo a 0 |
| 20 | u32 | marcas: 1 viene de un bundle, 2 bundle de escenas |
| 24 | 16 bytes | MD5 del archivo original |
| 40, 44 | u32, u32 | series: posición y cuántas |
| 48, 52 | u32, u32 | bloques |
| 56, 60 | u32, u32 | recursos |
| 64, 68 | u32, u32 | contenedor |
| 72, 76 | u32, u32 | precarga |
| 80, 84 | u32, u32 | cadenas: posición y bytes |
| 88 | cadena | ruta original relativa |
| 92 | u32 | 0 |

### Serie (64 bytes)

Una serie es un SerializedFile. Un archivo suelto tiene una; un bundle de escenas, dos por escena.

| Desp. | Tipo | Campo |
|---|---|---|
| 0 | cadena | nombre: `CAB-…`, `level0`, `resources.assets`… |
| 4 | cadena | el mismo nombre en minúsculas |
| 8 | u32 | marcas: 1 escena, 2 `sharedAssets` |
| 12, 16 | u32, u32 | objetos: posición y cuántos |
| 20, 24 | u32, u32 | tipos |
| 28, 32 | u32, u32 | externos |
| 36, 40 | u32, u32 | primer bloque y cuántos |
| 44 | u32 | bytes de datos ya sueltos |
| 48 | i32 | índice del objeto `AssetBundle` o `ResourceManager`; -1 si no hay |
| 52 | 12 bytes | 0 |

### Objeto (24 bytes), ordenados por pathID ascendente

| Desp. | Tipo | Campo |
|---|---|---|
| 0 | i64 | pathID |
| 8 | u32 | posición dentro de los datos sueltos de la serie, múltiplo de 8 |
| 12 | u32 | tamaño |
| 16 | u16 | índice de tipo |
| 18 | u16 | marcas: 1 tiene recurso |
| 20 | i32 | índice de recurso, o -1 |

### Tipo (56 bytes), en el orden del original

| Desp. | Tipo | Campo |
|---|---|---|
| 0 | i32 | clase de Unity (114 es MonoBehaviour) |
| 4 | u32 | marcas: 1 script ausente en la compilación (el componente cuenta como nulo) |
| 8 | u64 | clave del esquema en `tipos.mue` |
| 16 | 16 bytes | ScriptID de Unity; ceros si no es un script |
| 32 | i64 | pathID del MonoScript |
| 40 | i32 | archivo del MonoScript, como en un PPtr |
| 44, 48, 52 | cadenas | ensamblado (con `.dll`), espacio de nombres y clase |

Los tres nombres permiten pedir la clase a il2cpp sin haber cargado el MonoScript. ScriptID es el MD4 de clase, espacio y ensamblado seguidos, y `m_PropertiesHash` del MonoScript es el hash del tipo.

### Externo (32 bytes)

| Desp. | Tipo | Campo |
|---|---|---|
| 0 | 16 bytes | GUID |
| 16 | i32 | tipo |
| 20 | cadena | ruta original |
| 24 | cadena | última parte de la ruta, en minúsculas |
| 28 | u32 | 0 |

### Resolver un PPtr

En los datos ocupa 12 bytes: `i32 m_FileID` y `i64 m_PathID`.

- pathID 0: nulo.
- `m_FileID` 0: la misma serie. `m_FileID` n: el externo n-1 de la serie.
- Externo `archive:/…`: la serie ya cargada cuyo nombre en minúsculas sea el del desplazamiento 24. Si su bundle no está cargado, la referencia es nula, como en Unity.
- Otro externo: es un archivo suelto. La ruta es la original, cambiando `Library/` por `Resources/`, y el archivo sale de la regla del nombre.

### Bloque (8 bytes) y datos de una serie

`u32` posición y `u32` tamaño en el archivo. El bit 31 del tamaño dice que es un bloque LZ4 estándar, independiente de los demás. Cada bloque da 65 536 bytes, menos el último de cada serie. Para leer un objeto suelto bastan los bloques que lo cubren: `posición >> 16`.

### Recurso (80 bytes)

| Desp. | Tipo | Campo |
|---|---|---|
| 0 | 4 bytes | `TEX2`, `TEXC`, `AUDI` o `RAWB` |
| 4 | u32 | posición, múltiplo de 2048 |
| 8 | u32 | bytes en el archivo |
| 12 | u32 | CRC-32 de esos bytes |
| 16 | i64 | pathID del dueño |
| 24 | u16 | serie del dueño |
| 26 | u16 | formato |
| 28 | u32 | marcas |
| 32 | 11 × u32 | parámetros; los que sobran, 0 |
| 76 | u32 | tamaño ya suelto |

Marca `0x8000`: los datos van en tramos de 65 536 bytes sueltos. Cada tramo es un `u32` con el tamaño (bit 31: LZ4) y sus bytes, con relleno hasta múltiplo de 4. El audio nunca la lleva: se lee en flujo.

`TEX2` y `TEXC` (cubo). Parámetros: ancho, alto, niveles, caras (1 o 6) y formato original de Unity. Los datos van en disposición lineal, sin filas de relleno, cara a cara y, dentro de cada cara, del nivel mayor al menor. La primera fila es la de abajo, como en Unity. Un ancho o alto que no sea múltiplo de 4 ocupa bloques completos.

| Formato | Contenido | Formato de xsdk |
|---|---|---|
| 1 | DXT1 en palabras de 16 bits big-endian | `XSDK_FORMAT_DXT1` |
| 5 | DXT5 en palabras de 16 bits big-endian | `XSDK_FORMAT_DXT5` |
| 6 | `u32` 0xAARRGGBB | `XSDK_FORMAT_A8R8G8B8` |
| 7 | `u16` ARGB de 4 bits | `XSDK_FORMAT_A4R4G4B4` |
| 8 | un byte por texel: es el alfa | `XSDK_FORMAT_R8`, llevando el rojo al alfa con `xsdk_texture_swizzle` |

Marcas de textura: 1 recomprimida con pérdida, 2 `isReadable`, 4 espacio lineal, 8 venía en alto rango y se recortó a 0..1. `xsdk_texture_upload_rows` toma las filas en este orden y hace el mosaico. Las de hasta 4 096 texeles sin comprimir en origen se guardan en formato 6.

`AUDI`. Formato 1: PCM de 16 bits big-endian, canales intercalados. Formato 2: Vorbis. Marcas: 1 recodificado (se perdió calidad otra vez), 2 descodificado de Vorbis o ADPCM. Parámetros: canales, frecuencia, muestras por canal, inicio y fin de bucle (0 y 0: sin bucle) y, solo en Vorbis, bytes de la cabecera de identificación, bytes del `setup`, entradas del índice, número de paquetes y paquete mayor.

Datos de Vorbis, seguidos: cabecera de identificación (relleno a 4), `setup` (relleno a 4), índice y paquetes. Las dos cabeceras son paquetes Vorbis estándar, con sus enteros little-endian. El índice tiene una entrada cada 64 paquetes: `u32` primera muestra que devuelve ese paquete y `u32` posición desde el primer paquete. Para saltar, se empieza un paquete antes y se descarta lo que devuelva. Cada paquete es un `u16` big-endian con su longitud y sus bytes.

`RAWB`: un campo de bytes que se sacó del objeto. Parámetro 0: cadena con el nombre del campo (`m_FontData`, `compressedBlob`).

En los datos del objeto, el campo sacado (`image data`, `m_FontData`, `compressedBlob`) queda con longitud 0. `m_StreamData` y `m_Resource` conservan sus valores originales y no se usan.

### Contenedor (32 bytes), ordenado por hash y luego por nombre

| Desp. | Tipo | Campo |
|---|---|---|
| 0 | cadena | nombre del asset, como en el original |
| 4 | u32 | FNV-1a de 32 bits del nombre en minúsculas (inicio `811c9dc5`, primo `01000193`) |
| 8 | i32 | m_FileID |
| 12 | u32 | serie desde la que se interpreta |
| 16 | i64 | pathID |
| 24, 28 | u32, u32 | precarga: primera entrada y cuántas |

Sale de `AssetBundle.m_Container` o, en `globalgamemanagers`, de `ResourceManager.m_Container`. Puede haber varias entradas con el mismo nombre (una textura y sus sprites): se elige por el tipo pedido. En un bundle de escenas el nombre es la ruta de la escena, el pathID es 0 y `serie` es la de la escena.

### Precarga (16 bytes)

`i32` m_FileID, `u32` serie, `i64` pathID. Es `m_PreloadTable`, sin cambios de orden.

Esta tabla va siempre justo delante de las cadenas, y las cadenas cierran los metadatos. El motor no la usa, porque cierra cada lote por referencias. Al abrir un archivo se la salta y pone las cadenas en su lugar: en la copia en memoria cambian `tam_meta` (12), la cuenta (76) y la posición de las cadenas (80), y ya no valen ni el CRC-32 ni los campos 24 y 28 del contenedor. Si las posiciones no fueran esas, lee los metadatos enteros.

### Vértices e índices

En `Mesh` y `Sprite`, `m_VertexData.m_DataSize` y `m_IndexBuffer` son bytes para el esquema, pero sus números ya van en big-endian según `m_Channels` y `m_IndexFormat` (16 bits en los sprites).

## `.mue`: descripción de campos

Cabecera de 48 bytes, todo `u32` tras la magia: `MUE1`, versión 1, tamaño (8), CRC-32 del archivo con este campo a 0 (12), número de esquemas (16) y su posición (20), número de nodos (24) y su posición (28), posición (32) y bytes (36) de las cadenas, 0, 0.

Esquema (24 bytes), ordenados por clave: `u64` clave, `i32` clase de Unity, `u32` primer nodo, `u32` cuántos, `u32` 0. Los scripts con los mismos campos comparten esquema.

Nodo (16 bytes), en preorden:

| Desp. | Tipo | Campo |
|---|---|---|
| 0 | u8 | operación |
| 1 | u8 | nivel (0 es la raíz) |
| 2 | u8 | marcas: 1 alinea a 4 después |
| 3 | u8 | 0 |
| 4 | u16 | nodos del subárbol, él incluido: el hermano está en `i + eso` |
| 6 | u16 | bytes que ocupa si empieza en múltiplo de 4, o 0xFFFF si depende de los datos |
| 8 | cadena | nombre del campo |
| 12 | cadena | tipo de Unity (`Vector3f`, `PPtr<$Material>`, `ColorRGBA`…) |

| Op. | Lectura |
|---|---|
| 1 a 8 | u8, i8, u16, i16, u32, i32, u64, i64 |
| 9, 10, 11 | f32, f64, booleano de un byte |
| 12 | cadena: `u32` longitud y bytes UTF-8 |
| 13 | bytes: `u32` longitud y bytes (matrices de elementos de un byte) |
| 14 | matriz: `u32` cuántos y los elementos. El nodo siguiente describe el elemento |
| 15 | estructura: sus hijos seguidos |
| 16 | PPtr: 12 bytes |

El alineado es relativo al principio del objeto. La clave es la primera mitad, leída en big-endian, del MD4 de los nodos: para cada uno, operación, nivel, marcas, subárbol y tamaño (`>BBBHH`), nombre, 0, tipo y 0.

### Llenar un MonoBehaviour o una clase `[Serializable]`

1. La raíz tiene siempre cuatro primeros hijos: `m_GameObject`, `m_Enabled`, `m_Script` y `m_Name`. Los demás son campos del script, primero los de las clases base.
2. Con ensamblado, espacio y clase se pide la clase a il2cpp. Para cada hijo se busca el campo por nombre, subiendo por las clases base.
3. El tipo administrado manda sobre cómo se guarda: un `UInt8` puede ser `bool`, `byte` o una enumeración; una matriz puede ser `T[]` o `List<T>`.
4. Una estructura cuyo tipo es una clase `[Serializable]` se crea siempre, aunque esté vacía: Unity nunca deja nulos esos campos, ni las cadenas ni las matrices.
5. PPtr: se crea o se busca el objeto administrado y se guarda su referencia. Con referencia nula el campo queda en `null`.
6. Después de llenar los campos se llama a `ISerializationCallbackReceiver.OnAfterDeserialize`, y más tarde a `Awake` y `OnEnable`.
7. Un campo que esté en el esquema y no en la clase se salta con `mub_skip`.

Conviene resolver nombre a desplazamiento una vez por clase y guardar el resultado. Los nodos con tamaño fijo se pueden copiar en bloque solo si la clase administrada tiene la misma disposición.

Las clases del motor (Transform, Camera…) tienen un único esquema por compilación. Su lector puede escribirse a mano y comprobar la clave al arrancar.

## Operaciones

- `AssetBundle.LoadFromFile`: nombre del archivo, lectura de los metadatos sin la precarga, alta de sus series por nombre. Los datos no hacen falta hasta el primer asset.
- `LoadAsset`: búsqueda binaria en el contenedor por hash; se cargan el objeto y lo que alcanzan sus referencias, sin mirar la precarga. Unity acepta también el nombre sin carpeta o sin extensión: para eso se recorre el contenedor.
- `Resources.Load`: contenedor de `globalgamemanagers`; el `serie` de la entrada es esa, y `m_FileID` pasa por sus externos.
- Escena de compilación: `BuildSettings.scenes` de `globalgamemanagers` da el índice n, y el archivo es `level<n>`.
- Escena de bundle: contenedor, por ruta. `m_Dependencies` del objeto `AssetBundle` da los bundles previos, y `PreloadData` de su `sharedAssets` lo que hay que cargar antes.

## De dónde sale la descripción de cada tipo

| Origen | Tipos | Prueba |
|---|---|---|
| Typetree de los bundles | los que aparecen en algún bundle | hash de Unity de las clases del motor |
| Paquete público de tipos, que viene con UnityPy | clases del motor que solo están en archivos sueltos | hash de Unity |
| Ensamblados del juego, con `tools/port/managed/schema` | scripts que solo están en archivos sueltos | hash de Unity |

El hash de un script cuenta también campos que solo existen en el editor: `tangentMode` en cada punto de una curva y los de paquetes públicos que `typetree.py` lista en `EDITOR_FIELDS`.

Un hash que no coincide es un error, con dos excepciones: los scripts de los módulos del motor (`UnityEngine.*Module.dll`), donde cuenta campos del editor que sus ensamblados ya no traen, y las tres clases de AudioMixer, que son del editor; de estas se exige que el typetree del archivo y el del paquete público sean iguales. El conversor avisa de cada uno y queda la prueba que pasan todos los objetos: tienen que leerse justo hasta su último byte y con el relleno a cero.

## El audio Vorbis

Un FSB5 no lleva la cabecera `setup` de Vorbis: solo su CRC-32. Con libvorbis depende de la frecuencia, los canales y la calidad, así que el conversor codifica silencio con ffmpeg en cada calidad y se queda con las cabeceras cuyo CRC-32 coincide. Con ellas, los paquetes originales pasan sin tocarse. Un clip cuya cabecera no aparece se descodifica con FMOD: si dura menos de 10 s se queda en PCM, y si no, se vuelve a codificar con calidad 7.

## Repetirlo

`python tools/port/muse360_port.py build --only bake` convierte la copia entera y comprueba cada archivo: huellas, tamaños y todos los campos de todos los objetos. Hacen falta los paquetes de `tools/port/requirements.txt`, ffmpeg con libvorbis y el SDK de .NET. Con las mismas versiones, la misma copia da los mismos bytes; con otro ffmpeg pueden cambiar los audios que se vuelven a codificar.

## Límites conocidos

- La compresión a DXT la hace etcpak, que es rápido y no el mejor. Un codificador mejor no cambia el formato.
- Los shaders conservan sus propiedades, pero su programa es de Direct3D 11 y va en `RAWB`: no sirve en la consola. Los traduce el paso `shaders`.
- Los bytes opacos no se tocan. Lo que una biblioteca de serialización guarde en un campo de bytes, o el contenido binario de un `TextAsset`, sigue en little-endian.
- De `SerializeReference` solo se admite un objeto sin datos propios por campo, en la raíz de un script de un archivo suelto. El campo queda como una estructura con `id`, y al final va `references`: versión, la clase de cada objeto y la que cierra la lista. El motor salta los dos, así que vale lo que ponga el constructor de C#. Cualquier otro uso es un error.
- No se admiten búferes fijos ni otra versión de Unity: son un error.

# Motor del port

Fecha: 2026-12-29. Describe el código de `engine/` y de `games/musedash/`. No tiene relación con `runtime/`, el motor de ritmo propio, que está en [ARCHITECTURE.md](ARCHITECTURE.md).

El motor sustituye a la parte nativa de Unity 2019.4 en la Xbox 360. El código de C# de un juego, ya convertido a C++ con il2cpp, llama a funciones internas de Unity (crear un objeto, mover un `Transform`, dibujar un sprite); aquí están escritas de nuevo a partir de su firma pública y de su comportamiento documentado. No contiene código de Unity ni de ningún juego.

## Qué hay y qué falta en el repositorio

| Carpeta | Contenido |
|---|---|
| `engine/` | el motor. No nombra ningún juego: lo comprueba `tests/ci/test_engine.py` |
| `games/musedash/` | lo que solo vale para Muse Dash: programa principal, pantalla de bienvenida, recorrido automático de pruebas y atajos |

**Todavía no se puede compilar solo con lo que hay aquí.** Faltan las herramientas que convierten la copia de cada usuario, que se publicarán cuando dejen de citar textos de Unity y del juego. Lo que esas herramientas generan no se publica nunca, porque sale del juego o de Unity:

| Archivo o carpeta | De dónde sale |
|---|---|
| `muse_icalls.gen.h`, `muse_calls.gen.h`, `muse_fields.gen.h`, `muse_types.gen.h` y sus `.cpp` | firmas y campos de las clases que el juego usa |
| `muse_native_keys.gen.h` | clases nativas que aparecen en los datos |
| `shaders.bin` | sombreadores del juego traducidos a la GPU de la consola, más los de `engine/xenos/shaders` |
| cabeceras de `libil2cpp` | la instalación de Unity del usuario |
| código C++ del juego y sus datos | la copia del usuario |

`muse_gaps.gen.cpp` sí se puede generar ya: `python engine/tools/gaps.py <carpeta>` escribe una definición vacía de cada función de `engine/include`, para enlazar y probar una pieza sin las demás.

## Carpetas de `engine/`

| Carpeta | Contenido |
|---|---|
| `include/` | el contrato entre las piezas |
| `bridge/` | apoyo de las llamadas entre C# y el motor |
| `objects/` | objetos, jerarquía, escenas, guiones, corrutinas, `Instantiate` y limpieza de recursos |
| `data/` | archivos, hilos de carga, AssetBundle, Resources, serialización y JSON |
| `player/` | arranque, fotograma, tiempo, entrada, guardado, red sin conexión y diagnóstico |
| `render/` | cámara, texturas, materiales, mallas y sprites |
| `xenos/` | la GPU de la consola; es lo único que la conoce |
| `ui/` | Canvas, fuentes y texto |
| `animation/`, `particles/`, `audio/`, `physics/` | lo que dice su nombre; la física solo tiene cajas y rayos |
| `serialization/` | comparación rápida de patrones de texto |
| `<carpeta>/tests/` | pruebas que corren en la consola o en Xenia con datos inventados |

Cada carpeta define uno o varios módulos (`MuseModule`). La referencia es débil: un módulo que no se enlaza vale `NULL` y se salta.

## Qué añade cada juego

`engine/include/muse_game.h` declara `MuseGame`, una tabla de funciones opcionales. El juego define `muse_game` y rellena las que necesite: el título de la partida guardada, la pantalla en la que se piden perfil y lugar de guardado, los guiones que hay que dar de baja al destruirlos y sus líneas de diagnóstico. Sin esa definición el motor funciona igual y no pregunta nada.

El motor no puede nombrar clases de un juego. Si hace falta una excepción para uno, va en su carpeta detrás de una función de `MuseGame`.

## Objetos

- Todo objeto empieza por `MuseObject`, con su identificador en el desplazamiento 0: C# lo lee ahí con un puntero. Es positivo si viene de los datos, negativo si se creó en marcha y 0 si es nulo.
- Entre objetos nativos se guardan identificadores (`MuseId`), que se resuelven con `muse_ref<T>`. Uno destruido resuelve a `NULL`, así que no quedan punteros colgando. La excepción es la jerarquía, que se deshace junta.
- El objeto de C# se crea la primera vez que alguien lo pide y después es siempre el mismo.
- Una variable del motor que guarde un `Il2CppObject*` es un error: el recolector no recorre los datos estáticos del motor. Se usa la tabla de raíces (`muse_root_new`).
- `Destroy` encola y se vacía después de `LateUpdate`. Los mensajes de toda la rama van primero y la memoria se suelta después.
- Un guion puede destruir a otros, o a sí mismo, desde cualquier mensaje. Después de llamar a C# todo se vuelve a buscar por su identificador.

## Fotograma

`MusePhase` ([`muse_player.h`](../engine/include/muse_player.h)) da el orden: tiempo, red, integración de cargas, entrada, pasos fijos, `Update`, corrutinas, continuaciones de `await`, animación, partículas, `LateUpdate`, destrucciones, interfaz, sonido, dibujo, fin de fotograma, presentación y memoria. Los nombres son los de `UnityEngine.PlayerLoop`.

El dibujo no recibe avisos cuando algo se mueve: compara `MuseTransform::version` una vez por fotograma.

## Errores

- Toda llamada del motor a C# va dentro de `muse_guard`. Una excepción que escapa se anota y el fotograma sigue con el siguiente guion.
- El motor no lanza excepciones propias. `muse_throw` levanta una de C#, solo desde una llamada interna y antes de cambiar nada.
- Como una excepción de C# cruza funciones del motor, ninguna llama a C# con un cerrojo tomado ni con memoria que solo conozca una variable local.
- `MuseReader` no se sale nunca del objeto que lee. Un objeto dañado o de una clase desconocida se salta con un aviso.

## Carga e hilos

- Un lote (`MuseBatch`) junta los objetos pedidos y lo que necesitan. Los hilos de carga leen y descomprimen; el principal publica, llena y despierta. Nada se ve hasta que está completo.
- Los hilos del motor no se registran en el recolector: no guardan ni un instante un puntero de C#.
- Si el código de C# espera una carga en un bucle sin soltar el fotograma, la operación se termina ahí mismo.

## Arranque

El programa puede empezar en la escena 0 de los datos o en otra que se le indique, con una pantalla de carga del color que el juego tiene en sus ajustes. Muse Dash usa la segunda; el motivo está en [DECISIONS.md](DECISIONS.md), sección 10.

## Memoria

- `muse_alloc` lleva la cuenta por uso y `muse_try_alloc` se niega antes de agotar la consola.
- Las texturas que C# no lee se pueden soltar y volver a traer. Con poca memoria libre se sueltan las que llevan más tiempo sin verse.

## Compilar y probar

Se compila con GCC para PowerPC y xsdk, con las mismas herramientas que el runtime de consola ([X360.md](X360.md)). Un cambio en `engine/` o en `games/` se da por bueno cuando compila sin avisos, pasan las pruebas de `tests/` de las carpetas tocadas y una canción entera corre en Xenia sin excepciones. Quien no tenga las herramientas de conversión tiene que decirlo en el pull request: el dueño del repositorio lo compila y lo prueba.

Los tiempos, la memoria y el sonido solo valen medidos en la consola.

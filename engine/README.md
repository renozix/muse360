# Motor del port

Motor nativo en C++ para llevar a la Xbox 360 (RGH/JTAG) juegos hechos con Unity 2019.4. Sustituye a la parte nativa de Unity: el código de C# de un juego, ya convertido a C++ con il2cpp, llama a funciones internas de Unity (crear un objeto, mover un `Transform`, dibujar un sprite), y aquí están escritas de nuevo a partir de su firma pública y de su comportamiento documentado.

- Solo tiene lo que ha hecho falta hasta ahora, no Unity entero.
- No contiene código ni archivos de Unity ni de ningún juego, y no nombra ninguno.
- Solo funciona en la Xbox 360, con [xsdk](https://github.com/xenosworks/xsdk).

Las rutas de este documento son desde esta carpeta. `include/` es la mejor entrada para leer el código.

## Usarlo en otro proyecto

La carpeta no depende de nada de fuera, así que basta con copiarla entera, con su [licencia](LICENSE). Las carpetas de cabeceras son esta, `include/`, `bridge/` y la de los archivos generados.

El juego pone el programa principal: rellena un `MuseStart`, llama a `muse_player_start` y después a `muse_player_frame` hasta que devuelve `false`; `muse_player_stop` cierra.

Hace falta además lo que se genera en cada equipo, que no se publica nunca porque sale del juego o de Unity:

| Archivo o carpeta | De dónde sale |
|---|---|
| `muse_icalls.gen.h`, `muse_calls.gen.h`, `muse_fields.gen.h`, `muse_types.gen.h` y sus `.cpp` | firmas y campos de las clases que el juego usa |
| `muse_native_keys.gen.h` | clases nativas que aparecen en los datos |
| `shaders.bin` | sombreadores del juego traducidos a la GPU de la consola, más los de `xenos/shaders` |
| cabeceras de `libil2cpp` | la instalación de Unity del usuario |
| código C++ del juego y sus datos | la copia del usuario |

`muse_gaps.gen.cpp` no depende de ningún juego: `python tools/gaps.py <carpeta>` escribe una definición vacía de cada función de `include/`, para enlazar y probar una pieza sin las demás.

## Carpetas

| Carpeta | Contenido |
|---|---|
| `include/` | el contrato entre las piezas |
| `bridge/` | apoyo de las llamadas entre C# y el motor |
| `objects/` | objetos, jerarquía, escenas, guiones, corrutinas, `Instantiate` y limpieza de recursos |
| `data/` | archivos, hilos de carga, AssetBundle, Resources, serialización y JSON |
| `player/` | arranque, fotograma, sistemas que C# añade al bucle (`PlayerLoop`), tiempo, entrada, guardado, red sin conexión y diagnóstico |
| `render/` | cámara, texturas, materiales, mallas (también con huesos), sprites, grupos de orden (`SortingGroup`), líneas y estelas |
| `xenos/` | la GPU de la consola; es lo único que la conoce |
| `ui/` | Canvas, fuentes y texto |
| `animation/`, `particles/`, `audio/`, `physics/` | lo que dice su nombre; la física solo tiene cajas, esferas y rayos, y el mezclador de sonido solo el volumen de cada grupo |
| `serialization/` | comparación rápida de patrones de texto |
| `<carpeta>/tests/` | pruebas que corren en la consola o en Xenia con datos inventados |
| `tools/` | `gaps.py`, los huecos de arriba, y `pack_data.py`, que junta los datos ya convertidos en un solo archivo |

Cada carpeta define uno o varios módulos (`MuseModule`). La referencia es débil: un módulo que no se enlaza vale `NULL` y se salta.

## Qué añade cada juego

[`include/muse_game.h`](include/muse_game.h) declara `MuseGame`, una tabla de funciones opcionales. El juego define `muse_game` y rellena las que necesite: el título de la partida guardada, la pantalla en la que se piden perfil y lugar de guardado, los guiones que hay que dar de baja al destruirlos y sus líneas de diagnóstico. Sin esa definición el motor funciona igual y no pregunta nada.

El motor no puede nombrar clases de un juego. Si hace falta una excepción para uno, va en el código de ese juego, detrás de una función de `MuseGame`.

## Objetos

- Todo objeto empieza por `MuseObject`, con su identificador en el desplazamiento 0: C# lo lee ahí con un puntero. Es positivo si viene de los datos, negativo si se creó en marcha y 0 si es nulo.
- Entre objetos nativos se guardan identificadores (`MuseId`), que se resuelven con `muse_ref<T>`. Uno destruido resuelve a `NULL`, así que no quedan punteros colgando. La excepción es la jerarquía, que se deshace junta.
- El objeto de C# se crea la primera vez que alguien lo pide y después es siempre el mismo.
- Una variable del motor que guarde un `Il2CppObject*` es un error: el recolector no recorre los datos estáticos del motor. Se usa la tabla de raíces (`muse_root_new`).
- `Destroy` encola y se vacía después de `LateUpdate`. Los mensajes de toda la rama van primero y la memoria se suelta después.
- Un guion puede destruir a otros, o a sí mismo, desde cualquier mensaje. Después de llamar a C# todo se vuelve a buscar por su identificador.

## Fotograma

`MusePhase` ([`muse_player.h`](include/muse_player.h)) da el orden: tiempo, red, integración de cargas, entrada, pasos fijos, `Update`, corrutinas, continuaciones de `await`, animación, partículas, `LateUpdate`, destrucciones, interfaz, sonido, dibujo, fin de fotograma, presentación y memoria. Los nombres son los de `UnityEngine.PlayerLoop`.

`PlayerLoop.SetPlayerLoop` guarda los sistemas de C# y los llama antes o después del trabajo de su fase. Los propios del motor aparecen en la lista como una sola entrada por fase: se pueden mover, pero no quitar.

El dibujo no recibe avisos cuando algo se mueve: compara `MuseTransform::version` una vez por fotograma.

## Texto

Cuando un campo de texto de Unity escucha, A abre el teclado de la consola (`player/keyboard.cpp`). Lo escrito llega por `Event.PopEvent` como pulsaciones, así que el campo aplica sus reglas y avisa al juego igual que en Windows. Cancelar equivale a Escape. Un campo con más de 256 letras no lo abre.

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

El programa puede empezar en la escena 0 de los datos o en otra que se le indique, con una pantalla de carga del color que el juego tiene en sus ajustes. La elige el campo `game_scene` de `MuseStart`. La segunda sirve para un juego cuya primera escena solo prepara algo que no existe en la consola.

## Memoria

- `muse_alloc` lleva la cuenta por uso y `muse_try_alloc` se niega antes de agotar la consola.
- Las texturas que C# no lee se pueden soltar y volver a traer. Con poca memoria libre se sueltan las que llevan más tiempo sin verse.

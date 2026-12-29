# Chart normalizado

El conversor escribe un `chart.json` por canción y dificultad antes de empaquetar. Es el punto de inspección del proceso: texto, estable entre ejecuciones y con el origen de cada nota. Implementación: `tools/convert/muse_convert/chart.py`.

## Estructura

```json
{
  "format": "muse360-chart",
  "version": 1,
  "meta": {
    "title": "", "artist": "", "charter": "", "level": "",
    "source_id": "", "scene": "", "source_md5": "",
    "bpm": 120.0, "difficulty_slot": 2, "lanes": 2, "audio_offset_us": 0
  },
  "source": {
    "map_name": "", "music": "", "difficulty": 2, "delay_us": 0,
    "entries": 0, "dropped": {"placeholder": 0, "hold_ticks": 0}
  },
  "stats": {"notes": 0, "events": 0, "by_type": {}, "first_us": 0, "last_us": 0},
  "notes": [],
  "events": []
}
```

Una nota:

```json
{
  "time_us": 1500000, "duration_us": 0, "lane": 0, "type": "TAP",
  "flags": ["DOUBLE"], "speed": 2,
  "windows_us": {"perfect_early": 50000, "perfect_late": 50000,
                 "great_early": 130000, "great_late": 130000},
  "src_type": 14, "value": 200, "lead_us": 500000,
  "source": {"id": 12, "uid": "...", "type": 1}
}
```

Un evento:

```json
{"time_us": 500000, "duration_us": 0, "kind": "BOSS", "arg": 0, "src_type": 46,
 "source": {"id": 3, "uid": "...", "type": 0}}
```

## Reglas

- Los tiempos son microsegundos enteros. Los valores de origen son decimales en segundos; se multiplican por 1 000 000 y se redondean al entero más cercano, con los empates al par.
- El tiempo 0 es la primera muestra del audio. `audio_offset_us` es 0 en los charts convertidos.
- Los tiempos de las notas y `audio_offset_us` tienen los límites del pack (ver "Límites" en `docs/PACK_FORMAT.md`): una nota no empieza más de 600 s antes del audio ni acaba después de 2 139 s. Un chart que los pasa no se escribe. Los charts medidos quedan muy lejos del final: el más largo acaba en 345 s.
- Las notas van ordenadas por `time_us`, luego por carril, luego por `source.id`. Los eventos, por `time_us` y `source.id`. La ordenación es estable: dos elementos con la misma clave conservan el orden de origen. Ocurre con eventos, porque algunas acciones del jefe traen `id` -1.
- `flags` es una lista de nombres en orden alfabético, sin repetidos.
- `duration_us` de una nota es 0 salvo en `HOLD` y `MASH`, aunque la entrada de origen traiga `length`. Un `HOLD` siempre tiene duración; un `MASH` puede tener 0. En un evento, `duration_us` es el `length` de origen sin más condiciones.
- `lead_us` es la antelación con la que el origen muestra la nota. El pack no la guarda; guarda `speed`.
- El archivo se escribe con claves ordenadas, sangría de un espacio, UTF-8 sin BOM, saltos de línea `\n` y un salto de línea final.

### Campos de inspección

El pack solo usa `meta`, y de cada nota y evento los campos que aparecen en `docs/PACK_FORMAT.md`. El resto existe para revisar la conversión y es opcional: el chart de demostración no lo trae. `verify --chart` exige `format`, `version`, `meta`, `notes` y `events`.

| Campo | Contenido |
|---|---|
| `meta.difficulty_slot` | Ranura pedida al conversor, de 1 a 5. Es el número del nombre del archivo |
| `source.difficulty` | Campo `difficulty` del `StageInfo`. No siempre coincide con la ranura |
| `source.map_name`, `source.music` | Campos `mapName` y `music` del `StageInfo` |
| `source.delay_us` | Campo raíz `delay` en microsegundos. Informativo: los tiempos ya son relativos al audio |
| `source.entries` | Entradas de `musicDatas`, contando las descartadas |
| `source.dropped` | Entradas descartadas: `placeholder` (marcador inicial) y `hold_ticks` (tramos de nota larga) |
| `stats.notes`, `stats.events` | Tamaño de las dos listas |
| `stats.by_type` | Notas por tipo |
| `stats.first_us` | `time_us` de la primera nota; 0 si no hay notas |
| `stats.last_us` | Máximo de `time_us + duration_us` entre las notas; 0 si no hay |
| `source.id` de una nota o evento | `configData.id` de la entrada |
| `source.uid` | `configData.note_uid` de la entrada |
| `source.type` | Campo `type` de la fila de la tabla, como entero |
| `lead_us` | Campo `dt` de la entrada, en microsegundos |

## De dónde sale cada dato

Cada dificultad es un objeto `StageInfo`. Sus campos simples (`mapName`, `music`, `scene`, `difficulty`, `md5`, `bpm`) se leen del typetree. La lista de notas está aparte, en un bloque binario de Odin Serializer con tres campos raíz: `musicDatas`, `delay` y `dialogEvents`. El conversor solo usa los dos primeros.

Cada entrada de `musicDatas` tiene campos propios (`isLongPressing`, `isLongPressEnd`, `isDouble`, `dt`) y un objeto anidado `configData` con `id`, `time`, `note_uid`, `length` y `blood`. Por `note_uid` apunta a una fila de la tabla de notas (`notedata.json`). La fila aporta el tipo, el carril, las ventanas, los puntos y la velocidad. La entrada aporta el instante (`time`), la duración (`length`) y si es doble o lleva vida.

Todos los campos de la tabla son texto, incluidos los números. Los del chart son números y booleanos. Si falta un campo, incluido `delay`, o su valor no tiene el tipo esperado (un booleano que llega como entero, un `id` con decimales o escrito como texto, un `time` de texto, un número de la tabla que no es texto, un `bpm` que no es un número finito), el conversor se detiene con un mensaje que nombra el campo y la entrada o la fila. No sustituye valores por defecto. `isDouble` y `blood` se comprueban en todas las entradas, también en las que acaban como evento.

Antes de escribir el chart, el conversor comprueba que cabe en un pack (ver "Qué comprueba el escritor" en `docs/PACK_FORMAT.md`). Si no cabe, no escribe ni el chart ni el pack.

### Entradas que se descartan

- La entrada 0, que no tiene `note_uid`. Es un marcador.
- Las entradas con `isLongPressing` o `isLongPressEnd`. El origen genera una cada 0,1 s dentro de una nota larga para puntuarla. La nota larga ya lleva su duración.

### Tipos

El campo `type` de la tabla decide la clase.

| `type` de origen | Resultado | Notas |
|---|---|---|
| 0 | evento `BOSS` | Acciones del jefe |
| 1 | `TAP` | |
| 2 | `AVOID` | |
| 3 | `HOLD` | Exige duración mayor que 0 |
| 4 | `TAP` con `HIDDEN` | |
| 5 | `TAP` | Golpe al jefe. En la tabla medida todas sus filas usan un código de carril 2 |
| 6, 7 | `PICKUP` | Vida y nota musical |
| 8 | `MASH` | |
| 9 | evento `SCENE` | Cambio de escenario |
| 10 a 54 | evento `EFFECT` | Interruptores visuales |
| otro | error | El conversor se detiene |

En un evento, `kind` es la clase de la tabla anterior y `arg` es el `type` de origen como entero: 0 en `BOSS`, 9 en `SCENE` y de 10 a 54 en `EFFECT`. Así un `EFFECT` conserva qué interruptor era.

El carril sale de `pathway` en la tabla: 0 suelo, 1 aire. Hay una excepción que no depende del tipo: si el texto de `ibms_id` es `11`, `12`, `16` o `17` (37, 38, 42 y 43 leídos en base 36), la nota usa el carril 2, que acepta un golpe en cualquiera de los dos.

Banderas: `DOUBLE` si la entrada tiene `isDouble`; `BOSS` si el `boss_action` de la fila no es el texto `0` ni está vacío; `HEART` si la entrada tiene `blood`; `HIDDEN` en el tipo 4.

`src_type` es el campo `ibms_id` de la fila leído en base 36, tanto en notas como en eventos. `value` es `score` y `speed` es `speed`, los dos como enteros.

### Ventanas

Los cuatro campos de la tabla son texto con segundos en decimal (por ejemplo `0.05`). Se convierten a microsegundos con la misma regla que los tiempos y después se suman. El pack las guarda en unidades de 100 µs y exige que el resultado sea múltiplo exacto; en la tabla medida lo son las 2.363 filas.

| Campo | Fórmula |
|---|---|
| `perfect_early` | `left_perfect_range` |
| `perfect_late` | `right_perfect_range` |
| `great_early` | `left_perfect_range + left_great_range` |
| `great_late` | `right_perfect_range + right_great_range` |

### Casos límite medidos

Medido el 2026-12-23 sobre los 2.417 charts de la copia instalada (1.190.198 notas, 65.888 eventos, 0 fallos de lectura):

- 56 `uid` de la tabla aparecen en varias filas que solo difieren en `speed`. Se usa la primera fila. Si una repetición difiere en otro campo de los que usa el conversor, este se detiene: no hay forma de saber qué fila aplica.
- 6 entradas tienen tiempo negativo. Se conservan: `time_us` tiene signo.
- Los tipos 51 a 54 suman 38 entradas y traen puntos o ventanas. Se tratan como eventos `EFFECT` hasta saber qué hacen.
- `sceneEvents` solo conserva un identificador por elemento, sin instante. No se usa.
- 25 charts traen `dialogEvents`. No se usa.
- El chart más largo acaba en 345 s y el más denso tiene 2.085 notas.
- Los archivos de configuración traen comentarios `//` y comas finales. El lector los quita fuera de las cadenas.

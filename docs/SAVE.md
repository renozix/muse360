# Pasar tu partida de PC a la Xbox 360

`tools/save` lee tu partida de Muse Dash de PC y escribe `importar.sav`, el archivo que el port importa en la consola. Hace falta:

- Windows con Python 3.11 o posterior. Nada más: no usa otros paquetes.
- Tu partida de PC. La herramienta la busca donde la guarda Steam (`%LOCALAPPDATA%\Steam\MuseDash`).
- La carpeta del port, la que contiene `default.xex` y `datos`. De ella saca qué canciones y artículos existen en esa versión. Vale la de cualquiera de las dos versiones del juego que admite el port, la de 2021 o la 6.10; haz un `importar.sav` para cada una.

## Con la ventana

```powershell
python tools/save/muse360_save.py
```

1. Elige la partida y la carpeta del port.
2. Si en la consola hay varios perfiles, escribe el nombre del tuyo: el archivo solo se importará en ese. Vacío, vale para cualquiera, y es lo que hace falta si juegas sin perfil.
3. Pulsa **Revisar**. Aparece cuántas canciones, récords y artículos pasan y cuántos no. Todavía no se ha escrito nada.
4. Pulsa **Guardar importar.sav**.

## Con la línea de órdenes

```powershell
python tools/save/muse360_save.py --port "<carpeta del port>" --profile "<perfil>"
```

| Opción | Efecto |
|---|---|
| `--port CARPETA` | carpeta del port |
| `--save ARCHIVO` | partida de PC, o su número si hay varias. Si falta, se busca |
| `--profile NOMBRE` | perfil de la consola que puede importarla. Si falta, cualquiera |
| `--out CARPETA` | dónde escribir `importar.sav`. Si falta, en la carpeta del port |
| `--force` | sustituir el `importar.sav` que ya haya |
| `--dry-run` | mostrar el resumen sin escribir nada |

Sale con 0 si todo fue bien y con 2 si algo falla.

## En la consola

1. Deja `importar.sav` junto a `default.xex`. Si guardaste en otra carpeta, cópialo.
2. Arranca el port, pulsa el botón de la bienvenida y elige perfil y lugar de guardado. La partida se importa en ese momento.

**Lo importado sustituye al progreso, los récords y los logros que ese perfil tuviera en el port**; no los suma. El port conserva aparte lo que había la primera vez que importas, pero no trae un menú para recuperarlo.

Cada archivo se importa una sola vez por perfil. Para traer más progreso del PC, haz otro `importar.sav` y sustituye el anterior. Después puedes borrarlo.

## Qué pasa y qué no

| Pasa | No pasa |
|---|---|
| nivel, canciones desbloqueadas, favoritas e historial | compras, DLC y contenido de pago |
| récords, combos completos y contadores | cuenta, sesión, nombre e identificadores |
| logros | canciones y artículos posteriores a la versión del port |
| personajes, elfins y pantallas gratuitos | tareas y mensajes pendientes |
| ajustes de juego guardados con el progreso | volumen, desfase y teclas |

Las marcas de compra y de cuenta no se escriben: en la consola quedan como en una partida nueva, sin comprar y sin cuenta.

## Seguridad

- La partida de PC solo se lee, y en su carpeta no se escribe nunca.
- Un `importar.sav` que ya exista no se sustituye sin confirmarlo.
- Lo escrito se relee y se compara antes de darle su nombre definitivo.
- Si la partida o los datos del port no tienen la forma esperada, la herramienta se detiene y lo dice. No adivina.
- El nombre del archivo de la partida lleva el identificador de tu cuenta de Steam: la herramienta no lo muestra. Tápalo si compartes una captura del explorador de archivos.

`importar.sav` es tuyo: no lo subas a una incidencia ni a un pull request.

## Formato

`importar.sav` es big-endian: `MPI1`, la huella FNV-1a de 64 bits del nombre del perfil en minúsculas (0: cualquiera) y una partida del port. Esa partida es `MPF1`, el número de entradas y, por cada una, dos longitudes de 32 bits con su clave y su valor; al final, la huella FNV-1a de 64 bits de todo lo anterior desde `MPF1`. Lo lee `prefs_import`, en `engine/player/prefs.cpp`. No puede llegar a 1 MiB.

El juego carga cada tabla sobre sus valores iniciales, clave a clave. Por eso basta con omitir las claves que no deben pasar y no hace falta una partida del port como plantilla.

La lista de canciones y artículos gratuitos no está en el repositorio: se lee cada vez de los `.mub` de la carpeta del port, cuyo formato describe `engine/include/mub.h`.

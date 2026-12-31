"""Qué datos de Muse Dash van a la consola. Todo se averigua en la copia de cada uno; aquí no hay listas. Lo usa el paso content.

Ante la duda, una canción es de pago: si un álbum no dice claramente que es gratis, su música y los bundles de sus cartas se quedan
fuera, igual que los que no pide ningún álbum. Se quedan las portadas y las muestras, que el juego enseña bloqueadas, y unas pocas cartas
que van en el mismo bundle que las del tutorial, sin su música. Las comprobaciones de compra del juego no se tocan.
"""
from collections import defaultdict

from muse_port.errors import need

CHART, MUSIC, COVER = "noteJson", "music", "cover"          # campos de una canción, que son también las clases de bundle
DIFFICULTIES = "12345"
LEFT_OUT = {CHART, MUSIC}                                    # portadas y muestras se quedan: el juego las enseña bloqueadas
SCENE = "UnityEngine.ResourceManagement.ResourceProviders.SceneInstance"
START_CLASS = "WelcomeProgram"
OPTIONS, HIDDEN_LAYOUT = "OptionSelect", "HorizontalLayoutGroup"
HIDDEN_CLASSES = OPTIONS,


# ---- Contenido de pago
def is_paid(album):
    """De pago salvo que el álbum diga que no se compra o que se consigue jugando."""
    return album.get("needPurchase") is not False and album.get("free") is not True


def album_list(data):
    albums = data.table("albums")
    need(albums, "no se puede leer la lista de álbumes")
    return [a for a in albums if a.get("jsonName")]


def requests(song):
    """(clase, clave de Addressables) de lo que pide una canción."""
    for field in (COVER, "demo", MUSIC, "hexieCover"):
        if song.get(field):
            yield MUSIC if field == MUSIC else COVER, song[field]
    need(song.get("noteJson"), "una canción no dice cuáles son sus cartas")
    for d in DIFFICULTIES:
        yield CHART, song["noteJson"] + d


def paid_bundles(data):
    """({bundle: clase} de los que solo tienen contenido de pago, {bundle compartido con algo que ninguna canción pide: cartas de pago que lleva})."""
    catalog, owned = data.catalog, defaultdict(set)
    for e in catalog.entries:
        if not e.bundle and e.needs >= 0:
            owned[catalog.home(e)].add(e.key)
    asked, kinds, charts, keys, music = defaultdict(set), defaultdict(set), defaultdict(set), set(), set()
    for album in album_list(data):
        songs = data.table(album["jsonName"])
        need(songs, "no se puede leer la tabla de un álbum")
        for song in songs:
            for kind, key in requests(song):
                for e in catalog.find(key):
                    bundle = catalog.home(e)
                    asked[bundle].add(is_paid(album))
                    kinds[bundle].add(kind)
                    if kind == CHART:
                        charts[bundle].add(key)
                    keys.add(key)
                    if kind == MUSIC and is_paid(album):
                        music.add(bundle)
    paid, shared = {}, {}
    for bundle, who in asked.items():
        if who == {True}:
            if owned[bundle] <= keys:
                need(len(kinds[bundle]) == 1, "un bundle de pago mezcla cartas, música y portadas")
                paid[bundle], = kinds[bundle]
            else:
                shared[bundle] = len(charts[bundle])
    # Los bundles de cartas y de música empiezan por el nombre de su grupo. Uno que ningún álbum pide no se sabe qué es: fuera.
    groups = {b.key.partition("_")[0]: kind for b, kind in paid.items() if kind in LEFT_OUT}
    for e in catalog.entries:
        if e.bundle and e not in asked and e.key.partition("_")[0] in groups:
            paid[e] = groups[e.key.partition("_")[0]]
    need(sum(n > 0 for n in shared.values()) <= 1, "más de un bundle mezcla cartas de pago con otras cosas: solo se esperaba el del tutorial")
    # Las cartas de un bundle compartido no se pueden quitar, así que sin su música no puede quedar ninguna canción de pago.
    need(music <= set(paid), "la música de una canción de pago va en un bundle con otras cosas: no se puede dejar fuera")
    return paid, shared


def left_out(data):
    out = {b for b, kind in paid_bundles(data)[0].items() if kind in LEFT_OUT}
    asking = [e for e in data.catalog.entries if not e.bundle and e.needs >= 0 and data.catalog.home(e) not in out and out & set(data.catalog.bundles(e))]
    need(not asking, "%d recursos que se quedan necesitan contenido de pago" % len(asking))
    return out


# ---- Paneles de depuración
def hidden(objects):
    """Los botones de prueba de la pantalla de opciones, que en algunas escenas vienen activos: la única fila que cuelga del objeto
    con OptionSelect."""
    for component in objects.of_class(OPTIONS):
        rows = [child for child in objects.children(objects.owner(component)) if any(objects.type(c).name == HIDDEN_LAYOUT for c in objects.components(child))]
        need(len(rows) == 1, "la pantalla de opciones no es la esperada: no sé qué botones son de prueba")
        yield rows[0]


# ---- Comprobaciones
def check(data):
    """Están y se leen todas las tablas de álbum, la común y la de cada idioma: el juego da por comprado un álbum sin su tabla."""
    albums = data.table("albums")
    need(albums, "no se puede leer la lista de álbumes")
    names = [a["jsonName"] for a in album_list(data)]
    need(len(names) == len(set(names)), "álbumes repetidos")
    prefix = "albums_"
    languages = sorted(k[len(prefix):] for k in data.catalog.keys if isinstance(k, str) and k.startswith(prefix))
    need(languages, "no hay ningún idioma")
    bad, songs = sum(len(data.table(prefix + l) or ()) != len(albums) for l in languages), 0
    for name in names:
        rows = data.table(name) or ()
        songs += len(rows)
        bad += (not rows) + sum(len(data.table(name + "_" + l) or ()) != len(rows) for l in languages)
    need(not bad, "faltan, no se leen o no cuadran %d tablas de álbum: el juego los daría por comprados" % bad)
    return "álbumes: %d, en %d idiomas; canciones: %d; cartas de pago sin música, junto a las del tutorial: %d" % (
        len(names), len(languages), songs, sum(paid_bundles(data)[1].values()))


def start(data):
    """La segunda escena del juego. La primera solo comprueba Steam (docs/DECISIONS.md, sección 10)."""
    catalog, found = data.catalog, []
    scenes = [e for e in catalog.entries if e.type == SCENE]
    for bundle in dict.fromkeys(map(catalog.home, scenes)):
        m = data.mub(data.path(bundle))
        first = {c.name.lower() for c in m.container if any(m.series[c.series].types[o.type].name == START_CLASS for o in m.series[c.series].objects)}
        found += [e for e in scenes if e.id.lower() in first]
    need(len(found) == 1 and isinstance(found[0].key, str), "la escena de inicio no está una sola vez en el catálogo")
    need(catalog.find(found[0].key) == found, "la clave de la escena de inicio da varias cosas")
    return found[0].key

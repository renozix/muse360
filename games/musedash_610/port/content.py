"""Qué datos de Muse Dash van a la consola. Todo se averigua en la copia de cada uno; aquí no hay listas. Lo usa el paso content.

Ante la duda, una canción es de pago: si un álbum no dice claramente que es gratis, los bundles con su música y sus cartas se quedan
fuera, igual que los que no pide ningún álbum. Se quedan las portadas y las muestras, que el juego enseña bloqueadas. Las comprobaciones
de compra del juego no se tocan.
"""
from collections import defaultdict

from muse_port.errors import need

CHART, MUSIC, COVER = "noteJson", "music", "cover"          # campos de una canción, que son también las clases de bundle
DIFFICULTIES = "12345"
LEFT_OUT = {CHART, MUSIC}                                    # portadas y muestras se quedan: el juego las enseña bloqueadas
BASE_ALBUM = "music_package_0"                               # las canciones que vienen con el juego
SCENE = "UnityEngine.ResourceManagement.ResourceProviders.SceneInstance"
START_CLASS = "WelcomeProgram"
OPTIONS, OPTIONS_FIELD = "OptionSelect", "m_GmButtons"       # la pantalla de opciones y su campo con los botones de prueba
# Componentes cuyo objeto es solo para depurar: esos botones, el contador de fotogramas, el editor de peces, la consola de mensajes, el
# panel de órdenes con su botón flotante y el servidor de las pruebas automáticas, que escucha en la red. Los tres últimos no los carga nadie.
DEBUG_CLASSES = "GMButton", "FPSCounter", "PnlEditorFishDebug", "DebugLogManager", "GmPanelBindings", "GmFloatingButton", "PocoManager"
HIDDEN_CLASSES = OPTIONS, *DEBUG_CLASSES


# ---- Contenido de pago
def is_paid(album):
    """De pago salvo que el álbum diga que es gratis (free, que es lo que mira el juego: se consigue jugando) o que no se compra."""
    return album.get("needPurchase") is not False and album.get("free") is not True


def album_list(data):
    albums = data.table("albums")
    need(albums, "no se puede leer la lista de álbumes")
    found = [a for a in albums if a.get("jsonName")]
    # El juego no lee needPurchase. Solo puede contradecir a free en el álbum base, que se tiene al comprar el juego.
    odd = [a for a in found if not is_paid(a) and a.get("free") is not True and a.get("uid") != BASE_ALBUM]
    need(not odd, "hay álbumes que dicen que no se compran y que no son gratis:", len(odd))
    return found


def requests(song):
    """(clase, clave de Addressables) de lo que pide una canción."""
    for field in (COVER, "demo", MUSIC, "hexieCover"):
        if song.get(field):
            yield MUSIC if field == MUSIC else COVER, song[field]
    need(song.get("noteJson"), "una canción no dice cuáles son sus cartas")
    for d in DIFFICULTIES:
        yield CHART, song["noteJson"] + d


def paid_bundles(data):
    """{bundle: clases de lo que lleva} de los que solo tienen contenido de pago."""
    catalog, owned = data.catalog, defaultdict(set)
    for e in catalog.entries:
        if not e.bundle and e.needs >= 0:
            owned[catalog.home(e)].add(e.key)
    asked, kinds, keys, stems = defaultdict(set), defaultdict(set), set(), defaultdict(set)
    for album in album_list(data):
        songs = data.table(album["jsonName"])
        need(songs, "no se puede leer la tabla de un álbum")
        for song in songs:
            for kind, key in requests(song):
                for e in catalog.find(key):
                    bundle = catalog.home(e)
                    asked[bundle].add(is_paid(album))
                    kinds[bundle].add(kind)
                    keys.add(key)
                    if kind == MUSIC and key.endswith("_" + MUSIC):
                        stems[bundle].add(key[:-len(MUSIC)])
    paid = {}
    for bundle, who in asked.items():
        if True not in who:
            continue
        # Lo que ninguna tabla pide y empieza por el nombre de la canción es otra versión de su música, que el juego pide por su cuenta.
        others = {k for k in owned[bundle] - keys if not any(k.startswith(s) for s in stems[bundle])}
        if not kinds[bundle] & LEFT_OUT:
            if who == {True} and not others:
                paid[bundle] = kinds[bundle]
            continue
        need(kinds[bundle] <= LEFT_OUT, "un bundle de pago mezcla cartas o música con portadas")
        need(who == {True}, "un bundle mezcla cartas o música de pago con las de una canción gratis: no se pueden dejar fuera")
        need(not others, "un bundle mezcla cartas o música de pago con otras cosas: no se pueden dejar fuera")
        paid[bundle] = kinds[bundle]
    # Los bundles de cartas y de música empiezan por el nombre de su grupo. Uno que ningún álbum pide no se sabe qué es: fuera.
    groups = {b.key.partition("_")[0]: kind for b, kind in paid.items() if kind & LEFT_OUT}
    for e in catalog.entries:
        if e.bundle and e not in asked and e.key.partition("_")[0] in groups:
            paid[e] = groups[e.key.partition("_")[0]]
    return paid


def left_out(data):
    out = {b for b, kind in paid_bundles(data).items() if kind & LEFT_OUT}
    asking = [e for e in data.catalog.entries if not e.bundle and e.needs >= 0 and data.catalog.home(e) not in out and out & set(data.catalog.bundles(e))]
    need(not asking, "%d recursos que se quedan necesitan contenido de pago" % len(asking))
    return out


# ---- Paneles de depuración
def hidden(objects):
    """Los objetos de depuración. El juego apaga casi todos al arrancar, pero en los datos vienen activos."""
    found = [objects.owner(c) for name in DEBUG_CLASSES for c in objects.of_class(name)]
    for component in objects.of_class(OPTIONS):
        file, buttons = objects.read(component)[OPTIONS_FIELD]
        need(file == 0 and buttons in objects.children(objects.owner(component)), "la pantalla de opciones no es la esperada: no sé qué botones son de prueba")
        found.append(buttons)
    return list(dict.fromkeys(found))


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
        # El juego busca el texto de cada idioma por la posición de la canción, así que una fila de más al final no estorba.
        bad += (not rows) + sum(len(data.table(name + "_" + l) or ()) < len(rows) for l in languages)
    need(not bad, "faltan, no se leen o no cuadran %d tablas de álbum: el juego los daría por comprados" % bad)
    free = [song for a in album_list(data) if not is_paid(a) for song in data.table(a["jsonName"])]
    charts = [key for song in free for kind, key in requests(song) if kind == CHART and data.catalog.find(key)]
    return "álbumes: %d, en %d idiomas; canciones: %d, de ellas gratis %d, con %d cartas" % (len(names), len(languages), songs, len(free), len(charts))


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

"""Lector del catálogo JSON de Addressables 1.x (aa/catalog.json).

Resuelve una ruta de asset a los bundles que la contienen sin adivinar nombres
de archivo: los hashes de los bundles cambian con cada actualización del juego.
"""
import base64
import json
import struct
from collections import namedtuple

from .errors import UnexpectedFormat

BUNDLE_PROVIDER = "UnityEngine.ResourceManagement.ResourceProviders.AssetBundleProvider"
REQUIRED = ("m_InternalIds", "m_KeyDataString", "m_BucketDataString", "m_EntryDataString",
            "m_ExtraDataString", "m_ProviderIds")

Location = namedtuple("Location", "index internal_id provider dependency_key primary_key resource_type data_index")


def _b64(doc, name):
    try:
        return base64.b64decode(doc[name])
    except (ValueError, TypeError) as exc:
        raise UnexpectedFormat("El campo %s del catálogo no es base64 válido" % name) from exc


def read_object(data, offset):
    """Decodifica un objeto serializado por SerializationUtilities."""
    kind = data[offset]
    offset += 1
    if kind == 0:    # cadena ASCII
        (length,) = struct.unpack_from("<i", data, offset)
        return data[offset + 4:offset + 4 + length].decode("ascii", "replace")
    if kind == 1:    # cadena UTF-16
        (length,) = struct.unpack_from("<i", data, offset)
        return data[offset + 4:offset + 4 + length].decode("utf-16-le", "replace")
    if kind == 2:
        return struct.unpack_from("<H", data, offset)[0]
    if kind == 3:
        return struct.unpack_from("<I", data, offset)[0]
    if kind == 4:
        return struct.unpack_from("<i", data, offset)[0]
    if kind in (5, 6):   # Hash128 o Type: longitud de un byte y texto
        length = data[offset]
        return data[offset + 1:offset + 1 + length].decode("ascii", "replace")
    if kind == 7:    # objeto JSON: ensamblado, clase y texto UTF-16
        length = data[offset]
        assembly = data[offset + 1:offset + 1 + length].decode("ascii", "replace")
        offset += 1 + length
        length = data[offset]
        class_name = data[offset + 1:offset + 1 + length].decode("ascii", "replace")
        offset += 1 + length
        (length,) = struct.unpack_from("<i", data, offset)
        text = data[offset + 4:offset + 4 + length].decode("utf-16-le", "replace")
        return {"assembly": assembly, "class": class_name, "json": text}
    raise UnexpectedFormat("Tipo de clave %d desconocido en el catálogo" % kind)


class Catalog:
    def __init__(self, doc):
        missing = [name for name in REQUIRED if name not in doc]
        if missing:
            raise UnexpectedFormat("Al catálogo le faltan campos: %s" % ", ".join(missing))
        if doc.get("m_InternalIdPrefixes"):
            raise UnexpectedFormat("El catálogo usa prefijos de internalId; formato no soportado")
        self.internal_ids = doc["m_InternalIds"]
        self.providers = doc["m_ProviderIds"]
        for name, values in (("m_InternalIds", self.internal_ids), ("m_ProviderIds", self.providers)):
            if not isinstance(values, list) or not all(isinstance(v, str) for v in values):
                raise UnexpectedFormat("El campo %s del catálogo no es una lista de textos" % name)
        self._extra = _b64(doc, "m_ExtraDataString")
        key_data = _b64(doc, "m_KeyDataString")
        bucket_data = _b64(doc, "m_BucketDataString")
        entry_data = _b64(doc, "m_EntryDataString")
        try:
            self._parse(key_data, bucket_data, entry_data)
        except (struct.error, IndexError) as exc:
            raise UnexpectedFormat("El catálogo está truncado o tiene otra disposición: %s" % exc) from exc

    @classmethod
    def load(cls, path):
        with open(path, "r", encoding="utf-8") as handle:
            try:
                doc = json.load(handle)
            except ValueError as exc:
                raise UnexpectedFormat("catalog.json no es JSON válido: %s" % exc) from exc
        if not isinstance(doc, dict):
            raise UnexpectedFormat("catalog.json no es un objeto JSON")
        return cls(doc)

    def _parse(self, key_data, bucket_data, entry_data):
        (bucket_count,) = struct.unpack_from("<i", bucket_data, 0)
        pos = 4
        buckets = []
        for _ in range(bucket_count):
            key_offset, count = struct.unpack_from("<ii", bucket_data, pos)
            pos += 8
            entries = struct.unpack_from("<%di" % count, bucket_data, pos)
            pos += 4 * count
            buckets.append((key_offset, entries))
        (key_count,) = struct.unpack_from("<i", key_data, 0)
        if key_count != bucket_count:
            raise UnexpectedFormat("El catálogo declara %d claves y %d cubetas" % (key_count, bucket_count))
        for offset, _entries in buckets:
            # Los primeros 4 bytes son el número de claves. Un desplazamiento negativo
            # no es un error para Python: hay que comprobarlo a mano.
            if not 4 <= offset < len(key_data):
                raise UnexpectedFormat("Una clave del catálogo apunta fuera de sus datos: %d" % offset)
        self.keys = [read_object(key_data, offset) for offset, _entries in buckets]
        (entry_count,) = struct.unpack_from("<i", entry_data, 0)
        self.locations = []
        for index in range(entry_count):
            (internal, provider, dep_key, _dep_hash, data_index, primary, res_type) = struct.unpack_from(
                "<7i", entry_data, 4 + 28 * index)
            # Un índice negativo no es un error para Python: hay que comprobarlo a mano.
            if not (0 <= internal < len(self.internal_ids) and 0 <= provider < len(self.providers)
                    and 0 <= primary < key_count and -1 <= dep_key < key_count):
                raise UnexpectedFormat("La entrada %d del catálogo tiene índices fuera de rango" % index)
            self.locations.append(Location(
                index, self.internal_ids[internal], self.providers[provider],
                dep_key if dep_key >= 0 else None, primary, res_type, data_index))
        self._by_key = {}
        for key_index, (_offset, entries) in enumerate(buckets):
            for entry in entries:
                if not 0 <= entry < entry_count:
                    raise UnexpectedFormat("Una cubeta apunta a la entrada %d, que no existe" % entry)
            self._by_key[key_index] = entries
        self._by_internal = {}
        for location in self.locations:
            self._by_internal.setdefault(location.internal_id.lower(), []).append(location)

    def find(self, internal_id):
        """Ubicaciones cuyo internalId coincide (sin distinguir mayúsculas)."""
        return list(self._by_internal.get(internal_id.lower(), ()))

    def asset_paths(self):
        """internalIds que son rutas de asset (no bundles)."""
        return [loc.internal_id for loc in self.locations if loc.provider != BUNDLE_PROVIDER]

    def dependencies(self, location):
        """Ubicaciones de bundle de las que depende un asset; la primera lo contiene."""
        if location.dependency_key is None:
            return []
        return [self.locations[i] for i in self._by_key.get(location.dependency_key, ())]

    def bundle_for(self, internal_id):
        """internalId del bundle que contiene el asset."""
        found = self.find(internal_id)
        if not found:
            raise UnexpectedFormat("El catálogo no contiene el asset %s" % internal_id)
        bundles = []
        for location in found:
            deps = self.dependencies(location)
            if deps and deps[0].provider == BUNDLE_PROVIDER:
                bundles.append(deps[0].internal_id)
        unique = sorted(set(bundles))
        if not unique:
            raise UnexpectedFormat("El asset %s no declara un bundle en el catálogo" % internal_id)
        if len(unique) > 1:
            raise UnexpectedFormat("El asset %s aparece en varios bundles: %s"
                                   % (internal_id, ", ".join(unique)))
        return unique[0]

    def extra(self, location):
        if location.data_index < 0:
            return None
        return read_object(self._extra, location.data_index)

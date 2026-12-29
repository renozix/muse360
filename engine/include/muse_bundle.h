// Archivos, series horneadas, bundles, Resources y lotes de carga. Dueño: datos.
#pragma once
#include "muse_serial.h"

// ---- Archivos. Se nombran por la huella de su ruta original relativa a los datos (regla de data/FORMAT.md). Detrás puede haber
// archivos sueltos o un paquete único con índice: abrir en la memoria USB es caro y el que llama no lo nota.
enum { MUSE_FILE_NONE = 0xFFFFFFFF };
bool muse_file_mount(const char* root);
uint32_t muse_file_open(uint64_t hash);                                  // MUSE_FILE_NONE si no existe
uint32_t muse_file_size(uint32_t file);
bool muse_file_read(uint32_t file, uint32_t at, void* to, uint32_t size);// bloquea; hilos de carga o carga síncrona
bool muse_file_keep(uint32_t file);                                     // un uso más; se devuelve con muse_file_close
void muse_file_close(uint32_t file);
uint64_t muse_file_hash_of_path(const char* path);                       // acepta la absoluta que ve C# y la relativa
// Los archivos que C# abre por su cuenta (catálogo, partida) van por la capa de archivos de libil2cpp, no por aquí.

// ---- Series
struct MusePack;
struct MuseSeries
{
	uint32_t index;                                  // 1..n mientras esté abierta
	MusePack* pack;
	const uint8_t* record;                           // fila de la serie en los metadatos del .mub
	const char* name;                                // en minúsculas; clave de los externos archive:/
	MuseId* ids;                                     // identificador de cada objeto, 0 mientras nadie lo haya pedido
	uint8_t** blocks;                                // bloques de 64 KiB ya sueltos
	bool is_scene, is_shared;
};
// Un .mub abierto: solo metadatos en memoria.
struct MusePack
{
	uint32_t file;
	uint64_t hash;
	MubFile mub;
	MuseSeries* series;
	uint32_t series_count, users;
	MuseId bundle;                                   // AssetBundle que lo abrió, o 0
};
MusePack* muse_pack_open(uint64_t hash);                                 // suma un uso
void muse_pack_close(MusePack* pack);
MuseSeries* muse_series_get(uint32_t index);
MuseSeries* muse_series_find(const char* lower_name);
// Traduce una referencia. Crea el identificador si hace falta, aunque el objeto no esté cargado. 0 si su archivo no está abierto.
MuseId muse_series_reference(const MuseSeries* series, int32_t file_id, int64_t path_id);
bool muse_series_locate(MuseId id, MuseSeries** series, uint32_t* object);
void muse_series_objects(MuseSeries* series, MuseArray<MuseId>* objects);// todos los suyos, estén o no cargados: el lote de una escena

// ---- Recursos (texturas, sonido, bytes sacados del objeto)
struct MuseResource { char kind[5]; uint32_t file, at, packed, loose, flags; uint16_t format; uint32_t parameters[11]; };
bool muse_resource_get(const MuseSeries* series, int32_t resource, MuseResource* out);
// Lee y suelta tramos [first, first + count) de 64 KiB en to. En el sonido, bytes tal cual.
bool muse_resource_read(const MuseResource* resource, uint32_t at, void* to, uint32_t size);

// ---- Lote de carga: un asset con su precarga, una escena o los ajustes del programa.
// Hilo de carga: calcula el cierre por referencias, lee, suelta, construye y lee los nativos, y sube sus recursos a memoria.
// Hilo principal, a trozos: publica todo, crea los gestionados, llena los guiones y despierta los nativos. Los GameObject de un
// prefab no despiertan. Nada del lote se ve desde fuera hasta que se publica entero.
// Al acabar, los objetos de una escena están publicados, unidos y llenos, pero sus GameObject y componentes siguen sin despertar:
// eso es de muse_awake_batch. Un ScriptableObject despierta con MuseTypeInfo::awake de la clase 114, si la tiene.
struct MuseBatch;
MuseBatch* muse_batch_new(const MuseId* wanted, uint32_t count);
bool muse_batch_read(MuseBatch* batch);                                  // hilo de carga; false si hay datos dañados
bool muse_batch_integrate(MuseBatch* batch, int64_t until_us);           // principal; true cuando acaba
const MuseId* muse_batch_objects(const MuseBatch* batch, uint32_t* count);
float muse_batch_progress(const MuseBatch* batch);
void muse_batch_free(MuseBatch* batch);
bool muse_load_now(const MuseId* wanted, uint32_t count);                // las tres cosas seguidas, en el principal

// ---- Bundles
struct MuseAssetBundle : MuseObject
{
	MusePack* pack;
	bool is_scenes;
	MuseArray<MuseId> loaded;                        // assets vivos que salieron de él
};
MuseAssetBundle* muse_bundle_open(const char* path, uint32_t crc);       // crc no se comprueba; repetido o ausente: NULL con aviso
void muse_bundle_unload(MuseAssetBundle* bundle, bool destroy_loaded);
// name NULL da todos. Por ruta entera, por archivo o sin extensión, sin mayúsculas. klass filtra e incluye subassets.
void muse_bundle_find(MuseAssetBundle* bundle, const char* name, Il2CppClass* klass, bool sub_assets, MuseArray<MuseId>* found);
bool muse_bundle_find_scene(const char* name_or_path, MuseSeries** scene);

// ---- Resources y archivos del programa
bool muse_player_data_open();                                            // globalgamemanagers y lo que arrastra
const uint8_t* muse_settings_read(int32_t class_id, MuseReader* reader); // objeto de ajustes sin instanciar; NULL si no está
void muse_resources_find(const char* path, Il2CppClass* klass, bool all, MuseArray<MuseId>* found);
const char* muse_build_scene_path(int32_t build_index);                  // NULL si no existe
int32_t muse_build_scene_index(const char* name_or_path);                // -1

struct MuseTextAsset : MuseObject { uint8_t* bytes; uint32_t size, text; };   // text: referencia débil al texto ya convertido

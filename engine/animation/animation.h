// Privado de animación: clips, controladores, propiedades unidas a sus objetos y máquina de estados.
#pragma once
#include "muse_media.h"
#include "muse_player.h"
#include "muse_render.h"
#include "muse_ui.h"
#include "muse_icalls.gen.h"

enum { MUSE_CLASS_RuntimeAnimatorController = 93, MUSE_CLASS_Motion = 207 };

// CRC32 de zlib, el de Animator.StringToHash. Se puede encadenar: seed es el resultado de lo anterior.
uint32_t anim_crc(uint32_t seed, const char* text, uint32_t length);
inline uint32_t anim_hash(const char* text) { return anim_crc(0, text, (uint32_t)strlen(text)); }

template<class T> struct AnimList : MuseArray<T>
{
	AnimList() { this->data = NULL; this->count = this->capacity = 0; }
	~AnimList() { this->clear(); }
	void add(const T& v) { this->push(v, MUSE_MEM_ANIMATION); }
};

// ---- clip.cpp
struct ClipKey { float time, c3, c2, c1, value; };                       // valor = ((c3·d + c2)·d + c1)·d + value, d desde time
struct ClipCurve { uint32_t first, count; };
enum { CURVE_DENSE = 0xFFFFFFFFu };                  // en count: no tiene claves, y first es su columna en ClipDense::samples
// Curvas grabadas a paso fijo. Se guarda la tabla porque un tramo por muestra ocuparía cinco veces más.
struct ClipDense { uint32_t frames, width; float rate, begin; MuseArray<float> samples; };      // un fotograma detrás de otro, con width columnas
struct ClipBinding
{
	uint32_t path, attribute;                        // CRC32
	MuseId script;                                   // MonoScript
	int32_t class_id;
	uint32_t curve;                                  // la primera; ocupa width
	uint8_t custom, width;
	bool reference;                                  // el valor es un índice de ClipData::references
};
struct ClipEvent { float time; char *function, *text; MuseId object; float number; int32_t integer; bool required; };
struct ClipData : MuseObject
{
	bool legacy, loop, generic_root, motion_float;
	float rate, length;
	int32_t wrap;
	MuseArray<ClipCurve> curves;
	MuseArray<ClipKey> keys;
	ClipDense dense;
	MuseArray<ClipBinding> bindings;
	MuseArray<MuseId> references;
	MuseArray<ClipEvent> events;                     // por tiempo
};
float clip_sample(const ClipData* clip, uint32_t curve, float time);
// Avisa a los guiones del objeto. Llama a C#.
void clip_fire(MuseId clip, uint32_t event, MuseId game_object);

// ---- controller.cpp
struct Condition { uint32_t mode, parameter; float threshold; };
struct Transition
{
	uint32_t first_condition, condition_count, target, full, id, user;
	float duration, offset, exit;
	int32_t interruption;
	bool has_exit, fixed, ordered, to_self;
};
struct State
{
	uint32_t name, path, full, tag;
	float speed;
	uint32_t speed_parameter;                        // multiplica la velocidad; 0 si no lo hay
	int32_t motion;                                  // índice en los clips del controlador, -1 sin movimiento
	uint32_t first, count;                           // transiciones
	bool write_defaults;
};
struct SelectorExit { uint32_t target, first_condition, condition_count; };
struct Selector { uint32_t first, count; bool entry; };
struct Machine
{
	MuseArray<State> states;
	MuseArray<Transition> transitions;               // las de cada estado y, desde any_first, las de cualquier estado
	MuseArray<Condition> conditions;
	MuseArray<Selector> selectors;
	MuseArray<SelectorExit> exits;
	uint32_t any_first, any_count, start;
};
struct Layer { uint32_t machine, name; float weight; bool additive; };
enum { PARAMETER_FLOAT = 1, PARAMETER_INT = 3, PARAMETER_BOOL = 4, PARAMETER_TRIGGER = 9, SELECTOR_BASE = 30000 };
union Value { float f; int32_t i; };
struct Parameter { uint32_t id; int32_t type; Value value; };
struct Label { uint32_t hash; char* text; };
struct BehaviourRange { uint32_t state, layer, first, count; };

// Propiedades que anima un grupo de clips. Cada una ocupa width números seguidos desde at.
enum PropertyKind
{
	PROPERTY_POSITION, PROPERTY_ROTATION, PROPERTY_SCALE, PROPERTY_RECT, PROPERTY_ACTIVE, PROPERTY_ENABLED, PROPERTY_FIELD, PROPERTY_FIELD_REFERENCE,
	PROPERTY_SPRITE, PROPERTY_SPRITE_COLOR, PROPERTY_ALPHA, PROPERTY_MATERIAL, PROPERTY_CAMERA_SIZE, PROPERTY_PARTICLE, PROPERTY_PLAY_ON_AWAKE
};
struct Property { uint32_t path, attribute; MuseId script; int32_t class_id; uint32_t at; uint8_t kind, width, part; };
struct Layout
{
	struct Use { MuseId clip; MuseArray<uint16_t> property; };           // por cada unión del clip; 0xFFFF si no se anima
	MuseArray<Property> properties;
	MuseArray<Use> uses;
	uint32_t floats;
	bool built;
};
void layout_build(Layout* layout, const MuseId* clips, uint32_t count);
void layout_clear(Layout* layout);
// Escribe en pose las propiedades que anima el clip y las marca en mask.
void layout_sample(const Layout* layout, uint32_t use, float time, float* pose, uint8_t* mask);
// Mezcla: to = de a hacia b, con b en su peso.
void property_mix(const Property& property, float* to, const float* a, const float* b, float weight);
inline MuseId pose_id(const float* v) { MuseId id; memcpy(&id, v, 4); return id; }

struct RuntimeData : MuseObject { Layout layout; };
struct ControllerData : RuntimeData
{
	MuseArray<Layer> layers;
	MuseArray<Machine> machines;
	MuseArray<Parameter> parameters;
	MuseArray<Label> labels;                         // por hash
	MuseArray<MuseId> clips, behaviours;
	MuseArray<BehaviourRange> ranges;
	MuseArray<uint32_t> range_items;                 // índices de behaviours
	bool odd;                                        // trae algo sin escribir
};
struct OverrideData : RuntimeData { MuseId controller; MuseArray<MuseId> pairs; };     // original y sustituto alternados
const ControllerData* controller_base(MuseId controller);               // NULL si falta
Layout* controller_layout(MuseId controller);                            // el del propio o el del sustituto
const char* controller_label(const ControllerData* controller, uint32_t hash);

// ---- bound.cpp: las propiedades de un Layout unidas a los objetos de una jerarquía.
struct Slot { MuseId object; uint32_t offset; int32_t group; uint8_t op; };  // object 0: nadie la tiene. offset: campo del guion
struct MaterialGroup { MuseId renderer; int32_t name; float value[4]; };
struct Bound
{
	MuseArray<Slot> slots;
	MuseArray<float> defaults, values;
	MuseArray<MaterialGroup> materials;
	MuseArray<MuseId> renderers;                     // para el recorte; vacía si hay alguno que no se sabe si se ve
};
void bound_open(Bound* bound, const Layout* layout, MuseTransform* root);
void bound_close(Bound* bound);
bool bound_visible(const Bound* bound);
// Escribe bound->values. Con mask, solo lo marcado. Llama a C#: después no vale ningún puntero que se tuviera.
void bound_write(Bound* bound, const Layout* layout, const uint8_t* mask, bool transforms);
void bound_visit(const Bound* bound, const Layout* layout, MuseVisitor* visitor);

// ---- Tipos y llamadas entre archivos
void clip_types();
void controller_types();
void animator_types();
void legacy_types();
void legacy_update(float delta);

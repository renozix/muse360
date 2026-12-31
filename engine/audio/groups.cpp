// AudioMixer, AudioMixerGroup y AudioMixerSnapshot: el árbol de grupos, el volumen de cada uno en decibelios y los parámetros
// expuestos. De los efectos se hace uno: el atenuador que baja un grupo según lo que otros le envían. El resto y el tono se leen y no se hacen.
#include "audio.h"
#include <math.h>

namespace
{
enum { CLASS_MIXER = 241, CLASS_GROUP = 243, CLASS_SNAPSHOT = 245 };
const uint32_t NO_INDEX = 0xFFFFFFFFu;
enum { MOST_DEPTH = 32 };
// Clases de efecto. El volumen del grupo es uno más: su sitio dice si un envío sale antes o después de aplicarlo.
enum { EFFECT_VOLUME = -2, EFFECT_SEND = -3, EFFECT_DUCK = -5 };
enum { DUCK_THRESHOLD, DUCK_RATIO, DUCK_ATTACK, DUCK_RELEASE, DUCK_MAKEUP, DUCK_KNEE, DUCK_SIDECHAIN, DUCK_VALUES };      // el orden de los datos
typedef MixerGuid Guid;
typedef MixerGroup Group;
struct GroupRow { int32_t parent; uint32_t volume; bool mute, bypass; };
struct EffectRow { int32_t type; uint32_t group, target, level; bool bypass; uint32_t values[DUCK_VALUES]; };       // level y values: índices en Mixer::values
struct Exposed { uint32_t name, index; };
struct Mixer : MuseObject
{
	MuseId output, master, start;
	int32_t update_mode;
	MuseArray<MuseId> snapshots;
	MuseArray<GroupRow> rows;
	MuseArray<EffectRow> effects;
	uint32_t duck;                                               // el efecto que atenúa, o NO_INDEX
	MuseArray<Guid> guids, snapshot_guids;
	MuseArray<uint32_t> sizes;                                   // valores de cada instantánea, que van seguidos en all
	MuseArray<float> all, values;                                // values: los que valen ahora
	MuseArray<Exposed> exposed;
	bool settled;
};
struct Snapshot : MuseObject { MuseId mixer; Guid guid; };
MuseId duck_owner;                                           // el AudioMixer cuyo atenuador lleva la mezcla

Guid read_guid(MuseReader* r) { Guid g; for (int i = 0; i < 4; i++) g.word[i] = muse_read_u32(r); return g; }
void read_words(MuseReader* r) { muse_read_bytes(r, muse_read_count(r, 4) * 4); }
void read_text(MuseReader* r) { muse_read_bytes(r, muse_read_count(r, 1)); muse_read_align(r); }

// El primer atenuador al que alguien envía: sin envíos no bajaría nunca. Avisa de los efectos que se quedan sin hacer.
uint32_t find_duck(const Mixer* m)
{
	uint32_t duck = NO_INDEX;
	for (uint32_t i = 0; i < m->effects.count && duck == NO_INDEX; i++)
	{
		const EffectRow& e = m->effects[i];
		if (e.type == EFFECT_SEND && !e.bypass && e.target < m->effects.count && m->effects[e.target].type == EFFECT_DUCK && !m->effects[e.target].bypass) duck = e.target;
	}
	for (uint32_t i = 0; i < m->effects.count; i++)
	{
		const EffectRow& e = m->effects[i];
		const bool done = e.bypass || e.type == EFFECT_VOLUME || (duck != NO_INDEX && (i == duck || (e.type == EFFECT_SEND && e.target == duck)));
		if (!done) muse_warn_once("AudioMixer: efectos sin hacer", NULL);
	}
	return duck;
}
bool read_mixer(MuseObject* o, MuseReader* r)
{
	Mixer* m = (Mixer*)o;
	m->name = muse_read_string(r, MUSE_MEM_AUDIO);
	m->output = muse_read_reference(r);
	m->master = muse_read_reference(r);
	for (uint32_t n = muse_read_count(r, 12); n-- && !r->failed; ) m->snapshots.push(muse_read_reference(r), MUSE_MEM_AUDIO);
	muse_read_align(r);
	m->start = muse_read_reference(r);
	muse_read_f32(r);
	muse_read_bool(r); muse_read_align(r);
	m->update_mode = muse_read_i32(r); muse_read_align(r);
	for (uint32_t n = muse_read_count(r, 16); n-- && !r->failed; )
	{
		GroupRow g;
		g.parent = muse_read_i32(r);
		g.volume = muse_read_u32(r);
		muse_read_u32(r);
		g.mute = muse_read_bool(r);
		muse_read_bool(r);
		g.bypass = muse_read_bool(r); muse_read_align(r);
		m->rows.push(g, MUSE_MEM_AUDIO);
	}
	for (uint32_t n = muse_read_count(r, 16); n-- && !r->failed; ) m->guids.push(read_guid(r), MUSE_MEM_AUDIO);
	for (uint32_t n = muse_read_count(r, 28); n-- && !r->failed; )
	{
		EffectRow e;
		memset(&e, 0, sizeof(e));
		e.type = muse_read_i32(r);
		e.group = muse_read_u32(r); e.target = muse_read_u32(r); e.level = muse_read_u32(r);
		muse_read_u32(r);
		e.bypass = muse_read_bool(r) || (e.group < m->rows.count && m->rows[e.group].bypass); muse_read_align(r);
		const uint32_t count = muse_read_count(r, 4);
		for (uint32_t i = 0; i < count; i++) { const uint32_t v = muse_read_u32(r); if (i < DUCK_VALUES) e.values[i] = v; }
		if (e.type == EFFECT_DUCK && count != DUCK_VALUES) e.type = 0;       // no es el que se conoce: cuenta como efecto sin hacer
		m->effects.push(e, MUSE_MEM_AUDIO);
	}
	m->duck = find_duck(m);
	muse_read_bytes(r, muse_read_count(r, 16) * 16);
	muse_read_u32(r);
	for (uint32_t n = muse_read_count(r, 16); n-- && !r->failed; )
	{
		muse_read_u32(r);
		const uint32_t count = muse_read_count(r, 4);
		m->sizes.push(count, MUSE_MEM_AUDIO);
		for (uint32_t i = 0; i < count; i++) m->all.push(muse_read_f32(r), MUSE_MEM_AUDIO);
		read_words(r); read_words(r);
	}
	for (uint32_t n = muse_read_count(r, 16); n-- && !r->failed; ) m->snapshot_guids.push(read_guid(r), MUSE_MEM_AUDIO);
	read_text(r); read_text(r); read_text(r);
	const uint32_t names = muse_read_count(r, 4);
	for (uint32_t i = 0; i < names && !r->failed; i++) { const Exposed e = { muse_read_u32(r), NO_INDEX }; m->exposed.push(e, MUSE_MEM_AUDIO); }
	const uint32_t indices = muse_read_count(r, 4);
	for (uint32_t i = 0; i < indices && !r->failed; i++) { const uint32_t v = muse_read_u32(r); if (i < m->exposed.count) m->exposed[i].index = v; }
	return !r->failed;
}
bool read_group(MuseObject* o, MuseReader* r)
{
	Group* g = (Group*)o;
	g->name = muse_read_string(r, MUSE_MEM_AUDIO);
	g->mixer = muse_read_reference(r);
	g->guid = read_guid(r);
	for (uint32_t n = muse_read_count(r, 12); n-- && !r->failed; ) g->children.push(muse_read_reference(r), MUSE_MEM_AUDIO);
	muse_read_align(r);
	return !r->failed;
}
bool read_snapshot(MuseObject* o, MuseReader* r)
{
	Snapshot* s = (Snapshot*)o;
	s->name = muse_read_string(r, MUSE_MEM_AUDIO);
	s->mixer = muse_read_reference(r);
	s->guid = read_guid(r);
	return !r->failed;
}
void visit_mixer(MuseObject* o, MuseVisitor* v)
{
	const Mixer* m = (const Mixer*)o;
	muse_visit(v, m->output); muse_visit(v, m->master); muse_visit(v, m->start);
	for (uint32_t i = 0; i < m->snapshots.count; i++) muse_visit(v, m->snapshots[i]);
}
void visit_group(MuseObject* o, MuseVisitor* v)
{
	const Group* g = (const Group*)o;
	muse_visit(v, g->mixer);
	for (uint32_t i = 0; i < g->children.count; i++) muse_visit(v, g->children[i]);
}
void visit_snapshot(MuseObject* o, MuseVisitor* v) { muse_visit(v, ((const Snapshot*)o)->mixer); }
void destruct_mixer(MuseObject* o)
{
	Mixer* m = (Mixer*)o;
	if (duck_owner != 0 && duck_owner == m->id) { duck_owner = 0; mixer_duck(NULL); }
	m->snapshots.clear(); m->rows.clear(); m->effects.clear(); m->guids.clear(); m->snapshot_guids.clear(); m->sizes.clear(); m->all.clear(); m->values.clear(); m->exposed.clear();
}
void destruct_group(MuseObject* o) { ((Group*)o)->children.clear(); }

#define AUDIO "UnityEngine.AudioModule", "UnityEngine.Audio"
MuseTypeInfo mixer_type = { CLASS_MIXER, "AudioMixer", NULL, sizeof(Mixer), MUSE_TYPE_ASSET, AUDIO, 0x4e260caa166b59f6ull, NULL, read_mixer, NULL, NULL, NULL, visit_mixer, destruct_mixer };
MuseTypeInfo group_type = { CLASS_GROUP, "AudioMixerGroup", NULL, sizeof(Group), MUSE_TYPE_ASSET, AUDIO, 0x749e9eec53e25cfaull, NULL, read_group, NULL, NULL, NULL, visit_group, destruct_group };
MuseTypeInfo snapshot_type = { CLASS_SNAPSHOT, "AudioMixerSnapshot", NULL, sizeof(Snapshot), MUSE_TYPE_ASSET, AUDIO, 0xbc1112d9c9f4a3e0ull, NULL, read_snapshot, NULL, NULL, NULL, visit_snapshot, NULL };

template<class T> T* typed(MuseId id, int32_t class_id) { MuseObject* o = muse_object_find(id); return o && o->type->class_id == class_id ? (T*)o : NULL; }

float value_at(const Mixer* m, uint32_t index, float otherwise) { return index < m->values.count ? m->values[index] : otherwise; }
float from_db(float db) { return db <= -80 ? 0 : powf(10, db * 0.05f); }
float share_of(float seconds) { return seconds > 0 ? 1 - expf(-(float)AUDIO_BLOCK / (seconds * AUDIO_RATE)) : 1; }       // parte del camino en un bloque
// Lleva a la mezcla el atenuador con los valores de ahora. La mezcla solo tiene sitio para el de un AudioMixer.
void set_duck(const Mixer* m)
{
	if (m->duck == NO_INDEX) return;
	if (duck_owner != m->id && typed<Mixer>(duck_owner, CLASS_MIXER) != NULL) { muse_warn_once("AudioMixer: solo se hace un atenuador a la vez", NULL); return; }
	const uint32_t* at = m->effects[m->duck].values;
	const float ratio = value_at(m, at[DUCK_RATIO], 1), knee = value_at(m, at[DUCK_KNEE], 0);
	if (value_at(m, at[DUCK_SIDECHAIN], 1) < 1) muse_warn_once("AudioMixer: el atenuador solo oye lo que le envian, no su propio grupo", NULL);
	Duck d;
	d.threshold = value_at(m, at[DUCK_THRESHOLD], 0); d.slope = ratio > 1 ? 1 / ratio - 1 : 0; d.knee = knee > 0 ? knee : 0; d.makeup = value_at(m, at[DUCK_MAKEUP], 0);
	d.attack = share_of(value_at(m, at[DUCK_ATTACK], 0)); d.release = share_of(value_at(m, at[DUCK_RELEASE], 0));
	duck_owner = m->id;
	mixer_duck(&d);
}
// Pone los valores de una instantánea. Sin ella, los de la primera.
void settle(Mixer* m, const Snapshot* s)
{
	uint32_t at = 0, which = 0;
	for (uint32_t i = 0; s != NULL && i < m->snapshot_guids.count; i++) if (m->snapshot_guids[i] == s->guid) which = i;
	for (uint32_t i = 0; i < which && i < m->sizes.count; i++) at += m->sizes[i];
	m->values.count = 0;
	for (uint32_t i = 0; which < m->sizes.count && i < m->sizes[which]; i++) m->values.push(m->all[at + i], MUSE_MEM_AUDIO);
	m->settled = true;
	set_duck(m);
}
Mixer* ready(Mixer* m) { if (m != NULL && !m->settled) settle(m, typed<Snapshot>(m->start, CLASS_SNAPSHOT)); return m; }
float* parameter(Mixer* m, Il2CppString* name)
{
	const uint32_t hash = (uint32_t)muse_Animator_StringToHash(name);        // el mismo CRC32 con el que vienen en los datos
	for (uint32_t i = 0; i < m->exposed.count; i++) if (m->exposed[i].name == hash && m->exposed[i].index < m->values.count) return &m->values[m->exposed[i].index];
	muse_warn_once("AudioMixer: parámetro sin exponer", NULL);
	return NULL;
}
void search(const Group* g, const char* above, const char* wanted, int depth, MuseArray<MuseId>* found)
{
	char path[256];
	snprintf(path, sizeof(path), "%s%s%s", above, above[0] ? "/" : "", muse_object_name(g));
	if (strstr(path, wanted) != NULL) found->push(g->id, MUSE_MEM_AUDIO);
	for (uint32_t i = 0; depth < MOST_DEPTH && i < g->children.count; i++) if (const Group* child = typed<Group>(g->children[i], CLASS_GROUP)) search(child, path, wanted, depth + 1, found);
}
Mixer* self_mixer(Il2CppObject* self) { return ready(muse_self<Mixer>(self)); }
}

void groups_types()
{
	MuseTypeInfo* all[] = { &mixer_type, &group_type, &snapshot_type };
	for (MuseTypeInfo* t : all) { t->base = muse_type_by_id(MUSE_CLASS_Object); muse_type_register(t); }
}

GroupPath group_path(MuseId id)
{
	GroupPath p = { 1, 0, false };
	const Group* g = typed<Group>(id, CLASS_GROUP);
	Mixer* m = g ? ready(typed<Mixer>(g->mixer, CLASS_MIXER)) : NULL;
	if (m == NULL) return p;
	if (m->duck != NO_INDEX && duck_owner != m->id) set_duck(m);             // por si el que ocupaba el sitio ya no está
	const uint32_t duck = duck_owner == m->id ? m->duck : NO_INDEX;
	uint32_t at = 0;
	while (at < m->guids.count && !(m->guids[at] == g->guid)) at++;
	for (int depth = 0; at < m->rows.count && depth < MOST_DEPTH; depth++)
	{
		const GroupRow& row = m->rows[at];
		if (row.mute) { p.gain = 0; break; }
		const float before = p.gain;
		p.gain *= from_db(value_at(m, row.volume, 0));
		bool applied = false;
		for (uint32_t i = 0; duck != NO_INDEX && i < m->effects.count; i++)
		{
			const EffectRow& e = m->effects[i];
			if (e.group != at) continue;
			if (e.type == EFFECT_VOLUME) applied = true;
			else if (i == duck) p.ducked = true;
			else if (e.type == EFFECT_SEND && !e.bypass && e.target == duck) p.send += (applied ? p.gain : before) * from_db(value_at(m, e.level, 0));
		}
		if (row.parent < 0) break;
		at = (uint32_t)row.parent;
	}
	return p;
}

// ---- C#
Il2CppArray* muse_AudioMixer_FindMatchingGroups(Il2CppObject* self, Il2CppString* subPath)
{
	const Mixer* m = self_mixer(self);
	char wanted[256];
	muse_string_utf8(subPath, wanted, sizeof(wanted));
	MuseArray<MuseId> found = { NULL, 0, 0 };
	if (const Group* master = typed<Group>(m->master, CLASS_GROUP)) search(master, "", wanted, 0, &found);
	Il2CppArray* a = muse_managed_array(muse_type_class(&group_type), found.data, found.count);
	found.clear();
	return a;
}
Il2CppObject* muse_AudioMixer_FindSnapshot(Il2CppObject* self, Il2CppString* name)
{
	const Mixer* m = self_mixer(self);
	char wanted[256];
	muse_string_utf8(name, wanted, sizeof(wanted));
	for (uint32_t i = 0; i < m->snapshots.count; i++) { const Snapshot* s = typed<Snapshot>(m->snapshots[i], CLASS_SNAPSHOT); if (s && strcmp(muse_object_name(s), wanted) == 0) return muse_managed_id(s->id); }
	return NULL;
}
bool muse_AudioMixer_GetFloat(Il2CppObject* self, Il2CppString* name, float* value)
{
	const float* v = parameter(self_mixer(self), name);
	*value = v ? *v : 0;
	return v != NULL;
}
bool muse_AudioMixer_SetFloat(Il2CppObject* self, Il2CppString* name, float value)
{
	float* v = parameter(self_mixer(self), name);
	if (v == NULL) return false;
	if (*v != value) { *v = value; set_duck(self_mixer(self)); sources_regroup(); }
	return true;
}
bool muse_AudioMixer_ClearFloat(Il2CppObject* self, Il2CppString* name)
{
	Mixer* m = self_mixer(self);
	const float* v = parameter(m, name);
	if (v == NULL) return false;
	const uint32_t at = (uint32_t)(v - m->values.data);
	const float now = *v;
	MuseArray<float> kept = { NULL, 0, 0 };
	for (uint32_t i = 0; i < m->values.count; i++) kept.push(m->values[i], MUSE_MEM_AUDIO);
	settle(m, typed<Snapshot>(m->start, CLASS_SNAPSHOT));
	for (uint32_t i = 0; i < m->values.count && i < kept.count; i++) if (i != at) m->values[i] = kept[i];
	kept.clear();
	set_duck(m);
	if (at < m->values.count && m->values[at] != now) sources_regroup();
	return true;
}
// El cambio es inmediato: no se reparte en timeToReach.
void muse_AudioMixer_TransitionToSnapshotInternal(Il2CppObject* self, Il2CppObject* snapshot, float) { settle(self_mixer(self), muse_argument<Snapshot>(snapshot)); sources_regroup(); }
Il2CppObject* muse_AudioMixer_get_outputAudioMixerGroup(Il2CppObject* self) { return muse_managed_id(self_mixer(self)->output); }
void muse_AudioMixer_set_outputAudioMixerGroup(Il2CppObject* self, Il2CppObject* value) { self_mixer(self)->output = muse_id(muse_argument<Group>(value)); }
int32_t muse_AudioMixer_get_updateMode(Il2CppObject* self) { return self_mixer(self)->update_mode; }
void muse_AudioMixer_set_updateMode(Il2CppObject* self, int32_t value) { self_mixer(self)->update_mode = value; }
Il2CppObject* muse_AudioMixerGroup_get_audioMixer(Il2CppObject* self) { return muse_managed_id(muse_self<Group>(self)->mixer); }
Il2CppObject* muse_AudioMixerSnapshot_get_audioMixer(Il2CppObject* self) { return muse_managed_id(muse_self<Snapshot>(self)->mixer); }

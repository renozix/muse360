// Une cada propiedad animada con el objeto que la tiene, y la lee y la escribe.
#include "animation.h"

namespace
{
struct MonoScriptView : MuseObject { int32_t order; char *assembly, *space, *class_name; };      // como el de objects/script.cpp

Il2CppClass* script_class(MuseId id)
{
	const MuseObject* o = muse_object_find(id);
	if (o == NULL || o->type->class_id != MUSE_CLASS_MonoScript || o->type->size != sizeof(MonoScriptView)) return NULL;
	const MonoScriptView* s = (const MonoScriptView*)o;
	return s->class_name ? muse_script_find(s->assembly, s->space, s->class_name) : NULL;
}

// Ruta con puntos cuyo CRC32 es hash. Los planes son cortos y se recorren una vez por unión.
bool find_path(const MusePlan* plan, uint32_t hash, uint32_t seed, char* path, uint32_t at, uint32_t size)
{
	for (uint32_t i = 0; plan != NULL && i < plan->count; i++)
	{
		const MusePlanField& f = plan->fields[i];
		const uint32_t n = (uint32_t)strlen(f.name);
		if (f.kind == MUSE_FIELD_SKIP || at + n + 2 > size) continue;
		memcpy(path + at, f.name, n + 1);
		const uint32_t crc = anim_crc(seed, f.name, n);
		if (crc == hash) return true;
		if ((f.kind == MUSE_FIELD_BITS || f.kind == MUSE_FIELD_STRUCT) && f.inner != NULL)
		{
			path[at + n] = '.';
			if (find_path(f.inner, hash, anim_crc(crc, ".", 1), path, at + n + 1, size)) return true;
		}
	}
	return false;
}

bool bind_field(MuseMonoBehaviour* b, const Property& p, Slot* s)
{
	static struct { Il2CppClass* klass; uint32_t hash, offset; uint8_t op; } known[64];      // la misma clase se une cientos de veces
	if (b->script == NULL) return false;
	Il2CppClass* k = b->script->klass;
	auto& c = known[((uintptr_t)k >> 4 ^ p.attribute) & 63];
	if (c.klass != k || c.hash != p.attribute)
	{
		char path[256];
		const MusePlan* plan = b->script->plan ? b->script->plan : muse_plan_of_class(k);
		uint32_t offset = 0;
		const MusePlanField* f = find_path(plan, p.attribute, 0, path, 0, sizeof(path)) ? muse_plan_find(plan, path, &offset) : NULL;
		c.klass = k; c.hash = p.attribute; c.offset = offset;
		c.op = f == NULL ? 0 : f->kind == MUSE_FIELD_REFERENCE ? (uint8_t)MUB_PPTR : f->kind == MUSE_FIELD_BITS ? f->op : 0;
	}
	if (c.op == 0 || (c.op == MUB_PPTR) != (p.kind == PROPERTY_FIELD_REFERENCE)) return false;
	s->offset = c.offset;
	s->op = c.op;
	return true;
}

// Los materiales guardan solo 28 bits del CRC32 del nombre de la propiedad.
int32_t material_name(uint32_t hash)
{
	for (RNameId id = 1;; id++)
	{
		const char* text = render_name_text(id);
		if (text == NULL || *text == 0) return 0;
		if ((anim_hash(text) & 0x0FFFFFFF) == (hash & 0x0FFFFFFF)) return id;
	}
}

MuseComponent* component_of(MuseGameObject* go, int32_t class_id)
{
	for (uint32_t i = 0; i < go->components.count; i++) if (muse_type_is(go->components[i]->type, class_id)) return go->components[i];
	return NULL;
}

void bind(Bound* b, const Property& p, MuseGameObject* go, Slot* s)
{
	s->group = -1;
	if (p.kind == PROPERTY_ACTIVE) { s->object = go->id; return; }
	if (p.class_id == MUSE_CLASS_MonoBehaviour)
	{
		Il2CppClass* want = script_class(p.script);
		for (uint32_t i = 0; i < go->components.count && s->object == 0; i++)
		{
			MuseMonoBehaviour* m = (MuseMonoBehaviour*)go->components[i];
			if (m->type->class_id != MUSE_CLASS_MonoBehaviour || m->script == NULL) continue;
			if (want != NULL && m->script->klass != want && !il2cpp_class_is_subclass_of(m->script->klass, want, false)) continue;
			// Sin el MonoScript vale el primero que tenga el campo, pero "habilitado" lo tienen todos.
			if (p.kind == PROPERTY_ENABLED ? want != NULL : bind_field(m, p, s)) s->object = m->id;
		}
		return;
	}
	MuseComponent* c = component_of(go, p.class_id);
	if (c == NULL) return;
	if (p.kind == PROPERTY_MATERIAL)
	{
		const MuseRenderer* r = (const MuseRenderer*)c;
		const int32_t name = muse_type_is(c->type, MUSE_CLASS_Renderer) && r->materials.count ? material_name(p.attribute) : 0;
		if (name == 0) { muse_warn_once("propiedad de material animada sin nombre conocido", NULL); return; }
		for (s->group = 0; s->group < (int32_t)b->materials.count; s->group++) if (b->materials[s->group].renderer == c->id && b->materials[s->group].name == name) break;
		if (s->group == (int32_t)b->materials.count)
		{
			MaterialGroup g = { c->id, name, { 0, 0, 0, 0 } };
			MuseColor now = MuseColor();
			Il2CppObject* material = muse_managed_id(r->materials[0]);
			if (material) muse_Material_GetColorImpl_Injected(material, name, &now);
			memcpy(g.value, &now.r, 16);
			b->materials.push(g, MUSE_MEM_ANIMATION);
		}
	}
	s->object = c->id;
}

struct Number { union { uint8_t u8; int8_t i8; uint16_t u16; int16_t i16; uint32_t u32; int32_t i32; float f32; } v; uint32_t size; };
Number to_field(uint8_t op, float f)
{
	Number n;
	const int32_t i = (int32_t)__builtin_floorf(f + 0.5f);
	n.size = mub_width(op);
	n.v.u32 = 0;
	if (op == MUB_F32) n.v.f32 = f;
	else if (op == MUB_BOOL) n.v.u8 = f > 0.001f || f < -0.001f;
	else if (n.size == 1) n.v.u8 = (uint8_t)i;
	else if (n.size == 2) n.v.u16 = (uint16_t)i;
	else n.v.i32 = i;
	return n;
}
float from_field(uint8_t op, const void* p)
{
	switch (op)
	{
	case MUB_F32: { float f; memcpy(&f, p, 4); return f; }
	case MUB_BOOL: case MUB_U8: return *(const uint8_t*)p;
	case MUB_I8: return *(const int8_t*)p;
	case MUB_U16: return *(const uint16_t*)p;
	case MUB_I16: return *(const int16_t*)p;
	case MUB_U32: return (float)*(const uint32_t*)p;
	default: return (float)*(const int32_t*)p;
	}
}

float* rect_part(MuseRectTransform* t, uint8_t part)
{
	switch (part) { case 0: return &t->anchored.x; case 1: return &t->anchored.y; case 2: return &t->size_delta.x; case 3: return &t->size_delta.y; case 4: return &t->pivot.x; default: return &t->position.z; }
}

bool is_on(const MuseObject* o) { return muse_type_is(o->type, MUSE_CLASS_GameObject) ? ((const MuseGameObject*)o)->active_self : ((const MuseBehaviour*)o)->enabled; }

void read(const Bound* b, const Property& p, const Slot& s, float* v)
{
	MuseObject* o = muse_ref<MuseObject>(s.object);
	if (o == NULL) return;
	const MuseTransform* t = (const MuseTransform*)o;
	switch (p.kind)
	{
	case PROPERTY_POSITION: memcpy(v, &t->position, 12); break;
	case PROPERTY_ROTATION: memcpy(v, &t->rotation, 16); break;
	case PROPERTY_SCALE: memcpy(v, &t->scale, 12); break;
	case PROPERTY_RECT: *v = *rect_part((MuseRectTransform*)o, p.part); break;
	case PROPERTY_ACTIVE: case PROPERTY_ENABLED: *v = is_on(o); break;
	case PROPERTY_PLAY_ON_AWAKE: *v = ((const MuseAudioSource*)o)->play_on_awake; break;
	case PROPERTY_ALPHA: *v = ((const MuseCanvasGroup*)o)->alpha; break;
	case PROPERTY_MATERIAL: *v = b->materials[s.group].value[p.part]; break;
	case PROPERTY_PARTICLE: muse_particle_property(o->id, p.attribute, v, false); break;
	default:
		Il2CppObject* m = muse_managed(o);
		if (m == NULL) break;
		if (p.kind == PROPERTY_FIELD) *v = from_field(s.op, (char*)m + s.offset);
		else if (p.kind == PROPERTY_CAMERA_SIZE) *v = muse_Camera_get_orthographicSize(m);
		else if (p.kind == PROPERTY_SPRITE_COLOR) { MuseColor c; muse_SpriteRenderer_get_color_Injected(m, &c); *v = (&c.r)[p.part]; }
		else
		{
			const MuseId id = muse_id(muse_native(p.kind == PROPERTY_SPRITE ? muse_SpriteRenderer_get_sprite(m) : *(Il2CppObject**)((char*)m + s.offset)));
			memcpy(v, &id, 4);
		}
	}
}

// Devuelve true si cambió un campo de un guion. Lo que enciende y apaga objetos se deja para el final.
bool write(Bound* b, const Property& p, const Slot& s, const float* v)
{
	MuseObject* o = muse_ref<MuseObject>(s.object);
	if (o == NULL || (o->flags & MUSE_OBJECT_DESTROYING)) return false;
	MuseTransform* t = (MuseTransform*)o;
	switch (p.kind)
	{
	case PROPERTY_POSITION: if (memcmp(&t->position, v, 12) != 0) { const MuseVector3 a = { v[0], v[1], v[2] }; muse_transform_set_local(t, &a, NULL, NULL); } return false;
	case PROPERTY_ROTATION: if (memcmp(&t->rotation, v, 16) != 0) { const MuseQuaternion a = { v[0], v[1], v[2], v[3] }; muse_transform_set_local(t, NULL, &a, NULL); } return false;
	case PROPERTY_SCALE: if (memcmp(&t->scale, v, 12) != 0) { const MuseVector3 a = { v[0], v[1], v[2] }; muse_transform_set_local(t, NULL, NULL, &a); } return false;
	case PROPERTY_RECT:
	{
		MuseRectTransform* r = (MuseRectTransform*)o;
		float* to = rect_part(r, p.part);
		if (*to == *v) return false;
		if (p.part == 5) { const MuseVector3 a = { r->position.x, r->position.y, *v }; muse_transform_set_local(r, &a, NULL, NULL); }
		else { *to = *v; muse_rect_changed(r); }
		return false;
	}
	case PROPERTY_PLAY_ON_AWAKE: ((MuseAudioSource*)o)->play_on_awake = *v > 0.001f; return false;
	case PROPERTY_MATERIAL: b->materials[s.group].value[p.part] = *v; return false;
	case PROPERTY_PARTICLE: { float a = *v; if (!muse_particle_property(o->id, p.attribute, &a, true)) muse_warn_once("propiedad de partículas animada sin escribir", NULL); return false; }
	case PROPERTY_ACTIVE: case PROPERTY_ENABLED: return false;
	default: break;
	}
	Il2CppObject* m = muse_managed(o);
	if (m == NULL) return false;
	switch (p.kind)
	{
	case PROPERTY_ALPHA: muse_CanvasGroup_set_alpha(m, *v); return false;
	case PROPERTY_CAMERA_SIZE: muse_Camera_set_orthographicSize(m, *v); return false;
	case PROPERTY_SPRITE_COLOR:
	{
		MuseColor c;
		muse_SpriteRenderer_get_color_Injected(m, &c);
		if ((&c.r)[p.part] != *v) { (&c.r)[p.part] = *v; muse_SpriteRenderer_set_color_Injected(m, &c); }
		return false;
	}
	case PROPERTY_SPRITE:
	{
		Il2CppObject* sprite = muse_managed_id(pose_id(v));
		if (muse_SpriteRenderer_get_sprite(m) != sprite) muse_SpriteRenderer_set_sprite(m, sprite);
		return false;
	}
	case PROPERTY_FIELD:
	{
		const Number n = to_field(s.op, *v);
		void* at = (char*)m + s.offset;
		if (memcmp(at, &n.v, n.size) == 0) return false;
		memcpy(at, &n.v, n.size);
		return true;
	}
	default:
		Il2CppObject* value = muse_managed_id(pose_id(v));
		Il2CppObject** at = (Il2CppObject**)((char*)m + s.offset);
		if (*at == value) return false;
		il2cpp_gc_wbarrier_set_field(m, (void**)at, value);
		return true;
	}
}

// Un solo MaterialPropertyBlock prestado para todos: Set y Get copian su contenido.
void write_materials(const Bound* b)
{
	static uint32_t root;
	if (root == 0)
	{
		const Il2CppAssembly* a = il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule");
		Il2CppClass* k = a ? il2cpp_class_from_name(il2cpp_assembly_get_image(a), "UnityEngine", "MaterialPropertyBlock") : NULL;
		if (k == NULL) { muse_warn_once("material animado sin MaterialPropertyBlock", NULL); return; }
		Il2CppObject* block = il2cpp_object_new(k);
		root = muse_root_new(block);
		il2cpp_runtime_object_init(block);
	}
	Il2CppObject* block = muse_root_get(root);
	for (uint32_t i = 0; i < b->materials.count; i++)
	{
		const MaterialGroup& g = b->materials[i];
		Il2CppObject* renderer = muse_managed_id(g.renderer);
		if (renderer == NULL) continue;
		MuseVector4 v = { g.value[0], g.value[1], g.value[2], g.value[3] };
		muse_Renderer_Internal_GetPropertyBlock(renderer, block);
		muse_MaterialPropertyBlock_SetVectorImpl_Injected(block, g.name, &v);
		muse_Renderer_Internal_SetPropertyBlock(renderer, block);
	}
}

struct Walk { const Layout* layout; Bound* bound; bool unknown; };
void walk(Walk* w, MuseTransform* t, uint32_t path, bool root)
{
	MuseGameObject* go = t->game_object;
	if (go == NULL) return;
	for (uint32_t i = 0; i < w->layout->properties.count; i++)
	{
		const Property& p = w->layout->properties[i];
		if (p.path == path && w->bound->slots[i].object == 0) bind(w->bound, p, go, &w->bound->slots[i]);
	}
	for (uint32_t i = 0; i < go->components.count; i++)
	{
		const MuseComponent* c = go->components[i];
		if (!muse_type_is(c->type, MUSE_CLASS_Renderer)) continue;
		if (c->type->class_id == MUSE_CLASS_SpriteRenderer || c->type->class_id == MUSE_CLASS_MeshRenderer) w->bound->renderers.push(c->id, MUSE_MEM_ANIMATION);
		else w->unknown = true;
	}
	for (uint32_t i = 0; i < t->children.count; i++)
	{
		MuseTransform* child = t->children[i];
		const char* name = child->game_object && child->game_object->name ? child->game_object->name : "";
		walk(w, child, anim_crc(root ? 0 : anim_crc(path, "/", 1), name, (uint32_t)strlen(name)), false);
	}
}
}

void bound_open(Bound* b, const Layout* l, MuseTransform* root)
{
	bound_close(b);
	b->slots.resize(l->properties.count, MUSE_MEM_ANIMATION);
	b->defaults.resize(l->floats, MUSE_MEM_ANIMATION);
	b->values.resize(l->floats, MUSE_MEM_ANIMATION);
	Walk w = { l, b, false };
	walk(&w, root, 0, true);
	if (w.unknown) b->renderers.clear();
	for (uint32_t i = 0; i < l->properties.count; i++) read(b, l->properties[i], b->slots[i], &b->defaults[l->properties[i].at]);
	if (l->floats) memcpy(b->values.data, b->defaults.data, l->floats * 4);
}

void bound_close(Bound* b) { b->slots.clear(); b->defaults.clear(); b->values.clear(); b->materials.clear(); b->renderers.clear(); }

bool bound_visible(const Bound* b)
{
	for (uint32_t i = 0; i < b->renderers.count; i++) { const MuseRenderer* r = muse_ref<MuseRenderer>(b->renderers[i]); if (r != NULL && r->visible) return true; }
	return b->renderers.count == 0;
}

void bound_write(Bound* b, const Layout* l, const uint8_t* mask, bool transforms)
{
	struct Toggle { MuseId object; bool on; };
	AnimList<MuseId> changed;
	AnimList<Toggle> toggles;
	muse_guard("animación", [&]
	{
		for (uint32_t i = 0; i < l->properties.count; i++)
		{
			const Property& p = l->properties[i];
			const Slot& s = b->slots[i];
			if (s.object == 0 || (mask != NULL && !mask[i]) || (!transforms && p.kind <= PROPERTY_SCALE)) continue;
			const float* v = &b->values[p.at];
			if (p.kind == PROPERTY_ACTIVE || p.kind == PROPERTY_ENABLED)
			{
				const MuseObject* o = muse_object_find(s.object);
				const Toggle t = { s.object, *v > 0.001f || *v < -0.001f };
				if (o != NULL && is_on(o) != t.on) toggles.add(t);
			}
			else if (write(b, p, s, v) && (changed.count == 0 || changed[changed.count - 1] != s.object)) changed.add(s.object);
		}
		if (b->materials.count) write_materials(b);
	});
	for (uint32_t i = 0; i < changed.count; i++) if (MuseMonoBehaviour* m = muse_ref<MuseMonoBehaviour>(changed[i])) muse_message(m, MUSE_MSG_OnDidApplyAnimationProperties, NULL, NULL);
	for (uint32_t i = 0; i < toggles.count; i++)
	{
		MuseObject* o = muse_object_find(toggles[i].object);
		if (o == NULL) continue;
		if (o->type->class_id == MUSE_CLASS_GameObject) muse_game_object_set_active((MuseGameObject*)o, toggles[i].on);
		else muse_behaviour_set_enabled((MuseBehaviour*)o, toggles[i].on);
	}
}

void bound_visit(const Bound* b, const Layout* l, MuseVisitor* v)
{
	for (uint32_t i = 0; i < l->properties.count && i < b->slots.count; i++)
		if (l->properties[i].kind == PROPERTY_SPRITE || l->properties[i].kind == PROPERTY_FIELD_REFERENCE) { muse_visit(v, pose_id(&b->defaults[l->properties[i].at])); muse_visit(v, pose_id(&b->values[l->properties[i].at])); }
}

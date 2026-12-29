// Lienzos de la interfaz: mallas en el espacio del lienzo raíz, recorte, máscaras de plantilla y mezcla de dibujos seguidos.
#include "xenos.h"
#include <algorithm>

struct Canvas { RCanvasState state; u32 version; Vec<RCanvasItem> items; bool own_order, shown; RCanvas root; u32 serial; };
struct BakedVertex { float position[3]; u32 color; float uv[2]; };      // la misma disposición que LAYOUT_SPRITE: se copia de una vez
static_assert(sizeof(BakedVertex) == 24, "los 24 bytes de LAYOUT_SPRITE");
struct Item
{
	RCanvas canvas; int depth; RMatrix matrix; Vec<RUiVertex> vertices; Vec<u16> indices; Vec<RMaterial> materials; RMaterial pop; RTexture texture, alpha; float color[4], inherited;
	bool clipped, cull, cull_transparent, stale, transparent; RRect clip; RVec2 softness; const void* owner; Vec<BakedVertex> baked; float low[2], high[2]; u32 canvas_version;
};
static Pool<Canvas> canvases; static Pool<Item> items; static bool order_stale; static u32 canvas_serial;
struct Overlay { int order; u32 arrival, index; bool operator<(const Overlay& o) const { return order != o.order ? order < o.order : arrival < o.arrival; } };

static u32 dropped[5];
RCanvas render_canvas_create(void) { order_stale = true; const RCanvas h = canvases.create(); Canvas* c = canvases.get(h); if (c) c->serial = ++canvas_serial; return h; }
void render_canvas_destroy(RCanvas h) { Canvas* c = canvases.get(h); if (c) { c->items.drop(); canvases.destroy(h); order_stale = true; } }
void render_canvas_set(RCanvas h, const RCanvasState* s)
{
	Canvas* c = canvases.get(h); if (!c) return;
	if (memcmp(&c->state.local_to_world, &s->local_to_world, sizeof(RMatrix))) c->version++;
	if (c->state.enabled != s->enabled || c->state.parent != s->parent || c->state.override_sorting != s->override_sorting || !c->version) order_stale = true;
	c->state = *s; if (!c->version) c->version = 1;
}
RCanvasItem render_canvas_item_create(const void* owner)
{
	const RCanvasItem h = items.create(); Item* i = items.get(h); if (!i) { XLOG("xenos: no caben más elementos de lienzo"); return 0; }
	i->owner = owner; for (int k = 0; k < 4; k++) i->color[k] = 1.0f;
	i->inherited = 1.0f; matrix_identity(&i->matrix); order_stale = true; return h;
}
void render_canvas_item_destroy(RCanvasItem h) { Item* i = items.get(h); if (i) { i->vertices.drop(); i->indices.drop(); i->materials.drop(); i->baked.drop(); items.destroy(h); order_stale = true; } }
void render_canvas_item_place(RCanvasItem h, RCanvas canvas, int depth, const RMatrix* m)
{
	Item* i = items.get(h); if (!i) return;
	if (i->canvas != canvas || i->depth != depth) { i->canvas = canvas; i->depth = depth; i->stale = order_stale = true; }
	if (memcmp(&i->matrix, m, sizeof *m)) { i->matrix = *m; i->stale = true; }
}
void render_canvas_item_mesh(RCanvasItem h, const RUiVertex* v, uint32_t vertices, const uint16_t* x, uint32_t indices) { Item* i = items.get(h); if (i && vertices <= 65535) { i->vertices.assign(v, vertices); i->indices.assign(x, indices - indices % 3); i->stale = true; } }
const RUiVertex* render_canvas_item_vertices(RCanvasItem h, uint32_t* count) { Item* i = items.get(h); *count = i ? i->vertices.count : 0; return *count ? i->vertices.data : NULL; }
void render_canvas_item_materials(RCanvasItem h, const RMaterial* m, uint32_t n) { Item* i = items.get(h); if (i) i->materials.assign(m, n); }
void render_canvas_item_pop_material(RCanvasItem h, RMaterial m) { Item* i = items.get(h); if (i) i->pop = m; }
void render_canvas_item_textures(RCanvasItem h, RTexture main_texture, RTexture alpha) { Item* i = items.get(h); if (i) { i->texture = main_texture; i->alpha = alpha; } }
void render_canvas_item_color(RCanvasItem h, const float c[4], float inherited) { Item* i = items.get(h); if (i && (memcmp(i->color, c, 16) || i->inherited != inherited)) { memcpy(i->color, c, 16); i->inherited = inherited; i->stale = true; } }
void render_canvas_item_clip(RCanvasItem h, int enabled, const RRect* r, RVec2 softness) { Item* i = items.get(h); if (i) { i->clipped = enabled != 0 && r; if (r) i->clip = *r; i->softness = softness; } }
void render_canvas_item_flags(RCanvasItem h, int cull, int transparent) { Item* i = items.get(h); if (i) { i->cull = cull != 0; i->cull_transparent = transparent != 0; } }
void render_canvas_item_clear(RCanvasItem h) { Item* i = items.get(h); if (i) { i->vertices.count = i->indices.count = i->baked.count = i->materials.count = 0; i->pop = 0; i->texture = i->alpha = 0; i->clipped = false; i->stale = true; } }

// ---- Orden: cada lienzo raíz, o anidado con orden propio, lleva los elementos de los suyos por profundidad.
struct Placed { int depth; u32 arrival; RCanvasItem item; bool operator<(const Placed& o) const { return depth != o.depth ? depth < o.depth : arrival < o.arrival; } };
// A igual orden: el lienzo raíz que llegó antes y, dentro de él, el recorrido de su jerarquía.
struct Ranked { u32 root; int depth; u32 serial, index; bool operator<(const Ranked& o) const { return root != o.root ? root < o.root : depth != o.depth ? depth < o.depth : serial < o.serial; } };
static Vec<Ranked> ranked;
static void order_rebuild()
{
	order_stale = false; static Vec<Placed> placed; static Vec<u32> owner; owner.count = 0; owner.resize(canvases.top);
	for (u32 i = 0; i < canvases.top; i++) {
		Canvas* c = canvases.at(i); if (!c) continue;
		c->items.count = 0; c->shown = c->state.enabled != 0; c->own_order = !canvases.get(c->state.parent) || c->state.override_sorting; c->root = canvases.handle(i); RCanvas own = c->own_order ? c->root : 0;
		for (u32 k = 0; k < 32; k++) { const Canvas* p = canvases.get(canvases.get(c->root)->state.parent); if (!p) break; c->root = canvases.get(c->root)->state.parent; if (!p->state.enabled) c->shown = false; if (!own && (p->state.override_sorting || !canvases.get(p->state.parent))) own = c->root; }
		owner[i] = own;
	}
	placed.count = 0; for (u32 i = 0; i < items.top; i++) { const Item* t = items.at(i); if (t && canvases.get(t->canvas)) { const Placed p = { t->depth, i, items.handle(i) }; placed.push(p); } }
	std::sort(placed.data, placed.data + placed.count);
	for (u32 i = 0; i < placed.count; i++) { const Item* t = items.get(placed[i].item); const Canvas* c = canvases.get(t->canvas); Canvas* o = canvases.get(owner[(t->canvas & 0xFFFF) - 1]); if (c->shown && o) o->items.push(placed[i].item); }
	ranked.count = 0;
	for (u32 i = 0; i < canvases.top; i++) { const Canvas* c = canvases.at(i); if (!c || !c->own_order || !c->shown || !c->items.count) continue; const Canvas* root = canvases.get(c->root); const Ranked r = { root ? root->serial : c->serial, items.get(c->items[0])->depth, c->serial, i }; ranked.push(r); }
	std::sort(ranked.data, ranked.data + ranked.count);
}

static bool overlay(const Canvas* root) { return root->state.mode == RCANVAS_OVERLAY || (root->state.mode == RCANVAS_CAMERA && !root->state.camera); }
u32 canvas_count() { if (order_stale) order_rebuild(); return ranked.count; }
bool canvas_visible(u32 index, RCamera camera, u32 mask, int* layer_value, int* order, float position[3])
{
	const Canvas* c = index < ranked.count ? canvases.at(ranked[index].index) : NULL; if (!c) return false;
	const Canvas* root = canvases.get(c->root); if (!root || overlay(root) || !(mask >> (c->state.layer & 31) & 1) || (root->state.mode == RCANVAS_CAMERA && root->state.camera != camera)) return false;
	*layer_value = c->state.layer_value; *order = c->state.order; memcpy(position, &root->state.local_to_world.m[12], 12); return true;
}

void canvases_trace()
{
	const u32 n = canvas_count();
	for (u32 i = 0; i < canvases.top; i++) { const Canvas* c = canvases.at(i); if (c) XLOG("rastro: lienzo %u encendido=%d visto=%d propio=%d raiz=%u padre=%u modo=%d camara=%u capa=%d orden=%d/%d elementos=%u z=%.1f", (unsigned)canvases.handle(i), c->state.enabled, c->shown, c->own_order, (unsigned)c->root, (unsigned)c->state.parent, c->state.mode, (unsigned)c->state.camera, c->state.layer, c->state.layer_value, c->state.order, (unsigned)c->items.count, (double)c->state.local_to_world.m[14]); }
	XLOG("rastro: lienzos con orden=%u", (unsigned)n);
}

// ---- Dibujo
static bool item_bake(Item* t, const Canvas* root)
{
	if (!t->stale && t->canvas_version == root->version) return t->baked.count != 0;
	t->stale = false; t->canvas_version = root->version; RMatrix inverse, m; matrix_inverse(&inverse, &root->state.local_to_world); matrix_mul(&m, &inverse, &t->matrix); if (!t->baked.resize(t->vertices.count)) return false;
	const float tint[4] = { t->color[0], t->color[1], t->color[2], t->color[3] * t->inherited }; bool plain = true; for (int i = 0; i < 4; i++) if (tint[i] != 1.0f) plain = false;
	u32 alpha = 0; t->low[0] = t->low[1] = 1e30f; t->high[0] = t->high[1] = -1e30f;
	for (u32 i = 0; i < t->vertices.count; i++) {
		const RUiVertex& v = t->vertices[i]; BakedVertex& o = t->baked[i]; matrix_point(m.m, v.position, o.position); o.uv[0] = v.uv0.x; o.uv[1] = v.uv0.y;
		o.color = plain ? (u32)v.color.r << 24 | (u32)v.color.g << 16 | (u32)v.color.b << 8 | v.color.a : pack_color(v.color.r * tint[0] / 255.0f, v.color.g * tint[1] / 255.0f, v.color.b * tint[2] / 255.0f, v.color.a * tint[3] / 255.0f); alpha |= o.color & 255;
		for (int k = 0; k < 2; k++) { if (o.position[k] < t->low[k]) t->low[k] = o.position[k]; if (o.position[k] > t->high[k]) t->high[k] = o.position[k]; }
	}
	t->transparent = alpha == 0; return t->baked.count != 0;
}
static u32 item_layout(RMaterial h)
{
	const Material* m = material_get(h); const Shader* s = m ? shader_get(m->shader) : NULL; const u32 basic = 1u << RCHANNEL_POSITION | 1u << RCHANNEL_COLOR | 1u << RCHANNEL_UV0, more = s ? s->inputs & ~basic : 0;
	return !more ? LAYOUT_SPRITE : more == 1u << RCHANNEL_UV1 ? LAYOUT_UI2 : LAYOUT_UI;
}
enum Clip { CLIP_NONE, CLIP_CROSSES, CLIP_OUTSIDE };
static Clip item_clip(const Item* t)
{
	if (!t->clipped) return CLIP_NONE;
	const float x0 = t->clip.x, y0 = t->clip.y, x1 = x0 + t->clip.w, y1 = y0 + t->clip.h; if (t->high[0] <= x0 || t->low[0] >= x1 || t->high[1] <= y0 || t->low[1] >= y1) return CLIP_OUTSIDE;
	return t->low[0] >= x0 + t->softness.x && t->high[0] <= x1 - t->softness.x && t->low[1] >= y0 + t->softness.y && t->high[1] <= y1 - t->softness.y ? CLIP_NONE : CLIP_CROSSES;
}

static struct { const Item* items[512]; u32 count, vertices, indices; RMaterial material; Clip clip; } batch;
static void batch_flush(const Canvas* root, u32 state)
{
	if (!batch.count) return;
	const Item* t = batch.items[0]; Geometry g; g.layout = item_layout(batch.material); const u32 stride = layout_get(g.layout)->stride; g.bytes = batch.vertices * stride; g.count = batch.indices; g.primitive = XSDK_PRIMITIVE_TRIANGLE_LIST;
	volatile u32* v = ring_alloc(g.bytes, &g.address); volatile u32* o = v ? ring_alloc((batch.indices * 2 + 3) & ~3u, &g.indices) : NULL;
	if (v && o) {
		u32 base = 0, pair = 0, n = 0;
		for (u32 k = 0; k < batch.count; k++) {
			const Item* s = batch.items[k];
			if (g.layout == LAYOUT_SPRITE) {
				const u32 words = s->baked.count * 6; const u32* b = (const u32*)s->baked.data;
				if (words >= 64) memcpy((void*)v, (const void*)b, words * 4); else for (u32 w = 0; w < words; w++) v[w] = b[w];
				v += words;
			}
			else for (u32 i = 0; i < s->baked.count; i++) {
				const u32* b = (const u32*)&s->baked[i]; const u32* f = (const u32*)&s->vertices[i];
				if (g.layout == LAYOUT_UI) { v[0] = b[0]; v[1] = b[1]; v[2] = b[2]; for (u32 w = 3; w < 10; w++) v[w] = f[w]; v[10] = b[3]; for (u32 w = 11; w < 19; w++) v[w] = f[w]; v += 19; }
				else { for (u32 w = 0; w < 6; w++) v[w] = b[w]; v[6] = f[13]; v[7] = f[14]; v += 8; }
			}
			for (u32 i = 0; i < s->indices.count; i++) { pair = pair << 16 | (s->indices[i] + base); if (n++ & 1) *o++ = pair; }
			base += s->baked.count;
		}
		if (n & 1) *o = pair << 16;
		const Texture* x = texture_get(t->texture); const float r[4] = { t->clip.x, t->clip.y, t->clip.x + t->clip.w, t->clip.y + t->clip.h };
		draw_values_canvas(&root->state.local_to_world, t->texture, t->alpha, batch.clip == CLIP_CROSSES ? r : NULL, t->softness, x && x->desc.format == RFORMAT_A8);      // las páginas de texto solo traen alfa
		draw_material(batch.material, (batch.clip == CLIP_CROSSES ? KEYWORD_UI_CLIP : 0) | (t->alpha ? KEYWORD_EXTERNAL_ALPHA : 0), state, &g, 1);
	}
	batch.count = batch.vertices = batch.indices = 0;
}
static void item_draw(const Item* t, RMaterial material, Clip clip, const Canvas* root, u32 state)
{
	if (!material) material = material_default(true);
	if (batch.count) {
		const Item* a = batch.items[0]; const bool same = batch.material == material && batch.clip == clip && a->texture == t->texture && a->alpha == t->alpha && batch.count < 512 && batch.vertices + t->baked.count <= 65535 && batch.indices + t->indices.count <= 65532 &&
			(clip != CLIP_CROSSES || (!memcmp(&a->clip, &t->clip, sizeof a->clip) && !memcmp(&a->softness, &t->softness, sizeof a->softness)));
		if (!same) batch_flush(root, state);
	}
	batch.material = material; batch.clip = clip; batch.items[batch.count++] = t; batch.vertices += t->baked.count; batch.indices += t->indices.count;
}
static int stencil_reference(RMaterial m) { static RNameId n; if (!n) n = render_name_id("_Stencil"); RVec4 v; return render_material_get(m, n, &v) ? (int)v.x : 0; }

// Una máscara de plantilla se deshace cuando acaba lo que tapa. El módulo no ve la jerarquía, pero la referencia que
// escribe cada nivel crece (1, 3, 7...): al llegar otra de nivel igual o menor, o al final, las de encima ya sobran.
void canvas_draw(u32 index, u32 state)
{
	const Canvas* c = index < ranked.count ? canvases.at(ranked[index].index) : NULL; const Canvas* root = c ? canvases.get(c->root) : NULL; if (!root) return;
	static struct { const Item* item; int reference; Clip clip; } open[16]; u32 depth = 0; memset(dropped, 0, sizeof dropped); const u32 before = frame.stats.draws;
	for (u32 i = 0; i < c->items.count; i++) {
		Item* t = items.get(c->items[i]); if (!t || t->cull || !t->indices.count || !item_bake(t, root)) { dropped[!t ? 0 : t->cull ? 1 : 2]++; continue; }
		const Clip clip = item_clip(t); if (clip == CLIP_OUTSIDE) { dropped[3]++; continue; }
		const int reference = t->pop && t->materials.count ? stencil_reference(t->materials[0]) : 0;
		if (t->pop) while (depth && reference <= open[depth - 1].reference) { depth--; item_draw(open[depth].item, open[depth].item->pop, open[depth].clip, root, state); }
		if (t->transparent && t->cull_transparent && !t->pop) { dropped[4]++; continue; }
		if (!t->materials.count) item_draw(t, 0, clip, root, state);
		for (u32 k = 0; k < t->materials.count; k++) item_draw(t, t->materials[k], clip, root, state);
		if (t->pop) { if (depth < 16) { open[depth].item = t; open[depth].reference = reference; open[depth++].clip = clip; } else XLOG_ONCE("xenos: más de 16 máscaras anidadas en un lienzo"); }
	}
	while (depth) { depth--; item_draw(open[depth].item, open[depth].item->pop, open[depth].clip, root, state); }
	batch_flush(root, state); draw_textures(0, 0);
	if (tracing == 2) XLOG("    rastro: lienzo %u elementos=%u dibujos=%u; perdidos=%u tapados=%u sin malla=%u fuera=%u transparentes=%u", (unsigned)index, (unsigned)c->items.count, (unsigned)(frame.stats.draws - before), (unsigned)dropped[0], (unsigned)dropped[1], (unsigned)dropped[2], (unsigned)dropped[3], (unsigned)dropped[4]);
}

void scene_overlays()
{
	static Vec<Overlay> order; order.count = 0; const u32 n = canvas_count();
	for (u32 i = 0; i < n; i++) { const Canvas* c = canvases.at(ranked[i].index); const Canvas* root = c ? canvases.get(c->root) : NULL; if (!root || !overlay(root)) continue; const Overlay o = { c->state.order, i, i }; order.push(o); }
	if (!order.count) return;
	std::sort(order.data, order.data + order.count); target_set(0);
	// Un lienzo superpuesto está en píxeles, con el origen abajo a la izquierda.
	View v; memset(&v, 0, sizeof v); matrix_identity(&v.view); matrix_identity(&v.projection); v.projection.m[0] = 2.0f / (float)frame.width; v.projection.m[5] = 2.0f / (float)frame.height; v.projection.m[10] = -1e-4f; v.projection.m[12] = v.projection.m[13] = -1.0f;
	v.near_clip = -10000.0f; v.far_clip = 10000.0f; v.orthographic = true; v.size = (float)frame.height * 0.5f; view_set(v);
	for (u32 i = 0; i < order.count; i++) canvas_draw(order[i].index, STATE_UI_OVERLAY);
}

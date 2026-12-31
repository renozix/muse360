// CommandBuffer: una lista de órdenes que se recorre al ejecutarla.
#include "xenos.h"

enum Op { OP_TARGET, OP_TEMPORARY, OP_RELEASE, OP_CLEAR, OP_VIEWPORT, OP_SCISSOR, OP_VIEW, OP_MESH, OP_RENDERER, OP_BLIT, OP_VECTOR, OP_TEXTURE };
struct Command { u8 op; bool a, b; int submesh, pass; u32 x, y, material; RNameId name; RTargetDesc desc; RMatrix matrix[2]; RRect rect; RVec4 vector; float depth; Sheet block; };
struct Commands { Vec<Command> list; };
static Pool<Commands> buffers;

RCommands render_commands_create(void) { return buffers.create(); }
void render_commands_clear(RCommands h) { Commands* c = buffers.get(h); if (!c) return; for (u32 i = 0; i < c->list.count; i++) c->list[i].block.drop(); c->list.count = 0; }
void render_commands_destroy(RCommands h) { Commands* c = buffers.get(h); if (!c) return; render_commands_clear(h); c->list.drop(); buffers.destroy(h); }
static Command* add(RCommands h, u8 op) { Commands* c = buffers.get(h); if (!c || !c->list.resize(c->list.count + 1)) { static Command lost; memset((void*)&lost, 0, sizeof lost); return &lost; } Command* n = &c->list[c->list.count - 1]; n->op = op; return n; }

void render_commands_target(RCommands h, RTexture color, RTexture depth) { Command* c = add(h, OP_TARGET); c->x = color; c->y = depth; }
void render_commands_temporary(RCommands h, RNameId name, const RTargetDesc* d) { Command* c = add(h, OP_TEMPORARY); c->name = name; c->desc = *d; }
void render_commands_release_temporary(RCommands h, RNameId name) { add(h, OP_RELEASE)->name = name; }
void render_commands_clear_target(RCommands h, int color, int depth, const float rgba[4], float value) { Command* c = add(h, OP_CLEAR); c->a = color != 0; c->b = depth != 0; memcpy(&c->vector, rgba, 16); c->depth = value; }
void render_commands_viewport(RCommands h, const RRect* r) { add(h, OP_VIEWPORT)->rect = *r; }
void render_commands_scissor(RCommands h, int enabled, const RRect* r) { Command* c = add(h, OP_SCISSOR); c->a = enabled != 0; if (r) c->rect = *r; }
void render_commands_view_projection(RCommands h, const RMatrix* view, const RMatrix* projection) { Command* c = add(h, OP_VIEW); c->matrix[0] = *view; c->matrix[1] = *projection; }
void render_commands_draw_mesh(RCommands h, RMesh mesh, const RMatrix* m, RMaterial material, int submesh, int pass, RBlock block) { Command* c = add(h, OP_MESH); c->x = mesh; c->matrix[0] = *m; c->material = material; c->submesh = submesh; c->pass = pass; const Sheet* b = block_get(block); if (b) c->block.copy(*b); }
void render_commands_draw_renderer(RCommands h, RRenderer r, RMaterial material, int submesh, int pass) { Command* c = add(h, OP_RENDERER); c->x = r; c->material = material; c->submesh = submesh; c->pass = pass; }
void render_commands_blit(RCommands h, RTexture source, RTexture target, RMaterial material, int pass, const RVec4* st) { static const RVec4 same = { 1, 1, 0, 0 }; Command* c = add(h, OP_BLIT); c->x = source; c->y = target; c->material = material; c->pass = pass; c->vector = st ? *st : same; }
void render_commands_global_vector(RCommands h, RNameId name, const RVec4* v) { Command* c = add(h, OP_VECTOR); c->name = name; c->vector = *v; }
void render_commands_global_texture(RCommands h, RNameId name, RTexture t) { Command* c = add(h, OP_TEXTURE); c->name = name; c->x = t; }

struct Run { Vec<TextureValue> temporaries; RTexture camera; };
static RTexture resolve(const Run& r, RTexture t)
{
	if (t == RTARGET_CAMERA) return r.camera;
	if (t == RTARGET_CURRENT) return target_wanted;
	if (t >> 31) { for (u32 i = 0; i < r.temporaries.count; i++) if (r.temporaries[i].name == (RNameId)(t & 0x7FFFFFFF)) return r.temporaries[i].texture; return 0; }
	return t;
}
void commands_run(RCommands h, RTexture camera)
{
	Commands* c = buffers.get(h); if (!c || !frame.open) return;
	Run run; memset(&run, 0, sizeof run); run.camera = camera; View view = view_current; bool has_view = view.view.m[15] != 0.0f;      // sin matrices propias valen las de la cámara
	for (u32 i = 0; i < c->list.count; i++) {
		const Command& o = c->list[i]; Geometry g;
		switch (o.op) {
		case OP_TARGET: target_set(resolve(run, o.x)); if (has_view) view_set(view); break;
		case OP_TEMPORARY: { const TextureValue t = { o.name, render_target_temporary(&o.desc) }; if (t.texture) { run.temporaries.push(t); render_global_set_texture(o.name, t.texture); } break; }
		case OP_RELEASE: for (u32 k = 0; k < run.temporaries.count; k++) if (run.temporaries[k].name == o.name) { render_target_release_temporary(run.temporaries[k].texture); run.temporaries.remove(k); break; } break;
		case OP_CLEAR: target_clear(NULL, o.a ? &o.vector.x : NULL, o.b, o.depth); break;
		case OP_VIEWPORT: target_viewport(&o.rect); break;
		case OP_SCISSOR: target_scissor(o.a ? &o.rect : NULL); break;
		case OP_VIEW: view.view = o.matrix[0]; view.projection = o.matrix[1]; view.near_clip = 0.3f; view.far_clip = 1000.0f; has_view = true; view_set(view); break;
		case OP_MESH: if (!mesh_geometry(mesh_get(o.x), o.submesh, &g)) break; draw_values_reset(); draw_object(&o.matrix[0]); draw_state.block = o.block.empty() ? NULL : &o.block; if (o.pass >= 0) draw_geometry(o.material, (u32)o.pass, 0, 0, g); else draw_material(o.material, 0, 0, &g, 1, true); draw_state.block = NULL; break;
		case OP_RENDERER: renderer_draw(o.x, o.material, o.submesh, o.pass); break;
		case OP_BLIT: blit_draw(resolve(run, o.x), resolve(run, o.y), o.material, o.pass, o.vector, true); if (has_view) view_set(view); break;
		case OP_VECTOR: globals_set(o.name, &o.vector.x, 1); break;
		case OP_TEXTURE: render_global_set_texture(o.name, resolve(run, o.x)); break;
		}
	}
	for (u32 k = 0; k < run.temporaries.count; k++) render_target_release_temporary(run.temporaries[k].texture);
	run.temporaries.drop();
}
void render_commands_execute(RCommands h) { const RTexture before = target_wanted; commands_run(h, before); target_set(before); }

// Graphics, GL, CommandBuffer y ajustes de dibujo.
#include "render.h"

// ---- CommandBuffer. Los destinos temporales se piden aquí al grabar: engine_render.h no da un manejador para nombrarlos.
struct TemporaryTarget { RNameId name; RTexture texture; };
struct CommandsData { RCommands handle; MuseArray<TemporaryTarget> temporary; RMatrix view, projection; };
static CommandsData* commands_of(Il2CppObject* self)
{
	CommandsData* c = self ? (CommandsData*)muse_get<muse_fields::CommandBuffer_m_Ptr>(self) : NULL;
	if (c == NULL) muse_throw_null("CommandBuffer");
	return c;
}
static void commands_clear(CommandsData* c)
{
	for (uint32_t i = 0; i < c->temporary.count; i++) if (c->temporary[i].texture) render_target_release_temporary(c->temporary[i].texture);
	c->temporary.count = 0;
	render_commands_clear(c->handle);
}
static RTexture identifier(const CommandsData* c, const MuseRenderTargetIdentifier* id)
{
	switch (id->m_Type)
	{
		case 0: return 0;
		case 1: return RTARGET_CURRENT;
		case 2: return RTARGET_CAMERA;
		case -1: case -2: return muse_texture_handle(id->m_InstanceID);
		case -3: return (RTexture)id->m_BufferPointer;
		case -4:
			for (uint32_t i = c->temporary.count; i-- > 0; ) if (c->temporary[i].name == id->m_NameID) return c->temporary[i].texture;
			break;
	}
	muse_warn_once("CommandBuffer: destino sin soporte", NULL);
	return 0;
}
static void temporary_new(CommandsData* c, RNameId name, int32_t width, int32_t height, int32_t depth, int32_t filter, int32_t graphics, int32_t samples)
{
	// -1 es el tamaño en píxeles de la cámara, -2 la mitad, etc.
	const int32_t w = muse_settings.width ? muse_settings.width : 1280, h = muse_settings.height ? muse_settings.height : 720;
	RTargetDesc d;
	d.width = width > 0 ? width : width < 0 ? w / -width : w;
	d.height = height > 0 ? height : height < 0 ? h / -height : h;
	d.format = graphics == 46 || graphics == 48 || graphics == 50 || graphics == 52 ? RFORMAT_RGBA16F : graphics == 73 || graphics == 74 ? RFORMAT_RGB10A2F : graphics == 45 || graphics == 49 ? RFORMAT_R32F : RFORMAT_RGBA8;
	d.depth_bits = depth > 16 ? 24 : depth;
	d.samples = samples > 0 ? samples : 1;
	d.filter = filter;
	d.wrap = RWRAP_CLAMP;
	drawing_open();
	const TemporaryTarget t = { name, render_target_temporary(&d) };
	if (t.texture == 0) muse_warn_once("CommandBuffer: sin destino temporal", NULL);
	c->temporary.push(t, MUSE_MEM_MISC);
}
static void commands_free(void* p)
{
	CommandsData* c = (CommandsData*)p;
	commands_clear(c);
	render_commands_destroy(c->handle);
	c->temporary.clear();
	muse_free(c);
}

// ---- GL: modo inmediato
namespace
{
struct Matrices { RMatrix view, projection; };
Matrices gl = { { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1 } }, { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } } };
Matrices gl_stack[8];
uint32_t gl_depth;
RMaterial gl_material;
int32_t gl_pass, gl_mode;
struct GlVertex { float position[3]; RColor32 color; float uv[3]; };
GlVertex gl_now;
MuseArray<GlVertex> gl_vertices;

RCommands immediate()                                // dirigido al RenderTexture activo
{
	static RCommands c;
	drawing_open();
	if (c == 0) c = render_commands_create();
	render_commands_clear(c);
	TextureData* t = target_active();
	if (t == NULL) render_commands_target(c, camera_current ? (RTexture)RTARGET_CURRENT : 0, 0);
	else { const RTexture h = muse_texture_handle(t->id); render_commands_target(c, h, h); }
	return c;
}
bool whole(const TextureData* a, const TextureData* b, int32_t x, int32_t y, int32_t w, int32_t h, int32_t tx, int32_t ty) { return x == 0 && y == 0 && tx == 0 && ty == 0 && w == a->width && h == a->height && w == b->width && h == b->height; }
void copy_region(Il2CppObject* src, int32_t se, int32_t sm, int32_t sx, int32_t sy, int32_t w, int32_t h, Il2CppObject* dst, int32_t de, int32_t dm, int32_t dx, int32_t dy)
{
	TextureData* a = muse_self<TextureData>(src);
	TextureData* b = muse_self<TextureData>(dst);
	uint32_t aw, ah, bw, bh;
	const uint8_t* from = texture_pixels(a, se, sm, &aw, &ah);
	uint8_t* to = texture_pixels(b, de, dm, &bw, &bh);
	if (w < 0) { w = aw; h = ah; }
	if (sx < 0 || sy < 0 || dx < 0 || dy < 0 || sx + w > (int32_t)aw || sy + h > (int32_t)ah || dx + w > (int32_t)bw || dy + h > (int32_t)bh) muse_throw_argument("CopyTexture");
	if (from && to && a->storage == b->storage)
	{
		const bool blocks = a->storage == RFORMAT_DXT1 || a->storage == RFORMAT_DXT5;
		const uint32_t unit = blocks ? 4 : 1, bytes = texture_row(a->storage, unit), n = texture_row(a->storage, w);
		for (int32_t y = 0; y < h; y += unit) memcpy(to + (dy + y) / unit * texture_row(b->storage, bw) + dx / unit * bytes, from + (sy + y) / unit * texture_row(a->storage, aw) + sx / unit * bytes, n);
		if (b->handle) render_texture_upload(b->handle, de, dm, to, texture_row(b->storage, bw));
		b->update_count++;
		return;
	}
	if (b->is_target && sm == 0 && dm == 0 && whole(a, b, sx, sy, w, h, dx, dy)) { render_blit(muse_texture_handle(a->id), muse_texture_handle(b->id), 0, 0); return; }
	muse_warn_once("CopyTexture: solo entre texturas con datos de CPU o a un RenderTexture entero", NULL);
}
}

extern "C" {
intptr_t muse_CommandBuffer_InitBuffer()
{
	drawing_open();
	CommandsData* c = (CommandsData*)muse_alloc(sizeof(CommandsData), MUSE_MEM_MISC);
	c->handle = render_commands_create();
	for (int i = 0; i < 4; i++) c->view.m[i * 5] = c->projection.m[i * 5] = 1;
	return (intptr_t)c;
}
void muse_CommandBuffer_ReleaseBuffer(Il2CppObject* self) { void* c = (void*)muse_get<muse_fields::CommandBuffer_m_Ptr>(self); if (c) muse_defer(commands_free, c); }
void muse_CommandBuffer_Clear(Il2CppObject* self) { commands_clear(commands_of(self)); }
void muse_CommandBuffer_set_name(Il2CppObject* self, Il2CppString* value) { commands_of(self); }                 // solo la muestra el depurador de Unity
void muse_CommandBuffer_BeginSample(Il2CppObject* self, Il2CppString* name) { commands_of(self); }
void muse_CommandBuffer_EndSample(Il2CppObject* self, Il2CppString* name) { commands_of(self); }
bool muse_CommandBuffer_ValidateAgainstExecutionFlags(Il2CppObject* self, int32_t requiredFlags, int32_t invalidFlags) { commands_of(self); return (requiredFlags & 2) == 0; }   // AsyncCompute no hay
void muse_CommandBuffer_GetTemporaryRT(Il2CppObject* self, int32_t nameID, int32_t width, int32_t height, int32_t depthBuffer, int32_t filter, int32_t format, int32_t antiAliasing, bool enableRandomWrite, int32_t memorylessMode, bool useDynamicScale) { temporary_new(commands_of(self), nameID, width, height, depthBuffer, filter, format, antiAliasing); }
void muse_CommandBuffer_GetTemporaryRTWithDescriptor_Injected(Il2CppObject* self, int32_t nameID, MuseRenderTextureDescriptor* desc, int32_t filter) { temporary_new(commands_of(self), nameID, desc->width, desc->height, target_depth_bits[desc->_depthBufferBits & 3], filter, desc->_graphicsFormat, desc->msaaSamples); }
// La textura sigue en pie hasta que se vacíe el búfer: se graba ahora y se ejecuta después, quizá varias veces.
void muse_CommandBuffer_ReleaseTemporaryRT(Il2CppObject* self, int32_t nameID) { CommandsData* c = commands_of(self); for (uint32_t i = c->temporary.count; i-- > 0; ) if (c->temporary[i].name == nameID) { c->temporary[i].name = 0; return; } }
void muse_CommandBuffer_SetRenderTargetSingle_Internal_Injected(Il2CppObject* self, MuseRenderTargetIdentifier* rt, int32_t colorLoadAction, int32_t colorStoreAction, int32_t depthLoadAction, int32_t depthStoreAction) { CommandsData* c = commands_of(self); const RTexture t = identifier(c, rt); render_commands_target(c->handle, t, t); }
void muse_CommandBuffer_SetRenderTargetColorDepth_Internal_Injected(Il2CppObject* self, MuseRenderTargetIdentifier* color, MuseRenderTargetIdentifier* depth, int32_t colorLoadAction, int32_t colorStoreAction, int32_t depthLoadAction, int32_t depthStoreAction) { CommandsData* c = commands_of(self); render_commands_target(c->handle, identifier(c, color), identifier(c, depth)); }
void muse_CommandBuffer_ClearRenderTarget_Injected(Il2CppObject* self, bool clearDepth, bool clearColor, MuseColor* backgroundColor, float depth) { render_commands_clear_target(commands_of(self)->handle, clearColor, clearDepth, &backgroundColor->r, depth); }
void muse_CommandBuffer_SetViewport_Injected(Il2CppObject* self, MuseRect* pixelRect) { render_commands_viewport(commands_of(self)->handle, (const RRect*)pixelRect); }
void muse_CommandBuffer_EnableScissorRect_Injected(Il2CppObject* self, MuseRect* scissor) { render_commands_scissor(commands_of(self)->handle, 1, (const RRect*)scissor); }
void muse_CommandBuffer_DisableScissorRect(Il2CppObject* self) { const RRect none = { 0, 0, 0, 0 }; render_commands_scissor(commands_of(self)->handle, 0, &none); }
void muse_CommandBuffer_SetViewProjectionMatrices_Injected(Il2CppObject* self, MuseMatrix4x4* view, MuseMatrix4x4* proj)
{
	CommandsData* c = commands_of(self);
	c->view = *render_matrix(view);
	c->projection = *render_matrix(proj);
	render_commands_view_projection(c->handle, &c->view, &c->projection);
}
// El dibujo las recibe juntas: la otra es la última que se grabó en este mismo búfer.
void muse_CommandBuffer_SetViewMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* view) { CommandsData* c = commands_of(self); c->view = *render_matrix(view); render_commands_view_projection(c->handle, &c->view, &c->projection); }
void muse_CommandBuffer_SetProjectionMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* proj) { CommandsData* c = commands_of(self); c->projection = *render_matrix(proj); render_commands_view_projection(c->handle, &c->view, &c->projection); }
void muse_CommandBuffer_SetRenderTargetMulti_Internal_Injected(Il2CppObject* self, Il2CppArray* colors, MuseRenderTargetIdentifier* depth, Il2CppArray*, Il2CppArray*, int32_t, int32_t)
{
	CommandsData* c = commands_of(self);
	const uint32_t n = colors ? il2cpp_array_length(colors) : 0;
	if (n != 1) muse_warn_once("CommandBuffer.SetRenderTarget: varios destinos sin soporte; vale el primero", NULL);
	render_commands_target(c->handle, n ? identifier(c, &muse_items<MuseRenderTargetIdentifier>(colors)[0]) : 0, identifier(c, depth));
}
void muse_CommandBuffer_SetGlobalFloat(Il2CppObject* self, int32_t nameID, float value) { const RVec4 v = { value, value, value, value }; render_commands_global_vector(commands_of(self)->handle, nameID, &v); }
void muse_CommandBuffer_SetGlobalVector_Injected(Il2CppObject* self, int32_t nameID, MuseVector4* value) { render_commands_global_vector(commands_of(self)->handle, nameID, (const RVec4*)value); }
void muse_CommandBuffer_SetGlobalColor_Injected(Il2CppObject* self, int32_t nameID, MuseColor* value) { render_commands_global_vector(commands_of(self)->handle, nameID, (const RVec4*)value); }
void muse_CommandBuffer_SetGlobalTexture_Impl(Il2CppObject* self, int32_t nameID, MuseRenderTargetIdentifier* rt, int32_t element) { CommandsData* c = commands_of(self); render_commands_global_texture(c->handle, nameID, identifier(c, rt)); }
void muse_CommandBuffer_Internal_DrawMesh_Injected(Il2CppObject* self, Il2CppObject* mesh, MuseMatrix4x4* matrix, Il2CppObject* material, int32_t submeshIndex, int32_t shaderPass, Il2CppObject* properties) { render_commands_draw_mesh(commands_of(self)->handle, muse_mesh_handle(muse_id(muse_argument<MuseMesh>(mesh))), render_matrix(matrix), muse_material_handle(muse_id(muse_argument<MuseMaterial>(material))), submeshIndex, shaderPass, properties ? block_of(properties)->handle : 0); }
void muse_CommandBuffer_Internal_DrawRenderer(Il2CppObject* self, Il2CppObject* renderer, Il2CppObject* material, int32_t submeshIndex, int32_t shaderPass) { CommandsData* c = commands_of(self); if (MuseRenderer* r = muse_argument<MuseRenderer>(renderer)) render_commands_draw_renderer(c->handle, muse_renderer_handle(r), muse_material_handle(muse_id(muse_argument<MuseMaterial>(material))), submeshIndex, shaderPass); }
static void blit(CommandsData* c, RTexture source, RTexture dest, Il2CppObject* mat, int32_t pass, const MuseVector2* scale, const MuseVector2* offset)
{
	const RVec4 st = { scale->x, scale->y, offset->x, offset->y };
	render_commands_blit(c->handle, source, dest, muse_material_handle(muse_id(muse_argument<MuseMaterial>(mat))), pass, &st);
}
void muse_CommandBuffer_Blit_Identifier_Injected(Il2CppObject* self, MuseRenderTargetIdentifier* source, MuseRenderTargetIdentifier* dest, Il2CppObject* mat, int32_t pass, MuseVector2* scale, MuseVector2* offset, int32_t sourceDepthSlice, int32_t destDepthSlice) { CommandsData* c = commands_of(self); blit(c, identifier(c, source), identifier(c, dest), mat, pass, scale, offset); }
void muse_CommandBuffer_Blit_Texture_Injected(Il2CppObject* self, Il2CppObject* source, MuseRenderTargetIdentifier* dest, Il2CppObject* mat, int32_t pass, MuseVector2* scale, MuseVector2* offset, int32_t sourceDepthSlice, int32_t destDepthSlice) { CommandsData* c = commands_of(self); blit(c, muse_texture_handle(muse_id(muse_argument<MuseTexture>(source))), identifier(c, dest), mat, pass, scale, offset); }

void muse_Camera_AddCommandBufferImpl(Il2CppObject* self, int32_t evt, Il2CppObject* buffer) { MuseCamera* c = muse_self<MuseCamera>(self); render_camera_add_commands(muse_camera_handle(c->id), evt, commands_of(buffer)->handle); }
void muse_Camera_RemoveCommandBufferImpl(Il2CppObject* self, int32_t evt, Il2CppObject* buffer) { MuseCamera* c = muse_self<MuseCamera>(self); render_camera_remove_commands(muse_camera_handle(c->id), evt, commands_of(buffer)->handle); }

// ---- Graphics
void muse_Graphics_ExecuteCommandBuffer(Il2CppObject* buffer) { render_commands_execute(commands_of(buffer)->handle); }
// Solo la llama OnGUI, y el motor no da la vuelta de dibujo de IMGUI.
void muse_Graphics_Internal_DrawTexture(MuseInternal_DrawTextureArguments*) { muse_warn_once("Graphics.DrawTexture", "sin interfaz IMGUI"); }
static void blit_now(Il2CppObject* source, Il2CppObject* dest, RMaterial material, int32_t pass, bool activate)
{
	drawing_open();
	const MuseId from = muse_id(muse_argument<MuseTexture>(source)), to = muse_id(muse_argument<MuseTexture>(dest));
	render_blit(muse_texture_handle(from), muse_texture_handle(to), material, pass);
	if (activate) target_activate(to);
}
void muse_Graphics_Blit2(Il2CppObject* source, Il2CppObject* dest) { blit_now(source, dest, 0, 0, true); }
void muse_Graphics_Internal_BlitMaterial5(Il2CppObject* source, Il2CppObject* dest, Il2CppObject* mat, int32_t pass, bool setRT)
{
	MaterialData* m = muse_argument<MaterialData>(mat);
	if (m == NULL) muse_throw_null("mat");
	blit_now(source, dest, muse_material_handle(m->id), pass, setRT);
}
void muse_Graphics_CopyTexture_Slice(Il2CppObject* src, int32_t srcElement, int32_t srcMip, Il2CppObject* dst, int32_t dstElement, int32_t dstMip) { copy_region(src, srcElement, srcMip, 0, 0, -1, -1, dst, dstElement, dstMip, 0, 0); }
void muse_Graphics_CopyTexture_Region(Il2CppObject* src, int32_t srcElement, int32_t srcMip, int32_t srcX, int32_t srcY, int32_t srcWidth, int32_t srcHeight, Il2CppObject* dst, int32_t dstElement, int32_t dstMip, int32_t dstX, int32_t dstY) { if (srcWidth < 0 || srcHeight < 0) muse_throw_argument("CopyTexture"); copy_region(src, srcElement, srcMip, srcX, srcY, srcWidth, srcHeight, dst, dstElement, dstMip, dstX, dstY); }
void muse_Graphics_Internal_SetMRTSimple_Injected(Il2CppArray* color, MuseRenderBuffer* depth, int32_t mip, int32_t face, int32_t depthSlice)
{
	const uint32_t n = color ? il2cpp_array_length(color) : 0;
	if (n > 1 || mip || face > 0) muse_warn_once("SetRenderTarget: varios destinos, caras o niveles sin soporte; vale el primero", NULL);
	target_activate(n ? muse_items<MuseRenderBuffer>(color)[0].m_RenderTextureInstanceID : 0);
}
int32_t muse_Graphics_Internal_GetMaxDrawMeshInstanceCount() { return 511; }           // el valor de Unity en D3D11
bool muse_Graphics_GetPreserveFramebufferAlpha() { return false; }
int32_t muse_Graphics_get_activeTier() { return 0; }

// ---- GL
void muse_GL_PushMatrix() { if (gl_depth < 8) gl_stack[gl_depth++] = gl; else muse_warn_once("GL.PushMatrix: pila llena", NULL); }
void muse_GL_PopMatrix() { if (gl_depth) gl = gl_stack[--gl_depth]; }
void muse_GL_LoadOrtho()
{
	static const Matrices ortho = { { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } }, { { 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, -2 / 101.0f, 0, -1, -1, -99 / 101.0f, 1 } } };     // 0 a 1, z de -1 a 100
	gl = ortho;
}
void muse_GL_GetGPUProjectionMatrix_Injected(MuseMatrix4x4* proj, bool renderIntoTexture, MuseMatrix4x4* ret)
{
	float m[16];
	memcpy(m, proj, sizeof(m));
	for (int c = 0; c < 4; c++)                      // z de D3D11 invertida: 1 cerca y 0 lejos; hacia una textura, cabeza abajo
	{
		m[c * 4 + 2] = (m[c * 4 + 3] - m[c * 4 + 2]) * 0.5f;
		if (renderIntoTexture) m[c * 4 + 1] = -m[c * 4 + 1];
	}
	memcpy(ret, m, sizeof(m));
}
void muse_GL_GLClear_Injected(bool clearDepth, bool clearColor, MuseColor* backgroundColor, float depth)
{
	const RCommands c = immediate();
	render_commands_clear_target(c, clearColor, clearDepth, &backgroundColor->r, depth);
	render_commands_execute(c);
}
bool muse_Material_SetPass(Il2CppObject* self, int32_t pass)
{
	gl_material = muse_material_handle(muse_self<MuseMaterial>(self)->id);
	gl_pass = pass;
	return gl_material != 0 && pass < render_material_pass_count(gl_material);
}
void muse_GL_Begin(int32_t mode) { gl_mode = mode; gl_vertices.count = 0; }
void muse_GL_ImmediateColor(float r, float g, float b, float a)
{
	const float c[4] = { r, g, b, a };
	for (int i = 0; i < 4; i++) (&gl_now.color.r)[i] = (uint8_t)((c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i]) * 255 + 0.5f);
}
void muse_GL_TexCoord3(float x, float y, float z) { gl_now.uv[0] = x; gl_now.uv[1] = y; gl_now.uv[2] = z; }
void muse_GL_Vertex3(float x, float y, float z) { gl_now.position[0] = x; gl_now.position[1] = y; gl_now.position[2] = z; gl_vertices.push(gl_now, MUSE_MEM_MESH); }
void muse_GL_End()
{
	static RMesh mesh;
	const uint32_t n = gl_vertices.count;
	// Modos de OpenGL: 1 líneas, 4 triángulos, 5 tira de triángulos, 7 cuadrados.
	const int topology = gl_mode == 1 ? 3 : gl_mode == 4 || gl_mode == 5 ? 0 : gl_mode == 7 ? 2 : -1;
	if (topology < 0) { muse_warn_once("GL.Begin: modo sin soporte", NULL); return; }
	if (n == 0 || n > 21000 || gl_material == 0) return;
	const uint32_t count = gl_mode == 5 ? (n > 2 ? (n - 2) * 3 : 0) : n;
	uint16_t* indices = (uint16_t*)muse_alloc(count * 2 + 2, MUSE_MEM_MESH);
	for (uint32_t i = 0; i < count; i++) indices[i] = gl_mode != 5 ? i : i / 3 & 1 ? i / 3 + (i % 3 == 0 ? 1 : i % 3 == 1 ? 0 : 2) : i / 3 + i % 3;
	const RCommands c = immediate();
	if (mesh == 0) mesh = render_mesh_create(1);
	const RSubMesh part = { 0, count, 0, topology };
	RMeshData d;
	memset(&d, 0, sizeof(d));
	d.vertices = gl_vertices.data;
	d.stride = sizeof(GlVertex);
	d.vertex_count = n;
	const RVertexChannel position = { 0, RVERTEX_FLOAT, 3, 0 }, color = { 12, RVERTEX_UNORM8, 4, 0 }, uv = { 16, RVERTEX_FLOAT, 3, 0 };
	d.channels[RCHANNEL_POSITION] = position;
	d.channels[RCHANNEL_COLOR] = color;
	d.channels[RCHANNEL_UV0] = uv;
	d.indices = indices;
	d.index_count = count;
	d.submeshes = &part;
	d.submesh_count = 1;
	if (count && render_mesh_set(mesh, &d))
	{
		static const RMatrix identity = { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } };
		render_commands_view_projection(c, &gl.view, &gl.projection);
		render_commands_draw_mesh(c, mesh, &identity, gl_material, 0, gl_pass, 0);
		render_commands_execute(c);
	}
	muse_free(indices);
}

// ---- Ajustes
static bool linear_intensity;
Il2CppObject* muse_GraphicsSettings_get_INTERNAL_currentRenderPipeline() { return NULL; }                       // tubería incorporada
bool muse_GraphicsSettings_get_lightsUseLinearIntensity() { return linear_intensity; }
void muse_GraphicsSettings_set_lightsUseLinearIntensity(bool value) { linear_intensity = value; }
// La tubería por guion no se usa: quien la pone se queda con la incorporada, y get_currentRenderPipeline lo dice.
void muse_GraphicsSettings_set_INTERNAL_defaultRenderPipeline(Il2CppObject* value) { if (value != NULL) muse_warn_once("GraphicsSettings.defaultRenderPipeline", "solo hay tubería incorporada"); }
void muse_GraphicsSettings_set_useScriptableRenderPipelineBatching(bool) {}
bool muse_GraphicsSettings_AllowEnlightenSupportForUpgradedProject() { return false; }
float muse_ScalableBufferManager_get_widthScaleFactor() { return 1; }                                          // la consola dibuja siempre a tamaño completo
float muse_ScalableBufferManager_get_heightScaleFactor() { return 1; }
void muse_ScalableBufferManager_ResizeBuffers(float widthScale, float heightScale) { if (widthScale != 1 || heightScale != 1) muse_warn_once("ScalableBufferManager: escala sin soporte", NULL); }
}

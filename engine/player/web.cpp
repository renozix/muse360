// UnityWebRequest en un equipo sin conexión. Una dirección de red acaba con el error que da Unity cuando no hay red: no se
// encuentra el servidor. Un archivo local (file://) no es red y sí se lee.
#include "player.h"
#include "muse_bundle.h"
#include <stdio.h>
#include <stdlib.h>

namespace
{
// UnityWebRequest.UnityWebRequestError
enum { WEB_OK = 0, WEB_UNSUPPORTED = 3, WEB_MALFORMED = 4, WEB_NO_HOST = 6, WEB_OUT_OF_MEMORY = 12, WEB_ABORTED = 16 };
enum { METHOD_GET, METHOD_POST, METHOD_PUT, METHOD_HEAD, METHOD_CUSTOM };

// Lo comparten el objeto de C# y la petición; se suelta con el último.
struct Handler
{
	int32_t users;
	bool is_bundle;
	uint8_t* data;
	char* path;                                          // de dónde salió data, si es un archivo local
	uint32_t size, crc;
	MuseId bundle;
};
enum { KEEP_DATA = 64 << 10 };                           // lo mayor se suelta tras la primera lectura y, si se vuelve a pedir, se relee
struct Request
{
	int32_t users;                                       // el objeto de C# y la operación en marcha
	char *url, *custom;
	int32_t method, error, code;
	volatile bool started, done, aborted;
	Handler *download, *upload;
	MuseOperation* operation;                            // NULL cuando ya acabó
	uint64_t received;
};
uint32_t sent, local_files;

void handler_drop(void* p)
{
	Handler* h = (Handler*)p;
	if (h == NULL || __atomic_sub_fetch(&h->users, 1, __ATOMIC_ACQ_REL) != 0) return;
	muse_free(h->data); muse_free(h->path);
	muse_free(h);
}
Handler* handler_new() { Handler* h = (Handler*)muse_alloc(sizeof(Handler), MUSE_MEM_FILE); h->users = 1; return h; }
void handler_set(Handler** to, Handler* h) { if (h != NULL) __atomic_add_fetch(&h->users, 1, __ATOMIC_RELAXED); handler_drop(*to); *to = h; }

void request_drop(void* p)
{
	Request* r = (Request*)p;
	if (r == NULL || __atomic_sub_fetch(&r->users, 1, __ATOMIC_ACQ_REL) != 0) return;
	handler_drop(r->download); handler_drop(r->upload);
	muse_free(r->url); muse_free(r->custom);
	muse_free(r);
}

template<class Field> void* pointer(Il2CppObject* self)
{
	void* p = self ? (void*)muse_get<Field>(self) : NULL;
	if (p == NULL) muse_throw("System", "ObjectDisposedException", "UnityWebRequest");
	return p;
}
inline Request* request_of(Il2CppObject* self) { return (Request*)pointer<muse_fields::UnityWebRequest_m_Ptr>(self); }
inline Handler* download_of(Il2CppObject* self) { return (Handler*)pointer<muse_fields::DownloadHandler_m_Ptr>(self); }

// Ruta local de una dirección file://, con sus %xx deshechos. false si es de red.
bool local_path(const char* url, char* out, uint32_t size)
{
	if (strncmp(url, "file://", 7) != 0) return false;
	uint32_t n = 0;
	for (const char* p = url + 7; *p && n + 1 < size; p++)
	{
		unsigned v;
		if (*p == '%' && sscanf(p + 1, "%2x", &v) == 1) { out[n++] = (char)v; p += 2; }
		else out[n++] = *p == '\\' ? '/' : *p;
	}
	out[n] = 0;
	return true;
}

// Hilo de carga.
void web_work(MuseOperation* op)
{
	Request* r = (Request*)op->context;
	char path[512];
	if (r->aborted || !local_path(r->url, path, sizeof(path)) || (r->download != NULL && r->download->is_bundle)) return;
	FILE* f = fopen(path, "rb");
	if (f == NULL) { r->code = 404; return; }
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t* data = size >= 0 ? (uint8_t*)muse_try_alloc((size_t)size + 1, MUSE_MEM_FILE) : NULL;
	if (data == NULL) r->error = WEB_OUT_OF_MEMORY;
	else if (fread(data, 1, (size_t)size, f) != (size_t)size) { muse_free(data); r->code = 404; }
	else
	{
		r->code = 200;
		r->received = (uint64_t)size;
		if (r->download != NULL && r->download->data == NULL) { r->download->size = (uint32_t)size; r->download->path = muse_strdup(path, MUSE_MEM_FILE); r->download->data = data; }
		else muse_free(data);
	}
	fclose(f);
}

void finish(Request* r)
{
	char path[512];
	r->operation = NULL;
	if (r->aborted) r->error = WEB_ABORTED;
	else if (local_path(r->url, path, sizeof(path)))
	{
		local_files++;
		if (r->download != NULL && r->download->is_bundle)
		{
			MuseAssetBundle* bundle = muse_bundle_open(path, r->download->crc);
			r->code = bundle ? 200 : 404;
			r->download->bundle = muse_id(bundle);
		}
	}
	else r->error = strncmp(r->url, "http://", 7) == 0 || strncmp(r->url, "https://", 8) == 0 ? WEB_NO_HOST : WEB_UNSUPPORTED;
	r->done = true;
}
bool web_integrate(MuseOperation* op, int64_t)
{
	Request* r = (Request*)op->context;
	op->context = NULL;
	if (r != NULL) { finish(r); request_drop(r); }
	return true;
}
void web_cancel(MuseOperation* op)
{
	Request* r = (Request*)op->context;
	op->context = NULL;
	if (r == NULL) return;
	r->operation = NULL;
	r->error = WEB_ABORTED;
	r->done = true;
	request_drop(r);
}

const char* error_text(int32_t error)
{
	// Un texto por cada valor de UnityWebRequestError, en su orden.
	static const char* const texts[] = { "ok", "unknown error", "sdk error", "protocol not supported", "bad url", "proxy not found", "host not found", "connection failed", "access denied",
		"http error", "write failed", "read failed", "out of memory", "timed out", "post failed", "ssl connection failed", "aborted", "too many redirects", "empty response",
		"host without ssl", "send failed", "receive failed", "bad ssl certificate", "ssl cipher not available", "bad ssl authority", "unknown content encoding", "login failed",
		"ssl shutdown failed", "no network" };
	return error >= 0 && error < (int32_t)(sizeof(texts) / sizeof(texts[0])) ? texts[error] : texts[1];
}
}

// Quien espera con "while (!isDone)" sin soltar el fotograma tiene que ver el final: isDone lo empuja. Aquí no queda nada más.
void web_update() {}
void web_close() { MUSE_LOG("red: peticiones=%u; locales=%u; el resto acabo sin conexion", sent, local_files); }

intptr_t muse_UnityWebRequest_Create()
{
	Request* r = (Request*)muse_alloc(sizeof(Request), MUSE_MEM_FILE);
	r->users = 1;
	r->url = muse_strdup("", MUSE_MEM_FILE);
	return (intptr_t)r;
}
// Llega también desde el hilo de los finalizadores: solo marca o encola.
void muse_UnityWebRequest_Abort(Il2CppObject* self)
{
	Request* r = (Request*)muse_get<muse_fields::UnityWebRequest_m_Ptr>(self);
	if (r == NULL || !r->started || r->done) return;
	r->aborted = true;
	r->error = WEB_ABORTED;
	r->done = true;
}
void muse_UnityWebRequest_Release(Il2CppObject* self) { if (void* r = (void*)muse_get<muse_fields::UnityWebRequest_m_Ptr>(self)) muse_defer(request_drop, r); }

Il2CppObject* muse_UnityWebRequest_BeginWebRequest(Il2CppObject* self)
{
	ONLY_MAIN();
	Request* r = request_of(self);
	if (r->started) muse_throw("System", "InvalidOperationException", "this request was already sent");
	MuseOperation* op = muse_operation_new(MUSE_OP_WEB, "UnityWebRequestAsyncOperation");
	if (op == NULL) return NULL;
	r->started = true;
	r->operation = op;
	__atomic_add_fetch(&r->users, 1, __ATOMIC_RELAXED);
	sent++;
	op->context = r;
	op->work = web_work;
	op->integrate = web_integrate;
	op->cancel = web_cancel;
	Il2CppObject* managed = muse_operation_managed(op);
	muse_operation_start(op);
	return managed;
}

bool muse_UnityWebRequest_get_isDone(Il2CppObject* self)
{
	Request* r = request_of(self);
	if (!r->done && r->operation != NULL) muse_operation_is_done(r->operation);
	return r->done;
}
bool muse_UnityWebRequest_IsExecuting(Il2CppObject* self) { const Request* r = request_of(self); return r->started && !r->done; }
bool muse_UnityWebRequest_get_isModifiable(Il2CppObject* self) { return !request_of(self)->started; }
bool muse_UnityWebRequest_get_isNetworkError(Il2CppObject* self) { const Request* r = request_of(self); return r->done && r->error != WEB_OK; }
bool muse_UnityWebRequest_get_isHttpError(Il2CppObject* self) { const Request* r = request_of(self); return r->done && r->error == WEB_OK && r->code >= 400; }
int64_t muse_UnityWebRequest_get_responseCode(Il2CppObject* self) { const Request* r = request_of(self); return r->done ? r->code : 0; }
int32_t muse_UnityWebRequest_GetError(Il2CppObject* self) { return request_of(self)->error; }
Il2CppString* muse_UnityWebRequest_GetWebErrorString(int32_t err) { return muse_string_new(error_text(err)); }
Il2CppString* muse_UnityWebRequest_GetHTTPStatusString(int64_t responseCode)
{
	static const struct { int16_t code; const char* text; } known[] = { { 200, "OK" }, { 204, "No Content" }, { 301, "Moved Permanently" }, { 302, "Found" }, { 304, "Not Modified" }, { 400, "Bad Request" },
		{ 401, "Unauthorized" }, { 403, "Forbidden" }, { 404, "Not Found" }, { 405, "Method Not Allowed" }, { 408, "Request Timeout" }, { 500, "Internal Server Error" }, { 502, "Bad Gateway" }, { 503, "Service Unavailable" }, { 504, "Gateway Timeout" } };
	for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) if (known[i].code == responseCode) return muse_string_new(known[i].text);
	return muse_string_new("Unknown Error");
}
uint64_t muse_UnityWebRequest_get_downloadedBytes(Il2CppObject* self) { const Request* r = request_of(self); return r->done ? r->received : 0; }
float muse_UnityWebRequest_GetDownloadProgress(Il2CppObject* self) { const Request* r = request_of(self); return !r->started ? -1.0f : r->done ? 1.0f : 0.0f; }

int32_t muse_UnityWebRequest_SetUrl(Il2CppObject* self, Il2CppString* url)
{
	Request* r = request_of(self);
	char* text = muse_string_dup(url, MUSE_MEM_FILE);
	if (text[0] == 0) { muse_free(text); return WEB_MALFORMED; }
	muse_free(r->url);
	r->url = text;
	return WEB_OK;
}
Il2CppString* muse_UnityWebRequest_GetUrl(Il2CppObject* self) { return muse_string_new(request_of(self)->url); }
int32_t muse_UnityWebRequest_SetMethod(Il2CppObject* self, int32_t methodType) { request_of(self)->method = methodType; return WEB_OK; }
int32_t muse_UnityWebRequest_GetMethod(Il2CppObject* self) { return request_of(self)->method; }
int32_t muse_UnityWebRequest_SetCustomMethod(Il2CppObject* self, Il2CppString* customMethodName)
{
	Request* r = request_of(self);
	muse_free(r->custom);
	r->custom = muse_string_dup(customMethodName, MUSE_MEM_FILE);
	r->method = METHOD_CUSTOM;
	return WEB_OK;
}
Il2CppString* muse_UnityWebRequest_GetCustomMethod(Il2CppObject* self)
{
	static const char* const names[] = { "GET", "POST", "PUT", "HEAD" };
	const Request* r = request_of(self);
	return muse_string_new(r->method >= METHOD_GET && r->method <= METHOD_HEAD ? names[r->method] : r->custom);
}
// Lo que solo cuenta al transmitir se acepta y no se guarda: ninguna petición llega a salir.
int32_t muse_UnityWebRequest_InternalSetRequestHeader(Il2CppObject* self, Il2CppString*, Il2CppString*) { request_of(self); return WEB_OK; }
int32_t muse_UnityWebRequest_SetTimeoutMsec(Il2CppObject* self, int32_t) { request_of(self); return WEB_OK; }
int32_t muse_UnityWebRequest_SetChunked(Il2CppObject* self, bool) { request_of(self); return WEB_OK; }
void muse_UnityWebRequest_SetRedirectLimitFromScripting(Il2CppObject* self, int32_t) { request_of(self); }
int32_t muse_UnityWebRequest_SetCertificateHandler(Il2CppObject* self, Il2CppObject*) { request_of(self); return WEB_OK; }
Il2CppString* muse_UnityWebRequest_GetResponseHeader(Il2CppObject* self, Il2CppString*) { request_of(self); return NULL; }
Il2CppArray* muse_UnityWebRequest_GetResponseHeaderKeys(Il2CppObject* self) { request_of(self); return NULL; }
int32_t muse_UnityWebRequest_SetDownloadHandler(Il2CppObject* self, Il2CppObject* dh)
{
	handler_set(&request_of(self)->download, dh ? (Handler*)muse_get<muse_fields::DownloadHandler_m_Ptr>(dh) : NULL);
	return WEB_OK;
}
int32_t muse_UnityWebRequest_SetUploadHandler(Il2CppObject* self, Il2CppObject* uh)
{
	handler_set(&request_of(self)->upload, uh ? (Handler*)muse_get<muse_fields::UploadHandler_m_Ptr>(uh) : NULL);
	return WEB_OK;
}

// ---- Descarga, subida y certificados
intptr_t muse_DownloadHandlerBuffer_Create(Il2CppObject*) { return (intptr_t)handler_new(); }
void muse_DownloadHandler_Release(Il2CppObject* self) { if (void* h = (void*)muse_get<muse_fields::DownloadHandler_m_Ptr>(self)) muse_defer(handler_drop, h); }
Il2CppString* muse_DownloadHandler_GetContentType(Il2CppObject* self) { download_of(self); return NULL; }
Il2CppArray* muse_DownloadHandler_InternalGetByteArray(Il2CppObject* dh)
{
	Handler* h = download_of(dh);
	// Vacía y no nula si no llegó nada: sin red, el juego lee su longitud para montar el mensaje de error antes de avisar del fallo.
	const uint32_t size = h->data != NULL || h->path != NULL ? h->size : 0;
	Il2CppArray* a = il2cpp_array_new(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "Byte"), size);
	if (size == 0) return a;
	if (h->data != NULL)
	{
		memcpy(muse_items<uint8_t>(a), h->data, size);
		// Addressables no cierra nunca la petición de su catálogo: sus bytes, varios MB, se quedaban en memoria toda la partida.
		if (h->path != NULL && size > KEEP_DATA) { muse_free(h->data); h->data = NULL; }
		return a;
	}
	FILE* f = fopen(h->path, "rb");
	const bool whole = f != NULL && fread(muse_items<uint8_t>(a), 1, size, f) == size;
	if (f != NULL) fclose(f);
	if (!whole) muse_throw("System.IO", "IOException", h->path);
	return a;
}
intptr_t muse_DownloadHandlerAssetBundle_Create(Il2CppObject*, Il2CppString*, uint32_t crc)
{
	Handler* h = handler_new();
	h->is_bundle = true;
	h->crc = crc;
	return (intptr_t)h;
}
intptr_t muse_DownloadHandlerAssetBundle_CreateCached_Injected(Il2CppObject* obj, Il2CppString* url, Il2CppString*, MuseHash128*, uint32_t crc) { return muse_DownloadHandlerAssetBundle_Create(obj, url, crc); }
Il2CppObject* muse_DownloadHandlerAssetBundle_get_assetBundle(Il2CppObject* self) { return muse_managed_id(download_of(self)->bundle); }
intptr_t muse_UploadHandlerRaw_Create(Il2CppObject*, Il2CppArray*) { return (intptr_t)handler_new(); }      // los bytes no se copian: no van a salir
void muse_UploadHandler_InternalSetContentType(Il2CppObject*, Il2CppString*) {}
void muse_UploadHandler_Release(Il2CppObject* self) { if (void* h = (void*)muse_get<muse_fields::UploadHandler_m_Ptr>(self)) muse_defer(handler_drop, h); }
void muse_CertificateHandler_Release(Il2CppObject*) {}

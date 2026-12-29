// Backend de PC: ventana Win32, Direct3D 11, XAudio2 y XInput.
//
// La ventana vive en su propio hilo. Ese hilo atiende los mensajes y lee los
// mandos cada milisegundo, y sella cada pulsación con el contador de alta
// resolución en el momento en que llega. El hilo del juego dibuja y espera al
// refresco vertical sin retrasar la entrada.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <mmsystem.h>
#include <xaudio2.h>
#include <xinput.h>

#include "../common/plat_dxt.h"
#include "../plat.h"

// ---- tiempo ------------------------------------------------------------------

static LARGE_INTEGER g_frequency;

static void init_time(void)
{
    if (g_frequency.QuadPart == 0) {
        QueryPerformanceFrequency(&g_frequency);
    }
}

u64 plat_time_us(void)
{
    LARGE_INTEGER now;
    u64 ticks;
    u64 frequency;
    init_time();
    QueryPerformanceCounter(&now);
    ticks = (u64)now.QuadPart;
    frequency = (u64)g_frequency.QuadPart;
    // Segundos enteros y resto por separado para no desbordar.
    return ticks / frequency * 1000000u + ticks % frequency * 1000000u / frequency;
}

// ---- entrada -----------------------------------------------------------------

enum {
    QUEUE_SIZE = 256,
    PAD_COUNT = 4
};

static CRITICAL_SECTION g_input_lock;
static PlatInputEvent g_queue[QUEUE_SIZE];
static u32 g_queue_count = 0;
static u8 g_key_down[256];
static u32 g_button_held[PLAT_BUTTON_COUNT];   // cuántas teclas o botones mantienen cada acción
static WORD g_pad_buttons[PAD_COUNT];
static int g_pad_present[PAD_COUNT];
static u64 g_pad_retry_us[PAD_COUNT];

static void push_event(int button, int down)
{
    EnterCriticalSection(&g_input_lock);
    if (g_queue_count < QUEUE_SIZE) {
        g_queue[g_queue_count].time_us = plat_time_us();
        g_queue[g_queue_count].button = (u8)button;
        g_queue[g_queue_count].down = (u8)down;
        g_queue_count += 1;
    }
    LeaveCriticalSection(&g_input_lock);
}

// Varias teclas pueden llevar a la misma acción. Cada pulsación física cuenta
// como un golpe; la suelta solo se avisa cuando no queda ninguna pulsada.
static void action(int button, int down)
{
    if (button < 0) {
        return;
    }
    if (down) {
        g_button_held[button] += 1;
        push_event(button, 1);
    } else if (g_button_held[button] != 0) {
        g_button_held[button] -= 1;
        if (g_button_held[button] == 0) {
            push_event(button, 0);
        }
    }
}

static int key_button(WPARAM key)
{
    switch (key) {
    case 'S': case 'D': case 'F': return PLAT_BUTTON_LANE0;
    case 'J': case 'K': case 'L': return PLAT_BUTTON_LANE1;
    case VK_RETURN: case VK_SPACE: return PLAT_BUTTON_CONFIRM;
    case VK_ESCAPE: return PLAT_BUTTON_BACK;
    case VK_LEFT: return PLAT_BUTTON_LEFT;
    case VK_RIGHT: return PLAT_BUTTON_RIGHT;
    case VK_UP: return PLAT_BUTTON_UP;
    case VK_DOWN: return PLAT_BUTTON_DOWN;
    }
    return -1;
}

static void release_all_keys(void)
{
    u32 key;
    for (key = 0; key < 256; ++key) {
        if (g_key_down[key]) {
            g_key_down[key] = 0;
            action(key_button(key), 0);
        }
    }
}

static const struct {
    WORD mask;
    int button;
} PAD_MAP[] = {
    { XINPUT_GAMEPAD_A, PLAT_BUTTON_LANE0 },
    { XINPUT_GAMEPAD_X, PLAT_BUTTON_LANE0 },
    { XINPUT_GAMEPAD_LEFT_SHOULDER, PLAT_BUTTON_LANE0 },
    { XINPUT_GAMEPAD_B, PLAT_BUTTON_LANE1 },
    { XINPUT_GAMEPAD_Y, PLAT_BUTTON_LANE1 },
    { XINPUT_GAMEPAD_RIGHT_SHOULDER, PLAT_BUTTON_LANE1 },
    { XINPUT_GAMEPAD_START, PLAT_BUTTON_CONFIRM },
    { XINPUT_GAMEPAD_BACK, PLAT_BUTTON_BACK },
    { XINPUT_GAMEPAD_DPAD_LEFT, PLAT_BUTTON_LEFT },
    { XINPUT_GAMEPAD_DPAD_RIGHT, PLAT_BUTTON_RIGHT },
    { XINPUT_GAMEPAD_DPAD_UP, PLAT_BUTTON_UP },
    { XINPUT_GAMEPAD_DPAD_DOWN, PLAT_BUTTON_DOWN }
};

static void poll_pads(void)
{
    u64 now = plat_time_us();
    DWORD pad;
    for (pad = 0; pad < PAD_COUNT; ++pad) {
        XINPUT_STATE state;
        WORD buttons = 0;
        WORD changed;
        u32 i;
        // Consultar un mando desconectado es lento: se reintenta una vez por segundo.
        if (!g_pad_present[pad] && now < g_pad_retry_us[pad]) {
            continue;
        }
        if (XInputGetState(pad, &state) == ERROR_SUCCESS) {
            g_pad_present[pad] = 1;
            buttons = state.Gamepad.wButtons;
        } else {
            g_pad_present[pad] = 0;
            g_pad_retry_us[pad] = now + 1000000u;
        }
        changed = (WORD)(buttons ^ g_pad_buttons[pad]);
        if (changed == 0) {
            continue;
        }
        for (i = 0; i < sizeof(PAD_MAP) / sizeof(PAD_MAP[0]); ++i) {
            if ((changed & PAD_MAP[i].mask) != 0) {
                action(PAD_MAP[i].button, (buttons & PAD_MAP[i].mask) != 0);
            }
        }
        g_pad_buttons[pad] = buttons;
    }
}

u32 plat_input_poll(PlatInputEvent* out, u32 max_events)
{
    u32 n;
    u32 i;
    EnterCriticalSection(&g_input_lock);
    n = g_queue_count < max_events ? g_queue_count : max_events;
    for (i = 0; i < n; ++i) {
        out[i] = g_queue[i];
    }
    for (i = n; i < g_queue_count; ++i) {
        g_queue[i - n] = g_queue[i];
    }
    g_queue_count -= n;
    LeaveCriticalSection(&g_input_lock);
    return n;
}

const char* plat_input_label(int button)
{
    switch (button) {
    case PLAT_BUTTON_LANE0: return "F D S / A X LB";
    case PLAT_BUTTON_LANE1: return "J K L / B Y RB";
    case PLAT_BUTTON_CONFIRM: return "ENTER / START";
    case PLAT_BUTTON_BACK: return "ESC / BACK";
    }
    return "";
}

int plat_input_interactive(void)
{
    return 1;
}

int plat_input_script(const PlatScriptEvent* events, u32 count)
{
    (void)events;
    (void)count;
    return 0;
}

// ---- ventana -----------------------------------------------------------------

static HWND g_window = 0;
static HANDLE g_window_thread = 0;
static HANDLE g_window_ready = 0;
static volatile LONG g_window_stop = 0;
static char g_window_title[128];
static int g_display = 1;
static int g_take_focus = 1;

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (wparam < 256 && !g_key_down[wparam]) {
            g_key_down[wparam] = 1;
            action(key_button(wparam), 1);
        }
        if (message == WM_SYSKEYDOWN && wparam == VK_F4) {
            // Alt+F4: el sistema lo convierte en WM_CLOSE solo si el mensaje llega a
            // DefWindowProc. Las demás teclas con Alt no se le pasan: un Alt suelto o
            // F10 abrirían el menú de la ventana y se tragarían las teclas siguientes.
            break;
        }
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (wparam < 256 && g_key_down[wparam]) {
            g_key_down[wparam] = 0;
            action(key_button(wparam), 0);
        }
        return 0;
    case WM_KILLFOCUS:
        release_all_keys();
        return 0;
    case WM_CLOSE:
        push_event(PLAT_BUTTON_QUIT, 1);
        return 0;
    }
    return DefWindowProcA(window, message, wparam, lparam);
}

struct DisplayPick {
    int wanted;
    int others;   // pantallas no principales vistas hasta ahora
    int found;
    RECT area;
};

// La pantalla 1 es la principal; las demás se numeran desde 2 en el orden del sistema.
static BOOL CALLBACK pick_display(HMONITOR monitor, HDC context, LPRECT rect, LPARAM param)
{
    DisplayPick* pick = (DisplayPick*)param;
    MONITORINFO info;
    int index;
    (void)context;
    (void)rect;
    ZeroMemory(&info, sizeof(info));
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoA(monitor, &info)) {
        return TRUE;
    }
    if ((info.dwFlags & MONITORINFOF_PRIMARY) != 0) {
        index = 1;
    } else {
        pick->others += 1;
        index = 1 + pick->others;
    }
    if (index == pick->wanted) {
        pick->area = info.rcWork;
        pick->found = 1;
        return FALSE;
    }
    return TRUE;
}

static DWORD WINAPI window_thread(LPVOID unused)
{
    WNDCLASSA window_class;
    RECT frame;
    DisplayPick pick;
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    (void)unused;
    ZeroMemory(&window_class, sizeof(window_class));
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = GetModuleHandleA(0);
    window_class.hCursor = LoadCursor(0, IDC_ARROW);
    window_class.lpszClassName = "Muse360Window";
    RegisterClassA(&window_class);
    frame.left = 0;
    frame.top = 0;
    frame.right = PLAT_CANVAS_WIDTH;
    frame.bottom = PLAT_CANVAS_HEIGHT;
    AdjustWindowRect(&frame, style, FALSE);
    ZeroMemory(&pick, sizeof(pick));
    pick.wanted = g_display;
    EnumDisplayMonitors(0, 0, pick_display, (LPARAM)&pick);
    if (pick.found) {
        // Centrada en la pantalla pedida, sin salirse por arriba ni por la izquierda.
        x = pick.area.left + ((pick.area.right - pick.area.left) - (frame.right - frame.left)) / 2;
        y = pick.area.top + ((pick.area.bottom - pick.area.top) - (frame.bottom - frame.top)) / 2;
        if (x < pick.area.left) {
            x = pick.area.left;
        }
        if (y < pick.area.top) {
            y = pick.area.top;
        }
    } else if (g_display != 1) {
        plat_log("aviso: no existe esa pantalla; se usa la que elija el sistema");
    }
    g_window = CreateWindowExA(0, window_class.lpszClassName, g_window_title, style, x, y,
                               frame.right - frame.left, frame.bottom - frame.top, 0, 0,
                               window_class.hInstance, 0);
    if (g_window != 0) {
        ShowWindow(g_window, g_take_focus ? SW_SHOW : SW_SHOWNOACTIVATE);
    }
    SetEvent(g_window_ready);
    timeBeginPeriod(1);
    while (g_window != 0 && !g_window_stop) {
        MSG message;
        // Despierta con cada mensaje o, como mucho, cada milisegundo para leer los mandos.
        MsgWaitForMultipleObjectsEx(0, 0, 1, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        while (PeekMessageA(&message, 0, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageA(&message);
        }
        poll_pads();
    }
    timeEndPeriod(1);
    if (g_window != 0) {
        DestroyWindow(g_window);
        g_window = 0;
    }
    return 0;
}

// ---- dibujo ------------------------------------------------------------------

enum {
    MAX_RECTS = 8192,
    MAX_TEXTURES = 8
};

struct Vertex {
    float x;
    float y;
    float u;
    float v;
    u32 color;   // bytes R, G, B, A en memoria
};

static ID3D11Device* g_device = 0;
static ID3D11DeviceContext* g_context = 0;
static IDXGISwapChain* g_swap_chain = 0;
static ID3D11RenderTargetView* g_target = 0;
static ID3D11VertexShader* g_vertex_shader = 0;
static ID3D11PixelShader* g_pixel_shader = 0;
static ID3D11InputLayout* g_layout = 0;
static ID3D11Buffer* g_vertices = 0;
static ID3D11BlendState* g_blend = 0;
static ID3D11RasterizerState* g_raster = 0;
static ID3D11SamplerState* g_sampler = 0;
static ID3D11ShaderResourceView* g_white = 0;
static ID3D11ShaderResourceView* g_textures[MAX_TEXTURES];
static int g_present_failed = 0;

static const char SHADER_SOURCE[] =
    "struct VSIn { float2 pos : POSITION; float2 uv : TEXCOORD0; float4 color : COLOR0; };\n"
    "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; float4 color : COLOR0; };\n"
    "Texture2D tex : register(t0);\n"
    "SamplerState smp : register(s0);\n"
    "VSOut vs_main(VSIn i) { VSOut o; o.pos = float4(i.pos, 0.0, 1.0); o.uv = i.uv; o.color = i.color; return o; }\n"
    "float4 ps_main(VSOut i) : SV_Target { return tex.Sample(smp, i.uv) * i.color; }\n";

template <typename T>
static void release(T** object)
{
    if (*object != 0) {
        (*object)->Release();
        *object = 0;
    }
}

static int create_shaders(void)
{
    ID3DBlob* vs_code = 0;
    ID3DBlob* ps_code = 0;
    static const D3D11_INPUT_ELEMENT_DESC ELEMENTS[3] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 }
    };
    int ok = 0;
    if (SUCCEEDED(D3DCompile(SHADER_SOURCE, sizeof(SHADER_SOURCE) - 1, 0, 0, 0, "vs_main", "vs_4_0",
                             0, 0, &vs_code, 0))
        && SUCCEEDED(D3DCompile(SHADER_SOURCE, sizeof(SHADER_SOURCE) - 1, 0, 0, 0, "ps_main",
                                "ps_4_0", 0, 0, &ps_code, 0))
        && SUCCEEDED(g_device->CreateVertexShader(vs_code->GetBufferPointer(),
                                                  vs_code->GetBufferSize(), 0, &g_vertex_shader))
        && SUCCEEDED(g_device->CreatePixelShader(ps_code->GetBufferPointer(),
                                                 ps_code->GetBufferSize(), 0, &g_pixel_shader))
        && SUCCEEDED(g_device->CreateInputLayout(ELEMENTS, 3, vs_code->GetBufferPointer(),
                                                 vs_code->GetBufferSize(), &g_layout))) {
        ok = 1;
    }
    release(&vs_code);
    release(&ps_code);
    return ok;
}

static ID3D11ShaderResourceView* create_view(u32 width, u32 height, DXGI_FORMAT format,
                                             const void* data, u32 pitch)
{
    D3D11_TEXTURE2D_DESC desc;
    D3D11_SUBRESOURCE_DATA initial;
    ID3D11Texture2D* texture = 0;
    ID3D11ShaderResourceView* view = 0;
    ZeroMemory(&desc, sizeof(desc));
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ZeroMemory(&initial, sizeof(initial));
    initial.pSysMem = data;
    initial.SysMemPitch = pitch;
    if (SUCCEEDED(g_device->CreateTexture2D(&desc, &initial, &texture))) {
        g_device->CreateShaderResourceView(texture, 0, &view);
    }
    release(&texture);
    return view;
}

static int create_states(void)
{
    D3D11_BUFFER_DESC buffer;
    D3D11_BLEND_DESC blend;
    D3D11_RASTERIZER_DESC raster;
    D3D11_SAMPLER_DESC sampler;
    static const u32 WHITE = 0xFFFFFFFFu;
    ZeroMemory(&buffer, sizeof(buffer));
    buffer.ByteWidth = MAX_RECTS * 6 * sizeof(Vertex);
    buffer.Usage = D3D11_USAGE_DYNAMIC;
    buffer.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ZeroMemory(&blend, sizeof(blend));
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ZeroMemory(&raster, sizeof(raster));
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    ZeroMemory(&sampler, sizeof(sampler));
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    g_white = create_view(1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, &WHITE, 4);
    return g_white != 0 && SUCCEEDED(g_device->CreateBuffer(&buffer, 0, &g_vertices))
           && SUCCEEDED(g_device->CreateBlendState(&blend, &g_blend))
           && SUCCEEDED(g_device->CreateRasterizerState(&raster, &g_raster))
           && SUCCEEDED(g_device->CreateSamplerState(&sampler, &g_sampler));
}

void plat_gfx_placement(int display, int take_focus)
{
    g_display = display < 1 ? 1 : display;
    g_take_focus = take_focus != 0;
}

int plat_gfx_open(const char* title)
{
    DXGI_SWAP_CHAIN_DESC desc;
    ID3D11Texture2D* back_buffer = 0;
    IDXGIFactory* factory = 0;
    D3D_FEATURE_LEVEL level;
    u32 i;
    init_time();
    g_present_failed = 0;
    InitializeCriticalSection(&g_input_lock);
    for (i = 0; title[i] != 0 && i + 1 < sizeof(g_window_title); ++i) {
        g_window_title[i] = title[i];
    }
    g_window_title[i] = 0;
    g_window_stop = 0;
    g_window_ready = CreateEventA(0, TRUE, FALSE, 0);
    g_window_thread = CreateThread(0, 0, window_thread, 0, 0, 0);
    if (g_window_ready == 0 || g_window_thread == 0) {
        return 0;
    }
    WaitForSingleObject(g_window_ready, INFINITE);
    if (g_window == 0) {
        return 0;
    }
    ZeroMemory(&desc, sizeof(desc));
    desc.BufferCount = 2;
    desc.BufferDesc.Width = PLAT_CANVAS_WIDTH;
    desc.BufferDesc.Height = PLAT_CANVAS_HEIGHT;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = g_window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(D3D11CreateDeviceAndSwapChain(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, 0, 0,
                                             D3D11_SDK_VERSION, &desc, &g_swap_chain, &g_device,
                                             &level, &g_context))) {
        // Sin GPU utilizable (sesión remota, máquina virtual): rasterizador por software.
        if (FAILED(D3D11CreateDeviceAndSwapChain(0, D3D_DRIVER_TYPE_WARP, 0, 0, 0, 0,
                                                 D3D11_SDK_VERSION, &desc, &g_swap_chain,
                                                 &g_device, &level, &g_context))) {
            return 0;
        }
    }
    // DXGI cambia a pantalla completa con Alt+Intro por su cuenta. Este backend no
    // atiende cambios de tamaño ni vuelve a crear los búferes, así que tras ese cambio
    // Present fallaría siempre. Se le pide a DXGI que no toque esa combinación; tiene
    // que ser la fábrica que creó la cadena de intercambio.
    if (SUCCEEDED(g_swap_chain->GetParent(__uuidof(IDXGIFactory), (void**)&factory))) {
        factory->MakeWindowAssociation(g_window, DXGI_MWA_NO_ALT_ENTER);
        release(&factory);
    }
    if (FAILED(g_swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back_buffer))) {
        return 0;
    }
    if (FAILED(g_device->CreateRenderTargetView(back_buffer, 0, &g_target))) {
        release(&back_buffer);
        return 0;
    }
    release(&back_buffer);
    return create_shaders() && create_states();
}

u32 plat_gfx_texture_create(const PlatTextureDesc* desc)
{
    u32 block_bytes = desc->format == PLAT_TEXTURE_DXT5 ? 16u : 8u;
    DXGI_FORMAT format = desc->format == PLAT_TEXTURE_DXT5 ? DXGI_FORMAT_BC3_UNORM
                                                           : DXGI_FORMAT_BC1_UNORM;
    u8* ordered;
    u32 i;
    if (g_device == 0 || (desc->format != PLAT_TEXTURE_DXT1 && desc->format != PLAT_TEXTURE_DXT5)
        || (desc->width & 3u) != 0 || (desc->height & 3u) != 0 || desc->width == 0
        || desc->height == 0
        || desc->size != (u32)(desc->width / 4u) * (u32)(desc->height / 4u) * block_bytes) {
        return 0;
    }
    for (i = 0; i < MAX_TEXTURES; ++i) {
        if (g_textures[i] == 0) {
            break;
        }
    }
    if (i == MAX_TEXTURES) {
        return 0;
    }
    ordered = (u8*)plat_mem_alloc(desc->size);
    if (ordered == 0) {
        return 0;
    }
    // La GPU del PC quiere los bloques en el orden estándar.
    plat_dxt_standard_order(desc, ordered);
    g_textures[i] = create_view(desc->width, desc->height, format, ordered,
                                (u32)(desc->width / 4u) * block_bytes);
    plat_mem_free(ordered);
    return g_textures[i] != 0 ? i + 1 : 0;
}

void plat_gfx_texture_destroy(u32 texture)
{
    if (texture >= 1 && texture <= MAX_TEXTURES) {
        release(&g_textures[texture - 1]);
    }
}

int plat_gfx_capture(const char* path)
{
    (void)path;
    return 0;
}

// Present dejó de funcionar (el controlador se reinició, se quitó la GPU...). Sin
// imagen no se puede seguir jugando: se avisa una vez y se pide cerrar, como si se
// cerrara la ventana, en vez de dejar la canción sonando con la pantalla congelada.
static void present_failed(HRESULT result)
{
    static const char DIGITS[] = "0123456789ABCDEF";
    char line[96] = "error: la salida de vídeo ha dejado de funcionar (HRESULT 0x00000000); se cierra";
    u32 value = (u32)result;
    u32 at = 0;
    int i;
    if (g_present_failed) {
        return;
    }
    g_present_failed = 1;
    while (line[at] != 0 && !(line[at] == '0' && line[at + 1] == 'x')) {
        ++at;
    }
    for (i = 0; i < 8 && line[at] != 0; ++i) {
        line[at + 2 + i] = DIGITS[(value >> (28 - 4 * i)) & 15u];
    }
    plat_log(line);
    push_event(PLAT_BUTTON_QUIT, 1);
}

static void put_vertex(Vertex* v, float x, float y, float u, float w, u32 rgba)
{
    // Del lienzo de 1280x720 con el origen arriba a la izquierda al espacio de recorte.
    v->x = x * (2.0f / (float)PLAT_CANVAS_WIDTH) - 1.0f;
    v->y = 1.0f - y * (2.0f / (float)PLAT_CANVAS_HEIGHT);
    v->u = u;
    v->v = w;
    v->color = ((rgba >> 24) & 0xFFu) | (((rgba >> 16) & 0xFFu) << 8) | (((rgba >> 8) & 0xFFu) << 16)
               | ((rgba & 0xFFu) << 24);
}

void plat_gfx_present(const PlatRect* rects, u32 count, u32 clear_rgba)
{
    D3D11_MAPPED_SUBRESOURCE mapped;
    D3D11_VIEWPORT viewport;
    float clear[4];
    UINT stride = sizeof(Vertex);
    UINT offset = 0;
    HRESULT result;
    u64 before;
    u32 i;
    if (g_context == 0) {
        return;
    }
    if (g_present_failed) {
        // Ya se pidió cerrar; mientras llega, no se insiste con un dispositivo perdido.
        Sleep(4);
        return;
    }
    if (count > MAX_RECTS) {
        count = MAX_RECTS;
    }
    clear[0] = (float)((clear_rgba >> 24) & 0xFFu) / 255.0f;
    clear[1] = (float)((clear_rgba >> 16) & 0xFFu) / 255.0f;
    clear[2] = (float)((clear_rgba >> 8) & 0xFFu) / 255.0f;
    clear[3] = 1.0f;
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = (float)PLAT_CANVAS_WIDTH;
    viewport.Height = (float)PLAT_CANVAS_HEIGHT;
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    // Con intercambio por volteo hay que volver a enlazar el destino en cada fotograma.
    g_context->OMSetRenderTargets(1, &g_target, 0);
    g_context->RSSetViewports(1, &viewport);
    g_context->ClearRenderTargetView(g_target, clear);
    if (count != 0 && SUCCEEDED(g_context->Map(g_vertices, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        Vertex* v = (Vertex*)mapped.pData;
        u32 run_start = 0;
        for (i = 0; i < count; ++i) {
            const PlatRect* r = &rects[i];
            float x0 = r->x;
            float y0 = r->y;
            float x1 = r->x + r->w;
            float y1 = r->y + r->h;
            put_vertex(v++, x0, y0, 0.0f, 0.0f, r->rgba);
            put_vertex(v++, x1, y0, 1.0f, 0.0f, r->rgba);
            put_vertex(v++, x0, y1, 0.0f, 1.0f, r->rgba);
            put_vertex(v++, x0, y1, 0.0f, 1.0f, r->rgba);
            put_vertex(v++, x1, y0, 1.0f, 0.0f, r->rgba);
            put_vertex(v++, x1, y1, 1.0f, 1.0f, r->rgba);
        }
        g_context->Unmap(g_vertices, 0);
        g_context->IASetInputLayout(g_layout);
        g_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_context->IASetVertexBuffers(0, 1, &g_vertices, &stride, &offset);
        g_context->VSSetShader(g_vertex_shader, 0, 0);
        g_context->PSSetShader(g_pixel_shader, 0, 0);
        g_context->PSSetSamplers(0, 1, &g_sampler);
        g_context->OMSetBlendState(g_blend, 0, 0xFFFFFFFFu);
        g_context->RSSetState(g_raster);
        // Un envío por cada tramo de rectángulos seguidos con la misma textura.
        for (i = 1; i <= count; ++i) {
            if (i == count || rects[i].texture != rects[run_start].texture) {
                u32 id = rects[run_start].texture;
                ID3D11ShaderResourceView* view = g_white;
                if (id >= 1 && id <= MAX_TEXTURES && g_textures[id - 1] != 0) {
                    view = g_textures[id - 1];
                }
                g_context->PSSetShaderResources(0, 1, &view);
                g_context->Draw((i - run_start) * 6, run_start * 6);
                run_start = i;
            }
        }
    }
    before = plat_time_us();
    result = g_swap_chain->Present(1, 0);
    if (FAILED(result)) {
        // Una ventana tapada o minimizada no es un fallo: da un código de éxito.
        present_failed(result);
    }
    if (plat_time_us() - before < 2000u) {
        // Con la ventana minimizada u oculta, Present no espera: se cede el procesador.
        Sleep(4);
    }
}

void plat_gfx_close(void)
{
    u32 i;
    for (i = 0; i < MAX_TEXTURES; ++i) {
        release(&g_textures[i]);
    }
    release(&g_white);
    release(&g_sampler);
    release(&g_raster);
    release(&g_blend);
    release(&g_vertices);
    release(&g_layout);
    release(&g_pixel_shader);
    release(&g_vertex_shader);
    release(&g_target);
    release(&g_swap_chain);
    release(&g_context);
    release(&g_device);
    if (g_window_thread != 0) {
        InterlockedExchange(&g_window_stop, 1);
        WaitForSingleObject(g_window_thread, 2000);
        CloseHandle(g_window_thread);
        g_window_thread = 0;
    }
    if (g_window_ready != 0) {
        CloseHandle(g_window_ready);
        g_window_ready = 0;
    }
}

// ---- audio -------------------------------------------------------------------

enum {
    AUDIO_BUFFERS = 3,
    AUDIO_BUFFER_FRAMES = 480   // 10 ms a 48 kHz
};

static IXAudio2* g_xaudio = 0;
static IXAudio2MasteringVoice* g_master = 0;
static IXAudio2SourceVoice* g_voice = 0;
static PlatAudioFill g_fill = 0;
static void* g_fill_user = 0;
static s16 g_audio_data[AUDIO_BUFFERS][AUDIO_BUFFER_FRAMES * 2];
static volatile LONG g_audio_running = 0;

static void submit_buffer(u32 index)
{
    XAUDIO2_BUFFER buffer;
    g_fill(g_fill_user, g_audio_data[index], AUDIO_BUFFER_FRAMES);
    ZeroMemory(&buffer, sizeof(buffer));
    buffer.AudioBytes = AUDIO_BUFFER_FRAMES * 4;
    buffer.pAudioData = (const BYTE*)g_audio_data[index];
    buffer.pContext = (void*)(size_t)index;
    g_voice->SubmitSourceBuffer(&buffer);
}

// XAudio2 avisa desde su hilo cuando termina un búfer: se rellena y se vuelve a encolar.
struct VoiceCallback : public IXAudio2VoiceCallback {
    void STDMETHODCALLTYPE OnBufferEnd(void* context)
    {
        if (g_audio_running) {
            submit_buffer((u32)(size_t)context);
        }
    }
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() {}
    void STDMETHODCALLTYPE OnStreamEnd() {}
    void STDMETHODCALLTYPE OnBufferStart(void*) {}
    void STDMETHODCALLTYPE OnLoopEnd(void*) {}
    void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) {}
};

static VoiceCallback g_voice_callback;

int plat_audio_open(u32 sample_rate, PlatAudioFill fill, void* user)
{
    WAVEFORMATEX format;
    g_fill = fill;
    g_fill_user = user;
    CoInitializeEx(0, COINIT_MULTITHREADED);
    if (FAILED(XAudio2Create(&g_xaudio, 0, XAUDIO2_DEFAULT_PROCESSOR))
        || FAILED(g_xaudio->CreateMasteringVoice(&g_master))) {
        return 0;
    }
    ZeroMemory(&format, sizeof(format));
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 2;
    format.nSamplesPerSec = sample_rate;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 4;
    format.nAvgBytesPerSec = sample_rate * 4;
    return SUCCEEDED(g_xaudio->CreateSourceVoice(&g_voice, &format, 0, XAUDIO2_DEFAULT_FREQ_RATIO,
                                                 &g_voice_callback));
}

void plat_audio_start(void)
{
    u32 i;
    if (g_voice == 0 || g_audio_running) {
        return;
    }
    InterlockedExchange(&g_audio_running, 1);
    for (i = 0; i < AUDIO_BUFFERS; ++i) {
        submit_buffer(i);
    }
    g_voice->Start(0);
}

u64 plat_audio_frames_played(void)
{
    XAUDIO2_VOICE_STATE state;
    if (g_voice == 0 || !g_audio_running) {
        return 0;
    }
    g_voice->GetState(&state, 0);
    return state.SamplesPlayed;
}

void plat_audio_close(void)
{
    InterlockedExchange(&g_audio_running, 0);
    if (g_voice != 0) {
        g_voice->Stop(0);
        g_voice->FlushSourceBuffers();
        g_voice->DestroyVoice();
        g_voice = 0;
    }
    if (g_master != 0) {
        g_master->DestroyVoice();
        g_master = 0;
    }
    release(&g_xaudio);
}

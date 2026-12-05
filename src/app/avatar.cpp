#include "app/avatar.h"
#include "app/dev_script.h"
#include "app/github_logic.h"
#include "app/image_view.h"
#include "app/tasks.h"
#include "zc/http.h"
#include "zc/vec.h"
#include <windows.h>
#include <d3d11.h>
#include <wincodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "windowscodecs")

static constexpr u32 AVATAR_MAX_BYTES = 2u * 1024 * 1024;
static constexpr u32 AVATAR_MAX_SIDE = 4096;        // larger images are refused before decoding
static constexpr u32 AVATAR_MAX_PX = 256;           // drawn size cap (the request's ?s=)

namespace {
struct AvatarReq {
    char url[160];
    u32 px;
    // Worker side: the download, filled by the HTTP handlers.
    Vec<u8> body;
    bool too_big;
    HttpResult res;
    HANDLE done;
    // Result: px * px RGBA (straight alpha) when ok.
    Vec<u8> rgba;
};
}  // namespace

static void on_data(void* user, const char* bytes, u32 len) {
    AvatarReq* r = (AvatarReq*)user;
    if (r->body.count + (u64)len > AVATAR_MAX_BYTES || !vec_append(&r->body, (const u8*)bytes, len)) r->too_big = true;
}

static void on_done(void* user, const HttpResult* res) {
    AvatarReq* r = (AvatarReq*)user;
    r->res = *res;
    SetEvent(r->done);
}

// Downloads r->url into r->body; false on any failure (also cancel / a non-200 answer).
static bool download(TaskCtx* t, AvatarReq* r) {
    r->done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!r->done) return false;
    HttpRequest req = {};
    req.url = r->url;
    req.connect_timeout_ms = 10000;
    req.idle_timeout_ms = 15000;
    req.max_response_bytes = AVATAR_MAX_BYTES;
    const HttpHandlers h = { r, nullptr, on_data, on_done };
    HttpCall* call = http_start(&req, &h);
    if (call) {
        bool cancelled = false;
        while (WaitForSingleObject(r->done, 100) == WAIT_TIMEOUT)
            if (!cancelled && task_was_cancelled(t)) {
                http_cancel(call);
                cancelled = true;
            }
        http_release(call);
    }
    CloseHandle(r->done);
    r->done = nullptr;
    return call && !r->too_big && r->res.status == 200 && !r->res.win32_error && !r->res.cancelled && r->body.count;
}

// Decodes r->body with the built-in decoder of its signature, scaled to r->px square (cropped to the centre square
// first when it isn't one).
static bool decode(AvatarReq* r) {
    const CLSID* dec_id = nullptr;
    switch (ghl_image_kind(r->body.data, r->body.count)) {
        case GHL_IMG_PNG: dec_id = &CLSID_WICPngDecoder2; break;
        case GHL_IMG_JPEG: dec_id = &CLSID_WICJpegDecoder; break;
        case GHL_IMG_GIF: dec_id = &CLSID_WICGifDecoder; break;
        default: return false;
    }
    IWICImagingFactory* wic = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapClipper* clip = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* conv = nullptr;
    UINT w = 0, h = 0;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (SUCCEEDED(hr)) hr = wic->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromMemory(r->body.data, (DWORD)r->body.count);
    if (SUCCEEDED(hr)) hr = CoCreateInstance(*dec_id, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dec));
    if (SUCCEEDED(hr)) hr = dec->Initialize(stream, WICDecodeMetadataCacheOnDemand);
    if (SUCCEEDED(hr)) hr = dec->GetFrame(0, &frame);
    if (SUCCEEDED(hr)) hr = frame->GetSize(&w, &h);
    if (SUCCEEDED(hr) && (!w || !h || w > AVATAR_MAX_SIDE || h > AVATAR_MAX_SIDE)) hr = E_FAIL;
    if (SUCCEEDED(hr)) hr = wic->CreateBitmapClipper(&clip);
    if (SUCCEEDED(hr)) {
        const UINT side = w < h ? w : h;
        const WICRect rc = { (INT)((w - side) / 2), (INT)((h - side) / 2), (INT)side, (INT)side };
        hr = clip->Initialize(frame, &rc);
    }
    if (SUCCEEDED(hr)) hr = wic->CreateBitmapScaler(&scaler);
    if (SUCCEEDED(hr)) hr = scaler->Initialize(clip, r->px, r->px, WICBitmapInterpolationModeHighQualityCubic);
    if (SUCCEEDED(hr)) hr = wic->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) hr = conv->Initialize(scaler, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    const u32 bytes = r->px * r->px * 4;
    if (SUCCEEDED(hr) && !vec_reserve(&r->rgba, bytes)) hr = E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) hr = conv->CopyPixels(nullptr, r->px * 4, bytes, r->rgba.data);
    if (SUCCEEDED(hr)) r->rgba.count = bytes;
    if (conv) conv->Release();
    if (scaler) scaler->Release();
    if (clip) clip->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    if (stream) stream->Release();
    if (wic) wic->Release();
    return SUCCEEDED(hr);
}

static void avatar_work(TaskCtx* t) {
    AvatarReq* r = (AvatarReq*)t->user;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    t->ok = download(t, r) && decode(r);
    if (SUCCEEDED(co)) CoUninitialize();
    vec_free(&r->body);
}

// ---- cache (UI thread) -------------------------------------------------------------------------------------------

static char s_login[64];
static u32 s_px;
static bool s_loading;
static ID3D11ShaderResourceView* s_srv;

static ID3D11ShaderResourceView* upload(const AvatarReq* r) {
    ID3D11Device* dev = (ID3D11Device*)gui_d3d_device();
    if (!dev || r->rgba.count != r->px * r->px * 4) return nullptr;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = td.Height = r->px;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA init = { r->rgba.data, r->px * 4, 0 };
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    if (SUCCEEDED(dev->CreateTexture2D(&td, &init, &tex))) dev->CreateShaderResourceView(tex, nullptr, &srv);
    if (tex) tex->Release();
    return srv;
}

static void avatar_done(TaskCtx* t) {
    AvatarReq* r = (AvatarReq*)t->user;
    s_loading = false;
    if (t->ok && !task_was_cancelled(t)) {
        if (s_srv) s_srv->Release();
        s_srv = upload(r);
    }
    vec_free(&r->rgba);
    free(r);
}

void avatar_free() {
    if (s_srv) s_srv->Release();
    s_srv = nullptr;
}

ImTextureID avatar_texture(const char* host, const char* login, u32 px) {
    if (!login || !login[0] || (host && host[0] && _stricmp(host, "github.com"))) return ImTextureID_Invalid;
    if (px > AVATAR_MAX_PX) px = AVATAR_MAX_PX;
    if (px < 8) px = 8;
    if (!strcmp(login, s_login) && px == s_px) return s_srv ? (ImTextureID)(uintptr_t)s_srv : ImTextureID_Invalid;
    // Another login or size: one download at a time (a running one finishes first; the same login's picture keeps
    // showing at the old size until the new one replaces it, another login's is dropped).
    if (s_loading || g_dev_script_on) return ImTextureID_Invalid;
    char url[160];
    if (!ghl_avatar_url(login, px, url, sizeof(url))) return ImTextureID_Invalid;
    const bool same_login = !strcmp(login, s_login);
    snprintf(s_login, sizeof(s_login), "%s", login);
    s_px = px;
    if (!same_login) avatar_free();
    AvatarReq* r = (AvatarReq*)calloc(1, sizeof(AvatarReq));
    if (!r) return ImTextureID_Invalid;
    snprintf(r->url, sizeof(r->url), "%s", url);
    r->px = px;
    TaskDesc d = { "Loading the GitHub avatar", nullptr, TASK_READ, avatar_work, avatar_done, r };
    if (!task_start(&d)) {
        free(r);
        return ImTextureID_Invalid;
    }
    s_loading = true;
    return ImTextureID_Invalid;
}

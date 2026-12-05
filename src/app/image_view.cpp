#include "app/image_view.h"
#include "app/tasks.h"
#include "app/widgets.h"
#include "git/diff.h"
#include <windows.h>
#include <d3d11.h>
#include <wincodec.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "windowscodecs")

static constexpr u64 IMG_MAX_BYTES = 50ull * 1024 * 1024;
static constexpr u32 IMG_MAX_SIDE = 16384;      // larger images are refused
static constexpr u32 IMG_TEX_SIDE = 4096;       // larger ones are scaled down to this for display

// The image formats shown, by extension, and the Windows built-in (windowscodecs.dll) decoder for each. A file is only
// ever handed to the decoder its extension names: never to WIC's content sniffing, which would also pick installed
// third-party / Store codecs (camera RAW, HEIF, WebP, ...) for the bytes of a repository file.
namespace {
struct ImgFormat {
    const char* ext;
    const GUID* container;
    const CLSID* decoder;
    const char* name;
};
}  // namespace

static const ImgFormat k_img_formats[] = {
    { "png", &GUID_ContainerFormatPng, &CLSID_WICPngDecoder2, "PNG" },
    { "jpg", &GUID_ContainerFormatJpeg, &CLSID_WICJpegDecoder, "JPEG" },
    { "jpeg", &GUID_ContainerFormatJpeg, &CLSID_WICJpegDecoder, "JPEG" },
    { "jfif", &GUID_ContainerFormatJpeg, &CLSID_WICJpegDecoder, "JPEG" },
    { "gif", &GUID_ContainerFormatGif, &CLSID_WICGifDecoder, "GIF" },
    { "bmp", &GUID_ContainerFormatBmp, &CLSID_WICBmpDecoder, "BMP" },
    { "ico", &GUID_ContainerFormatIco, &CLSID_WICIcoDecoder, "ICO" },
    { "tif", &GUID_ContainerFormatTiff, &CLSID_WICTiffDecoder, "TIFF" },
    { "tiff", &GUID_ContainerFormatTiff, &CLSID_WICTiffDecoder, "TIFF" },
};

static const ImgFormat* format_of_path(const char* path) {
    if (!path) return nullptr;
    const char* dot = strrchr(path, '.');
    const char* slash = strrchr(path, '/');
    if (!dot || (slash && dot < slash)) return nullptr;
    for (const ImgFormat& f : k_img_formats)
        if (!_stricmp(dot + 1, f.ext)) return &f;
    return nullptr;
}

bool image_is_image_path(const char* path) { return format_of_path(path) != nullptr; }

// ---- decoding (worker thread) ----------------------------------------------------------------------------------

namespace {
struct ImgDecoded {
    bool wanted, ok;
    char error[200];
    u32 w, h;                       // the image's own size
    u32 tw, th;                     // the pixels' size (scaled down when large)
    u64 bytes;                      // file size
    char format[16];
    Vec<u8> px;                     // tw * th RGBA (straight alpha)
};
struct ImgLoadReq {
    u32 seq;
    char repo[1024];
    char old_rev[128], old_path[1024];
    char new_rev[128];              // "" = working tree
    char path[1024];
    ImgDecoded side[2];             // 0 = old, 1 = new
};
}  // namespace

// `fmt`: the format the file's extension names; the bytes are decoded as that format by the built-in decoder or not at all.
static void decode(IWICImagingFactory* wic, const ImgFormat* fmt, const Vec<u8>& data, ImgDecoded* out) {
    if (!fmt) {
        snprintf(out->error, sizeof(out->error), "This file type isn't shown as an image.");
        return;
    }
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* conv = nullptr;
    HRESULT hr = wic->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromMemory((BYTE*)data.data, (DWORD)data.count);
    if (SUCCEEDED(hr)) {
        hr = CoCreateInstance(*fmt->decoder, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dec));
        if (FAILED(hr))
            snprintf(out->error, sizeof(out->error), "The Windows %s decoder isn't available (0x%08lx).", fmt->name, (unsigned long)hr);
    }
    if (SUCCEEDED(hr)) hr = dec->Initialize(stream, WICDecodeMetadataCacheOnDemand);
    GUID container = {};
    if (SUCCEEDED(hr) && (FAILED(dec->GetContainerFormat(&container)) || container != *fmt->container)) hr = WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
    if (FAILED(hr)) {
        if (!out->error[0]) snprintf(out->error, sizeof(out->error), "This isn't a valid %s image (0x%08lx).", fmt->name, (unsigned long)hr);
        if (dec) dec->Release();
        if (stream) stream->Release();
        return;
    }
    snprintf(out->format, sizeof(out->format), "%s", fmt->name);
    // Icons hold several sizes: show the largest. Other formats: the first frame (GIF animations stay still).
    UINT frames = 0, pick = 0;
    dec->GetFrameCount(&frames);
    if (container == GUID_ContainerFormatIco) {
        u64 best = 0;
        for (UINT i = 0; i < frames && i < 64; ++i) {
            IWICBitmapFrameDecode* f = nullptr;
            UINT fw = 0, fh = 0;
            if (SUCCEEDED(dec->GetFrame(i, &f)) && SUCCEEDED(f->GetSize(&fw, &fh)) && (u64)fw * fh > best) {
                best = (u64)fw * fh;
                pick = i;
            }
            if (f) f->Release();
        }
    }
    UINT w = 0, h = 0;
    hr = dec->GetFrame(pick, &frame);
    if (SUCCEEDED(hr)) hr = frame->GetSize(&w, &h);
    if (SUCCEEDED(hr) && (!w || !h || w > IMG_MAX_SIDE || h > IMG_MAX_SIDE)) {
        snprintf(out->error, sizeof(out->error), "The image is too large to show (%u x %u px).", w, h);
        hr = E_FAIL;
    }
    IWICBitmapSource* src = frame;
    u32 tw = w, th = h;
    if (SUCCEEDED(hr) && (w > IMG_TEX_SIDE || h > IMG_TEX_SIDE)) {
        const f64 s = (f64)IMG_TEX_SIDE / (f64)(w > h ? w : h);
        tw = (u32)fmax(1.0, floor(w * s));
        th = (u32)fmax(1.0, floor(h * s));
        hr = wic->CreateBitmapScaler(&scaler);
        if (SUCCEEDED(hr)) hr = scaler->Initialize(frame, tw, th, WICBitmapInterpolationModeFant);
        src = scaler;
    }
    if (SUCCEEDED(hr)) hr = wic->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) hr = conv->Initialize(src, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(hr) && !vec_reserve(&out->px, tw * th * 4)) hr = E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) hr = conv->CopyPixels(nullptr, tw * 4, tw * th * 4, out->px.data);
    if (SUCCEEDED(hr)) {
        out->px.count = tw * th * 4;
        out->ok = true;
        out->w = w;
        out->h = h;
        out->tw = tw;
        out->th = th;
    } else if (!out->error[0]) {
        snprintf(out->error, sizeof(out->error), "Windows can't decode this image (0x%08lx).", (unsigned long)hr);
    }
    if (conv) conv->Release();
    if (scaler) scaler->Release();
    if (frame) frame->Release();
    dec->Release();
    stream->Release();
}

static void load_work(TaskCtx* t) {
    ImgLoadReq* r = (ImgLoadReq*)t->user;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* wic = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    for (u32 s = 0; s < 2; ++s) {
        ImgDecoded* d = &r->side[s];
        if (!d->wanted || task_was_cancelled(t)) continue;
        const char* path = s == 0 && r->old_path[0] ? r->old_path : r->path;
        const ImgFormat* fmt = format_of_path(path);       // renames can change the extension: per side
        if (!fmt) {
            snprintf(d->error, sizeof(d->error), "This file type isn't shown as an image.");
            continue;
        }
        Vec<u8> bytes = {};
        Err err = {};
        bool ok;
        if (s == 0) ok = git_blob_bytes(r->repo, r->old_rev, path, IMG_MAX_BYTES, &bytes, &err);
        else if (r->new_rev[0]) ok = git_blob_bytes(r->repo, r->new_rev, path, IMG_MAX_BYTES, &bytes, &err);
        else ok = git_worktree_bytes(r->repo, path, IMG_MAX_BYTES, &bytes, &err);
        if (!ok) snprintf(d->error, sizeof(d->error), "%s", err.msg[0] ? err.msg : "The file couldn't be read.");
        else if (!wic) snprintf(d->error, sizeof(d->error), "The Windows Imaging Component isn't available.");
        else {
            d->bytes = bytes.count;
            decode(wic, fmt, bytes, d);
        }
        vec_free(&bytes);
    }
    if (wic) wic->Release();
    if (SUCCEEDED(co)) CoUninitialize();
    t->ok = true;
}

// ---- cache (UI thread) -------------------------------------------------------------------------------------------

namespace {
struct ImgSide {
    bool wanted, ok;
    char error[200];
    u32 w, h, tw, th;
    u64 bytes;
    char format[16];
    ID3D11ShaderResourceView* srv;
};
}  // namespace

static char s_key[2600];                // source of what is shown / loading
static char s_shown_path[1100];         // path of the textures on screen (kept while the same file reloads)
static char s_fail[200];                // the current source can't be loaded at all (shown instead of the images)
static ImgSide s_side[2];
static u32 s_seq;
static bool s_loading;
static u32 s_mode;                      // 0 = 2-up, 1 = swipe, 2 = onion skin
static f32 s_swipe = 0.5f, s_onion = 0.5f;

static void release_sides() {
    for (ImgSide& s : s_side) {
        if (s.srv) s.srv->Release();
        s = {};
    }
}

void image_diff_set_mode(u32 mode) { s_mode = mode < 3 ? mode : 0; }

void image_diff_free() {
    release_sides();
    s_key[0] = s_shown_path[0] = s_fail[0] = 0;
    ++s_seq;
}

static ID3D11ShaderResourceView* upload(const ImgDecoded& d) {
    ID3D11Device* dev = (ID3D11Device*)gui_d3d_device();
    if (!dev || !d.ok || d.px.count < (u64)d.tw * d.th * 4) return nullptr;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = d.tw;
    td.Height = d.th;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = { d.px.data, d.tw * 4, 0 };
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    if (SUCCEEDED(dev->CreateTexture2D(&td, &init, &tex))) dev->CreateShaderResourceView(tex, nullptr, &srv);
    if (tex) tex->Release();
    return srv;
}

static void load_done(TaskCtx* t) {
    ImgLoadReq* r = (ImgLoadReq*)t->user;
    if (r->seq == s_seq) {
        s_loading = false;
        release_sides();
        snprintf(s_shown_path, sizeof(s_shown_path), "%s", r->path);
        for (u32 s = 0; s < 2; ++s) {
            const ImgDecoded& d = r->side[s];
            ImgSide& o = s_side[s];
            o.wanted = d.wanted;
            o.w = d.w;
            o.h = d.h;
            o.tw = d.tw;
            o.th = d.th;
            o.bytes = d.bytes;
            snprintf(o.format, sizeof(o.format), "%s", d.format);
            snprintf(o.error, sizeof(o.error), "%s", d.error);
            if (d.ok) {
                o.srv = upload(d);
                o.ok = o.srv != nullptr;
                if (!o.ok && !o.error[0]) snprintf(o.error, sizeof(o.error), "The image couldn't be shown.");
            }
        }
    }
    for (ImgDecoded& d : r->side) vec_free(&d.px);
    free(r);
}

// Copies `s` (null = "") into dst[cap]; false when it doesn't fit (a cut path could name another file).
static bool copy_whole(char* dst, size_t cap, const char* s) {
    const int n = snprintf(dst, cap, "%s", s ? s : "");
    return n >= 0 && (size_t)n < cap;
}

// Nothing is shown for the current source, only this message (its paths don't fit); cleared by the next source.
static void fail_source(const char* msg) {
    release_sides();
    s_shown_path[0] = 0;
    ++s_seq;                            // a load in flight is dropped when it finishes
    s_loading = false;
    snprintf(s_fail, sizeof(s_fail), "%s", msg);
}

static void start_load(const ImageDiffSrc* src, bool want_old, bool want_new) {
    ImgLoadReq* r = (ImgLoadReq*)calloc(1, sizeof(ImgLoadReq));
    if (!r) return;
    if (!copy_whole(r->repo, sizeof(r->repo), src->repo) || !copy_whole(r->old_rev, sizeof(r->old_rev), src->old_rev) ||
        !copy_whole(r->old_path, sizeof(r->old_path), src->old_path) || !copy_whole(r->new_rev, sizeof(r->new_rev), src->new_rev) ||
        !copy_whole(r->path, sizeof(r->path), src->path)) {
        free(r);
        fail_source("The file's path is too long to show the image.");
        return;
    }
    r->seq = ++s_seq;
    r->side[0].wanted = want_old && r->old_rev[0];
    r->side[1].wanted = want_new;
    if (strcmp(s_shown_path, r->path) != 0) {       // another file: the old textures go now
        release_sides();
        s_shown_path[0] = 0;
    }
    const TaskDesc d = { "Loading the image", r->repo, TASK_READ, load_work, load_done, r };
    if (task_start(&d)) s_loading = true;
    else free(r);
}

// ---- drawing --------------------------------------------------------------------------------------------------------

static void checkerboard(ImDrawList* dl, ImVec2 a, ImVec2 b) {
    const bool dark = theme_is_dark();
    const ImU32 c0 = dark ? IM_COL32(0x2E, 0x2E, 0x2E, 0xFF) : IM_COL32(0xFF, 0xFF, 0xFF, 0xFF);
    const ImU32 c1 = dark ? IM_COL32(0x3A, 0x3A, 0x3A, 0xFF) : IM_COL32(0xE6, 0xE6, 0xE6, 0xFF);
    dl->AddRectFilled(a, b, c0);
    const f32 cell = fmaxf(4.0f, ui_px(8));
    dl->PushClipRect(a, b, true);
    u32 row = 0;
    for (f32 y = a.y; y < b.y; y += cell, ++row)
        for (f32 x = a.x + ((row & 1) ? cell : 0.0f); x < b.x; x += cell * 2.0f) dl->AddRectFilled(ImVec2(x, y), ImVec2(x + cell, y + cell), c1);
    dl->PopClipRect();
}

static ImTextureRef tex(const ImgSide& s) { return ImTextureRef((ImTextureID)(uintptr_t)s.srv); }

static void size_text(u64 bytes, char* out, u32 cap) {
    if (bytes < 1024) snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    else if (bytes < 1024 * 1024) snprintf(out, cap, "%.1f KB", bytes / 1024.0);
    else snprintf(out, cap, "%.1f MB", bytes / (1024.0 * 1024.0));
}

static void caption(const ImgSide& s, char* out, u32 cap) {
    char sz[32];
    size_text(s.bytes, sz, sizeof(sz));
    snprintf(out, cap, "%u \xC3\x97 %u px  \xC2\xB7  %s%s%s", s.w, s.h, sz, s.format[0] ? "  \xC2\xB7  " : "", s.format);
}

// The image fitted into `box` (never enlarged), centered. Returns the drawn rect.
static void fit_rect(u32 w, u32 h, ImVec2 a, ImVec2 size, f32 scale, ImVec2* out_a, ImVec2* out_b) {
    const f32 dw = floorf(w * scale), dh = floorf(h * scale);
    *out_a = ImVec2(floorf(a.x + (size.x - dw) * 0.5f), floorf(a.y + (size.y - dh) * 0.5f));
    *out_b = ImVec2(out_a->x + fmaxf(dw, 1.0f), out_a->y + fmaxf(dh, 1.0f));
}

static f32 fit_scale(u32 w, u32 h, ImVec2 size) {
    if (!w || !h) return 1.0f;
    const f32 s = fminf(size.x / (f32)w, size.y / (f32)h);
    return fminf(s, 1.0f);
}

// One version in its panel: title (Deleted / Added color), the image on the checkerboard with a colored frame, caption.
static void panel(ImDrawList* dl, const ImgSide& s, const char* title, ImVec4 accent, ImVec2 a, ImVec2 size) {
    const f32 lh = ImGui::GetTextLineHeight(), gap = ui_px(4);
    ImGui::PushFont(g_fonts.medium, 0.0f);
    const f32 tw = ImGui::CalcTextSize(title).x;
    dl->AddText(ImVec2(floorf(a.x + (size.x - tw) * 0.5f), a.y), ui_col(accent), title);
    ImGui::PopFont();
    const ImVec2 ia(a.x, a.y + lh + gap), isz(size.x, fmaxf(size.y - (lh + gap) * 2.0f, 1.0f));
    if (!s.ok) {
        const char* msg = s.error[0] ? s.error : "Loading the image\xE2\x80\xA6";
        const ImVec2 ts = ImGui::CalcTextSize(msg, nullptr, false, size.x);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(floorf(a.x + (size.x - ts.x) * 0.5f), floorf(ia.y + ui_px(12))),
                    ui_col(s.error[0] ? g_pal.error : g_pal.on_surface_variant), msg, nullptr, size.x);
        return;
    }
    // Top-aligned under the title (centered horizontally), so title, image and caption stay together.
    ImVec2 p0, p1;
    fit_rect(s.w, s.h, ia, isz, fit_scale(s.w, s.h, isz), &p0, &p1);
    const f32 dy = p0.y - ia.y;
    p0.y -= dy;
    p1.y -= dy;
    checkerboard(dl, p0, p1);
    dl->AddImage(tex(s), p0, p1);
    dl->AddRect(ImVec2(p0.x - 1.0f, p0.y - 1.0f), ImVec2(p1.x + 1.0f, p1.y + 1.0f), ui_col(accent), 0.0f, 1.0f);
    // Caption: the full line, else shorter forms, else size and dimensions on two lines; clipped to the panel either way
    // (2-up panels in a narrow pane must not run into each other).
    char cap[160], sz[32];
    caption(s, cap, sizeof(cap));
    size_text(s.bytes, sz, sizeof(sz));
    const char* lines[2] = { cap, nullptr };
    char dims[48], short_cap[96];
    if (ImGui::CalcTextSize(cap).x > size.x) {
        snprintf(short_cap, sizeof(short_cap), "%u\xC3\x97%u \xC2\xB7 %s", s.w, s.h, sz);
        lines[0] = short_cap;
        if (ImGui::CalcTextSize(short_cap).x > size.x) {
            snprintf(dims, sizeof(dims), "%u\xC3\x97%u", s.w, s.h);
            lines[0] = dims;
            lines[1] = sz;
        }
    }
    dl->PushClipRect(a, ImVec2(a.x + size.x, a.y + size.y + lh * 2.0f), true);
    f32 y = floorf(p1.y + gap);
    for (const char* line : lines) {
        if (!line) continue;
        const f32 cw = ImGui::CalcTextSize(line).x;
        dl->AddText(ImVec2(floorf(a.x + fmaxf((size.x - cw) * 0.5f, 0.0f)), y), ui_col(g_pal.on_surface_variant), line);
        y += lh;
    }
    dl->PopClipRect();
}

// Swipe / onion: both versions in one box at a common scale.
static void overlay(ImDrawList* dl, bool swipe, ImVec2 a, ImVec2 size) {
    const ImgSide &o = s_side[0], &n = s_side[1];
    const f32 lh = ImGui::GetTextLineHeight(), gap = ui_px(4);
    const ImVec2 box_size(size.x, fmaxf(size.y - lh * 2.0f - gap * 2.0f - (swipe ? 0.0f : ImGui::GetFrameHeight() + gap), 1.0f));
    const u32 mw = o.w > n.w ? o.w : n.w, mh = o.h > n.h ? o.h : n.h;
    const f32 scale = fit_scale(mw, mh, box_size);
    ImVec2 ba, bb, oa, ob, na, nb;
    fit_rect(mw, mh, a, box_size, scale, &ba, &bb);
    const f32 dy = ba.y - a.y;          // top-aligned
    ba.y -= dy;
    bb.y -= dy;
    fit_rect(o.w, o.h, ba, ImVec2(bb.x - ba.x, bb.y - ba.y), scale, &oa, &ob);
    fit_rect(n.w, n.h, ba, ImVec2(bb.x - ba.x, bb.y - ba.y), scale, &na, &nb);
    checkerboard(dl, ba, bb);
    if (swipe) {
        ImGui::SetCursorScreenPos(ba);
        ImGui::InvisibleButton("##swipe", ImVec2(fmaxf(bb.x - ba.x, 1.0f), fmaxf(bb.y - ba.y, 1.0f)));
        if (ImGui::IsItemActive()) s_swipe = fminf(fmaxf((ImGui::GetIO().MousePos.x - ba.x) / fmaxf(bb.x - ba.x, 1.0f), 0.0f), 1.0f);
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        const f32 sx = floorf(ba.x + (bb.x - ba.x) * s_swipe);
        dl->PushClipRect(ba, ImVec2(sx, bb.y), true);
        dl->AddImage(tex(o), oa, ob);
        dl->PopClipRect();
        dl->PushClipRect(ImVec2(sx, ba.y), bb, true);
        dl->AddImage(tex(n), na, nb);
        dl->PopClipRect();
        dl->AddRectFilled(ImVec2(sx - 1.0f, ba.y), ImVec2(sx + 1.0f, bb.y), ui_col(g_pal.primary));
        dl->AddCircleFilled(ImVec2(sx, floorf((ba.y + bb.y) * 0.5f)), ui_px(7), ui_col(g_pal.primary));
    } else {
        dl->AddImage(tex(o), oa, ob);
        dl->AddImage(tex(n), na, nb, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, (int)(s_onion * 255.0f + 0.5f)));
    }
    dl->AddRect(ImVec2(ba.x - 1.0f, ba.y - 1.0f), ImVec2(bb.x + 1.0f, bb.y + 1.0f), ImGui::GetColorU32(ImGuiCol_Border));
    // Captions (old, then new) centered under the box; the onion slider below them.
    char co[170], cn[170], buf[160];
    caption(o, buf, sizeof(buf));
    snprintf(co, sizeof(co), "Old: %s", buf);
    caption(n, buf, sizeof(buf));
    snprintf(cn, sizeof(cn), "New: %s", buf);
    const f32 cx = (ba.x + bb.x) * 0.5f;
    f32 cy = floorf(bb.y + gap);
    dl->AddText(ImVec2(floorf(cx - ImGui::CalcTextSize(co).x * 0.5f), cy), ui_col(g_pal.error), co);
    cy += lh + ui_px(2);
    dl->AddText(ImVec2(floorf(cx - ImGui::CalcTextSize(cn).x * 0.5f), cy), ui_col(g_pal.ok), cn);
    if (!swipe) {
        const f32 sw = fmaxf(fminf(ui_px(260), size.x), ui_px(120));
        ImGui::SetCursorScreenPos(ImVec2(floorf(cx - sw * 0.5f), cy + lh + gap));
        ImGui::SetNextItemWidth(sw);
        ImGui::SliderFloat("##onion", &s_onion, 0.0f, 1.0f, "");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) theme_tooltip("Fade from the old version (left) to the new one (right)");
    }
}

void image_diff_draw(const char* id, const ImageDiffSrc* src, u8 status, ImVec2 size) {
    const bool want_old = status != DFS_ADDED && status != DFS_UNTRACKED && src->old_rev && src->old_rev[0];
    const bool want_new = status != DFS_DELETED;
    // The cache key must name the source exactly (length-prefixed fields: a '|' in a path can't make two sources
    // look alike); one that doesn't fit is never cached nor loaded.
    const char* repo = src->repo ? src->repo : "";
    const char* old_rev = src->old_rev ? src->old_rev : "";
    const char* old_path = src->old_path ? src->old_path : "";
    const char* new_rev = src->new_rev ? src->new_rev : "";
    const char* path = src->path ? src->path : "";
    char key[sizeof(s_key)];
    const int kn = snprintf(key, sizeof(key), "%zu:%s|%zu:%s|%zu:%s|%zu:%s|%zu:%s|%u|%d%d", strlen(repo), repo, strlen(old_rev), old_rev,
                            strlen(old_path), old_path, strlen(new_rev), new_rev, strlen(path), path, src->gen, want_old, want_new);
    if (kn < 0 || (size_t)kn >= sizeof(key)) {
        if (s_key[0] || !s_fail[0]) {
            s_key[0] = 0;
            fail_source("The file's path is too long to show the image.");
        }
    } else if (strcmp(key, s_key) != 0) {
        memcpy(s_key, key, (size_t)kn + 1);
        s_fail[0] = 0;
        start_load(src, want_old, want_new);
    }
    ImGui::PushID(id);
    ImGui::BeginChild("##image_diff", size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    const f32 pad = theme_section_pad(), gap = ui_px(10);
    const bool loaded = !s_fail[0] && s_shown_path[0] && !strcmp(s_shown_path, src->path ? src->path : "");
    if (s_fail[0]) {
        dl->AddText(ImVec2(a.x + pad, a.y + pad), ui_col(g_pal.error), s_fail);
    } else if (!loaded) {
        dl->AddText(ImVec2(a.x + pad, a.y + pad), ui_col(g_pal.on_surface_variant), s_loading ? "Loading the image\xE2\x80\xA6" : "");
    } else {
        f32 y = a.y + pad;
        const bool both = s_side[0].wanted && s_side[1].wanted;
        const bool both_ok = both && s_side[0].ok && s_side[1].ok;
        if (both_ok) {
            static const char* const modes[] = { "2-up", "Swipe", "Onion skin" };
            ImGui::SetCursorScreenPos(ImVec2(a.x + pad, y));
            theme_segmented("##img_mode", modes, 3, &s_mode);
            y += ImGui::GetFrameHeight() + ui_px(6);
        }
        const ImVec2 area(a.x + pad, y), asz(fmaxf(avail.x - pad * 2.0f, 1.0f), fmaxf(a.y + avail.y - y - pad, 1.0f));
        if (both_ok && s_mode != 0) {
            overlay(dl, s_mode == 1, area, asz);
        } else if (both) {
            const f32 half = floorf((asz.x - gap) * 0.5f);
            panel(dl, s_side[0], "Old", g_pal.error, area, ImVec2(half, asz.y));
            panel(dl, s_side[1], "New", g_pal.ok, ImVec2(area.x + half + gap, area.y), ImVec2(half, asz.y));
        } else if (s_side[1].wanted) {
            panel(dl, s_side[1], status == DFS_UNTRACKED || status == DFS_ADDED ? "Added" : "New", g_pal.ok, area, asz);
        } else if (s_side[0].wanted) {
            panel(dl, s_side[0], "Deleted", g_pal.error, area, asz);
        }
    }
    ImGui::EndChild();
    ImGui::PopID();
}

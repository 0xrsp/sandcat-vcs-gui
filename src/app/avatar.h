#pragma once
// The signed-in account's GitHub profile picture for the toolbar's account chip: one public, unauthenticated HTTPS GET
// of https://avatars.githubusercontent.com/<login>?s=<px> (zc/http.h, no token or cookie is ever sent) on a read task,
// decoded with the Windows built-in PNG / JPEG / GIF decoder the bytes' signature names (no WIC sniffing), scaled to
// the size it is drawn at, uploaded as a D3D11 texture. Only github.com accounts (Enterprise avatars need a login);
// nothing is fetched in scripted runs (dev scripts / end-to-end tests stay offline). One picture is cached; a failed
// download isn't retried for that login and size this session.
#include "zc/types.h"
#include "imgui.h"

// Texture of `login`'s picture at `px` x `px` pixels, ImTextureID_Invalid while loading or when there is none (draw
// the placeholder icon then). The first call for a login / size starts the download.
ImTextureID avatar_texture(const char* host, const char* login, u32 px);
void avatar_free();     // shutdown: releases the texture

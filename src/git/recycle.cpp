// git_recycle_paths_ex (git/index.h): Recycle Bin moves that never fall back to a permanent delete on their own.
// SHFileOperation either deletes non-recyclable files for good (FOF_NOCONFIRMATION) or asks with a shell dialog
// (FOF_WANTNUKEWARNING) from whatever thread runs it. IFileOperation tells a progress sink about every delete before it
// happens: TSF_DELETE_RECYCLE_IF_POSSIBLE is missing when the item would be destroyed instead of recycled, and failing
// PreDeleteItem stops the operation before that item. The refused item is set aside and the rest runs again.
#include "git/index.h"
#include "core/file.h"
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

namespace {

// A COM sink has to be a C++ implementation of the interface (virtuals by necessity). It lives on the stack of one
// call: reference counting is a no-op.
struct RecycleSink final : IFileOperationProgressSink {
    bool refused = false;
    wchar_t refused_path[4096] = {};

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IFileOperationProgressSink)) {
            *out = static_cast<IFileOperationProgressSink*>(this);
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD flags, IShellItem* item) override {
        if (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) return S_OK;
        refused = true;
        refused_path[0] = 0;
        PWSTR name = nullptr;
        if (item && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)) && name) {
            wcsncpy(refused_path, name, ARRAY_COUNT(refused_path) - 1);
            CoTaskMemFree(name);
        }
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }

    HRESULT STDMETHODCALLTYPE StartOperations() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostDeleteItem(DWORD, IShellItem*, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE UpdateProgress(UINT, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResetTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PauseTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResumeTimer() override { return S_OK; }
};

bool rc_exists(const wchar_t* w) { return GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES; }

// repo\path as UTF-16 with backslashes (heap: count paths of up to 4096 characters).
bool rc_full_path(const char* repo, const char* path, Vec<wchar_t>* out) {
    char full[4096];
    if ((u32)snprintf(full, sizeof(full), "%s\\%s", repo, path) >= sizeof(full)) return false;
    if (!vec_reserve(out, 4096)) return false;
    if (!wide_from_utf8(out->data, 4096, full)) return false;
    out->count = (u32)wcslen(out->data);
    for (u32 i = 0; i < out->count; ++i)
        if (out->data[i] == L'/') out->data[i] = L'\\';
    return true;
}

// One IFileOperation over every pending item. Returns false on a failure other than the sink's refusal.
bool rc_run(Vec<wchar_t>* full, const u8* pending, u32 count, void* owner, RecycleSink* sink, Err* err) {
    IFileOperation* op = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(FileOperation), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op));
    if (FAILED(hr)) {
        err_set(err, "could not start the Recycle Bin operation (0x%08lx)", (unsigned long)hr);
        return false;
    }
    if (owner) op->SetOwnerWindow((HWND)owner);
    hr = op->SetOperationFlags(FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT |
                               FOFX_EARLYFAILURE);
    DWORD cookie = 0;
    if (SUCCEEDED(hr)) hr = op->Advise(sink, &cookie);
    u32 added = 0;
    for (u32 i = 0; SUCCEEDED(hr) && i < count; ++i) {
        if (!pending[i]) continue;
        IShellItem* item = nullptr;
        hr = SHCreateItemFromParsingName(full[i].data, nullptr, IID_PPV_ARGS(&item));
        if (FAILED(hr)) {
            if (!rc_exists(full[i].data)) { hr = S_OK; continue; }      // gone meanwhile: nothing to do
            break;
        }
        hr = op->DeleteItem(item, nullptr);
        item->Release();
        ++added;
    }
    if (SUCCEEDED(hr) && added) hr = op->PerformOperations();
    BOOL aborted = FALSE;
    op->GetAnyOperationsAborted(&aborted);
    if (cookie) op->Unadvise(cookie);
    op->Release();
    if (sink->refused) return true;
    if (FAILED(hr) || aborted) {
        err_set(err, "could not move the files to the Recycle Bin (0x%08lx)", (unsigned long)hr);
        return false;
    }
    return true;
}

}  // namespace

bool git_recycle_paths_ex(const char* repo, const char* const* paths, u32 count, void* owner_hwnd, Vec<u32>* not_recycled,
                          Err* err) {
    if (not_recycled) not_recycled->count = 0;
    for (u32 i = 0; i < count; ++i)
        if (!diff_path_ok(paths[i])) {
            err_set(err, "invalid path: %s", paths[i] ? paths[i] : "(null)");
            return false;
        }
    if (!count) return true;
    Vec<Vec<wchar_t>> full = {};
    Vec<u8> pending = {};
    bool ok = vec_reserve(&full, count) && vec_reserve(&pending, count);
    if (ok) {
        memset(full.data, 0, sizeof(Vec<wchar_t>) * count);
        full.count = pending.count = count;
    }
    u32 left = 0;
    for (u32 i = 0; ok && i < count; ++i) {
        if (!rc_full_path(repo, paths[i], &full.data[i])) {
            err_set(err, "path too long: %s", paths[i]);
            ok = false;
            break;
        }
        pending.data[i] = rc_exists(full.data[i].data);
        left += pending.data[i];
    }
    if (ok && left) {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        // Each round either finishes or sets one refused item aside, so there are at most count + 1 rounds.
        for (u32 round = 0; ok && round <= count; ++round) {
            RecycleSink sink;
            ok = rc_run(full.data, pending.data, count, owner_hwnd, &sink, err);
            if (!ok || !sink.refused) break;
            // The refused item: by its path, else the first pending one that still exists (items run in order).
            u32 hit = ~0u;
            for (u32 i = 0; i < count && hit == ~0u; ++i)
                if (pending.data[i] && sink.refused_path[0] && !_wcsicmp(full.data[i].data, sink.refused_path)) hit = i;
            for (u32 i = 0; i < count && hit == ~0u; ++i)
                if (pending.data[i] && rc_exists(full.data[i].data)) hit = i;
            if (hit == ~0u) break;
            pending.data[hit] = 0;
            if (not_recycled) vec_push(not_recycled, hit);
            for (u32 i = 0; i < count; ++i)     // the ones recycled before the refusal are done
                if (pending.data[i] && !rc_exists(full.data[i].data)) pending.data[i] = 0;
        }
        if (SUCCEEDED(co)) CoUninitialize();
    }
    for (u32 i = 0; i < full.count; ++i) vec_free(&full.data[i]);
    vec_free(&full);
    vec_free(&pending);
    return ok;
}

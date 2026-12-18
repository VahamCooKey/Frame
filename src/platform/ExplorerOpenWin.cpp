#include "ExplorerOpenWin.h"

#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <atomic>
#include <memory>
#include <vector>

namespace {
// Registered only under HKCU by the Windows installer.
constexpr CLSID kOpenSelection{0x38a1c640, 0xc6be, 0x4326,
                               {0x87, 0xe1, 0x6f, 0x58, 0x60, 0x77, 0xed, 0xaf}};
struct Selection {
    HANDLE completed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::vector<std::wstring> files;
    bool accepting = true;
    ~Selection() { if (completed) CloseHandle(completed); }
};

// A single-use local server handles one shell selection. The factory and
// drop target share one COM identity and one STA event loop.
class ExplorerDrop final : public IClassFactory, public IDropTarget {
public:
    explicit ExplorerDrop(std::shared_ptr<Selection> selection) : m_selection(std::move(selection)) {}
    STDMETHODIMP QueryInterface(REFIID iid, void **result) override
    {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (iid == IID_IUnknown || iid == IID_IClassFactory)
            *result = static_cast<IClassFactory *>(this);
        else if (iid == IID_IDropTarget)
            *result = static_cast<IDropTarget *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++m_refs; }
    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG refs = --m_refs;
        if (!refs) delete this;
        return refs;
    }
    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID iid, void **result) override
    {
        return outer ? CLASS_E_NOAGGREGATION : QueryInterface(iid, result);
    }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
    STDMETHODIMP DragEnter(IDataObject *, DWORD, POINTL, DWORD *effect) override { return allowedEffect(effect); }
    STDMETHODIMP DragOver(DWORD, POINTL, DWORD *effect) override { return allowedEffect(effect); }
    STDMETHODIMP DragLeave() override { return S_OK; }
    STDMETHODIMP Drop(IDataObject *data, DWORD, POINTL, DWORD *effect) override
    {
        if (!data || !effect) return E_POINTER;
        if (!m_selection->accepting) return E_UNEXPECTED;
        FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM storage{};
        const HRESULT hr = data->GetData(&format, &storage);
        if (SUCCEEDED(hr)) {
            const auto drop = static_cast<HDROP>(storage.hGlobal);
            const UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                const UINT length = DragQueryFileW(drop, i, nullptr, 0);
                std::vector<wchar_t> path(length + 1);
                if (length && DragQueryFileW(drop, i, path.data(), length + 1) == length)
                    m_selection->files.emplace_back(path.data(), length);
            }
            ReleaseStgMedium(&storage);
        }
        m_selection->accepting = false;
        SetEvent(m_selection->completed);
        if (FAILED(hr)) { *effect = DROPEFFECT_NONE; return hr; }
        // Opening is a read, including when Explorer advertises MOVE.
        *effect &= DROPEFFECT_COPY | DROPEFFECT_LINK;
        return S_OK;
    }
private:
    static HRESULT allowedEffect(DWORD *effect)
    {
        if (!effect) return E_POINTER;
        *effect &= DROPEFFECT_COPY | DROPEFFECT_LINK;
        return S_OK;
    }
    std::atomic<ULONG> m_refs{1};
    std::shared_ptr<Selection> m_selection;
};
}

// A COM-launched server starts without foreground rights; any right the
// shell grants with the drop ends at the user's next input. Granting is the
// client's job (CoAllowSetForegroundWindow), so main.cpp just activates the
// window once, right after its first show.
std::vector<std::wstring> explorerOpenSelection()
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return {};
    auto selection = std::make_shared<Selection>();
    IClassFactory *factory = new ExplorerDrop(selection);
    DWORD cookie = 0;
    if (selection->completed && SUCCEEDED(CoRegisterClassObject(kOpenSelection, factory, CLSCTX_LOCAL_SERVER,
                                                                REGCLS_SINGLEUSE, &cookie))) {
        DWORD index;
        CoWaitForMultipleHandles(COWAIT_DISPATCH_CALLS | COWAIT_DISPATCH_WINDOW_MESSAGES, 30000,
                                 1, &selection->completed, &index);
        CoRevokeClassObject(cookie);
    }
    selection->accepting = false;
    factory->Release();
    CoUninitialize();
    return std::move(selection->files);
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "ExplorerRotate.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <atomic>
#include <new>
#include <string>
#include <vector>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>
#include <wil/stl.h>
#include <wil/win32_helpers.h>

#include "Common/PhotoViewerRotate.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace parity::wic
{
    namespace
    {
        std::atomic<long> g_objects{0};

        using DllGetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);

        // Photo Viewer's server, as registered machine-wide; it stays loaded.
        DllGetClassObjectFn LoadPhotoViewer() noexcept
        {
            const std::wstring key = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kPhotoViewerRotateClsid +
                                     L"\\InprocServer32";
            wchar_t path[MAX_PATH] = {};
            DWORD size = sizeof(path);
            if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, path, &size) !=
                    ERROR_SUCCESS ||
                _wcsicmp(PathFindFileNameW(path), L"ParityHeif.dll") == 0)
            {
                return nullptr;
            }
            const HMODULE module = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            return module ? reinterpret_cast<DllGetClassObjectFn>(GetProcAddress(module, "DllGetClassObject"))
                          : nullptr;
        }

        HRESULT CreatePhotoViewerHandler(REFIID iid, void** object) noexcept
        {
            static const DllGetClassObjectFn getClassObject = LoadPhotoViewer();
            RETURN_HR_IF(CLASS_E_CLASSNOTAVAILABLE, getClassObject == nullptr);
            wil::com_ptr_nothrow<IClassFactory> factory;
            RETURN_IF_FAILED(getClassObject(CLSID_PhotoViewerRotate, IID_PPV_ARGS(&factory)));
            return factory->CreateInstance(nullptr, iid, object);
        }

        bool IsContextMenu(REFIID iid) noexcept
        {
            return iid == __uuidof(IContextMenu) || iid == __uuidof(IContextMenu2) || iid == __uuidof(IContextMenu3);
        }

        std::wstring Verb(const CMINVOKECOMMANDINFO& info, IContextMenu* menu)
        {
            if ((info.fMask & CMIC_MASK_UNICODE) != 0 && info.cbSize >= sizeof(CMINVOKECOMMANDINFOEX))
            {
                const auto& extended = reinterpret_cast<const CMINVOKECOMMANDINFOEX&>(info);
                if (!IS_INTRESOURCE(extended.lpVerbW))
                {
                    return extended.lpVerbW;
                }
            }
            if (!IS_INTRESOURCE(info.lpVerb))
            {
                return std::wstring(info.lpVerb, info.lpVerb + strlen(info.lpVerb));
            }
            wchar_t verb[64] = {};
            if (FAILED(menu->GetCommandString(LOWORD(info.lpVerb), GCS_VERBW, nullptr, reinterpret_cast<LPSTR>(verb),
                                              ARRAYSIZE(verb) - 1)))
            {
                return {};
            }
            return verb;
        }

        std::vector<std::wstring> SelectedFiles(IDataObject* data)
        {
            std::vector<std::wstring> files;
            FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
            wil::unique_stg_medium medium;
            if (data == nullptr || FAILED(data->GetData(&format, &medium)))
            {
                return files;
            }
            const auto drop = static_cast<HDROP>(medium.hGlobal);
            const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i)
            {
                std::wstring path(DragQueryFileW(drop, i, nullptr, 0), L'\0');
                DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size() + 1));
                files.push_back(std::move(path));
            }
            return files;
        }

        bool IsHeif(const std::wstring& path) noexcept
        {
            const wchar_t* extension = PathFindExtensionW(path.c_str());
            return _wcsicmp(extension, L".heic") == 0 || _wcsicmp(extension, L".heif") == 0 ||
                   _wcsicmp(extension, L".hif") == 0;
        }

        // Runs ParityRotate.exe from this DLL's folder, in as few command lines as fit.
        void StartLosslessRotation(const std::vector<std::wstring>& files, bool right)
        {
            const auto module = wil::GetModuleFileNameW<std::wstring>(reinterpret_cast<HMODULE>(&__ImageBase));
            const std::wstring program = module.substr(0, module.find_last_of(L'\\') + 1) + L"ParityRotate.exe";
            const std::wstring prefix = L"\"" + program + L"\" " + (right ? L"--right" : L"--left");
            std::wstring line = prefix;
            const auto start = [&program, &line] {
                STARTUPINFOW startup{sizeof(startup)};
                wil::unique_process_information process;
                THROW_IF_WIN32_BOOL_FALSE(CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0,
                                                         nullptr, nullptr, &startup, &process));
            };
            for (const std::wstring& file : files)
            {
                if (line.size() + file.size() + 3 >= 32000 && line.size() > prefix.size())
                {
                    start();
                    line = prefix;
                }
                line += L" \"" + file + L"\"";
            }
            start();
        }

        // Runs 'verb' of a new Photo Viewer handler on 'files', for the rest of a mixed selection.
        void InvokePhotoViewer(const std::vector<std::wstring>& files, const CMINVOKECOMMANDINFO& info,
                               const char* verb, const wchar_t* wideVerb, IUnknown* site)
        {
            std::vector<PIDLIST_ABSOLUTE> ids;
            const auto freeIds = wil::scope_exit([&ids] {
                for (const PIDLIST_ABSOLUTE id : ids)
                {
                    CoTaskMemFree(id);
                }
            });
            for (const std::wstring& file : files)
            {
                PIDLIST_ABSOLUTE id = nullptr;
                THROW_IF_FAILED(SHParseDisplayName(file.c_str(), nullptr, &id, 0, nullptr));
                ids.push_back(id);
            }
            wil::com_ptr<IShellItemArray> items;
            THROW_IF_FAILED(SHCreateShellItemArrayFromIDLists(
                static_cast<UINT>(ids.size()), const_cast<PCIDLIST_ABSOLUTE_ARRAY>(ids.data()), &items));
            wil::com_ptr<IDataObject> data;
            THROW_IF_FAILED(items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)));

            wil::com_ptr<IShellExtInit> init;
            THROW_IF_FAILED(CreatePhotoViewerHandler(IID_PPV_ARGS(&init)));
            THROW_IF_FAILED(init->Initialize(nullptr, data.get(), nullptr));
            const auto menu = init.query<IContextMenu>();
            const auto withSite = menu.try_query<IObjectWithSite>();
            if (withSite && site)
            {
                THROW_IF_FAILED(withSite->SetSite(site));
            }
            const auto clearSite = wil::scope_exit([&withSite] {
                if (withSite)
                {
                    (void)withSite->SetSite(nullptr);
                }
            });
            const wil::unique_hmenu popup(CreatePopupMenu());
            THROW_LAST_ERROR_IF(!popup);
            THROW_IF_FAILED(menu->QueryContextMenu(popup.get(), 0, 1, 0x7FFF, CMF_NORMAL));
            CMINVOKECOMMANDINFOEX command{sizeof(command)};
            command.fMask = (info.fMask & CMIC_MASK_FLAG_NO_UI) | CMIC_MASK_UNICODE;
            command.hwnd = info.hwnd;
            command.lpVerb = verb;
            command.lpVerbW = wideVerb;
            command.nShow = info.nShow;
            THROW_IF_FAILED(menu->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&command)));
        }

        class ExplorerRotate final : public IShellExtInit, public IContextMenu3, public IObjectWithSite
        {
        public:
            explicit ExplorerRotate(wil::com_ptr_nothrow<IUnknown> handler) noexcept : handler_(std::move(handler))
            {
                ++g_objects;
            }

            IFACEMETHODIMP QueryInterface(REFIID iid, void** object) noexcept override
            {
                RETURN_HR_IF_NULL(E_POINTER, object);
                *object = nullptr;
                if (iid == __uuidof(IUnknown) || iid == __uuidof(IShellExtInit))
                {
                    *object = static_cast<IShellExtInit*>(this);
                }
                else if (IsContextMenu(iid))
                {
                    // Only the menu interfaces Photo Viewer's handler has.
                    wil::com_ptr_nothrow<IUnknown> probe;
                    RETURN_IF_FAILED_EXPECTED(handler_->QueryInterface(iid, probe.put_void()));
                    *object = static_cast<IContextMenu3*>(this);
                }
                else if (iid == __uuidof(IObjectWithSite))
                {
                    *object = static_cast<IObjectWithSite*>(this);
                }
                else
                {
                    return handler_->QueryInterface(iid, object);
                }
                AddRef();
                return S_OK;
            }

            IFACEMETHODIMP_(ULONG) AddRef() noexcept override
            {
                return ++references_;
            }

            IFACEMETHODIMP_(ULONG) Release() noexcept override
            {
                const ULONG references = --references_;
                if (references == 0)
                {
                    delete this;
                    --g_objects;
                }
                return references;
            }

            IFACEMETHODIMP Initialize(PCIDLIST_ABSOLUTE folder, IDataObject* data, HKEY key) noexcept override
            {
                data_ = data;
                const auto init = handler_.try_query<IShellExtInit>();
                RETURN_HR_IF(E_NOINTERFACE, !init);
                return init->Initialize(folder, data, key);
            }

            IFACEMETHODIMP QueryContextMenu(HMENU menu, UINT index, UINT first, UINT last, UINT flags) noexcept override
            {
                const auto handler = handler_.try_query<IContextMenu>();
                RETURN_HR_IF(E_NOINTERFACE, !handler);
                return handler->QueryContextMenu(menu, index, first, last, flags);
            }

            IFACEMETHODIMP InvokeCommand(CMINVOKECOMMANDINFO* info) noexcept override
            try
            {
                RETURN_HR_IF_NULL(E_INVALIDARG, info);
                const auto handler = handler_.try_query<IContextMenu>();
                RETURN_HR_IF(E_NOINTERFACE, !handler);
                const std::wstring verb = Verb(*info, handler.get());
                const bool right = _wcsicmp(verb.c_str(), L"rotate90") == 0;
                if (!right && _wcsicmp(verb.c_str(), L"rotate270") != 0)
                {
                    return handler->InvokeCommand(info);
                }
                std::vector<std::wstring> heif;
                std::vector<std::wstring> others;
                for (std::wstring& file : SelectedFiles(data_.get()))
                {
                    (IsHeif(file) ? heif : others).push_back(std::move(file));
                }
                if (heif.empty())
                {
                    return handler->InvokeCommand(info);
                }
                StartLosslessRotation(heif, right);
                if (!others.empty())
                {
                    InvokePhotoViewer(others, *info, right ? "rotate90" : "rotate270",
                                      right ? L"rotate90" : L"rotate270", site_.get());
                }
                return S_OK;
            }
            CATCH_RETURN();

            IFACEMETHODIMP GetCommandString(UINT_PTR command, UINT type, UINT* reserved, LPSTR name,
                                            UINT size) noexcept override
            {
                const auto handler = handler_.try_query<IContextMenu>();
                RETURN_HR_IF(E_NOINTERFACE, !handler);
                return handler->GetCommandString(command, type, reserved, name, size);
            }

            IFACEMETHODIMP HandleMenuMsg(UINT message, WPARAM wparam, LPARAM lparam) noexcept override
            {
                const auto handler = handler_.try_query<IContextMenu2>();
                RETURN_HR_IF(E_NOINTERFACE, !handler);
                return handler->HandleMenuMsg(message, wparam, lparam);
            }

            IFACEMETHODIMP HandleMenuMsg2(UINT message, WPARAM wparam, LPARAM lparam,
                                          LRESULT* result) noexcept override
            {
                const auto handler = handler_.try_query<IContextMenu3>();
                RETURN_HR_IF(E_NOINTERFACE, !handler);
                return handler->HandleMenuMsg2(message, wparam, lparam, result);
            }

            IFACEMETHODIMP SetSite(IUnknown* site) noexcept override
            {
                site_ = site;
                const auto withSite = handler_.try_query<IObjectWithSite>();
                return withSite ? withSite->SetSite(site) : S_OK;
            }

            IFACEMETHODIMP GetSite(REFIID iid, void** site) noexcept override
            {
                RETURN_HR_IF_NULL(E_POINTER, site);
                *site = nullptr;
                RETURN_HR_IF_EXPECTED(E_FAIL, !site_);
                return site_->QueryInterface(iid, site);
            }

        private:
            ~ExplorerRotate() = default;

            std::atomic<ULONG> references_{1};
            wil::com_ptr_nothrow<IUnknown> handler_; // Photo Viewer's
            wil::com_ptr_nothrow<IDataObject> data_;
            wil::com_ptr_nothrow<IUnknown> site_;
        };

        // A process-lifetime object: the reference count only tracks locks.
        class ExplorerRotateFactory final : public IClassFactory
        {
        public:
            IFACEMETHODIMP QueryInterface(REFIID iid, void** object) noexcept override
            {
                RETURN_HR_IF_NULL(E_POINTER, object);
                *object = nullptr;
                RETURN_HR_IF_EXPECTED(E_NOINTERFACE, iid != __uuidof(IUnknown) && iid != __uuidof(IClassFactory));
                *object = static_cast<IClassFactory*>(this);
                return S_OK;
            }

            IFACEMETHODIMP_(ULONG) AddRef() noexcept override
            {
                return 2;
            }

            IFACEMETHODIMP_(ULONG) Release() noexcept override
            {
                return 1;
            }

            IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** object) noexcept override
            {
                RETURN_HR_IF_NULL(E_POINTER, object);
                *object = nullptr;
                RETURN_HR_IF(CLASS_E_NOAGGREGATION, outer != nullptr);
                // The command's state (IExplorerCommandState) and the like stay Photo Viewer's.
                if (iid != __uuidof(IUnknown) && iid != __uuidof(IShellExtInit) && !IsContextMenu(iid))
                {
                    return CreatePhotoViewerHandler(iid, object);
                }
                wil::com_ptr_nothrow<IUnknown> handler;
                RETURN_IF_FAILED(CreatePhotoViewerHandler(IID_PPV_ARGS(&handler)));
                auto* rotate = new (std::nothrow) ExplorerRotate(std::move(handler));
                RETURN_IF_NULL_ALLOC(rotate);
                const HRESULT result = rotate->QueryInterface(iid, object);
                rotate->Release();
                return result;
            }

            IFACEMETHODIMP LockServer(BOOL lock) noexcept override
            {
                lock ? ++g_objects : --g_objects;
                return S_OK;
            }
        };
    }

    HRESULT GetExplorerRotateClassObject(REFIID iid, void** object) noexcept
    {
        static ExplorerRotateFactory factory;
        return factory.QueryInterface(iid, object);
    }

    bool HasExplorerRotateObjects() noexcept
    {
        return g_objects != 0;
    }
}

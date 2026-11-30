#include "appiconmenu.h"
#include <QCoreApplication>
#include <QDir>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#include <propkey.h>
#include <propvarutil.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

bool installAppIconMenu(const QString& newWindowTitle, std::function<void()>) {
    // Taskbar jump list: one task that starts this executable with --new-window.
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninit = SUCCEEDED(init);
    bool ok = false;
    do {
        ComPtr<ICustomDestinationList> list;
        if (FAILED(CoCreateInstance(CLSID_DestinationList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&list)))) break;
        UINT minimumSlots = 0; // not "slots": Qt defines it as a keyword macro
        ComPtr<IObjectArray> removed;
        if (FAILED(list->BeginList(&minimumSlots, IID_PPV_ARGS(&removed)))) break;
        ComPtr<IObjectCollection> tasks;
        if (FAILED(CoCreateInstance(CLSID_EnumerableObjectCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tasks)))) break;
        ComPtr<IShellLinkW> link;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) break;
        const auto exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
        link->SetPath(exe.c_str());
        link->SetArguments(L"--new-window");
        link->SetIconLocation(exe.c_str(), 0);
        ComPtr<IPropertyStore> properties;
        if (FAILED(link.As(&properties))) break;
        PROPVARIANT title;
        if (FAILED(InitPropVariantFromString(reinterpret_cast<PCWSTR>(newWindowTitle.utf16()), &title))) break;
        const HRESULT set = properties->SetValue(PKEY_Title, title);
        PropVariantClear(&title);
        if (FAILED(set) || FAILED(properties->Commit())) break;
        if (FAILED(tasks->AddObject(link.Get()))) break;
        ComPtr<IObjectArray> array;
        if (FAILED(tasks.As(&array)) || FAILED(list->AddUserTasks(array.Get()))) break;
        ok = SUCCEEDED(list->CommitList());
    } while (false);
    if (uninit) CoUninitialize();
    if (!ok) qWarning("jump_list could not be set");
    return ok;
}

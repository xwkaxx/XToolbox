/**
 * @file file_dialog.cpp
 * @brief Windows 原生目录与可执行文件选择器。
 * 管理 COM 生命周期并返回原生路径，不改变进程工作目录。
 */
#include "file_dialog.h"

#include <Windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <utility>

namespace xtoolbox::platform
{
    namespace
    {
        class ComApartment
        {
        public:
            ComApartment()
                : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))
            {
            }

            ~ComApartment()
            {
                if (SUCCEEDED(result_))
                    CoUninitialize();
            }

            bool IsAvailable() const
            {
                return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
            }

        private:
            HRESULT result_;
        };
    }

    FolderDialogResult SelectFolder(void* owner)
    {
        ComApartment apartment;
        if (!apartment.IsAvailable())
            return {FolderDialogStatus::Failed, {}};

        Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
        HRESULT result = CoCreateInstance(
            CLSID_FileOpenDialog,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(dialog.GetAddressOf()));
        if (FAILED(result))
            return {FolderDialogStatus::Failed, {}};

        FILEOPENDIALOGOPTIONS options{};
        result = dialog->GetOptions(&options);
        if (FAILED(result))
            return {FolderDialogStatus::Failed, {}};

        options |= FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR;
        if (FAILED(dialog->SetOptions(options)) ||
            FAILED(dialog->SetTitle(L"Select the CMake project directory")))
            return {FolderDialogStatus::Failed, {}};

        result = dialog->Show(static_cast<HWND>(owner));
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return {};
        if (FAILED(result))
            return {FolderDialogStatus::Failed, {}};

        Microsoft::WRL::ComPtr<IShellItem> selected_item;
        if (FAILED(dialog->GetResult(selected_item.GetAddressOf())))
            return {FolderDialogStatus::Failed, {}};

        PWSTR raw_path = nullptr;
        if (FAILED(selected_item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path)) || raw_path == nullptr)
            return {FolderDialogStatus::Failed, {}};

        std::filesystem::path selected_path(raw_path);
        CoTaskMemFree(raw_path);
        return {FolderDialogStatus::Selected, std::move(selected_path)};
    }

    FileDialogResult SelectExecutableFile(void* owner, const wchar_t* title)
    {
        ComApartment apartment;
        if (!apartment.IsAvailable())
            return {FileDialogStatus::Failed, {}};

        Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
        HRESULT result = CoCreateInstance(
            CLSID_FileOpenDialog,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(dialog.GetAddressOf()));
        if (FAILED(result))
            return {FileDialogStatus::Failed, {}};

        FILEOPENDIALOGOPTIONS options{};
        result = dialog->GetOptions(&options);
        if (FAILED(result))
            return {FileDialogStatus::Failed, {}};

        options |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST |
            FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR;
        const COMDLG_FILTERSPEC filters[] = {
            {L"Executable files", L"*.exe"},
            {L"All files", L"*.*"}
        };
        if (FAILED(dialog->SetOptions(options)) ||
            FAILED(dialog->SetFileTypes(
                static_cast<UINT>(sizeof(filters) / sizeof(filters[0])),
                filters)) ||
            FAILED(dialog->SetFileTypeIndex(1)) ||
            FAILED(dialog->SetDefaultExtension(L"exe")) ||
            FAILED(dialog->SetTitle(title != nullptr ? title : L"Select executable file")))
        {
            return {FileDialogStatus::Failed, {}};
        }

        result = dialog->Show(static_cast<HWND>(owner));
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return {};
        if (FAILED(result))
            return {FileDialogStatus::Failed, {}};

        Microsoft::WRL::ComPtr<IShellItem> selected_item;
        if (FAILED(dialog->GetResult(selected_item.GetAddressOf())))
            return {FileDialogStatus::Failed, {}};

        PWSTR raw_path = nullptr;
        if (FAILED(selected_item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path)) ||
            raw_path == nullptr)
        {
            return {FileDialogStatus::Failed, {}};
        }

        std::filesystem::path selected_path(raw_path);
        CoTaskMemFree(raw_path);
        return {FileDialogStatus::Selected, std::move(selected_path)};
    }
}

/**
 * @file file_dialog.h
 * @brief 原生目录与文件选择结果及调用接口。
 * 区分选中、取消与失败，避免将窗口实现细节暴露给业务模块。
 */
#pragma once

#include <filesystem>

namespace xtoolbox::platform
{
    enum class FolderDialogStatus
    {
        Selected,
        Cancelled,
        Failed
    };

    struct FolderDialogResult
    {
        FolderDialogStatus status = FolderDialogStatus::Cancelled;
        std::filesystem::path path;
    };

    enum class FileDialogStatus
    {
        Selected,
        Cancelled,
        Failed
    };

    struct FileDialogResult
    {
        FileDialogStatus status = FileDialogStatus::Cancelled;
        std::filesystem::path path;
    };

    // Opens the native Windows folder picker without changing the process directory.
    FolderDialogResult SelectFolder(void* owner);

    // Opens the native Windows file picker and restricts the initial view to
    // executable files. The user can still switch to the all-files filter.
    FileDialogResult SelectExecutableFile(void* owner, const wchar_t* title);
}

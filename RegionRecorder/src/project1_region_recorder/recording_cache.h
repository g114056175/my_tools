#pragma once

#include <windows.h>
#include <shellapi.h>
#include <objbase.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace lc::recorder {

// CF_HDROP publishes filenames. A dismissed result still needs its original
// file until the clipboard stops referring to it, even across recorder restarts.
class RecordingCache {
public:
    void Open(const std::wstring& settingsPath) {
        wchar_t directory[MAX_PATH]{};
        const DWORD size = GetTempPathW(ARRAYSIZE(directory), directory);
        if (!size || size >= ARRAYSIZE(directory)) return;
        const auto prefix = L"LightCapture-" + std::to_wstring(std::hash<std::wstring>{}(settingsPath)) + L"-";
        pathPrefix_ = directory + prefix;
        WIN32_FIND_DATAW entry{};
        HANDLE search = FindFirstFileW((pathPrefix_ + L"{*}.*").c_str(), &entry);
        if (search == INVALID_HANDLE_VALUE) return;
        do {
            if (entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const std::wstring name(entry.cFileName);
            if (name.size() != prefix.size() + 38 + 4 || !name.starts_with(prefix) ||
                (!name.ends_with(L".gif") && !name.ends_with(L".mp4"))) continue;
            GUID guid{};
            if (SUCCEEDED(CLSIDFromString(name.substr(prefix.size(), 38).c_str(), &guid)))
                retired_.push_back(directory + name);
        } while (FindNextFileW(search, &entry));
        FindClose(search);
    }

    std::wstring Create(bool gif) const {
        GUID guid{};
        wchar_t name[40]{};
        if (pathPrefix_.empty() || FAILED(CoCreateGuid(&guid))) return {};
        StringFromGUID2(guid, name, ARRAYSIZE(name));
        const auto path = pathPrefix_ + name + (gif ? L".gif" : L".mp4");
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return {};
        CloseHandle(file);
        return path;
    }

    void Retire(const std::wstring& path) {
        if (path.empty()) return;
        retired_.push_back(path);
        retryAfter_ = 0;
        Collect();
    }

    void Collect() {
        if (retired_.empty()) return;
        const DWORD sequence = GetClipboardSequenceNumber();
        if (sequence == lastSequence_ && GetTickCount64() < retryAfter_) return;
        lastSequence_ = sequence;
        retryAfter_ = GetTickCount64() + 2000;
        if (!OpenClipboard(nullptr)) return;

        std::vector<std::wstring> referenced;
        if (IsClipboardFormatAvailable(CF_HDROP)) {
            auto drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
            if (!drop) { CloseClipboard(); return; }
            const UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                std::wstring path(DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
                const UINT length = DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size()));
                path.resize(length);
                referenced.push_back(std::move(path));
            }
        }
        bool retry = false;
        std::erase_if(retired_, [&](const std::wstring& path) {
            for (const auto& ref : referenced)
                if (_wcsicmp(ref.c_str(), path.c_str()) == 0) return false;
            if (DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) return true;
            retry = true;
            return false;
        });
        CloseClipboard();
        if (!retry) retryAfter_ = MAXULONGLONG; // Wait for the next clipboard change.
    }

private:
    std::wstring pathPrefix_;
    std::vector<std::wstring> retired_;
    DWORD lastSequence_ = 0;
    ULONGLONG retryAfter_ = 0;
};

} // namespace lc::recorder

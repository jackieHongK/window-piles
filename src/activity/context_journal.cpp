#include "context_journal.h"

#include <windows.h>

#include <ctime>

#include "common/json.h"
#include "common/win_util.h"

namespace wp::context {

namespace {

std::wstring Folder() { return AppDataDir() + L"\\context"; }
std::wstring OffFlag() { return AppDataDir() + L"\\context.off"; }

void AppendLine(int pileId, const std::string& line) {
    if (pileId <= 0 || !Enabled()) return;
    CreateDirectoryW(Folder().c_str(), nullptr);
    std::wstring path = Folder() + L"\\" + std::to_wstring(pileId) + L".jsonl";
    HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    std::string s = line + "\n";
    DWORD wrote = 0;
    WriteFile(f, s.data(), (DWORD)s.size(), &wrote, nullptr);
    CloseHandle(f);
}

std::string Head(const char* type) {
    return "{\"at\":" + std::to_string((long long)time(nullptr)) + ",\"t\":\"" + type + "\"";
}

}  // namespace

bool Enabled() { return GetFileAttributesW(OffFlag().c_str()) == INVALID_FILE_ATTRIBUTES; }

void SetEnabled(bool on) {
    if (on) {
        DeleteFileW(OffFlag().c_str());
        return;
    }
    HANDLE f = CreateFileW(OffFlag().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}

void AppendFocus(int pileId, const Focus& f) {
    std::string s = Head("focus") + ",\"sec\":" + std::to_string(f.sec) + ",\"app\":" + json::Quote(f.app) +
                    ",\"title\":" + json::Quote(f.title);
    if (!f.url.empty()) s += ",\"url\":" + json::Quote(f.url);
    if (f.free) s += ",\"free\":true";
    AppendLine(pileId, s + "}");
}

void AppendEvent(int pileId, const char* type, const std::wstring& text) {
    std::string s = Head(type);
    if (!text.empty()) s += ",\"text\":" + json::Quote(text);
    AppendLine(pileId, s + "}");
}

void Prune() {
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((Folder() + L"\\*.jsonl").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    uint64_t n = ((uint64_t)now.dwHighDateTime << 32) | now.dwLowDateTime;
    const uint64_t keep = 14ULL * 86400 * 10000000;
    do {
        uint64_t w = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        if (n > w && n - w > keep) DeleteFileW((Folder() + L"\\" + fd.cFileName).c_str());
    } while (FindNextFileW(find, &fd));
    FindClose(find);
}

}  // namespace wp::context

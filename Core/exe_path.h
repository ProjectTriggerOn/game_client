#pragma once
// Directory of the running executable. Config, logs and the DLL search path
// resolve against it so a shortcut with a blank "Start in" or a script launched
// from elsewhere still finds them.

#include <string>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

// Ends with a backslash so callers can append a filename. Empty only if the
// OS query fails.
inline std::string ExeDirA()
{
    char buf[MAX_PATH];
    DWORD n = ::GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string s(buf, (n > 0 && n < MAX_PATH) ? n : 0u);
    size_t slash = s.find_last_of("\\/");
    return (slash == std::string::npos) ? std::string() : s.substr(0, slash + 1);
}

// For AddDllDirectory and other PCWSTR-only APIs.
inline std::wstring ExeDirW()
{
    wchar_t buf[MAX_PATH];
    DWORD n = ::GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring s(buf, (n > 0 && n < MAX_PATH) ? n : 0u);
    size_t slash = s.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? std::wstring() : s.substr(0, slash + 1);
}

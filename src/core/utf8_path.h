#pragma once

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <cwchar>
#endif

namespace vox {

inline std::filesystem::path fs_path_from_utf8(const std::string& utf8) {
#ifdef _WIN32
    std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
    return std::filesystem::path(u8);
#else
    return std::filesystem::path(utf8);
#endif
}

inline std::string utf8_from_fs_path(const std::filesystem::path& p) {
#ifdef _WIN32
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
#else
    return p.string();
#endif
}

inline std::FILE* fopen_utf8(const std::string& utf8_path, const char* mode) {
#ifdef _WIN32
    const std::wstring wpath = fs_path_from_utf8(utf8_path).wstring();
    std::wstring wmode;
    for (const char* p = mode; p && *p; ++p) {
        wmode.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    }
    return _wfopen(wpath.c_str(), wmode.c_str());
#else
    return std::fopen(utf8_path.c_str(), mode);
#endif
}

inline std::string env_var_utf8(const char* name) {
#ifdef _WIN32
    std::wstring wname;
    for (const char* p = name; p && *p; ++p) {
        wname.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    }
    const wchar_t* val = _wgetenv(wname.c_str());
    if (!val || !*val) return {};
    return utf8_from_fs_path(std::filesystem::path(val));
#else
    const char* val = std::getenv(name);
    return (val && *val) ? std::string(val) : std::string{};
#endif
}

} // namespace vox

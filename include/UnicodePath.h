#pragma once

#include <string>
#include <fstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef ERROR
#undef ERROR
#endif
#endif

namespace UnicodePath {

inline std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (wlen <= 0) return L"";
    std::wstring wpath(wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &wpath[0], wlen);
    if (!wpath.empty() && wpath.back() == L'\0') wpath.pop_back();
    return wpath;
}

inline std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    std::string utf8(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, &utf8[0], len, nullptr, nullptr);
    if (!utf8.empty() && utf8.back() == '\0') utf8.pop_back();
    return utf8;
}

inline bool IsPureAscii(const std::string& s) {
    for (unsigned char c : s) {
        if (c > 127) return false;
    }
    return true;
}

#ifdef _WIN32
inline std::string GetShortPath(const std::string& utf8Path) {
    std::wstring wpath = Utf8ToWide(utf8Path);
    if (wpath.empty()) return utf8Path;
    DWORD len = GetShortPathNameW(wpath.c_str(), nullptr, 0);
    if (len == 0) return utf8Path;
    std::wstring shortPath(len, L'\0');
    GetShortPathNameW(wpath.c_str(), &shortPath[0], len);
    if (!shortPath.empty() && shortPath.back() == L'\0') shortPath.pop_back();
    return WideToUtf8(shortPath);
}

inline std::string GetTempDir() {
    wchar_t tempDir[MAX_PATH];
    DWORD len = GetTempPathW(MAX_PATH, tempDir);
    if (len == 0) return "";
    return WideToUtf8(std::wstring(tempDir, len));
}

inline bool CopyFileToPath(const std::string& srcUtf8, const std::string& dstUtf8) {
    std::wstring wSrc = Utf8ToWide(srcUtf8);
    std::wstring wDst = Utf8ToWide(dstUtf8);
    return CopyFileW(wSrc.c_str(), wDst.c_str(), FALSE) != 0;
}

inline bool DeleteFileUtf8(const std::string& utf8Path) {
    std::wstring wpath = Utf8ToWide(utf8Path);
    return DeleteFileW(wpath.c_str()) != 0;
}
#endif

inline std::string GetFBXSafePath(const std::string& utf8Path) {
#ifdef _WIN32
    if (IsPureAscii(utf8Path)) return utf8Path;
    std::string shortPath = GetShortPath(utf8Path);
    if (IsPureAscii(shortPath)) return shortPath;

    static int counter = 0;
    std::string tempDir = GetTempDir();
    if (tempDir.empty()) return utf8Path;
    char tempName[64];
    snprintf(tempName, sizeof(tempName), "fbx2spine_temp_%d_%d.fbx",
             GetCurrentProcessId(), ++counter);
    std::string tempPath = tempDir + tempName;
    if (CopyFileToPath(utf8Path, tempPath)) {
        return tempPath;
    }
    return utf8Path;
#else
    return utf8Path;
#endif
}

inline bool IsTempFBXPath(const std::string& path) {
    return path.find("fbx2spine_temp_") != std::string::npos;
}

inline void CleanupTempFBX(const std::string& path) {
#ifdef _WIN32
    if (IsTempFBXPath(path)) {
        DeleteFileUtf8(path);
    }
#endif
}

inline std::ofstream OpenOfstream(const std::string& path, std::ios_base::openmode mode = std::ios_base::out) {
#ifdef _WIN32
    std::wstring wpath = Utf8ToWide(path);
    return std::ofstream(wpath, mode);
#else
    return std::ofstream(path, mode);
#endif
}

inline std::ifstream OpenIfstream(const std::string& path, std::ios_base::openmode mode = std::ios_base::in) {
#ifdef _WIN32
    std::wstring wpath = Utf8ToWide(path);
    return std::ifstream(wpath, mode);
#else
    return std::ifstream(path, mode);
#endif
}

inline bool FileExists(const std::string& path) {
#ifdef _WIN32
    std::wstring wpath = Utf8ToWide(path);
    DWORD attrs = GetFileAttributesW(wpath.c_str());
    return (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY));
#else
    std::ifstream f(path);
    return f.good();
#endif
}

}

#pragma once
// OpticalDrives.h - the optical drives of this machine, by name only: no drive is
// opened for it. Moved out of the interface, because the engine needs the list too.
#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <filesystem>
#endif
#include <algorithm>
#include <string>
#include <vector>

namespace opticaldrives {

// "F:\\" -> "F", "/dev/sr0" -> "sr0", anything that is no optical drive -> "".
inline std::string spec(const std::string& e) {
#ifdef _WIN32
    if (e.size() >= 2 && e[1] == ':') {
        const std::wstring w = { (wchar_t)(unsigned char)e[0], L':', L'\\' };
        if (GetDriveTypeW(w.c_str()) == DRIVE_CDROM) return e.substr(0, 1);
    }
#else
    if (e.rfind("/dev/sr", 0) == 0) return e.substr(5);
#endif
    return {};
}

inline std::vector<std::string> list() {
    std::vector<std::string> out;
#ifdef _WIN32
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if (mask & (1u << i))
            if (std::string d = spec(std::string(1, (char)('A' + i)) + ":\\"); !d.empty()) out.push_back(d);
#else
    std::error_code ec;
    for (std::filesystem::directory_iterator it("/dev", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string nm = it->path().filename().string();
        if (nm.size() > 2 && nm.compare(0, 2, "sr") == 0
            && std::all_of(nm.begin() + 2, nm.end(), [](unsigned char c) { return c >= '0' && c <= '9'; }))
            out.push_back(nm);
    }
    std::sort(out.begin(), out.end());
#endif
    return out;
}

} // namespace opticaldrives

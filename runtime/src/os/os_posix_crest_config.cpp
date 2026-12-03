// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"

#include <algorithm>
#include <cstdio>

void nx_os_resolve_config_path(std::string& path, const char* section, const char* key) {
    const char drive = path[0];
    if ((drive == 'Z' || drive == 'z') && path.size() >= 3 && (path[2] == '/' || path[2] == '\\')) {
        path.erase(0, 2);
        std::replace(path.begin(), path.end(), '\\', '/');
        return;
    }

    // This can be called while resolving [log] path, before the logger can open a file.
    static std::atomic<bool> warned{false};
    if (!warned.exchange(true, std::memory_order_relaxed))
        std::fprintf(stderr, "[config] [%s] %s: drive path '%s' is not resolvable on Linux; use a native path or Wine's Z:/ root\n",
                     section, key, path.c_str());
}

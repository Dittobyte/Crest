// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

#include "nxrt/config.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <unistd.h>

NXTEST_GROUP(linux_config_paths)

NXTEST(wine_root_is_shared_by_path_settings) {
    char file[] = "/tmp/nxrt-config-paths-XXXXXX";
    const int fd = mkstemp(file);
    REQUIRE(fd >= 0);
    close(fd);
    {
        std::ofstream out(file);
        out << "[fs]\nexefs = Z:/crest/exefs\nromfs = Z:\\crest\\romfs\nmain = z:/crest/exefs/main\n"
               "save_dir = z:\\crest\\my saves\nmods = mods\n"
               "[nvn]\nshader_cache = Z:/crest/spirv\nbc7_cache = /crest/native\n"
               "[aoc]\ndir = Z:/crest/dlc\n[album]\ndir = Z:/\n[log]\npath = z:\\crest\\Crest.log\n"
               "[audio]\nwav_dump = Z:/crest/audio.wav\ndevice = Z:/literal device\n";
    }
    const bool loaded = nxrt::config_load_file(file);
    unlink(file);
    REQUIRE(loaded);
    // The test runner supplies a shader cache environment override for graphics groups.
    const char* cache = std::getenv("NXRT_NVN_SHADER_CACHE");
    const bool had_cache = cache != nullptr;
    const std::string saved_cache = cache ? cache : "";
    unsetenv("NXRT_NVN_SHADER_CACHE");
    const char* cases[][3] = {
        {"FS", "EXEFS", "/crest/exefs"}, {"fs", "romfs", "/crest/romfs"}, {"fs", "main", "/crest/exefs/main"},
        {"fs", "save_dir", "/crest/my saves"}, {"fs", "mods", "mods"},
        {"nvn", "shader_cache", "/crest/spirv"}, {"nvn", "bc7_cache", "/crest/native"},
        {"aoc", "dir", "/crest/dlc"}, {"album", "dir", "/"}, {"log", "path", "/crest/Crest.log"},
        {"audio", "wav_dump", "/crest/audio.wav"}, {"audio", "device", "Z:/literal device"},
    };
    for (const auto& test : cases) CHECK_EQ(nxrt::config_get_str(test[0], test[1]), std::string(test[2]));
    if (had_cache) setenv("NXRT_NVN_SHADER_CACHE", saved_cache.c_str(), 1);
    nxrt::config_clear();
}

NXTEST(other_drives_stay_literal_and_warn_once) {
    const std::unique_ptr<FILE, decltype(&fclose)> output(tmpfile(), fclose);
    REQUIRE(output);
    fflush(stderr);
    const int saved = dup(STDERR_FILENO);
    REQUIRE(saved >= 0);
    const bool redirected = dup2(fileno(output.get()), STDERR_FILENO) >= 0;
    nxrt::config_set("log", "path", "C:\\logs\\Crest.log");
    nxrt::config_set("fs", "mods", "D:/mods");
    const auto first = nxrt::config_get_str("log", "path");
    const auto second = nxrt::config_get_str("fs", "mods");
    fflush(stderr);
    const bool restored = dup2(saved, STDERR_FILENO) >= 0;
    close(saved);
    nxrt::config_clear();
    REQUIRE(redirected && restored);
    CHECK_EQ(first, std::string("C:\\logs\\Crest.log"));
    CHECK_EQ(second, std::string("D:/mods"));
    rewind(output.get());
    char line[512];
    REQUIRE(fgets(line, sizeof line, output.get()));
    CHECK(std::string(line).find("not resolvable on Linux") != std::string::npos);
    CHECK(fgets(line, sizeof line, output.get()) == nullptr);
}

#endif

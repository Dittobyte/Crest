// SPDX-License-Identifier: GPL-3.0-or-later
#include "nvn_impl.h"
#include "nvn_shaders.h"
#if !defined(_WIN32)
#include "nxrt/log.h"
#include "nxrt/nvn.h"
#include "nxrt/nvn_backend.h"
#include "nvn_gpu.h"
#endif

#include <mutex>

namespace nxrt::nvn {

void register_all_impls() {
    static std::once_flag once;
    std::call_once(once, [] {
        register_api_builders();
        register_api_sampler();
        register_api_texture_builder();
        register_api_blend_color();
        register_api_vertex();
        register_api_depth_poly_ms();
        register_api_cmdbuf();
        register_api_cmd_state();
        register_api_cmd_work();
        register_api_device();
        register_api_memory();
        register_api_texture();
        register_api_program();
        register_api_dlss();
        // Open the shader cache now, at backend install: its recorded-order preload starts reading on background threads
        // before the game builds its first program.
#if defined(_WIN32)
        be::shader_cache();
#endif
    });
#if !defined(_WIN32)
    if (be::gpu::active()) be::shader_cache();
#endif
}

#if !defined(_WIN32)
void install_cpu_frontend() {
    install();
    register_all_impls();
    NXLOG_I("nvn", "Linux gfx = none: NVN front end active (%zu of %zu entry points); GPU work and presents are discarded",
            implemented_count(), entry_count());
}
#endif

}  // namespace nxrt::nvn

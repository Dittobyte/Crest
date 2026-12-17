// SPDX-License-Identifier: GPL-3.0-or-later
// The Windows vendor DLLs have no native backend here until L11.
#include "extras/framegen.h"
#include "extras/temporal.h"
#include "nxrt/log.h"

namespace nxrt::extras {

bool temporal_dlss_available() { return false; }
bool temporal_dlss_started() { return false; }
bool temporal_xess_available() { return false; }
bool temporal_xess_ready() { return false; }
bool temporal_ffx_available() { return false; }
void temporal_ffx_version_changed() {}
bool temporal_ffx_fsr4_gpu() { return false; }   // no FSR DLL here: the FSR Version row stays hidden

TemporalBackend* temporal_dlss(void*, bool) {
    static const auto unavailable = [] {
        NXLOG_W("dlss", "DLSS / DLAA not available on Linux (L11); using the fallback");
        return nullptr;
    }();
    return unavailable;
}

TemporalBackend* temporal_xess(void*) {
    static const auto unavailable = [] {
        NXLOG_W("xess", "XeSS not available on Linux (L11); using the fallback");
        return nullptr;
    }();
    return unavailable;
}

TemporalBackend* temporal_ffx(void*) {
    static const auto unavailable = [] {
        NXLOG_W("fsr", "FSR 3 upscaling not available on Linux (L11); using the fallback");
        return nullptr;
    }();
    return unavailable;
}

void xess_instance_setup(const std::vector<VkExtensionProperties>&, std::vector<const char*>&) {}
void xess_device_setup(VkInstance, VkPhysicalDevice, const std::vector<VkExtensionProperties>&, std::vector<const char*>&, void**) {}
void xess_shutdown() {}

PFN_vkGetInstanceProcAddr streamline_preinit() { return nullptr; }
void* streamline_proc(const char*) { return nullptr; }
bool streamline_framegen_available() { return false; }
bool streamline_framegen_files() { return false; }
void streamline_check_framegen(VkPhysicalDevice) {}
void streamline_shutdown() {}

}  // namespace nxrt::extras

#include <obs-module.h>
#include <obs-frontend-api.h>

OBS_DECLARE_MODULE()

bool obs_module_load(void) {
    const char* ver = obs_get_version_string();
    void* cfg = obs_frontend_get_profile_config();
    (void)ver;
    (void)cfg;
    return true;
}

void obs_module_unload(void) {}

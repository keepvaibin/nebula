/* SPDX-FileCopyrightText: 2026 keepvaibin */
/* SPDX-License-Identifier: GPL-3.0-only */
/* The smallest host extension: it opens no sound device and changes nothing else. tools/fleet/background.py gives it to a game that a test
   tool starts without the test extension (the benchmark), so the run is silent whatever the build. */
#include <stddef.h>

#include "nebula_host_extension.h"

#if defined(_WIN32)
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
const NebulaHostExtension* nebula_extension_attach(const NebulaHostForExtension* host) {
    static NebulaHostExtension quiet;
    if (host == NULL || host->version != NEBULA_HOST_EXTENSION_VERSION) return NULL;
    quiet.version = NEBULA_HOST_EXTENSION_VERSION;
    quiet.size = sizeof(quiet);
    quiet.flags = NEBULA_EXT_NO_SOUND_DEVICE;
    if (host->log != NULL) host->log(host->host, "quiet extension: no sound device is opened");
    return &quiet;
}

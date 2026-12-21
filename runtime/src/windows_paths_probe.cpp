// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// windows_paths_tests' two libraries: the probe imports the probe's dependency, as the test extension and a mod plugin
// import what sits beside them, so loading the probe makes Windows look for the dependency in the probe's own folder
// (LOAD_WITH_ALTERED_SEARCH_PATH): the step that fails past MAX_PATH with the plain path.
#if defined(GALAXY_PATHS_PROBE_DEP)
extern "C" __declspec(dllexport) int galaxy_paths_probe_dep_value() {
    return 7;
}
#else
extern "C" __declspec(dllimport) int galaxy_paths_probe_dep_value();
extern "C" __declspec(dllexport) int galaxy_paths_probe_value() {
    return galaxy_paths_probe_dep_value() * 6;
}
#endif

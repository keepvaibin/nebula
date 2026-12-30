"""A run's GALAXY_<KEY>= settings into its settings folder (argv: SETTINGS_FOLDER [NAME=value ...]).

The game reads its settings only from config.ini and runtime_settings.ini. A test still names a setting the way it
always has, GALAXY_MAX_FPS=30 among run.sh's assignments (or exported); this writes key=value into the file that holds
it. What a run sets lasts for that run only, as an environment value did: the line each key had before is kept in
.run_settings.json beside the files and put back first by the next run, so a later run in the same folder starts from
the folder's own settings. Assignments are taken in order after the exported environment, the last one winning.

A setting of 2.0.0 that is another one now (GALAXY_PER_PIXEL_LIGHTING, GALAXY_LOOK: OLD) is set by either name. The game
takes an old key that says something else than the new one as the newer choice, so what the folder has under the other name
goes for the run.
"""
import json
import os
import pathlib
import sys

# Environment name -> (file, key). Two names for one key: the later in this table wins, as the game read them.
RENDER = [
    ("GALAXY_VSYNC_INTERVAL", "vsync_interval"), ("GALAXY_MSAA_SAMPLES", "msaa_samples"),
    ("GALAXY_MAX_FPS", "max_fps"),
    ("GALAXY_TEXTURE_LOD_BIAS", "texture_lod_bias"),
    ("GALAXY_ANISOTROPIC_FILTERING", "anisotropic_filtering"),
    ("GALAXY_PER_PIXEL_LIGHTING", "per_pixel_lighting"), ("GALAXY_CURVED_SURFACES", "curved_surfaces"),
    ("GALAXY_DYNAMIC_RESOLUTION", "dynamic_resolution"), ("GALAXY_FAR_SCENERY_GOVERNOR", "far_scenery_governor"),
    ("GALAXY_DRAW_DISTANCE", "draw_distance"),
    ("GALAXY_ENHANCED_LIGHTING", "enhanced_lighting"), ("GALAXY_AMBIENT_OCCLUSION", "ambient_occlusion"),
    ("GALAXY_BLOOM", "bloom"), ("GALAXY_WIDE_SCENE", "wide_scene"), ("GALAXY_AO_SSAO", "ambient_occlusion_ssao"),
    ("GALAXY_POST_PROCESS", "post_process"), ("GALAXY_HUD_OUTPUT_RESOLUTION", "hud_output_resolution"),
    ("GALAXY_HUD_INTERNAL_RESOLUTION", "hud_internal_resolution"), ("GALAXY_HUD_RESOLUTION", "hud_resolution"),
    ("GALAXY_AA", "aa"), ("GALAXY_SMAA_QUALITY", "smaa_quality"), ("GALAXY_UPSCALER", "upscaler"),
    ("GALAXY_FRAME_GENERATION", "frame_generation"), ("GALAXY_TEMPORAL_QUALITY", "temporal_quality"),
    ("GALAXY_SPATIAL_QUALITY", "spatial_quality"), ("GALAXY_SHARPNESS", "sharpness"), ("GALAXY_HDR", "hdr"),
    ("GALAXY_PAPER_WHITE", "paper_white"), ("GALAXY_TEN_BIT_OUTPUT", "ten_bit_output"),
    ("GALAXY_TEXTURE_PACKS", "texture_packs"),
    ("GALAXY_TEXTURE_PACK_PRELOAD", "texture_pack_preload"), ("GALAXY_TEXTURE_DUMP", "texture_dump"),
    ("GALAXY_TEXTURE_PACK_BUDGET_MB", "texture_pack_budget_mb"), ("GALAXY_WINDOW_WIDTH", "window_width"),
    ("GALAXY_WINDOW_HEIGHT", "window_height"), ("GALAXY_DISPLAY_MODE", "display_mode"),
    ("GALAXY_MONITOR", "monitor"), ("GALAXY_GPU", "gpu"), ("GALAXY_ASPECT", "aspect"),
    ("GALAXY_RAY_TRACING", "ray_tracing_enabled"), ("GALAXY_RAY_TRACING_QUALITY", "ray_tracing_quality"),
    ("GALAXY_RAY_TRACING_CUSTOM", "ray_tracing_custom"), ("GALAXY_RAY_TRACING_SUN", "ray_tracing_sun"),
    ("GALAXY_RAY_TRACING_LIGHTS", "ray_tracing_lights"), ("GALAXY_RAY_TRACING_GI", "ray_tracing_gi"),
    ("GALAXY_RAY_TRACING_REFLECTIONS", "ray_tracing_reflections"), ("GALAXY_RAY_TRACING_CLEAR", "ray_tracing_clear"),
    ("GALAXY_RAY_TRACING_VOLUME", "ray_tracing_volume"), ("GALAXY_RAY_TRACING_DENOISER", "ray_tracing_denoiser"),
    ("GALAXY_RAY_TRACING_LANDING_SHADOW", "ray_tracing_landing_shadow"),
    ("GALAXY_RAY_TRACING_RECONSTRUCTION", "ray_tracing_reconstruction"),
    ("GALAXY_LOOK", "look"), ("GALAXY_RENDER_SCALE", "render_scale"), ("GALAXY_DLAA", "dlaa"), ("GALAXY_INTERNAL_HEIGHT", "internal_height"),
    ("GALAXY_INTERNAL_RESOLUTION", "internal_resolution"),
    ("GALAXY_PRESENT_MODE", "present_mode"), ("GALAXY_REFLEX", "reflex"), ("GALAXY_RT_PRESET", "rt_preset"),
    ("GALAXY_RT_SUN", "rt_sun"), ("GALAXY_RT_LIGHTS", "rt_lights"), ("GALAXY_RT_SKY", "rt_sky"),
    ("GALAXY_RT_REFLECTIONS", "rt_reflections"), ("GALAXY_RT_CLEAR", "rt_clear"), ("GALAXY_RT_VOLUMETRICS", "rt_volumetrics"),
    ("GALAXY_RT_DENOISER", "rt_denoiser"), ("GALAXY_RENDERER", "renderer"), ("GALAXY_HDR_PEAK", "hdr_peak"),
    ("GALAXY_HDR_BLACK", "hdr_black"),
]
# Each key of 2.0.0 and the key that holds its setting now (runtime/include/galaxy/ui/settings_keys.inc SETTING_OLD;
# harness_settings_test.py compares).
OLD = {
    "vsync_interval": "present_mode", "ray_tracing_enabled": "look", "enhanced_lighting": "look", "per_pixel_lighting": "look",
    "temporal_quality": "render_scale", "spatial_quality": "render_scale", "ray_tracing_quality": "rt_preset",
    "ray_tracing_custom": "rt_preset", "ray_tracing_sun": "rt_sun", "ray_tracing_lights": "rt_lights",
    "ray_tracing_gi": "rt_sky", "ray_tracing_reflections": "rt_reflections", "ray_tracing_clear": "rt_clear",
    "ray_tracing_volume": "rt_volumetrics", "ray_tracing_denoiser": "rt_denoiser", "ray_tracing_reconstruction": "rt_denoiser",
    "audio_sound_output": "audio_speakers", "internal_height": "internal_resolution", "far_scenery_governor": "draw_distance",
}
RUNTIME = [
    ("GALAXY_INPUT_MODE", "input_mode"), ("GALAXY_AUDIO_MASTER_GAIN", "audio_master_gain"),
    ("GALAXY_AUDIO_MUSIC_GAIN", "audio_music_gain"), ("GALAXY_AUDIO_EFFECTS_GAIN", "audio_sfx_gain"),
    ("GALAXY_AUDIO_SFX_GAIN", "audio_sfx_gain"), ("GALAXY_AUDIO_VOICE_GAIN", "audio_voice_gain"),
    ("GALAXY_AUDIO_AMBIENCE_GAIN", "audio_ambience_gain"), ("GALAXY_AUDIO_CUTSCENE_GAIN", "audio_cutscene_gain"),
    ("GALAXY_AUDIO_WIIMOTE_SPEAKER_GAIN", "audio_wiimote_speaker_gain"), ("GALAXY_TEXT_SPEED", "text_speed"),
    ("GALAXY_LANGUAGE", "language"), ("GALAXY_STORY_LANGUAGE", "story_language"),
    ("GALAXY_SHOW_FPS", "show_fps"), ("GALAXY_SCREENSHOT_KEY", "screenshot_key"), ("GALAXY_CO_STAR", "co_star"),
    ("GALAXY_DEVICE_MOTION", "device_motion_with_controller"),
    ("GALAXY_PHONE_GYRO_POINTER", "phone_gyro_pointer"), ("GALAXY_PHONE_GYRO_SENSITIVITY", "phone_gyro_sensitivity"),
    ("GALAXY_PHONE_INVERT_POINTER_X", "phone_invert_pointer_x"),
    ("GALAXY_PHONE_INVERT_POINTER_Y", "phone_invert_pointer_y"), ("GALAXY_PHONE_SHAKE", "phone_shake"),
    ("GALAXY_PHONE_TILT", "phone_tilt"),
    ("GALAXY_PHONE_SHAKE_SENSITIVITY", "phone_shake_sensitivity"),
    ("GALAXY_AUDIO_SPEAKERS", "audio_speakers"), ("GALAXY_BUTTON_ICONS", "button_icons"),
    ("GALAXY_MENU_TEXT_SIZE", "menu_text_size"), ("GALAXY_FOCUS_LOSS", "focus_loss"),
    ("GALAXY_DISCORD_STATUS", "discord_status"), ("GALAXY_CAPTURE_WHILE_HIDDEN", "capture_while_hidden"),
    ("GALAXY_AUDIO_HEADPHONES", "audio_headphones"), ("GALAXY_AUDIO_PROFILE", "audio_profile"),
    ("GALAXY_AUDIO_SPACE", "audio_space"), ("GALAXY_BATTERY_SIGN", "battery_sign"),
    ("GALAXY_CLEAR_POINTER", "clear_pointer"), ("GALAXY_COLOUR_FILTER", "colour_filter"),
    ("GALAXY_COLOUR_STRENGTH", "colour_strength"), ("GALAXY_COMET_BADGES", "comet_badges"),
    ("GALAXY_EARLY_SPIN", "early_spin"), ("GALAXY_HIGH_CONTRAST", "high_contrast"),
    ("GALAXY_HOLD_TO_SPIN", "hold_to_spin"), ("GALAXY_HUD_MARGIN", "hud_margin"),
    ("GALAXY_HUD_SCALE", "hud_scale"), ("GALAXY_HUD_SHAPE", "hud_shape"), ("GALAXY_MONO_AUDIO", "mono_audio"),
    ("GALAXY_REDUCE_MOTION", "reduce_motion"), ("GALAXY_SCREEN_SHAKE", "screen_shake"), ("GALAXY_SPEAKER_NAMES", "speaker_names"),
    ("GALAXY_SUBTITLE_BACKING", "subtitle_backing"), ("GALAXY_SUBTITLE_SCALE", "subtitle_scale"),
    ("GALAXY_TOGGLE_CROUCH", "toggle_crouch"),
]
FILES = {"config.ini": RENDER, "runtime_settings.ini": RUNTIME}
SIDECAR = ".run_settings.json"


def read_lines(path):
    return path.read_text(encoding="utf-8").splitlines() if path.exists() else []


def key_of(line):
    head, eq, _ = line.partition("=")
    return head.strip() if eq else None


def set_key(lines, key, line):
    """lines with every line of `key` replaced by `line` (removed when None); the old line, or None."""
    old = next((l for l in lines if key_of(l) == key), None)
    kept = [l for l in lines if key_of(l) != key]
    if line is not None:
        kept.append(line)
    return kept, old


def other_names(key, wanted):
    """The keys that say the same setting as `key` by its other name, without those the run itself sets."""
    others = {old for old, now in OLD.items() if now == key} | ({OLD[key]} if key in OLD else set())
    if key == "render_scale":
        others.add("internal_height")  # 2.0.0's one height for both; the internal resolution stays as the folder has it
    elif key == "internal_height":
        others.add("render_scale")  # an exact height, as 2.0.0 drew it
    return others - set(wanted)


def main():
    # A self-test that starts this tool as a child process runs it under the live-state guard (tools/gate/selftest_guard.py).
    # The test kit Nebula ships beside the game has no tools/gate.
    import pathlib as _pathlib
    import sys as _sys
    _gate = _pathlib.Path(__file__).resolve().parents[1] / "gate"
    if (_gate / "selftest_guard.py").is_file():
        _sys.path.insert(0, str(_gate))
        try:
            import selftest_guard
        finally:
            _sys.path.remove(str(_gate))
        selftest_guard.install_if_asked()
    folder = pathlib.Path(sys.argv[1])
    folder.mkdir(parents=True, exist_ok=True)
    values = {name: value for name, value in os.environ.items() if name.startswith("GALAXY_")}
    for assignment in sys.argv[2:]:
        name, eq, value = assignment.partition("=")
        if eq:
            values[name] = value
    sidecar = folder / SIDECAR
    before = json.loads(sidecar.read_text(encoding="utf-8")) if sidecar.exists() else {}
    record = {}
    for file, table in FILES.items():
        path = folder / file
        lines = read_lines(path)
        for key, old in before.get(file, {}).items():  # the last run's values out, the folder's own back
            lines, _ = set_key(lines, key, old)
        wanted = {}
        for name, key in table:
            if values.get(name):  # an empty value was an unset one
                wanted[key] = values[name]
        originals = {}
        for key, value in wanted.items():
            lines, old = set_key(lines, key, f"{key}={value}")
            originals[key] = old
        for key in sorted({other for key in wanted for other in other_names(key, wanted)}):
            lines, old = set_key(lines, key, None)
            if old is not None:
                originals[key] = old
        record[file] = originals
        if lines or path.exists():
            path.write_text("".join(l + "\n" for l in lines), encoding="utf-8")
    sidecar.write_text(json.dumps(record), encoding="utf-8")


if __name__ == "__main__":
    main()

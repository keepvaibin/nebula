// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Every setting of Nebula, declared once. The readers and writers of the files, the count of changes, Apply, Undo,
// settings_table.tsv and settings_transaction_tests.cpp are made from this list; a member of a settings struct that is
// neither here nor in a SETTING_EXEMPT line stops the build.
//
// SETTING_CONFIG(id, member, "key", codec, page, row, scope, "seen", "label", "offered")    config.ini, of ConfigFile
// SETTING_RUNTIME(the same)                                          runtime_settings.ini, of RuntimeSettings
// SETTING_TUNE(the same)                                             tune.<scheme>.<key>, of input::SchemeTuning
// SETTING_TOUCH, SETTING_UPDATE(the same)                            the phone's on-screen controls, the update check
// SETTING_OLD(store, "key", "now", "values", "what it loads as")     a key of 2.0.0 and the key it is read into now
// SETTING_LINE(store, "key", "type", "values", page, "seen", "label", "what")    a line of the file that is no one setting
// SETTING_EXEMPT(struct, member, "why")                              a member no file and no page holds
//
//   row      the menu row it belongs to: the settings of one row are one change
//   seen     Android, the game's own menu, macOS: y offered, n missing, s shown only, - not there
//   offered  when a page offers it
//
// A file that includes this defines the macros it wants; the others say nothing.

#ifndef SETTING_CONFIG
#define SETTING_CONFIG(...)
#endif
#ifndef SETTING_RUNTIME
#define SETTING_RUNTIME(...)
#endif
#ifndef SETTING_TUNE
#define SETTING_TUNE(...)
#endif
#ifndef SETTING_TOUCH
#define SETTING_TOUCH(...)
#endif
#ifndef SETTING_UPDATE
#define SETTING_UPDATE(...)
#endif
#ifndef SETTING_OLD
#define SETTING_OLD(...)
#endif
#ifndef SETTING_LINE
#define SETTING_LINE(...)
#endif
#ifndef SETTING_EXEMPT
#define SETTING_EXEMPT(...)
#endif

// ---- config.ini: the DISPLAY page
SETTING_CONFIG(DisplayMode, render.display_mode, "display_mode", DisplayModes(), Display, DisplayMode, Confirm, "-yy", "Display mode", "desktop; fullscreen (2) is read and opens borderless")
SETTING_CONFIG(Monitor, render.monitor, "monitor", FixedText(), Display, Monitor, Confirm, "-yy", "Monitor", "desktop, more than one display")
SETTING_CONFIG(WindowWidth, render.window_width, "window_width", WindowSize(), Display, Resolution, Confirm, "-yy", "Resolution", "desktop, windowed")
SETTING_CONFIG(WindowHeight, render.window_height, "window_height", WindowSize(), Display, Resolution, Confirm, "-yy", "Resolution", "desktop, windowed")
SETTING_CONFIG(Aspect, render.aspect_mode, "aspect", Aspects(), Display, Aspect, Now, "-yy", "Aspect ratio", "")
SETTING_CONFIG(PresentMode, render.chosen.present_mode, "present_mode", Named(kPresentModeNames), Display, PresentMode, Now, "-yy", "Vertical sync", "vsync on Apple's systems by default; immediate where the display's surface can show a picture before its refresh, fast where the renderer says so")
SETTING_CONFIG(Hdr, render.hdr, "hdr", Bool(), Display, Hdr, Now, "-yy", "HDR", "the display reports HDR")
SETTING_CONFIG(PaperWhite, render.paper_white, "paper_white", Whole(80u, 500u, 10u), Display, PaperWhite, Now, "-yy", "Paper white", "HDR on")
SETTING_CONFIG(HdrPeak, render.hdr_peak, "hdr_peak", HdrPeaks(), Display, HdrPeak, Now, "-y-", "Peak brightness", "HDR on (HDR calibration); 0 the display's report")
SETTING_CONFIG(HdrBlack, render.hdr_black, "hdr_black", Whole(0u, kHdrBlackSteps, 1u), Display, HdrBlack, Now, "-y-", "Black level", "HDR on (HDR calibration)")
SETTING_CONFIG(TenBitOutput, render.ten_bit_output, "ten_bit_output", Bool(), Display, TenBitOutput, Now, "-y-", "10-bit output", "Direct3D 12 and Vulkan; an SDR picture (Metal's is 10 bits always)")

// ---- config.ini: the GRAPHICS page
SETTING_CONFIG(Look, render.chosen.look, "look", Named(kLookNames), Graphics, Look, Now, "-yy", "Look", "enhanced with Direct3D 12, Vulkan and Metal; ray_traced where the device can trace (Direct3D 12 and Vulkan)")
SETTING_CONFIG(InternalResolution, render.internal_height, "internal_resolution", InternalHeights(), Graphics, InternalResolution, Now, "-yy", "Internal resolution", "the lines the scene is enlarged to, 0 the output's own; the row steps 0, 480 to 4320, and a file's 144, 240 and 360 stand")
SETTING_CONFIG(RenderScale, render.chosen.render_scale, "render_scale", Whole(kRenderScaleMin, kRenderScaleMax, 1u), Graphics, RenderScale, Now, "-yy", "Render scale", "above 100 without an upscaler only")
SETTING_CONFIG(Dlaa, render.chosen.dlaa, "dlaa", Bool(), Graphics, RenderScale, Now, "-y-", "DLAA", "DLSS at a render scale of 100; the DLSS mode row's first choice")
SETTING_CONFIG(Upscaler, render.chosen.upscaler, "upscaler", Upscalers(), Graphics, Upscaler, Now, "-yy", "Upscaling", "what the renderer and the device run; DLSS on NVIDIA RTX, MetalFX on Apple's systems, SGSR 2 with Vulkan and Metal and never ray traced")
SETTING_CONFIG(Sharpness, render.sharpness, "sharpness", Whole(0u, 100u, 10u), Graphics, Sharpness, Now, "-yy", "Sharpening (0-100)", "")
SETTING_CONFIG(DynamicResolution, render.dynamic_resolution, "dynamic_resolution", Bool(), Graphics, DynamicResolution, Now, "-y-", "Dynamic resolution", "the renderer offers it (dynamic_resolution_offered), upscaling off; the render scale is its upper limit")
SETTING_CONFIG(DrawDistance, render.draw_distance, "draw_distance", Named(kDrawDistanceNames), Graphics, DrawDistance, Now, "-y-", "Draw distance", "every renderer: original ends the scenery where the console did (not with ray tracing), auto thins far scenery under the GPU's budget, unrestricted draws all of it")
SETTING_CONFIG(HudResolution, render.hud_resolution, "hud_resolution", Named(kHudResolutionNames), Graphics, HudResolution, Now, "-y-", "HUD resolution", "display draws the 2D layer of play at the output's size, internal at the internal resolution")
SETTING_CONFIG(FrameGeneration, render.chosen.frame_generation, "frame_generation", FrameGenerations(), Graphics, Interpolation, Rebuild, "-yy", "Interpolation", "dlss on NVIDIA RTX with DLSS, fsr with FSR 3 or XeSS on a display of 119 Hz or more")
SETTING_CONFIG(MaxFps, render.max_fps, "max_fps", FrameRates(), Graphics, FrameRate, Now, "-yy", "Frame rate limit", "0 the display's rate, unlimited no cap (VSync off); without interpolation 30 or 60")
SETTING_CONFIG(Reflex, render.chosen.reflex, "reflex", Named(kReflexNames), Graphics, Reflex, Rebuild, "-y-", "Reflex", "NVIDIA, where the renderer offers it; on while DLSS frame generation runs")
SETTING_CONFIG(AntiAliasing, render.aa_mode, "aa", AntiAliasings(), Graphics, AntiAliasing, Now, "-yy", "Anti-aliasing", "no temporal upscaler")
SETTING_CONFIG(SmaaQuality, render.smaa_quality, "smaa_quality", Numbered(kSmaaQualityNames), Graphics, SmaaQuality, Now, "-yy", "Anti-aliasing quality", "aa smaa or auto")
SETTING_CONFIG(Msaa, render.msaa_samples, "msaa_samples", Set(1u, 2u, 4u, 8u), Graphics, Msaa, Now, "-yy", "MSAA", "the original look, no temporal upscaler")
SETTING_CONFIG(Anisotropy, render.anisotropic_filtering, "anisotropic_filtering", Set(1u, 2u, 4u, 8u, 16u), Graphics, Anisotropy, Now, "-yy", "Texture filtering", "")
SETTING_CONFIG(CurvedSurfaces, render.curved_surfaces, "curved_surfaces", Bool(), Graphics, CurvedSurfaces, Now, "-yy", "Curved surfaces", "the renderer offers it (curved_surfaces_offered)")
SETTING_CONFIG(AmbientOcclusion, render.ambient_occlusion, "ambient_occlusion", Bool(), Graphics, AmbientOcclusion, Now, "-yy", "Ambient occlusion", "not ray traced; one choice with ambient_occlusion_ssao")
SETTING_CONFIG(AmbientOcclusionSsao, render.ambient_occlusion_ssao, "ambient_occlusion_ssao", Bool(), Graphics, AmbientOcclusion, Now, "-yy", "Ambient occlusion", "not ray traced; one choice with ambient_occlusion")
SETTING_CONFIG(RtPreset, render.chosen.rt_preset, "rt_preset", Named(kRtPresetNames).unknown_as(kRtPresetUnknownAs).numbers_below(kRtNamedPresets), Graphics, RtPreset, Now, "-yn", "Ray tracing preset", "look ray_traced; 0-3 by name or number, custom by name: the six levels below; any other value reads as high")
SETTING_CONFIG(RtSun, render.chosen.rt_custom_levels[0], "rt_sun", Named(kRtLevelNames), Graphics, RtSun, Now, "-yn", "Sun shadows", "look ray_traced; Custom's level, kept while a named preset is chosen")
SETTING_CONFIG(RtLights, render.chosen.rt_custom_levels[1], "rt_lights", Named(kRtLevelNames), Graphics, RtLights, Now, "-yn", "Local and emissive lights", "look ray_traced; Custom's level, kept while a named preset is chosen")
SETTING_CONFIG(RtSky, render.chosen.rt_custom_levels[2], "rt_sky", Named(kRtLevelNames), Graphics, RtSky, Now, "-yn", "Sky and indirect lighting", "look ray_traced; Custom's level, kept while a named preset is chosen")
SETTING_CONFIG(RtReflections, render.chosen.rt_custom_levels[3], "rt_reflections", Named(kRtLevelNames), Graphics, RtReflections, Now, "-yn", "Reflections", "look ray_traced; Custom's level, kept while a named preset is chosen")
SETTING_CONFIG(RtClear, render.chosen.rt_custom_levels[4], "rt_clear", Named(kRtLevelNames), Graphics, RtClear, Now, "-yn", "Water, glass and crystals", "look ray_traced; Custom's level, kept while a named preset is chosen")
SETTING_CONFIG(RtVolumetrics, render.chosen.rt_custom_levels[5], "rt_volumetrics", Named(kRtLevelNames), Graphics, RtVolumetrics, Now, "-yn", "Volumetrics", "look ray_traced; Custom's level, kept while a named preset is chosen")
SETTING_CONFIG(RtDenoiser, render.chosen.rt_denoiser, "rt_denoiser", Named(kRtDenoiserNames), Graphics, RtDenoiser, Rebuild, "-y-", "Denoiser", "look ray_traced; ray_reconstruction with DLSS on NVIDIA RTX where its files are installed")
SETTING_CONFIG(RtLandingShadow, render.ray_tracing_landing_shadow, "ray_tracing_landing_shadow", Named(kRtLandingShadowNames), Graphics, RtLandingShadow, Now, "-y-", "Landing shadow", "look ray_traced; the tracer's mark under the player: off, only in the air, or always")
SETTING_CONFIG(Bloom, render.bloom, "bloom", Whole(0u, kMaxBloom, 10u), Graphics, Bloom, Now, "-yy", "Bloom", "")
SETTING_CONFIG(TexturePacks, render.texture_packs, "texture_packs", Bool(), Graphics, TexturePacks, Now, "-yy", "Texture packs", "one choice with texture_pack_preload")
SETTING_CONFIG(TexturePackPreload, render.texture_pack_preload, "texture_pack_preload", Bool(), Graphics, TexturePacks, Now, "-yy", "Texture packs", "one choice with texture_packs")
SETTING_CONFIG(TextureDump, render.texture_dump, "texture_dump", Bool(), Graphics, TextureDump, Now, "-yy", "Dump textures", "")

// ---- config.ini: read from the file and on no page
SETTING_CONFIG(TexturePackBudget, render.texture_pack_budget_mb, "texture_pack_budget_mb", Whole(64u, 65536u, 64u), None, None, Now, "---", "-", "")
SETTING_CONFIG(TextureLodBias, render.texture_lod_bias, "texture_lod_bias", Whole(0u, 8u, 1u), None, None, Now, "---", "-", "read by every renderer (Metal before macOS 26 and iOS 26: by the programs, the settings part only)")
SETTING_CONFIG(WideScene, render.wide_scene, "wide_scene", Bool(), None, None, Now, "---", "-", "")
SETTING_CONFIG(PostProcess, render.post_process, "post_process", Bool(), None, None, Now, "-s-", "-", "")
SETTING_CONFIG(OutputLines, output_lines, "output_lines", Whole(0u, 65535u, 1u), None, None, Now, "---", "-", "written by the game: the output's lines when it saved, which internal_height below is worked out from")

// ---- config.ini: the SYSTEM page, for the next start
SETTING_CONFIG(Gpu, start.gpu, "gpu", FixedText(), System, Gpu, NextStart, "-y-", "Graphics card", "more than one GPU; applies at the next start")
SETTING_CONFIG(Renderer, start.renderer, "renderer", Renderers(), System, Renderer, NextStart, "-y-", "Renderer", "Windows and Linux: the renderers the GPU runs; applies at the next start")

// The fields the renderers read follow from the choices above (render_config.h derive_engine_fields).
SETTING_EXEMPT(RenderConfig, vsync_interval, "from present_mode")
SETTING_EXEMPT(RenderConfig, per_pixel_lighting, "from look")
SETTING_EXEMPT(RenderConfig, enhanced_lighting, "from look")
SETTING_EXEMPT(RenderConfig, ray_tracing_enabled, "from look")
SETTING_EXEMPT(RenderConfig, ray_tracing_quality, "from rt_preset (Custom: the nearest named one)")
SETTING_EXEMPT(RenderConfig, ray_tracing_custom, "from rt_preset")
SETTING_EXEMPT(RenderConfig, ray_tracing_levels[0], "from rt_preset and rt_sun")
SETTING_EXEMPT(RenderConfig, ray_tracing_levels[1], "from rt_preset and rt_lights")
SETTING_EXEMPT(RenderConfig, ray_tracing_levels[2], "from rt_preset and rt_sky")
SETTING_EXEMPT(RenderConfig, ray_tracing_levels[3], "from rt_preset and rt_reflections")
SETTING_EXEMPT(RenderConfig, ray_tracing_levels[4], "from rt_preset and rt_clear")
SETTING_EXEMPT(RenderConfig, ray_tracing_levels[5], "from rt_preset and rt_volumetrics")
SETTING_EXEMPT(RenderConfig, ray_tracing_denoiser, "from rt_denoiser")
SETTING_EXEMPT(RenderConfig, upscaler, "from upscaler")
SETTING_EXEMPT(RenderConfig, frame_generation, "from frame_generation")
SETTING_EXEMPT(RenderConfig, temporal_quality, "from render_scale and upscaler")
SETTING_EXEMPT(RenderConfig, spatial_quality, "from render_scale and upscaler")
SETTING_EXEMPT(RenderConfig, gpu, "the card this session runs on; the file's is StartChoices::gpu")
SETTING_EXEMPT(RenderConfig, renderer, "the renderer this session runs; the file's is StartChoices::renderer")

// The keys of 2.0.0 whose settings are the ones above now. Read from a file that has no new key for them, or whose new key
// says something else (an older Nebula changed them since). Written for one release, so that going back works; the last
// three are only read.
SETTING_OLD(Config, "far_scenery_governor", "draw_distance", "0|1", "1: draw_distance auto, 0: unrestricted; written back as 0 for unrestricted")
SETTING_OLD(Config, "vsync_interval", "present_mode", "0|1|2", "present_mode immediate, vsync, half")
SETTING_OLD(Config, "ray_tracing_enabled", "look", "0|1", "look ray_traced")
SETTING_OLD(Config, "enhanced_lighting", "look", "0|1", "look enhanced")
SETTING_OLD(Config, "per_pixel_lighting", "look", "0|1", "look enhanced")
SETTING_OLD(Config, "temporal_quality", "render_scale", "native|quality|balanced|performance|ultra_performance|ultra_quality", "render_scale 100, 67, 58, 50, 33, 77 with a temporal upscaler")
SETTING_OLD(Config, "spatial_quality", "render_scale", "manual|quality|balanced|performance|ultra_performance|ultra_quality", "render_scale 100, 67, 58, 50, 33, 77 with FSR 1")
SETTING_OLD(Config, "internal_height", "internal_resolution", "0|144|240|360|480|720|1080|1440|2160", "upscaling off: the lines 2.0.0 draws at; read from a file with no internal_resolution, where it is the render scale's lines (output_lines) or an exact height at render_scale 100")
SETTING_OLD(Config, "ray_tracing_quality", "rt_preset", "low|medium|high|ultra", "rt_preset")
SETTING_OLD(Config, "ray_tracing_custom", "rt_preset", "0|1", "1: rt_preset custom, with the six levels below each as it is")
SETTING_OLD(Config, "ray_tracing_sun", "rt_sun", "off|low|medium|high|ultra", "with ray_tracing_custom 1; a missing one high")
SETTING_OLD(Config, "ray_tracing_lights", "rt_lights", "off|low|medium|high|ultra", "with ray_tracing_custom 1; a missing one high")
SETTING_OLD(Config, "ray_tracing_gi", "rt_sky", "off|low|medium|high|ultra", "with ray_tracing_custom 1; a missing one high")
SETTING_OLD(Config, "ray_tracing_reflections", "rt_reflections", "off|low|medium|high|ultra", "with ray_tracing_custom 1; a missing one high")
SETTING_OLD(Config, "ray_tracing_clear", "rt_clear", "off|low|medium|high|ultra", "with ray_tracing_custom 1; a missing one high")
SETTING_OLD(Config, "ray_tracing_volume", "rt_volumetrics", "off|low|medium|high|ultra", "with ray_tracing_custom 1; a missing one high")
SETTING_OLD(Config, "ray_tracing_denoiser", "rt_denoiser", "auto|dlss|built-in", "rt_denoiser auto, ray_reconstruction, built_in; the removed fourth one loads as auto")
SETTING_OLD(Config, "ray_tracing_reconstruction", "rt_denoiser", "auto|on|off", "rt_denoiser, from before ray_tracing_denoiser")
SETTING_OLD(Config, "hud_output_resolution", "-", "0|1", "nothing")
SETTING_OLD(Config, "hud_internal_resolution", "-", "0|1", "nothing")

// ---- runtime_settings.ini
SETTING_RUNTIME(InputMode, input_mode, "input_mode", InputModes(), Controls, InputMode, Confirm, "-yy", "Input", "real_wiimote, wiimote_motion where a Wii Remote can connect; phone on Android")
SETTING_RUNTIME(CoStar, co_star, "co_star", Bool(), Controls, CoStar, Now, "-y-", "Co-Star", "Windows' host and the SDL host (Linux, Android, macOS, iOS)")
SETTING_RUNTIME(DeviceMotion, device_motion, "device_motion_with_controller", Named(kDeviceMotionNames), Controls, DeviceMotion, Now, "-y-", "Use device motion with controller", "Android; a controller")
SETTING_RUNTIME(PhoneGyroPointer, phone_gyro_pointer, "phone_gyro_pointer", Bool(), Controls, PhonePointer, Now, "-y-", "Gyro pointer", "Android playing by touch; a gyroscope")
SETTING_RUNTIME(PhoneGyroSensitivity, phone_gyro_sensitivity, "phone_gyro_sensitivity", Number(0.2f, 5.0f, 0.1f), Controls, PhoneGyroSensitivity, Now, "-y-", "Gyro sensitivity", "Android playing by touch; the gyro pointer on")
SETTING_RUNTIME(PhoneInvertPointerX, phone_invert_pointer_x, "phone_invert_pointer_x", Bool(), Controls, PhoneInvertX, Now, "-y-", "Invert pointer left/right", "Android playing by touch; the gyro pointer on")
SETTING_RUNTIME(PhoneInvertPointerY, phone_invert_pointer_y, "phone_invert_pointer_y", Bool(), Controls, PhoneInvertY, Now, "-y-", "Invert pointer up/down", "Android playing by touch; the gyro pointer on")
SETTING_RUNTIME(PhoneTilt, phone_tilt, "phone_tilt", Bool(), Controls, PhoneTilt, Now, "-y-", "Tilt steering", "Android playing by touch; an accelerometer")
SETTING_RUNTIME(PhoneShake, phone_shake, "phone_shake", Bool(), Controls, PhoneShake, Now, "-y-", "Motion shake", "Android playing by touch; an accelerometer")
SETTING_RUNTIME(PhoneShakeSensitivity, phone_shake_sensitivity, "phone_shake_sensitivity", Whole(1u, 5u, 1u), Controls, PhoneShakeSensitivity, Now, "-y-", "Shake sensitivity", "Android playing by touch; an accelerometer")
SETTING_RUNTIME(AudioMaster, audio.master, "audio_master_gain", Gain(), Audio, AudioMaster, Now, "-yy", "Master", "the engine accepts up to 4 in a file")
SETTING_RUNTIME(AudioMusic, audio.music, "audio_music_gain", Gain(), Audio, AudioMusic, Now, "-yy", "Music", "")
SETTING_RUNTIME(AudioSfx, audio.sfx, "audio_sfx_gain", Gain(), Audio, AudioSfx, Now, "-yy", "Sound effects", "")
SETTING_RUNTIME(AudioVoice, audio.voice, "audio_voice_gain", Gain(), Audio, AudioVoice, Now, "-yy", "Voices", "")
SETTING_RUNTIME(AudioAmbience, audio.ambience, "audio_ambience_gain", Gain(), Audio, AudioAmbience, Now, "-yy", "Ambience", "")
SETTING_RUNTIME(AudioCutscene, audio.cutscene, "audio_cutscene_gain", Gain(), Audio, AudioCutscene, Now, "-yy", "Cutscenes", "")
SETTING_RUNTIME(AudioWiimoteSpeaker, audio.wiimote_speaker, "audio_wiimote_speaker_gain", Gain(), Audio, AudioWiimoteSpeaker, Now, "-yy", "Wiimote sounds", "")
SETTING_RUNTIME(AudioSpeakers, audio.speakers, "audio_speakers", Named(kSpeakerNames), Audio, AudioSpeakers, Now, "-yy", "Speakers", "the layouts the device has speakers for")
SETTING_RUNTIME(AudioProfile, audio.profile, "audio_profile", Named(kSoundProfileNames), Audio, AudioProfile, Now, "-yy", "Sound", "")
SETTING_RUNTIME(AudioSpace, audio.space, "audio_space", Named(kSoundSpaceNames), Audio, AudioSpace, Now, "-yy", "Reverb", "with audio_profile native")
SETTING_RUNTIME(AudioHeadphones, audio.headphones, "audio_headphones", Bool(), Audio, AudioHeadphones, Now, "-yy", "Headphones", "with audio_profile native, on two channels")
SETTING_OLD(Runtime, "audio_sound_output", "audio_speakers", "mono|stereo|surround", "audio_speakers mono, auto, encoded; from before audio_speakers, never written")
SETTING_RUNTIME(TextSpeed, text_speed, "text_speed", StrictWhole(1u, 4u, 1u), General, TextSpeed, Now, "-yy", "Text speed", "")
SETTING_RUNTIME(Language, language, "language", Languages(), General, Language, Restart, "-yy", "Language", "Nebula's 14 languages with any disc; english, french and spanish alone are the system region's")
SETTING_RUNTIME(StoryLanguage, story_language, "story_language", StoryLanguages(), General, StoryLanguage, Restart, "-yn", "Story language", "the languages the game's data holds; auto the one that fits language")
SETTING_RUNTIME(ButtonIcons, button_icons, "button_icons", Named(kButtonIconNames, Alias{"wii", 1u}), General, ButtonIcons, Now, "-yy", "Button icons", "")
SETTING_RUNTIME(MenuTextSize, menu_text_size, "menu_text_size", AutoWhole(70u, 200u, 10u), General, MenuTextSize, Now, "-yy", "Menu text size", "0 automatic, else 70..200")
SETTING_RUNTIME(FocusLoss, focus_loss, "focus_loss", Named(kFocusLossNames), General, FocusLoss, Now, "-yy", "On losing focus", "desktop")
SETTING_RUNTIME(ShowFps, show_fps, "show_fps", Named(kShowFpsNames), General, ShowFps, Now, "-yy", "Show FPS", "")
SETTING_RUNTIME(ScreenshotKey, screenshot_key, "screenshot_key", ScreenshotKeys(), General, ScreenshotKey, Now, "-yy", "Screenshot key", "desktop")
SETTING_RUNTIME(DiscordStatus, discord_status, "discord_status", Bool(), General, DiscordStatus, Now, "-yy", "Discord status", "desktop")
SETTING_RUNTIME(CaptureWhileHidden, capture_while_hidden, "capture_while_hidden", Bool(), System, CaptureWhileHidden, Now, "-y-", "Capture while hidden", "a mod may read the picture or the microphone while the window is minimised")
SETTING_RUNTIME(HudShape, hud.shape, "hud_shape", Named(kHudShapeNames), Display, HudShape, Now, "-yy", "HUD shape", "")
SETTING_RUNTIME(HudScale, hud.scale, "hud_scale", Whole(70u, 160u, 10u), Display, HudScale, Now, "-yy", "HUD size", "")
SETTING_RUNTIME(HudMargin, hud.margin, "hud_margin", Whole(0u, 15u, 1u), Display, HudMargin, Now, "-yy", "HUD margin", "")
SETTING_RUNTIME(BatterySign, hud.battery, "battery_sign", Named(kBatterySignNames), Display, BatterySign, Now, "-yy", "Controller battery", "a controller that reports its battery")
SETTING_RUNTIME(NoCutsceneLetterbox, access.no_cutscene_letterbox, "no_cutscene_letterbox", Bool(), Display, NoCutsceneLetterbox, Now, "-yy", "Cutscene letterbox", "")
SETTING_RUNTIME(ColourFilter, access.colour_filter, "colour_filter", Named(kColourFilterNames), Accessibility, ColourFilter, Now, "-yy", "Colour filter", "")
SETTING_RUNTIME(ColourStrength, access.colour_strength, "colour_strength", Whole(0u, 100u, 10u), Accessibility, ColourStrength, Now, "-yy", "Filter strength", "a colour filter on")
SETTING_RUNTIME(CometBadges, access.comet_badges, "comet_badges", Bool(), Accessibility, CometBadges, Now, "-yy", "Comet shapes", "")
SETTING_RUNTIME(ClearPointer, access.clear_pointer, "clear_pointer", Bool(), Accessibility, ClearPointer, Now, "-yy", "High-contrast pointer", "")
SETTING_RUNTIME(ScreenShake, access.screen_shake, "screen_shake", Whole(0u, 100u, 10u), Accessibility, ScreenShake, Now, "-yy", "Screen shake", "")
SETTING_RUNTIME(ReduceMotion, access.reduce_motion, "reduce_motion", Bool(), Accessibility, ReduceMotion, Now, "-yy", "Reduce motion", "")
SETTING_RUNTIME(HighContrast, access.high_contrast, "high_contrast", Bool(), Accessibility, HighContrast, Now, "-yy", "High contrast", "")
SETTING_RUNTIME(SubtitleScale, access.subtitle_scale, "subtitle_scale", Whole(80u, 180u, 10u), Accessibility, SubtitleScale, Now, "-yy", "Dialogue size", "")
SETTING_RUNTIME(SubtitleBacking, access.subtitle_backing, "subtitle_backing", Whole(0u, 100u, 10u), Accessibility, SubtitleBacking, Now, "-yy", "Dialogue background", "")
SETTING_RUNTIME(SpeakerNames, access.speaker_names, "speaker_names", Bool(), Accessibility, SpeakerNames, Now, "-yy", "Speaker names", "")
SETTING_RUNTIME(ToggleCrouch, access.toggle_crouch, "toggle_crouch", Bool(), Accessibility, ToggleCrouch, Now, "-yy", "Crouch", "")
SETTING_RUNTIME(HoldToSpin, access.hold_to_spin, "hold_to_spin", Bool(), Accessibility, HoldToSpin, Now, "-yy", "Spin while held", "")
SETTING_RUNTIME(EarlySpin, access.early_spin, "early_spin", Bool(), Accessibility, EarlySpin, Now, "-yy", "Spin help", "")
SETTING_RUNTIME(AssistMode, access.assist_mode, "assist_mode", Bool(), Accessibility, AssistMode, Now, "-yy", "Assist mode", "")
SETTING_RUNTIME(MonoAudio, access.mono_audio, "mono_audio", Bool(), Accessibility, MonoAudio, Now, "-yy", "Mono sound", "")

// Written by the game for itself: which defaults the bindings below were saved over.
SETTING_LINE(Runtime, "controls_version", "state", "-", None, "---", "-", "the layout of the default bindings when the file was saved")

// ---- runtime_settings.ini, one for each control scheme (input_bindings.h SchemeTuning; input_bindings.cpp reads and
// writes the lines). Every binding has its own bind.<scheme>.<input> line the same way.
SETTING_TUNE(StickDeadzone, stick_deadzone, "stick_deadzone", Number(0.0f, 0.5f, 0.02f, 0.0f, 0.9f), Controls, StickDeadzone, Now, "-yy", "Stick deadzone %", "a controller")
SETTING_TUNE(PointerDeadzone, pointer_deadzone, "pointer_deadzone", Number(0.0f, 0.5f, 0.02f, 0.0f, 0.9f), Controls, PointerDeadzone, Now, "-yy", "Pointer stick deadzone %", "a controller")
SETTING_TUNE(StickOuter, stick_outer, "stick_outer", Number(0.5f, 1.0f, 0.02f), Controls, StickOuter, Now, "-yy", "Stick outer deadzone %", "a controller")
SETTING_TUNE(StickCurve, stick_curve, "stick_curve", Number(1.0f, 3.0f, 0.1f), Controls, StickCurve, Now, "-yy", "Stick response curve", "a controller")
SETTING_TUNE(TriggerThreshold, trigger_threshold, "trigger_threshold", Number(0.05f, 0.95f, 0.05f), Controls, TriggerThreshold, Now, "-yy", "Trigger threshold %", "a controller")
SETTING_TUNE(PointerSpeed, pointer_speed, "pointer_speed", Number(0.2f, 6.0f, 0.2f, 0.1f, 10.0f), Controls, PointerSpeed, Now, "-yy", "Pointer speed", "")
SETTING_TUNE(InvertPointerY, invert_pointer_y, "invert_pointer_y", Bool(), Controls, InvertPointerY, Now, "-yy", "Invert pointer Y", "")
SETTING_TUNE(MouseShake, mouse_shake, "mouse_shake", Named(kMouseShakeNames), Controls, MouseShake, Now, "-yy", "Mouse shake", "keyboard and mouse; a pen too")
SETTING_TUNE(GyroPointer, gyro_pointer, "gyro_pointer", Bool(), Controls, Pointer, Now, "-yy", "Gyro pointer (right stick: camera)", "the pad has a gyroscope; one choice with touch_pointer")
SETTING_TUNE(GyroSensitivity, gyro_sensitivity, "gyro_sensitivity", Number(0.2f, 5.0f, 0.1f), Controls, GyroSensitivity, Now, "-yy", "Gyro sensitivity", "the pad has a gyroscope, or the device lends its own")
SETTING_TUNE(StandInPointer, stand_in_pointer, "device_pointer", Bool(), Controls, Pointer, Now, "-y-", "Gyro pointer by the device", "Android; the device stands in for the pad's sensors")
SETTING_TUNE(StandInShake, stand_in_shake, "device_motion", Named(kMotionShakeNames), Controls, MotionShake, Now, "-y-", "Motion by the device", "Android; the device stands in for the pad's sensors")
SETTING_TUNE(TouchPointer, touch_pointer, "touch_pointer", Bool(), Controls, Pointer, Now, "-yy", "Touchpad pointer", "the pad has a touchpad; one choice with gyro_pointer")
SETTING_TUNE(TouchSensitivity, touch_sensitivity, "touch_sensitivity", Number(0.2f, 5.0f, 0.1f), Controls, TouchSensitivity, Now, "-yy", "Touchpad sensitivity", "the pad has a touchpad")
SETTING_TUNE(PointerHideSeconds, pointer_hide_seconds, "pointer_hide_seconds", Number(0.0f, 30.0f, 1.0f, 0.0f, 60.0f), Controls, PointerHide, Now, "-yy", "Hide idle pointer (s)", "a controller")
SETTING_TUNE(PointerHideRadius, pointer_hide_radius, "pointer_hide_radius", Number(0.0f, 0.5f, 0.01f), None, None, Now, "---", "-", "a controller")
SETTING_TUNE(MotionShake, motion_shake, "motion", Named(kMotionShakeNames), Controls, MotionShake, Now, "-yy", "Motion", "the pad has motion sensors")
SETTING_TUNE(ShakeSensitivity, shake_sensitivity, "shake_sensitivity", Whole(1u, 5u, 1u), Controls, ShakeSensitivity, Now, "-yy", "Shake sensitivity", "the pad has motion sensors")
SETTING_TUNE(Vibration, vibration, "vibration", Bool(), Controls, Vibration, Now, "-yy", "Vibration", "the pad vibrates")
SETTING_TUNE(VibrationStrength, rumble, "rumble", Whole(10u, 100u, 10u), Controls, VibrationStrength, Now, "-yy", "Vibration strength", "the pad vibrates")

SETTING_LINE(Runtime, "bind.*.*", "text", "-", Controls, "-yy", "Bound to", "one line for each input of each scheme, and for each mod action the player changed")

// ---- The phone's on-screen controls (the host keeps them) and the update check (its own file).
SETTING_TOUCH(TouchSize, size, "size", AutoWhole(40u, 200u, 10u), Controls, TouchSize, Now, "-y-", "On-screen controls size", "Android; 0 automatic")
SETTING_TOUCH(TouchOpacity, opacity, "opacity", Whole(20u, 100u, 10u), Controls, TouchOpacity, Now, "-y-", "On-screen controls opacity", "Android")
SETTING_TOUCH(TouchVibration, vibration, "haptics", Bool(), Controls, TouchVibration, Now, "-y-", "On-screen controls vibration", "Android")
SETTING_UPDATE(CheckAtStart, check_at_start, "enabled", Bool(), System, CheckAtStart, Now, "-y-", "Check at start", "a release build")

#undef SETTING_CONFIG
#undef SETTING_RUNTIME
#undef SETTING_TUNE
#undef SETTING_TOUCH
#undef SETTING_UPDATE
#undef SETTING_OLD
#undef SETTING_LINE
#undef SETTING_EXEMPT

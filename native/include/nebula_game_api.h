/* The game module's interface to Nebula's host: plain C, so the game module
   (built against the game's own C++ library) and the host (the host's C++ library) share nothing else. The host fills
   NebulaHostServices and calls nebula_game_attach, then runs the game on its game thread with nebula_game_run. Game code
   runs on that thread only, but for nebula_game_sound_frame (the host's audio clock) and nebula_game_mii_valid (any
   thread, pure). */
#ifndef NEBULA_GAME_API_H
#define NEBULA_GAME_API_H

#include <stddef.h>
#include <stdint.h>
#include "nebula_frame_list.h"

struct NebulaModelRowSource; /* nebula_model.h */

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#if defined(NEBULA_GAME_MODULE)
#define NEBULA_GAME_API __declspec(dllexport)
#else
#define NEBULA_GAME_API __declspec(dllimport)
#endif
#else
#define NEBULA_GAME_API __attribute__((visibility("default")))
#endif

#define NEBULA_GAME_API_VERSION 193u

/* The game's fixed step: nebula_game_run's loop runs this many steps a second (frame_wait paces them), whatever the
   display's rate; the host presents each or interpolates between them. */
#define NEBULA_STEPS_PER_SECOND 60

/* Viewports, scissors, clears, target sizes and picture points count this many units across a frame on each axis. */
#define NEBULA_FRAME_UNITS 65536.0f

/* The height the game's 2D coordinates, effects and mip chains were authored for: the frame's height over it scales an
   effect's reach and a texture's mip bias. The one definition (the game's NebulaFrameClock and the renderer use it). */
#define NEBULA_AUTHORED_LINES 456

/* A colour word, R << 24 | G << 16 | B << 8 | A. */
#define NEBULA_RGBA(r, g, b, a) (((uint32_t)(r) << 24) | ((uint32_t)(g) << 16) | ((uint32_t)(b) << 8) | (uint32_t)(a))

/* Audio (the host's mixer): the game's voices mix at the output device's rate, one tick's worth per voices_mix call
   (the clock's rate, NEBULA_AUDIO_START). A voice plays one source (PCM16 or an oscillator) through
   its filters into mix buses or the surround panner; the game writes its settings, the mixer advances its playback.
   Volumes are gains (a send of 0.5 adds half the voice to its bus; voices_mix's gain scales the output). */
enum {
    NEBULA_AUDIO_BUS_NONE = 0,
    NEBULA_AUDIO_BUS_LEFT,
    NEBULA_AUDIO_BUS_RIGHT,
    NEBULA_AUDIO_BUS_EFFECT0, /* the inputs of the four effect lines */
    NEBULA_AUDIO_BUS_EFFECT1,
    NEBULA_AUDIO_BUS_EFFECT2,
    NEBULA_AUDIO_BUS_EFFECT3,
    NEBULA_AUDIO_BUS_SURROUND_RIGHT, /* two channels: matrix-encoded into left and right one subframe later; speakers of
                                        their own: the rear right (speaker_law.h) */
    NEBULA_AUDIO_BUS_SURROUND_LEFT,
    NEBULA_AUDIO_BUS_RIGHT_INVERTED, /* two channels: subtracted from the right; speakers of their own: added to it */
    NEBULA_AUDIO_BUS_DISCARD,
    NEBULA_AUDIO_BUS_CENTER, /* two channels: both sides at -3 dB; its own speaker where there is one */
    NEBULA_AUDIO_BUSES
};

/* What plays a voice (NebulaVoice.panner): its sends, the surround panner (pan, rear, panner_send, panner_volume), or
   its sends on two channels and the panner where the output has speakers of their own (a note whose sends carry a rear
   amount: the panner's constant-power law places it there, speaker_law.h). */
enum {
    NEBULA_VOICE_SENDS = 0,
    NEBULA_VOICE_PANNER = 1,
    NEBULA_VOICE_PLACED = 2,
};

/* A voice's source (NebulaVoice.format). Wave data is PCM16 in host order (the importer decodes the disc's forms). */
enum {
    NEBULA_AUDIO_SILENT = 0,
    NEBULA_AUDIO_PCM16,
    NEBULA_AUDIO_OSCILLATOR, /* waveform `oscillator`, no wave data */
};

/* Oscillator waveforms (NebulaVoice.oscillator); NebulaVoice.rate is its frequency in Hz. */
enum {
    NEBULA_AUDIO_SQUARE = 0,
    NEBULA_AUDIO_SAWTOOTH = 1,
    NEBULA_AUDIO_SQUARE_FM = 2, /* the square, its rate modulated by the surround-right bus (which it consumes) */
    NEBULA_AUDIO_PULSE25 = 3,   /* 25 % duty */
    NEBULA_AUDIO_TRIANGLE = 4,
    NEBULA_AUDIO_CONSTANT = 6,  /* the value `rate` */
    NEBULA_AUDIO_SINE = 7,
    NEBULA_AUDIO_SINE_PM = 10,
    NEBULA_AUDIO_NOISE_A = 11,
    NEBULA_AUDIO_NOISE_B = 12,
};

/* The volume settings a voice can follow (NebulaVoice.category). */
enum {
    NEBULA_SOUND_MUSIC = 0,
    NEBULA_SOUND_VOICE = 1,
    NEBULA_SOUND_EFFECT = 2,
    NEBULA_SOUND_AMBIENCE = 3,
    NEBULA_SOUND_CUTSCENE = 4,
};

typedef struct NebulaAudioSend {
    uint32_t bus;   /* NEBULA_AUDIO_BUS_* */
    float target;   /* gain reached over the next subframe */
    float current;  /* gain now (the mixer's) */
} NebulaAudioSend;

typedef struct NebulaVoice {
    uint16_t active;         /* the game plays it */
    uint16_t finished;       /* the mixer's: the source ended, or a forced stop faded out */
    uint16_t starting;       /* set at play start: the next mix starts the source over (the mixer clears it) */
    uint16_t paused;         /* holds its last output */
    uint16_t forced_stop;    /* every volume halves each subframe; finished once all are zero */
    float rate;              /* source samples played a second */
    uint16_t format;         /* NEBULA_AUDIO_SILENT..OSCILLATOR */
    uint16_t oscillator;     /* NEBULA_AUDIO_SQUARE.. */
    const uint8_t* wave;     /* the source's first byte */
    const uint8_t* wave_end; /* the end of its bytes */
    uint32_t restart;        /* the sample it starts at */
    uint32_t loop_start;     /* samples */
    uint32_t end;            /* samples: the end, or the loop's end when loop is set */
    uint16_t loop;           /* nonzero: plays on from loop_start after end */
    /* The position, advanced by the mixer each subframe (the stream player reads and moves it): */
    uint32_t address;        /* the next sample, in bytes from wave */
    uint32_t left;           /* samples before end */
    uint8_t fir_taps;        /* 0: no FIR (coefficients past the eighth are zero) */
    uint8_t iir_on;
    /* FIR: y[n] = sum fir[k] x[n - taps + k], k < taps; IIR: y[n] = iir[0] x[n] + iir[1] x[n-1] + iir[2] y[n-1] +
       iir[3] y[n-2]; designed for 32 kHz (the mixer keeps their responses at its own rate). */
    float fir[8];
    float iir[4];
    NebulaAudioSend sends[6];
    uint16_t panner;         /* NEBULA_VOICE_*: what plays the voice */
    float pan;               /* 0 left .. 1 right */
    float rear;              /* 0 front .. 1 rear */
    float panner_send;       /* effect send */
    float panner_volume;     /* gain now (the mixer's) */
    float panner_target;     /* gain reached over the next subframe */
    uint8_t category;        /* NEBULA_SOUND_*: the volume setting it follows */
    uint8_t named;           /* the game knows the sound playing it (else its source's format chose the category) */
    uint8_t has_place;       /* the sound comes from `place`; panner is then PANNER or PLACED with the same sound's pan and rear */
    uint8_t reserved_place;
    /* Where the sound is from the listener, in metres: to the right, up, behind. */
    float place[3];
    float occlusion;         /* 0: nothing between them .. 1: wholly behind something */
} NebulaVoice;

/* One of the four effect lines: a delay of `subframes` subframes fed by its input bus, an 8-tap FIR over the delayed
   signal (fir[k] at 8 - k samples of 32 kHz back) applied before (filter bit 0) or after (bit 1) its sends to `bus_a`
   and `bus_b`; the delayed signal (filtered when a bit is set) goes back into the delay with the input. `generation`
   changes when the game starts the line over (its delay then starts silent). filter 0: the line is off. */
typedef struct NebulaEffectLine {
    uint16_t filter;
    uint16_t subframes;
    uint16_t bus_a;
    uint16_t bus_b;
    float volume_a;
    float volume_b;
    float fir[8];
    uint32_t generation;
} NebulaEffectLine;

/* The stencil a pass tests and changes: every pixel it reaches (always), only where the value is zero, or only where it is
   not. The operation runs where the test and the depth test pass; add and take stop at the ends. Volume: one draw of a
   closed shape, no face culled: back faces add and front faces take, both wrapping past the ends (the faces of its two
   saturating passes: add with front faces culled, take with back faces culled). Where the camera is outside every
   shape and at most 15 overlap a pixel the count is theirs in any order of faces (FRAME-MODEL 2.12, P-143). A volume's
   material tests the depth GEQUAL (MR::initShadowVolumeMaterial): its faces pass behind the surface, so the count is of
   the faces behind it (Carmack's reverse), right with the camera inside a shape too. Volume clamped: the same, the
   shape's depth clamped at the near and far planes instead of clipped, so a back face past the far plane still counts
   and a shape reaching past it keeps its count. The count is
   four bits: the stencil's other four are the renderer's (the fade of its own far scenery, G10.15). */
enum {
    NEBULA_STENCIL_OFF = 0,
    NEBULA_STENCIL_ALWAYS,
    NEBULA_STENCIL_IF_ZERO,
    NEBULA_STENCIL_IF_SET,
};
enum {
    NEBULA_STENCIL_KEEP = 0,
    NEBULA_STENCIL_ADD,
    NEBULA_STENCIL_TAKE,
    NEBULA_STENCIL_ZERO,
    NEBULA_STENCIL_VOLUME,
    NEBULA_STENCIL_VOLUME_CLAMPED,
};
/* A light: colour, angle and distance terms, position and direction in view space. */
typedef struct NebulaLight {
    uint8_t color[4];
    float angle[3];
    float distance[3];
    float position[3];
    float direction[3];
} NebulaLight;

/* An image: its identity (the game's address of its bytes), format (the image file's format number), size, mipmap levels
   and its bytes (`size` of them, in the format's layout). */
typedef struct NebulaTextureImage {
    const void* bytes;
    uint32_t size;
    uint32_t width, height;
    uint8_t format;
    uint32_t levels;
} NebulaTextureImage;

/* A written shader (runtime/src/render/materials/<name>.hlsl). */
typedef enum NebulaShaderId {
    NEBULA_SHADER_NONE = 0,
    NEBULA_SHADER_WHIRLPOOL = 1, /* WhirlPool: the swirl over the warped screen behind */
    NEBULA_SHADER_OCEAN_BOWL = 2, /* OceanBowl: Beach Bowl's sea over the warped screen behind */
    NEBULA_SHADER_SCREEN_BLUR = 3, /* ScreenBlurEffect: the blurred scene where its depth lies beyond a threshold */
    NEBULA_SHADER_FLAT_COLOR = 4,  /* a flat colour (constants: rgba) */
    NEBULA_SHADER_RETIRED_5 = 5,   /* none (ClipFieldFillDraw's alpha-mask fill until R8.1); an id is never given again */
    NEBULA_SHADER_BIG_BUBBLE = 6,  /* BigBubbleDrawer: the rainbow bubble over its environment map */
    NEBULA_SHADER_WHIRLPOOL_ACCELERATOR = 7, /* WhirlPoolAccelerator: two colours mixed by the stream's texture */
    NEBULA_SHADER_SPIN_DRIVER_PATH = 8,      /* SpinDriverPathDrawer: a launch star path's colour under its mask */
    NEBULA_SHADER_SPIDER_THREAD = 9,         /* SpiderThread: the web's thread warped by its indirect texture */
    NEBULA_SHADER_TEX_MODULATE = 10,         /* a texture times the vertex colour, its alpha times a constant */
    NEBULA_SHADER_WATER_PLANT = 11,          /* WaterPlant: the plant texture, alpha-tested, in the water's fog */
    NEBULA_SHADER_OCEAN_RING_PIPE_INSIDE = 12, /* OceanRingPipeInside: the pipe's inside, warped by its own texture */
    NEBULA_SHADER_OCEAN_SPHERE = 13,         /* OceanSphere: the water sphere's surface */
    NEBULA_SHADER_OCEAN_SPHERE_ENV = 14,     /* OceanSphere: its inside seen from without (environment map) */
    NEBULA_SHADER_OCEAN_RING = 15,           /* OceanRingDrawer: the ring's water over the warped screen behind */
    NEBULA_SHADER_OCEAN_RING_BLOOM = 16,     /* OceanRingDrawer: its bloom */
    NEBULA_SHADER_WATER_ROAD = 17,           /* WaterRoad: the water tube (high and low detail) */
    NEBULA_SHADER_OCEAN_RING_PIPE_OUTSIDE = 18, /* OceanRingPipeOutside: the pipe's highlight with its rim */
    NEBULA_SHADER_COLOR_TEX_ALPHA = 19,      /* a colour at a texture's alpha */
    NEBULA_SHADER_VERTEX_COLOR = 20,         /* TDDraw draw mode 0: the vertex colour */
    NEBULA_SHADER_DD_TEXTURE = 21,           /* TDDraw draw mode 1: a texture */
    NEBULA_SHADER_DD_TEXTURE_COLOR = 22,     /* TDDraw draw mode 2: a texture plus a colour */
    NEBULA_SHADER_TEX_VERTEX_ALPHA = 23,     /* a texture, its alpha times the vertex alpha */
    NEBULA_SHADER_TEX_ALPHA_LERP = 24,       /* two colours mixed by a texture's alpha (MarioFoo, WarpPod) */
    NEBULA_SHADER_TRAMPLE_STAR = 25,         /* TrampleStar: the lit star with Mario's shadow */
    NEBULA_SHADER_TEX_CONST_ALPHA = 26,      /* a texture's colour at a constant alpha (FullScreenBlur) */
    NEBULA_SHADER_FONT_TEXT = 27,            /* Ui::CharWriter: glyphs mapped between two colours, by the vertex colour */
    NEBULA_SHADER_J2D_PICTURE = 28,          /* J2DPicture: up to four textures blended by constant ratios, remapped */
    NEBULA_SHADER_FUR = 29,                  /* FurDrawer: a fur shell over the body texture, lit */
    NEBULA_SHADER_PARTICLE = 30,             /* particles: the texture by the emitter's colours, its colour mode */
    NEBULA_SHADER_OCEAN_BOWL_BLOOM = 31,     /* Beach Bowl's sea from under water: the water at two scrolls over grey */
    NEBULA_SHADER_MII_FACE = 32,             /* Mii faces: a part's form, Mii's light or the Mii NPCs' stages */
    NEBULA_SHADER_MII_TEXTURE = 33,          /* a Mii's face texture parts: eyes, eyebrows, mouth, mustache, mole */
    NEBULA_SHADER_IMAGE_EFFECT = 34,         /* the game's screen texture passes: modulate, threshold, masks, edge */
    NEBULA_SHADER_GAUSSIAN_BLUR = 35,        /* ImageEffectLocalUtil::blurTexture: one axis of a Gaussian */
    NEBULA_SHADER_DOF_FINAL = 36,            /* the game's depth of field: blurred over sharp by the depth's ramp */
    NEBULA_SHADER_NORMAL_MAP = 37,           /* NormalMapBase: a normal-mapped shape lit through a light gradient */
    NEBULA_SHADER_MOVIE = 38,      /* MovieDraw (THPDraw): a movie frame's Y, U and V planes to RGB */
    NEBULA_SHADER_WATER_CAMERA = 39, /* WaterCameraFilter: the screen warped and darkened under water */
    NEBULA_SHADER_FRAME_RIPPLE = 40, /* MarioActor's heat and cold ripples: the frame, each row moved by a wave */
    NEBULA_SHADER_RETIRED_41 = 41, /* none (the frame's 8-bit depth until R8.2); an id is never given again */
    NEBULA_SHADER_RETIRED_42 = 42, /* none (the instanced particle quads until R4.9); an id is never given again */
    NEBULA_SHADER_GLYPH_INSTANCES = 43, /* the font material's vertex stage for CharWriter's instanced glyphs */
    NEBULA_SHADER_FLARE_SIGHT = 44, /* LensFlareDirector: how much of its bright object shows, from the frame's depth */
    NEBULA_SHADER_FLARE_BLEND = 45, /* LensFlareDirector: the frame with the flare and without it, mixed by that share */
    NEBULA_SHADER_SHAPE_INSTANCES = 46, /* TDDraw's shapes made by the vertex stage from their numbers (NebulaShapeInstance) */
    NEBULA_SHADER_WARP_TUBE = 47,  /* WarpPod: its tube, turned to the picture's view in the vertex stage */
    NEBULA_SHADER_SHADOW_OVAL = 48, /* ShadowSurfaceOval: its flattened sphere once, the edge's fade by the place on it */
    NEBULA_SHADER_PARTICLE_SHAPES = 49, /* the particle material's vertex stage building each shape from the picture's camera */
    NEBULA_SHADER_FIELD_MASK = 50, /* FallOutFieldDraw: where the field marked the nearest depth, as a mask (the frame's
                                      depth read by name) */
    NEBULA_SHADER_FADE_PATTERN = 51, /* the renderer's own, never the game's: the fade's stipple steps into the stencil's
                                        high bits (G10.15, runtime/src/render/core/fade_stencil.h) */
    NEBULA_SHADER_SILHOUETTE_RIM = 52, /* PlayerModel's body behind a surface in the enhanced and traced looks: a Fresnel rim
                                          of its eye-space normals, strictly behind the frame's depth (W4d) */
    NEBULA_SHADER_SNOW_FIELD = 53,     /* a snow floor's height field pressed by its stamps, into one of its two field
                                          targets, in the enhanced and traced looks (W4d) */
    NEBULA_SHADER_SNOW_SURFACE = 54,   /* a snow floor's layer lit as snow from its height field in the enhanced and traced
                                          looks (W4d) */
    NEBULA_SHADER_VIEW_COMPOSE = 55,   /* svc.viewport 1.1: the views over black through their shapes, masks, borders and
                                          opacities, in one pass */
    NEBULA_SHADER_COUNT
} NebulaShaderId;

enum {
    NEBULA_BLEND_REPLACE = 0,  /* blend_op: the source replaces */
    NEBULA_BLEND_ADD = 1,      /* source * blend_src + destination * blend_dst */
    NEBULA_BLEND_SUBTRACT = 2, /* destination - source */
};
enum {
    NEBULA_FACTOR_ZERO = 0, NEBULA_FACTOR_ONE, NEBULA_FACTOR_SRC_COLOR, NEBULA_FACTOR_INV_SRC_COLOR,
    NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_INV_SRC_ALPHA, NEBULA_FACTOR_DST_ALPHA, NEBULA_FACTOR_INV_DST_ALPHA,
    NEBULA_FACTOR_DST_COLOR, NEBULA_FACTOR_INV_DST_COLOR,
};
enum {
    NEBULA_COMPARE_NEVER = 0, NEBULA_COMPARE_LESS, NEBULA_COMPARE_EQUAL, NEBULA_COMPARE_LEQUAL,
    NEBULA_COMPARE_GREATER, NEBULA_COMPARE_NEQUAL, NEBULA_COMPARE_GEQUAL, NEBULA_COMPARE_ALWAYS,
};
/* Culling of the game's back or front faces, in its own winding. */
enum { NEBULA_CULL_NONE = 0, NEBULA_CULL_BACK = 1, NEBULA_CULL_FRONT = 2, NEBULA_CULL_ALL = 3 /* draw nothing */ };

/* A file or folder of the asset store. */
typedef struct NebulaAssetEntry {
    int32_t index;      /* in the file table; 0 is the root folder */
    uint32_t length;    /* a file's length in bytes; a folder's, from its first file to its last one's end */
    uint64_t position;  /* the first byte in the store */
    uint32_t children;  /* a folder's entries */
    uint8_t folder;
    uint8_t kind;       /* a file's NEBULA_ASSET_KIND_*, from the importer (cook/store.rs resource_kind) */
    uint8_t reserved[2];
    const char* name;   /* valid for the process's life */
} NebulaAssetEntry;

/* What the game makes of a file of an archive (ResourceHolder, LayoutHolder): its name's extension, at import. */
enum {
    NEBULA_ASSET_KIND_OTHER = 0,
    NEBULA_ASSET_KIND_MODEL,             /* bdl, bmd */
    NEBULA_ASSET_KIND_MOTION,            /* bck, bca */
    NEBULA_ASSET_KIND_TEXTURE_SRT,       /* btk */
    NEBULA_ASSET_KIND_COLOR_KEY,         /* bpk */
    NEBULA_ASSET_KIND_TEXTURE_PATTERN,   /* btp */
    NEBULA_ASSET_KIND_CLUSTER_KEY,       /* blk */
    NEBULA_ASSET_KIND_REGISTER_COLOR,    /* brk */
    NEBULA_ASSET_KIND_SOUND_ANIMATION,   /* bas */
    NEBULA_ASSET_KIND_MATERIALS,         /* bmt */
    NEBULA_ASSET_KIND_VISIBILITY,        /* bva */
    NEBULA_ASSET_KIND_MATERIAL_TABLE,    /* banmt */
    NEBULA_ASSET_KIND_TEXTURE,           /* bti */
    NEBULA_ASSET_KIND_LAYOUT,            /* brlyt */
    NEBULA_ASSET_KIND_LAYOUT_ANIMATION,  /* brlan */
    NEBULA_ASSET_KIND_COUNT
};

/* The settings the game reads from the player's system (system_setting). */
enum {
    NEBULA_SETTING_SOUND_MODE = 2,
    NEBULA_SETTING_WIDESCREEN,
    NEBULA_SETTING_REMOTE_SPEAKER, /* 1 while player 1's remote speaker can be heard (speaker_samples), else 0 */
};

/* A player's controller this frame, whatever the device (input_read). */
enum {
    NEBULA_BUTTON_A = 1u << 0,
    NEBULA_BUTTON_B = 1u << 1,
    NEBULA_BUTTON_1 = 1u << 2,
    NEBULA_BUTTON_2 = 1u << 3,
    NEBULA_BUTTON_PLUS = 1u << 4,
    NEBULA_BUTTON_MINUS = 1u << 5,
    NEBULA_BUTTON_HOME = 1u << 6,
    NEBULA_BUTTON_UP = 1u << 7,
    NEBULA_BUTTON_DOWN = 1u << 8,
    NEBULA_BUTTON_LEFT = 1u << 9,
    NEBULA_BUTTON_RIGHT = 1u << 10,
    NEBULA_BUTTON_C = 1u << 11, /* the Nunchuk's */
    NEBULA_BUTTON_Z = 1u << 12,
};
/* What only a real remote measures of its pointer (NebulaInputSample.pointer_measures): without a bit the game uses
   its own default for the field. */
enum {
    NEBULA_POINTER_ROLL = 1u << 0,
    NEBULA_POINTER_DISTANCE = 1u << 1,
};
typedef struct NebulaInputSample {
    uint32_t buttons;       /* NEBULA_BUTTON_* held */
    float stick[2];         /* the move stick, -1..1: right, up */
    float pointer[2];       /* where the player points, -1..1 across the picture: right, down (pointer_on) */
    float roll[2];          /* NEBULA_POINTER_ROLL: the pointer's roll as the screen sees it, a unit vector: (1, 0) level */
    float distance;         /* NEBULA_POINTER_DISTANCE: from the screen, in sensor bar units */
    float lean[3];          /* the main hand's tilt from the player's neutral, a direction (1 at rest): how far it leans
                               right, how far forward, and what is left upright; (0, 0, 1) at the neutral */
    float sub_lean[3];      /* the sub hand's, the same */
    uint8_t pointer_on;     /* 1: the player points at the picture */
    uint8_t spin_presses;   /* spins since the last read: the main hand's, then the sub hand's */
    uint8_t sub_spin_presses;
    uint8_t pointer_measures; /* NEBULA_POINTER_*: the fields of roll and distance that were measured */
} NebulaInputSample;
typedef struct NebulaInputDevice {
    uint8_t connected;
    uint8_t nunchuk;        /* 1: a Nunchuk is attached */
    uint8_t battery;        /* 0 empty .. 4 full */
    uint8_t reserved;
} NebulaInputDevice;
/* What the game asks of a player's controller (input_control). */
enum {
    NEBULA_INPUT_RUMBLE = 1, /* value: how strongly, 0 off to 255 */
    NEBULA_INPUT_RELEASE,    /* the game lets the controller go (players 3 and 4 in play) */
    NEBULA_INPUT_RESET,      /* a scene change: from rest */
};

/* The HOME Menu (services.home_menu). NEBULA_HOME_MENU_POLL returns the choice so far: -1 none yet, 0 close, 1 leave the game, 2 reset.
   The host keeps the menu (its keys and controllers' buttons) and the game draws it: NEBULA_HOME_MENU_VIEW returns -1 while
   it is closed, else the selected answer in bits 0-7 and in bits 8-15 the choice it asks about (0 none: the list,
   whose rows are close, reset and leave; 1 leave or 2 reset: "are you sure?", whose answers are no and yes). */
enum {
    NEBULA_HOME_MENU_OPEN = 1, /* value: none */
    NEBULA_HOME_MENU_POLL,
    NEBULA_HOME_MENU_CLOSE,    /* closed at once (a reset or power event) */
    NEBULA_HOME_MENU_VIEW,
    NEBULA_HOME_MENU_POINT,    /* value: the answer under the pointer, selected */
    NEBULA_HOME_MENU_CHOOSE,   /* value: the answer clicked */
    /* Launcher mode's home screen (docs/using-nebula/command-line-arguments.md --home), opened at the boot's title hold: 1 when the host opened
       it. While it is open and the HOME Menu is not, VIEW, POINT and CHOOSE are its own: the view has bit 16 set, bits
       0-7 the selected answer and bits 8-15 the page (0 the rows Play, Settings, Quit; 1 an update's notice, whose
       answers are Skip this version and Later, with bit 18 Update before them). */
    NEBULA_HOME_MENU_LAUNCHER_OPEN,
    NEBULA_HOME_MENU_LAUNCHER_POLL, /* its choice: -1 none yet, 0 play (the boot goes on to the title), 1 quit, 2 the
                                       benchmark (the game quits; the host starts again into it) */
    NEBULA_HOME_MENU_LAUNCHER_TEXT, /* value: bits 16-31 which (0 the update's version, 1 its notes), bits 0-15 a
                                       position: its code point there, 0 past the end */
    /* The title's press: 1 when the host shows the update the start's check found, its notice alone over the title (the
       launcher's view, page 1). LAUNCHER_POLL then answers 0 for Later and Skip this version (the game goes on) or 3
       for Update. Once a session. */
    NEBULA_HOME_MENU_LAUNCHER_NOTICE,
    /* Each frame no reset of the game's own runs, past the boot: once when the host asks the game back to its title
       through its reset (GameSystemRestartProcess), the saves read again and the file in play left blank (the benchmark
       in the running game, at its start and at its end), how it begins (NEBULA_HOME_RESET_*); else
       NEBULA_HOME_RESET_NONE. */
    NEBULA_HOME_MENU_RESET,
    /* That reset's saves are read: the title comes next. */
    NEBULA_HOME_MENU_RESET_DONE,
};

/* How the reset NEBULA_HOME_MENU_RESET asks for begins. */
enum {
    NEBULA_HOME_RESET_NONE = 0, /* none asked */
    NEBULA_HOME_RESET_FADE,     /* the picture fades to black first, as for any reset (the benchmark's start) */
    NEBULA_HOME_RESET_BLACK,    /* from black: the host has the picture black and the sound silent already (its end) */
};

/* What the settings' galaxy select asks of the scene (galaxy_travel). */
enum {
    NEBULA_GALAXY_TRAVEL_NONE = 0,
    NEBULA_GALAXY_TRAVEL_STAGE,       /* to `stage`, its star `star` */
    NEBULA_GALAXY_TRAVEL_GRAND_STARS, /* the save's Grand Stars 1 to `star`, then to `stage` (the Observatory) */
};

/* The picture's shape as the game draws it (NebulaFrameClock::display), from the output's shape the host latches at
   each frame (display_extent): the camera, the 2D screen and the layouts widen with it. */
/* The narrowest and widest shapes the game draws for (a phone held upright; three 32:9 panels side by side). An
   output beyond them shows the nearest of the two, fitted by the presentation. */
#define NEBULA_DISPLAY_NARROWEST_ASPECT (9.0 / 21.0)
#define NEBULA_DISPLAY_WIDEST_ASPECT (96.0 / 9.0)

typedef struct NebulaDisplay {
    int32_t wide;          /* 0: 16:9, nothing changes */
    float content_aspect;  /* width / height, NEBULA_DISPLAY_NARROWEST_ASPECT to NEBULA_DISPLAY_WIDEST_ASPECT */
    int32_t screen_width;  /* MR::getScreenWidth: 832 at 16:9, in proportion to the shape (nebula_view::screenWidthUnits) */
    float layout_width;    /* the layout canvas (608 at 16:9 and narrower) */
    float vertical_fit;    /* how much taller than 16:9's the view and the layouts' canvas are (1 at 16:9 and wider) */
} NebulaDisplay;

/* The input mode the player chose (NEBULA_OPTION_INPUT_MODE). */
typedef enum NebulaInputMode {
    NEBULA_INPUT_MODE_AUTO = 0,
    NEBULA_INPUT_MODE_KEYBOARD_MOUSE,
    NEBULA_INPUT_MODE_CONTROLLER,
    NEBULA_INPUT_MODE_WII_REMOTE
} NebulaInputMode;

/* Nebula options the game follows (option). */
enum {
    NEBULA_OPTION_TEXT_SPEED = 1, /* 1 to 3: text steps revealed per frame; 4: each page at once */
    NEBULA_OPTION_PIXEL_LIT,         /* 1: materials with light terms light at the pixel */
    NEBULA_OPTION_INPUT_MODE,        /* NebulaInputMode: the input mode the player chose */
    NEBULA_OPTION_BLOOM,             /* 1 when the renderer's bloom is built: BloomEffect and BloomEffectSimple give it
                                        their values (NebulaRender::bloomMarker); 0 no bloom */
    NEBULA_OPTION_MENU_TEXT_SIZE,    /* the menus' text in percent; 0: as the screen's size calls for */
    NEBULA_OPTION_WINDOW_WIDTH_DP,   /* the window's width in density-independent units; 0: not known */
    NEBULA_OPTION_MODS_CHANGED,      /* the mods chosen differ from those this run started with: a reset starts the game again */
    NEBULA_OPTION_PREPARE_KIND,      /* what the preparation screen is for: 1 mods' files, 2 the pipeline list */
    NEBULA_OPTION_PREPARATION,       /* a preparation the title waits for (NebulaPrepare): 0 none, 1 it opens, 2 it runs
                                        (the preparation screen shows) */
    NEBULA_OPTION_PREPARE_PROGRESS,  /* while NEBULA_OPTION_PREPARATION is 2: its progress, 0 to 10000, never going back */
    NEBULA_OPTION_DIAGNOSE_SCENE_LOADS, /* --diagnostics scene-loads: 1 logs what each scene change loads */
    NEBULA_OPTION_TOUCH_POINTER,       /* 0 no touch screen, 1 one, 2 the finger has the pointer, 3 and the game is on a
                                          menu: no pointer shows under a finger there */
    NEBULA_OPTION_GRAPHICS_BACKEND,    /* the renderer's backend, the same all session: 1 D3D12, 2 Vulkan, 3 D3D11, 4 Metal (draw.native) */
    NEBULA_OPTION_SCENE_TEXTURES,      /* 1 while texture packs' replacements of the textures a loaded scene made are still
                                          loading: the scene starts once this is 0 */
    NEBULA_OPTION_SCENE_PIPELINES,     /* 1 while pipelines the game has registered are still to make (the workers raised
                                          meanwhile): the scene starts once this is 0 */
    NEBULA_OPTION_CHECK_MATERIAL_ROWS, /* --diagnostics material-rows: 1 checks each model's CBLK against the game's own fill
                                          at load (ModelData.cpp) */
    /* Once as the game writes a frame's list: which path the groups of a switched step draw by (FRAME-MODEL 2.7.3; a
       test run's plan line, else 0). 0 main's defaults; 1 every group old; 2 the groups of NEBULA_OPTION_RENDER_PATHS_NEW
       new too. */
    NEBULA_OPTION_RENDER_PATHS,
    NEBULA_OPTION_RENDER_PATHS_NEW,   /* after NEBULA_OPTION_RENDER_PATHS: its groups, bits of RenderPath.hpp's Group */
    /* 1: G5's switch on (FRAME-MODEL 2.18, a test run's GALAXY_TEST_RUN_ALL): every actor runs, and a rule that asks
       whether a thing is seen asks one reference view volume, the same on every screen. 0: the judge as before. Read
       once a scene. */
    NEBULA_OPTION_RUN_ALL,
    /* --diagnostics kept-steps: 1 makes every answer the step keeps from the step before (an actor's light area, P-152; a
       shadow's drop, P-140) again and logs "[kept-steps] differ" where the two disagree, with counts of the kept and the
       made. Read once. */
    NEBULA_OPTION_CHECK_KEPT_STEPS,
    /* The frame counter (runtime settings SHOW FPS, NebulaFrameCounter): 0 off, 1 the frame rate, 2 with the frame time.
       0 while a benchmark runs and while a test's extension is attached, so no measured or kept picture has it. */
    NEBULA_OPTION_SHOW_FPS,
    /* The pictures the window showed a second over the last second (every present), as the renderer measured it, in
       hundredths; 0 not known yet. */
    NEBULA_OPTION_PRESENT_RATE,
    /* The window's safe area (notches, rounded corners, system bars) at its top right: the top inset in thousandths of
       the window's height in the low 16 bits, the right inset in thousandths of its width in the high 16; 0 none. */
    NEBULA_OPTION_SAFE_TOP_RIGHT,
    /* 1 when this start plays on Dev Mode's 120-star preset saves (--dev-save preset:120stars): a save folder with no
       save yet starts with user file 1 a finished game (NebulaPresetSave); 0 otherwise. The same all session. */
    NEBULA_OPTION_DEV_PRESET_SAVE,
    /* Dev Mode's messages reloads asked so far (0 without Dev Mode; CONTRACT-M1-M2 8.3): when it is not the number the
       game last took, the game reads its messages again from the store as it is now, then reports
       NEBULA_CONTEXT_DEV_TEXT_READ with it. */
    NEBULA_OPTION_DEV_TEXT_RELOAD,
    /* NEBULA_OPTION_SAFE_TOP_RIGHT's for the top left corner: the left inset in the high 16 bits. */
    NEBULA_OPTION_SAFE_TOP_LEFT,
    /* What the corner displays keep clear of inside the picture: a cutout that stands in a corner, never a strip the
       system keeps for its gestures (what the bars beside a fitted picture already keep clear taken off), in thousandths
       of the picture's height in the low 16 bits and of its width in the high 16: top and left, bottom and right. */
    NEBULA_OPTION_PICTURE_SAFE_TOP_LEFT,
    NEBULA_OPTION_PICTURE_SAFE_BOTTOM_RIGHT,
    /* The corner displays (runtime settings HUD SHAPE, MARGIN and SIZE): bits 0-7 NEBULA_HUD_*, 8-15 the margin in
       hundredths of the picture's height, 16-31 the size in percent. */
    NEBULA_OPTION_HUD,
    /* The controller's battery to show in the corner (CONTROLLER BATTERY): bits 0-7 its percent plus 1, 0 nothing to show;
       bit 8 it charges. 0 while a benchmark runs and while a test's extension is attached. */
    NEBULA_OPTION_PAD_BATTERY,
    NEBULA_OPTION_PLAY_AIDS,    /* NEBULA_AID_* (the ACCESSIBILITY page) */
    NEBULA_OPTION_SCREEN_SHAKE, /* percent of the game's own */
    NEBULA_OPTION_DIALOGUE,     /* bits 0-15 the dialogue's letters in percent, 16-31 the plate behind a story scene's text in percent */
    NEBULA_OPTION_EFFECT_LIGHT, /* 1: the effects take the light about them, shine past white and meet surfaces softly */
    /* The look the frame is drawn in: 0 Original, 1 Enhanced, 2 ray traced (the setting on and the tracer drawing; a
       tracer that could not start draws the enhanced look, 1). Draw code that only stands in for what the enhanced or
       traced picture does itself (the player's wall shade) reads it; game steps never do. */
    NEBULA_OPTION_LOOK,
    /* 1 when an actor may show its distance model ("<name>Low", LodCtrl) where its view group says far: only in a
       run of --diagnostics distance-models. 0 in play: every actor keeps its full model at every distance, for the
       models save the GPU nothing (detail_governor.h, nebula_view_policy.h). Read each step. */
    NEBULA_OPTION_DISTANCE_MODELS,
    /* 1 where the system has on-screen controls (phones and tablets): a tap on the screen there turns a lost controller's
       Controller or Wii Remote mode into the touch controls (galaxy::host::touch_controls_present). 0 elsewhere. */
    NEBULA_OPTION_TOUCH_CONTROLS,
    /* The graphics devices made after a loss since the start. Another number than the last read: every target drawn once
       and kept is empty, and whoever keeps one draws it again in this frame. Draw code reads it; game steps never do. */
    NEBULA_OPTION_DEVICES_REMADE,
    /* 1: draw no further than the console did (the DRAW DISTANCE setting's Original, without ray tracing): an actor past
       its distance is not kept drawn, nothing is flagged NEBULA_ITEM_FAR. Read once a step (ClippingJudge::movement). */
    NEBULA_OPTION_CONSOLE_DISTANCE,
    /* A replacement movie's picture size when one is playing (high 16 bits width, low 16 bits height), or 0 when
       playing the disc's own cooked THP (MoviePlayerSimple::draw). */
    NEBULA_OPTION_MOVIE_ASPECT,
};

/* NEBULA_OPTION_HUD's shapes: the corner displays at the picture's edges, or as far apart as on a 16:9 or 21:9 picture. */
enum { NEBULA_HUD_MATCH = 0, NEBULA_HUD_16_9 = 1, NEBULA_HUD_21_9 = 2 };

/* NEBULA_OPTION_PLAY_AIDS. */
enum {
    NEBULA_AID_GIVEN = 1u << 0,         /* always set by a host that has the settings */
    NEBULA_AID_SPEAKER_NAMES = 1u << 1, /* who speaks, above what they say */
    NEBULA_AID_TOGGLE_CROUCH = 1u << 2, /* a press of crouch crouches, the next one stands up */
    NEBULA_AID_HOLD_TO_SPIN = 1u << 3,  /* a held spin button spins again whenever Mario can */
    NEBULA_AID_EARLY_SPIN = 1u << 4,    /* a spin asked for a moment too early is kept until it can start */
    NEBULA_AID_COMET_BADGES = 1u << 5,  /* each Prankster Comet's own shape beside its colour */
    NEBULA_AID_CLEAR_POINTER = 1u << 6, /* the star pointer in two plain colours with a thick edge */
    NEBULA_AID_REDUCE_MOTION = 1u << 7, /* Nebula's menus fade in and out and turn pages at once: nothing slides or drops */
    NEBULA_AID_HIGH_CONTRAST = 1u << 8, /* Nebula's menus in darker inks: every text at least 7:1 (WCAG AAA) */
    NEBULA_AID_NO_CUTSCENE_LETTERBOX = 1u << 9, /* hides the top and bottom black bars during in-engine cutscenes (CinemaFrame) */
    NEBULA_AID_ASSIST_MODE = 1u << 10,          /* Switch-style Assist Mode: 6 max health and standing health regeneration */
};

/* post_register's result (draw.post, docs/modding/reference/services/draw.md). */
enum {
    NEBULA_POST_OK = 0,        /* *program is the compiled program (never 0) */
    NEBULA_POST_COMPILE = 1,   /* the device's compiler refused the text: its first error in `error` */
    NEBULA_POST_NO_MOTION = 2, /* it reads motion and the frame has no motion vectors (temporal upscaling off) */
};

/* The movie player's sound (movie_audio_control). */
enum {
    NEBULA_MOVIE_AUDIO_CLOSE = 1,
    NEBULA_MOVIE_AUDIO_RESET,  /* the waiting frames dropped, the gain at its target */
    NEBULA_MOVIE_AUDIO_RESUME, /* after a pause: a 5 ms fade in; the mixer's next frame is silent unless three wait */
};

/* The rates a movie's sound may have (movie_audio_open), in Hz. */
#define NEBULA_MOVIE_AUDIO_LOWEST_RATE 8000u
#define NEBULA_MOVIE_AUDIO_HIGHEST_RATE 192000u

/* The sound clock (sound_clock). */
enum {
    NEBULA_AUDIO_START = 1, /* value: ticks a second; the host calls nebula_game_sound_frame once a tick */
    NEBULA_AUDIO_STOP,
};

/* One operation on a save file of the game's (by name, e.g. "Nebula.sav"), in the player's save folder. */
enum {
    NEBULA_SAVE_READ = 1,  /* the whole file into buffer (capacity size); *length = its length */
    NEBULA_SAVE_WRITE,     /* buffer (size bytes) as the whole file, replaced atomically */
    NEBULA_SAVE_DELETE,
};
/* A request's status: pending until the host finishes, then done or what went wrong. */
enum {
    NEBULA_SAVE_PENDING = 1,
    NEBULA_SAVE_DONE = 0,
    NEBULA_SAVE_NO_FILE = -1,   /* read or delete of a file that is not there */
    NEBULA_SAVE_TOO_LARGE = -2, /* read: the file is longer than the buffer */
    NEBULA_SAVE_FAILED = -3,    /* the file system refused */
    NEBULA_SAVE_SESSION_OFF = 0,       /* save_session: the player's files */
    NEBULA_SAVE_SESSION_MEMORY = 1,    /* a session's files, in memory only */
    NEBULA_SAVE_SESSION_RESTORING = 2, /* the player's files read again; none written */
    NEBULA_SAVE_HELD = -4,      /* read: the file is there and cannot be read now; not damaged and not missing */
};
typedef struct NebulaSaveRequest {
    uint32_t op;
    const char* name;          /* a plain file name in the save folder, or "luma/<plain name>": a mod's global file
                                  (services-save 7) in its luma folder, made at the first write, kept without backups */
    void* buffer;
    uint32_t size;
    uint32_t* length;          /* read: the file's length (may be NULL) */
    int32_t* status;  /* the host sets NEBULA_SAVE_PENDING at once and the result when done (a release store; the game loads it acquire) */
} NebulaSaveRequest;

/* Nebula's settings menu as the host has it now (settings_view), for the game to draw in its own windows and words.
   The host keeps the settings, their pages, the draft and its apply, and takes the keyboard and controllers while the
   menu is open; the game shows it (and takes the pointer, settings_input). Texts are the host's own, in English
   (UTF-8): the game names each in the played language (NebulaSettingsMenu).
   The view has no fixed sizes: the page names and every row of the open page are sent whole. The strings, the page names
   and the rows are the host's, valid until the next settings_view call; the game copies what it keeps. */

enum {
    NEBULA_SETTINGS_ROW_HEADING = 1,     /* a section's title: never selected */
    NEBULA_SETTINGS_ROW_CHANGES = 2,     /* left and right change its value */
    NEBULA_SETTINGS_ROW_NAME = 4,        /* its value is a name (a monitor, a controller, a mod, a galaxy): shown as is */
    NEBULA_SETTINGS_ROW_ACTIVE = 8,      /* its value is the controller in use */
    NEBULA_SETTINGS_ROW_LABEL_NAME = 16, /* its label is a name (a mod's, its option's): shown as is */
    NEBULA_SETTINGS_ROW_BUTTONS = 32,    /* its value is its buttons' words, '|' between them ('-' before one:
                                            unavailable): left and right move between them (`selected_button`), A
                                            presses one */
    NEBULA_SETTINGS_ROW_MOD_OFF = 64,    /* the MODS page: a mod in the list of mods off (with HEADING: its title) */
    NEBULA_SETTINGS_ROW_MOD_ON = 128,    /* a mod in the list of mods on, the higher one winning (with HEADING: its title) */
    NEBULA_SETTINGS_ROW_HELD = 256,      /* the mod picked up to move: the arrows move it */
    NEBULA_SETTINGS_ROW_SLIDER = 512,    /* a setting along a range: `slider_steps` from its first value, at `slider_at` */
    NEBULA_SETTINGS_ROW_BINDING = 1024,  /* a control's binding: changing it waits for an input */
    NEBULA_SETTINGS_ROW_SHARED = 2048,   /* shown red: a binding with an input another control is bound to as well, or
                                            (with MOD_OFF or MOD_ON) a mod with errors */
    NEBULA_SETTINGS_ROW_CHANGED = 4096,  /* the player changed it and has not applied it: marked */
    NEBULA_SETTINGS_ROW_OFF = 8192,      /* disabled: dimmed */
    NEBULA_SETTINGS_ROW_SWATCH = 16384,  /* its button's word is a colour (#RRGGBB or #RRGGBBAA), shown beside it */
    NEBULA_SETTINGS_ROW_CARD = 32768,    /* a choice with a picture: the page's cards are laid in a grid */
    NEBULA_SETTINGS_ROW_CHOSEN = 65536,  /* the card of the value the option has */
};

/* The game's button icons (its picture font's A, B, C, Z, 1, 2, Plus, Minus, HOME and Control Pad, in this order):
   their style and, for each, the controller's button it stands for (galaxy::input::ButtonIconSpec). */
#define NEBULA_BUTTON_ICONS 10
enum {
    NEBULA_ICON_STYLE_WII = 0,
    NEBULA_ICON_STYLE_XBOX,
    NEBULA_ICON_STYLE_NINTENDO,
    NEBULA_ICON_STYLE_PLAYSTATION,
    NEBULA_ICON_STYLE_KEYBOARD, /* the keyboard and mouse: each icon a key (NEBULA_ICON_KEY) */
};
/* A model whose buttons are not its family's (galaxy::input::ButtonIconModel). */
enum {
    NEBULA_ICON_MODEL_STANDARD = 0,
    NEBULA_ICON_MODEL_SIXAXIS,  /* PLAYSTATION: Select and Start */
    NEBULA_ICON_MODEL_GAMECUBE, /* NINTENDO: face buttons, analog L and R, ZL and Z, Start */
    NEBULA_ICON_MODEL_STEAM,    /* XBOX: Steam button (HOME), quick access (CAPTURE), back buttons, trackpads */
    NEBULA_ICON_MODEL_DUALSENSE_EDGE, /* PLAYSTATION: back paddles and Fn buttons (GRIP) */
};
enum {
    NEBULA_ICON_KEEP = 0, /* the game's own icon */
    NEBULA_ICON_FACE,     /* place: 0 south, 1 east, 2 west, 3 north */
    NEBULA_ICON_SHOULDER, /* place: 0 left, 1 right */
    NEBULA_ICON_TRIGGER,
    NEBULA_ICON_STICK,    /* the stick's click */
    NEBULA_ICON_START,    /* Xbox Menu, Plus, Options */
    NEBULA_ICON_BACK,     /* Xbox View, Minus, Share or Create */
    NEBULA_ICON_HOME,
    NEBULA_ICON_DPAD,     /* place: 0 up, 1 down, 2 left, 3 right; KEYBOARD: the four keys of `pad_keys` */
    NEBULA_ICON_KEY,      /* place: NEBULA_KEY_* */
    NEBULA_ICON_CAPTURE,  /* Capture, the touchpad's click, Steam's quick access */
    NEBULA_ICON_CHAT,     /* Pro Controller 2 C, DualSense mute */
    NEBULA_ICON_GRIP,     /* place: 0 left, 1 right, 2 and 3 the Steam Controller's second pair, 4 and 5 the Edge's Fn buttons */
    NEBULA_ICON_TRACKPAD, /* place: 0 left, 1 right */
    NEBULA_ICON_STICK_AXIS, /* place: 0 up, 1 down, 2 left, 3 right; 4 on the right stick's */
};
/* The keys and mouse buttons a keyboard icon shows (NEBULA_ICON_KEY's place). Those from NEBULA_KEY_LAYOUT_FIRST print
   what the keyboard's layout puts on them (NebulaButtonIcons::layout); NEBULA_KEY_OTHER is any other key, unnamed. */
enum {
    NEBULA_KEY_A = 0,                        /* A to Z */
    NEBULA_KEY_0 = NEBULA_KEY_A + 26,        /* 0 to 9 */
    NEBULA_KEY_F1 = NEBULA_KEY_0 + 10,       /* F1 to F24 */
    NEBULA_KEY_NUM0 = NEBULA_KEY_F1 + 24,    /* the number pad's 0 to 9 */
    NEBULA_KEY_NUM_ADD = NEBULA_KEY_NUM0 + 10,
    NEBULA_KEY_NUM_SUBTRACT,
    NEBULA_KEY_NUM_MULTIPLY,
    NEBULA_KEY_NUM_DIVIDE,
    NEBULA_KEY_NUM_DECIMAL,
    NEBULA_KEY_SPACE,
    NEBULA_KEY_ENTER,
    NEBULA_KEY_TAB,
    NEBULA_KEY_BACKSPACE,
    NEBULA_KEY_ESCAPE,
    NEBULA_KEY_SHIFT,
    NEBULA_KEY_LEFT_SHIFT,
    NEBULA_KEY_RIGHT_SHIFT,
    NEBULA_KEY_CTRL,
    NEBULA_KEY_LEFT_CTRL,
    NEBULA_KEY_RIGHT_CTRL,
    NEBULA_KEY_ALT,
    NEBULA_KEY_LEFT_ALT,
    NEBULA_KEY_RIGHT_ALT,
    NEBULA_KEY_UP,
    NEBULA_KEY_DOWN,
    NEBULA_KEY_LEFT,
    NEBULA_KEY_RIGHT,
    NEBULA_KEY_INSERT,
    NEBULA_KEY_DELETE,
    NEBULA_KEY_HOME,
    NEBULA_KEY_END,
    NEBULA_KEY_PAGE_UP,
    NEBULA_KEY_PAGE_DOWN,
    NEBULA_KEY_CAPS_LOCK,
    NEBULA_KEY_NUM_LOCK,
    NEBULA_KEY_SCROLL_LOCK,
    NEBULA_KEY_PAUSE,
    NEBULA_KEY_PRINT_SCREEN,
    NEBULA_KEY_MENU,
    NEBULA_KEY_LEFT_WIN,
    NEBULA_KEY_RIGHT_WIN,
    NEBULA_KEY_LAYOUT_FIRST, /* US: ; = , - . / ` [ \ ] ' (none) and the ISO key's \ */
    NEBULA_KEY_MOUSE_LEFT = NEBULA_KEY_LAYOUT_FIRST + 13,
    NEBULA_KEY_MOUSE_RIGHT,
    NEBULA_KEY_MOUSE_MIDDLE,
    NEBULA_KEY_MOUSE_BACK,    /* the side buttons (Mouse4, Mouse5) */
    NEBULA_KEY_MOUSE_FORWARD,
    NEBULA_KEY_OTHER, /* a key without its own icon: its name (NebulaButtonIcons::other) on a key of its own */
    NEBULA_KEYS,
};
#define NEBULA_KEY_NAME_CHARS 8
#define NEBULA_KEY_LAYOUT_KEYS 13
typedef struct NebulaButtonIcons {
    uint8_t style; /* NEBULA_ICON_STYLE_* */
    uint8_t model; /* NEBULA_ICON_MODEL_* */
    uint8_t glyphs[NEBULA_BUTTON_ICONS]; /* NEBULA_ICON_KEEP... */
    uint8_t places[NEBULA_BUTTON_ICONS];
    uint8_t wii_remote; /* a real Wii Remote is in use: the game's pictures of one show */
    uint8_t pad_keys[4]; /* KEYBOARD: the Control Pad's up, down, left and right keys (NEBULA_KEY_*) */
    /* KEYBOARD: the capital each layout key prints (from NEBULA_KEY_LAYOUT_FIRST; UCS-2), 0 where the US label shows */
    uint16_t layout[NEBULA_KEY_LAYOUT_KEYS];
    /* KEYBOARD: each icon on NEBULA_KEY_OTHER, its key's name in capitals (ASCII, at most 6), else empty */
    char other[NEBULA_BUTTON_ICONS][NEBULA_KEY_NAME_CHARS];
    /* The spin's input (the Wii Remote's shake), as glyphs[] and places[] name an icon's: what the game's text that teaches
       a shake ("Shake [remote] to skate") shows where no remote is in use. NEBULA_ICON_KEEP: the remote's own picture. */
    uint8_t spin_glyph;
    uint8_t spin_place;
} NebulaButtonIcons;

/* What the line under the page says (with `status_number` or `status_text` where it has one). */
enum {
    NEBULA_SETTINGS_STATUS_HELP = 0,         /* the selected row's description (`help`) */
    NEBULA_SETTINGS_STATUS_CAPTURE_KEY,      /* a binding waits for a key or mouse button */
    NEBULA_SETTINGS_STATUS_CAPTURE_PAD,      /* a binding waits for a button, stick or trigger */
    NEBULA_SETTINGS_STATUS_MESSAGE,          /* a message for a moment (`status_text`) */
    NEBULA_SETTINGS_STATUS_DLSS_ASK,         /* download DLSS? yes: NEBULA_SETTINGS_APPLY, its license: NEBULA_SETTINGS_REVERT,
                                                no: NEBULA_SETTINGS_CLOSE */
    NEBULA_SETTINGS_STATUS_DLSS_INSTALLING,  /* DLSS downloads (`status_number` percent); NEBULA_SETTINGS_CLOSE stops it */
    NEBULA_SETTINGS_STATUS_DLSS_RESTART,     /* DLSS installed: restart now? yes: APPLY, later: CLOSE */
    NEBULA_SETTINGS_STATUS_DLSS_FAILED,      /* DLSS was not installed */
    NEBULA_SETTINGS_STATUS_KEEP_DISPLAY,     /* keep the new display? (`status_number` seconds before it reverts) */
    NEBULA_SETTINGS_STATUS_SAVE_FAILED,      /* the settings file could not be written */
    NEBULA_SETTINGS_STATUS_PENDING,          /* `status_number` changes wait to be applied */
    NEBULA_SETTINGS_STATUS_APPLIED,          /* just applied */
    NEBULA_SETTINGS_STATUS_LANGUAGE_RESTART, /* the new language applies at the next start */
    NEBULA_SETTINGS_STATUS_MODS_RESTART,     /* the mod changes apply at the next start */
    NEBULA_SETTINGS_STATUS_GPU_RESTART,      /* the new graphics card applies at the next start */
    NEBULA_SETTINGS_STATUS_LEAVE,            /* leaving with changes not applied: apply them or discard them?
                                                `status_number`: how many in its low 16 bits, then the page of the list
                                                shown (8 bits, from 0) and the list's pages; `long_text`: the page, a line
                                                a change (NEBULA_SETTINGS_LEAVE_LINES at most), its cells split by '\t':
                                                NEBULA_SETTINGS_LEAVE_* in decimal, the setting, its value before, now */
    NEBULA_SETTINGS_STATUS_MODS_RESTART_ASK, /* mod changes applied: restart now? yes: APPLY, later: CLOSE */
    NEBULA_SETTINGS_STATUS_JOYCON,           /* Pair Joy-Con: `status_number` NEBULA_JOYCON_* bits; CLOSE leaves */
    NEBULA_SETTINGS_STATUS_DIAGNOSTICS_ASK,  /* restart and record a diagnostics run (the launcher's recording)? yes:
                                                APPLY, no: CLOSE */
    NEBULA_SETTINGS_STATUS_MODS_CODE_ASK,    /* a mod turned on brings code (`status_text`: its name): allow it? yes:
                                                APPLY, no: CLOSE */
    NEBULA_SETTINGS_STATUS_XESS_ASK,         /* download XeSS? yes: APPLY, its license: REVERT, no: CLOSE */
    NEBULA_SETTINGS_STATUS_XESS_INSTALLING,  /* XeSS downloads (`status_number` percent); CLOSE stops it */
    NEBULA_SETTINGS_STATUS_XESS_RESTART,     /* XeSS installed: restart now? yes: APPLY, later: CLOSE */
    NEBULA_SETTINGS_STATUS_XESS_FAILED,      /* XeSS was not installed */
    NEBULA_SETTINGS_STATUS_LICENSE,          /* the maker's license: `long_text` one page, `status_number` its number from 1
                                                (-1 loading, -2 not reachable); next: APPLY, before: REVERT, back: CLOSE */
    NEBULA_SETTINGS_STATUS_PREPARING,        /* the settings in use want pipelines still being made (`status_number` percent) */
    NEBULA_SETTINGS_STATUS_ARRANGE,          /* the phone's on-screen controls are dragged where they go (the page under it
                                                hidden): save: APPLY, every control where the game places it: REVERT,
                                                cancel: CLOSE */
    NEBULA_SETTINGS_STATUS_MOD_ABOUT,        /* a mod's description and pictures, a page at a time: `long_text` the page's
                                                text, `picture` its picture (either may be empty; over the text with
                                                picture_header), `status_number` its
                                                number from 1, or for a picture page whose picture is not shown
                                                -(number * 4 + 1 it loads, 2 it can't be read, 3 it is missing);
                                                next: APPLY, before: REVERT, back: CLOSE */
    NEBULA_SETTINGS_STATUS_MOD_REMOVE_ASK,   /* remove the mod whose page is open? `status_number` 1: it goes to the
                                                recycle bin, 0: it is deleted. yes: APPLY, no: CLOSE */
    NEBULA_SETTINGS_STATUS_MOD_FORGET_ASK,   /* forget what a removed mod kept (its numbers and saved data)?
                                                `status_text` its id; `status_number` 1: delete the profile `status_text`
                                                names? yes: APPLY, no: CLOSE */
    NEBULA_SETTINGS_STATUS_BENCHMARK_ASK,    /* restart and run the benchmark? yes: APPLY, no: CLOSE */
    NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS, /* the benchmark's results, a page at a time: `status_text` the page's
                                                title, `long_text` its table (below), `status_number` the page from 0
                                                << 8 | the page count, | NEBULA_BENCHMARK_RESULTS_SENDABLE while the
                                                shown run may be sent; on the summary `picture` is the frame-time graph
                                                (`graph_*`). next: APPLY, before: REVERT, send to the developer: PRESS
                                                (BENCHMARK_SEND_ASK asks first), back: CLOSE */
    NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_ASK, /* send the last result to the developer? yes: APPLY, see what is sent:
                                                REVERT when `status_number`'s low bits are 1 (the report opens in the
                                                system's text viewer), no: CLOSE; | NEBULA_BENCHMARK_FROM_RESULTS */
    NEBULA_SETTINGS_STATUS_RENDERER_RESTART, /* the new renderer applies at the next start */
    NEBULA_SETTINGS_STATUS_BENCHMARK_SENDING, /* the report is being sent; no answer until it ends.
                                                `status_number`: NEBULA_BENCHMARK_FROM_RESULTS */
    NEBULA_SETTINGS_STATUS_BENCHMARK_SENT,   /* the report reached the developer. OK: APPLY or CLOSE.
                                                `status_number`: NEBULA_BENCHMARK_FROM_RESULTS */
    NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_FAILED, /* the report was not sent: `status_number`'s low byte why
                                                (NEBULA_BENCHMARK_SEND_*), | NEBULA_BENCHMARK_FROM_RESULTS;
                                                `status_text` the error as the sending reported it. OK: APPLY or CLOSE */
    NEBULA_SETTINGS_STATUS_HDR_CALIBRATION,  /* the HDR calibration, a step at a time over the game: `status_number` the
                                                step and its slider (NEBULA_HDR_*), `status_text` the level ("1000 NITS").
                                                Next (Save at the last step): APPLY, back: REVERT, cancel: CLOSE; the
                                                slider: CHANGE by steps, SET_VALUE to a place. The page under it is
                                                hidden. At the peak and black steps the last write draws a test box over
                                                the picture (NEBULA_HDR_BOX_*) on black, the window under it; at the
                                                paper white step the game shows as it is over the window. */
    NEBULA_SETTINGS_STATUS_KEEP_INPUT,      /* keep this input mode? the countdown in `status_number` (yes: APPLY, undo: CLOSE) */
    NEBULA_SETTINGS_STATUS_DENOISER_ASK,    /* ray tracing needs its denoiser, NVIDIA NRD: download it (`status_number`
                                                megabytes)? yes: APPLY, its license: REVERT, no: CLOSE */
    NEBULA_SETTINGS_STATUS_DENOISER_INSTALLING, /* it downloads (`status_number` percent); CLOSE stops it */
    NEBULA_SETTINGS_STATUS_DENOISER_RESTART, /* it is installed: restart now? yes: APPLY, later: CLOSE */
    NEBULA_SETTINGS_STATUS_DENOISER_NOT_INSTALLED, /* it is not, and nothing was applied: `status_number` 1 without an
                                                internet connection. OK: APPLY or CLOSE */
    NEBULA_SETTINGS_STATUS_MOD_RESET_ASK, /* reset a mod's settings to their defaults? `status_text` the mod's name.
                                                yes: APPLY, no: CLOSE */
    NEBULA_SETTINGS_STATUS_MOD_COLOR,     /* a mod's colour picker: `status_text` the option's name and value,
                                                `long_text` the pick (nebula_color_wheel.h). keep: APPLY, put back:
                                                CLOSE; a press on its picture: PICK */
    NEBULA_SETTINGS_STATUS_RETRO_PHONE,   /* sign in to RetroAchievements with a phone: `long_text` what to do, the
                                             picture the QR code. back: CLOSE */
};
/* A line of the leave question's list: which of its words are shown as they are, not translated. */
#define NEBULA_SETTINGS_LEAVE_LINES 8
#define NEBULA_SETTINGS_LEAVE_LABEL_NAME 1
#define NEBULA_SETTINGS_LEAVE_VALUE_NAME 2
#define NEBULA_SETTINGS_LEAVE_INPUTS 4

/* The benchmark's results table (NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS' `long_text`): lines split by '\n', cells by
   '\t'. A cell starts with any of these, in this order: '*' the shown run's line (the menu's blue), '#' a heading (the
   help's grey), '<' left aligned (column 0 always is), then '@' a stage, named in the game's own words, or '"' a name
   shown as it is. Any other cell is the host's capitals, translated as the rows are (numbers kept). A cell followed by
   an empty cell, or by the line's end before its group's last column, spans on over them, left aligned; it widens the
   last column it covers only when it is wider than all it covers. A line of four cells whose third is left aligned is
   two groups side by side (columns 0-1 and 2-3); a narrow window shows the second group's lines under the first's. */
/* NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS' `status_number`: the shown run may be sent to the developer
   (SENDABLE: Send to developer offered; SENT: shown greyed, it was sent or is being sent). */
enum { NEBULA_BENCHMARK_RESULTS_SENDABLE = 1 << 16, NEBULA_BENCHMARK_RESULTS_SENT = 1 << 17 };
/* The send's question and screens' `status_number`: they were opened from the results window, which they replace in
   place (its size) and which shows again after them. */
enum { NEBULA_BENCHMARK_FROM_RESULTS = 1 << 18 };
/* NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS' `status_number` on a page that compares two runs, in SENDABLE's and SENT's
   place: Export offered (PRESS writes the comparison to a file), or greyed, as it was written or is being written. */
enum { NEBULA_BENCHMARK_RESULTS_EXPORT = 1 << 19, NEBULA_BENCHMARK_RESULTS_EXPORTED = 1 << 20 };
/* Why a report was not sent (NEBULA_SETTINGS_STATUS_BENCHMARK_SEND_FAILED). */
enum {
    NEBULA_BENCHMARK_SEND_NO_CONNECTION = 1, /* the server did not answer */
    NEBULA_BENCHMARK_SEND_TOO_MANY = 2,      /* the server's daily limit for one network (HTTP 429) */
    NEBULA_BENCHMARK_SEND_SERVER_BUSY = 3,   /* the server takes no reports now (HTTP 503) */
    NEBULA_BENCHMARK_SEND_REFUSED = 4,       /* the server answered with another error */
    NEBULA_BENCHMARK_SEND_NOT_MADE = 5,      /* no report could be made from the result */
};
/* NEBULA_SETTINGS_STATUS_HDR_CALIBRATION's `status_number`: the step in the low bits, the slider's place and its last
   place (0 to last) above them. */
enum {
    NEBULA_HDR_STEP_PEAK = 1,        /* raise until the squares vanish into the box around them */
    NEBULA_HDR_STEP_BLACK = 2,       /* raise until just before the squares show on the black */
    NEBULA_HDR_STEP_PAPER_WHITE = 3, /* the game's white, set to taste */
    NEBULA_HDR_STEP_MASK = 0xF,
    NEBULA_HDR_PLACE_SHIFT = 4,
    NEBULA_HDR_LAST_SHIFT = 16,
    NEBULA_HDR_FIELD_MASK = 0xFFF,
};
/* The test box: a square of this share of the picture's shorter side, centred across the picture, its middle this share
   of the picture's height from its top. The window goes below it. */
#define NEBULA_HDR_BOX_SIDE 0.34f
#define NEBULA_HDR_BOX_CENTRE_Y 0.30f
/* The Pair Joy-Con screen's halves (NEBULA_SETTINGS_STATUS_JOYCON). */
enum {
    NEBULA_JOYCON_LEFT = 1,       /* a left half is connected */
    NEBULA_JOYCON_RIGHT = 2,      /* a right half is connected */
    NEBULA_JOYCON_LEFT_HELD = 4,  /* a left half's L is held */
    NEBULA_JOYCON_RIGHT_HELD = 8, /* a right half's R is held */
    NEBULA_JOYCON_PAIRED = 16,    /* a pair was just made: the screen closes in a moment */
    NEBULA_JOYCON_LEFT_PRESSES_SHIFT = 8,   /* 4 bits: the left halves' button presses, counted round */
    NEBULA_JOYCON_RIGHT_PRESSES_SHIFT = 12, /* 4 bits: the right halves' */
};

/* The hints name the keys or the buttons of what the player last used. A controller's buttons change, close, undo and
   apply as an Xbox controller's A, B, X and Y; a Switch controller's by their labels. */
enum {
    NEBULA_SETTINGS_INPUT_KEYBOARD = 0,
    NEBULA_SETTINGS_INPUT_XBOX,        /* Xbox, Steam and other controllers: A B X Y, LB RB */
    NEBULA_SETTINGS_INPUT_NINTENDO,    /* Switch Pro and Switch 2 Pro: A B X Y, L R */
    NEBULA_SETTINGS_INPUT_PLAYSTATION, /* cross circle square triangle, L1 R1 */
    NEBULA_SETTINGS_INPUT_TOUCH,       /* the finger: no key or button hints */
};

typedef struct NebulaSettingsRow {
    const char* label;
    const char* value;
    uint32_t flags; /* NEBULA_SETTINGS_ROW_* */
    uint16_t slider_steps;
    uint16_t slider_at;
    const char* mii; /* a Mii's ID whose face stands beside the row's button (NebulaMiiIcons); "" none */
    /* A card's picture (a choice with value_images): RGBA8, tightly packed, straight alpha; NULL none. With it, `mii` is the
       face drawn over the picture's head. */
    const uint8_t* thumb;
    uint16_t thumb_width;
    uint16_t thumb_height;
} NebulaSettingsRow;

/* The finger on a touch screen as Nebula's menus take it (menu_finger): the picture from -1 to 1 each way, left and top
   -1, as the pointer's (MR::getPointerPastPos). A touch that came and went between two reads shows as a new `touch` with
   `down` 0: a tap where it was lifted, or a flick. */
typedef struct NebulaMenuFinger {
    uint32_t touch;  /* counts the touches: a new value is a finger come down */
    uint32_t down;   /* 1 while it is on the screen */
    uint32_t moved;  /* 1 once it went past the display's touch slop since it came down: a drag, never a tap */
    float x, y;      /* where it is, or where it was lifted */
    float land_x, land_y; /* where it came down */
    float vx, vy;    /* its speed as it was lifted, in the same units a second (0 when it held still first) */
} NebulaMenuFinger;

/* The most parts a screen's place has (NebulaSettingsView's crumbs). */
#define NEBULA_SETTINGS_CRUMBS_MAX 3u

/* The settings footer's buttons (NebulaSettingsView's footer). */
enum {
    NEBULA_SETTINGS_FOOTER_PAGE = 0, /* Apply (NEBULA_SETTINGS_APPLY) and Back (NEBULA_SETTINGS_CLOSE) */
    NEBULA_SETTINGS_FOOTER_DONE,     /* one button with Apply's key: NEBULA_SETTINGS_APPLY (an import's result: Done) */
    NEBULA_SETTINGS_FOOTER_BACK,     /* one button with Back's key: NEBULA_SETTINGS_CLOSE (back, or a question's safe no) */
    NEBULA_SETTINGS_FOOTER_NONE,     /* none: the screen's answer is on its rows, or nothing is answered (a save written) */
};

typedef struct NebulaSettingsView {
    uint32_t open;
    uint32_t page;
    uint32_t page_count;
    const char* const* pages; /* `page_count` names */
    uint32_t controls_page;   /* the page whose rows are bindings (its hints differ) */
    uint32_t input;           /* what the player last used, for the hints: NEBULA_SETTINGS_INPUT_* */
    /* Changed by the host whenever anything else in the view changes: views with equal revisions are identical. */
    uint32_t revision;
    uint32_t total_rows;      /* the page's rows: `rows` holds all of them */
    const NebulaSettingsRow* rows;
    uint32_t selected;        /* counted from the page's first row */
    uint32_t selected_button; /* the selected row's, when it has buttons */
    /* The MODS page's lists (off, on): their lengths. */
    uint32_t mod_list_count[2];
    const char* help;
    uint32_t status; /* NEBULA_SETTINGS_STATUS_* */
    int32_t status_number;
    const char* status_text;
    const char* long_text; /* a license's page */
    /* A picture over the page (NEBULA_SETTINGS_STATUS_MOD_ABOUT): RGBA8 rows of picture_width texels, tightly packed,
       straight alpha; NULL when there is none. The same pointer holds the same picture; it stays until the revision
       changes. */
    const uint8_t* picture;
    uint32_t picture_width;
    uint32_t picture_height;
    uint32_t help_as_is; /* 1: `help` is already in the played language (a mod's refusal, as the validator words it):
                            shown as is, not translated */
    /* The benchmark's frames along the run (NEBULA_SETTINGS_STATUS_BENCHMARK_RESULTS' summary); 0 and NULL otherwise:
       `graph_columns` mean frame times and as many longest ones, in milliseconds, which the game draws as its two
       graphs (NebulaBenchmarkSummary.hpp), and the column each stage starts at (`graph_stage_count` of them, the
       first 0). */
    uint32_t graph_columns;
    const float* graph_mean_ms;
    const float* graph_longest_ms;
    uint32_t graph_stage_count;
    const uint32_t* graph_stage_starts;
    /* 1: the scene plays under the menu (a mod's live pause), given no controls, so the menu does not hold it; it holds
       it again at 0. */
    uint32_t scene_live;
    /* 1: `picture` is the page's header, over its text (a mod's banner on its first ABOUT page, at most
       NEBULA_ABOUT_HEADER_ROWS - 1 of the page's rows high, the last row the room under it); 0: it goes under the text. */
    uint32_t picture_header;
    /* 1: a question or a screen of its own is up (a window over the page, a mod's page, the mod log, an import's result,
       a MODS question, a save import): the pages are not turned, by key, button or swipe, until it is answered or left. */
    uint32_t locked;
    /* 1: changes wait to be applied: Apply and Undo have something to do. */
    uint32_t pending;
    /* A screen of its own: where it is, `crumb_count` parts shown in order in the pages' buttons' place, which do not
       show ("MODS", "LOG"). Each part is a host text, translated as the rows' are; the last one is a name, shown as is,
       when `crumb_last_name` is 1, the one before it when 2. With no parts the pages' buttons show. */
    uint32_t crumb_count;
    const char* crumbs[NEBULA_SETTINGS_CRUMBS_MAX];
    uint32_t crumb_last_name;
    /* The footer's buttons: NEBULA_SETTINGS_FOOTER_*. */
    uint32_t footer;
    /* NEBULA_SETTINGS_FOOTER_DONE's and _BACK's one button: its word, a host text translated as the rows' are (empty:
       Apply's or Back's own word). */
    const char* footer_word;
} NebulaSettingsView;

/* The rows of 18 units (the page's 12-unit letters, 1.5 apart) the ABOUT window's first page keeps for a header. */
#define NEBULA_ABOUT_HEADER_ROWS 6u

/* What a benchmark step measures (NebulaBenchmarkState). */
enum {
    NEBULA_BENCHMARK_PART_YOURS = 0, /* the player's settings */
    NEBULA_BENCHMARK_PART_PROBE,     /* one optional pass, alone, to price it */
    NEBULA_BENCHMARK_PART_AGAIN,     /* the first stage again, the device warmed up */
};

/* The run panel's line and bars (galaxy/benchmark_live.h, which the host checks these against): the line's pieces, and
   where a frame's time goes, the processor's parts first. */
enum { NEBULA_BENCHMARK_COLUMNS = 96, NEBULA_BENCHMARK_BUCKETS = 7, NEBULA_BENCHMARK_CPU_BUCKETS = 3 };
enum {
    NEBULA_BENCHMARK_BUCKET_GAME_THREAD,
    NEBULA_BENCHMARK_BUCKET_RENDER_THREAD,
    NEBULA_BENCHMARK_BUCKET_AUDIO,
    NEBULA_BENCHMARK_BUCKET_SCENE,
    NEBULA_BENCHMARK_BUCKET_RAY_TRACING,
    NEBULA_BENCHMARK_BUCKET_EFFECTS,
    NEBULA_BENCHMARK_BUCKET_OUTPUT,
};

/* A benchmark run as the game's run panel shows it (benchmark_state). */
typedef struct NebulaBenchmarkState {
    uint32_t step;       /* the step running, from 1 */
    uint32_t steps;      /* the run's steps */
    uint32_t part;       /* NEBULA_BENCHMARK_PART_* */
    uint32_t showing;    /* 1 while the step's stage is on screen (under the cover until play, warming up or measured); 0 while it
                            loads */
    uint32_t fps_tenths; /* pictures shown a second (every present) over the last second, in tenths; 0 not known */
    uint32_t progress;   /* the whole run, 0 to 10000, never going back */
    uint32_t stopping;   /* 1 once the player stopped it: the game starts again in a moment */
    uint32_t input;      /* what the player last used, for the stop hint: NEBULA_SETTINGS_INPUT_* */
    uint32_t cover;      /* black over the game, under the panel, 0 to 255: a step's settings change under full black */
    char stage[64];      /* the step's stage, the game's name for it (CosmosGardenGalaxy), NUL-ended */
    float frame_ms[NEBULA_BENCHMARK_COLUMNS];  /* the last moments, oldest first: the longest frame on screen in each 25
                                                  milliseconds; 0: none was shown */
    float bucket_ms[NEBULA_BENCHMARK_BUCKETS]; /* milliseconds for each shown picture; below 0: not known */
} NebulaBenchmarkState;

/* The player's input to the settings menu (settings_input); the keyboard and controllers reach it through the host. */
enum {
    NEBULA_SETTINGS_OPEN = 1,
    NEBULA_SETTINGS_CLOSE,       /* as B or Escape: it asks first when changes wait */
    NEBULA_SETTINGS_SELECT_PAGE, /* arg: the page */
    NEBULA_SETTINGS_SELECT_ROW,  /* arg: the row */
    NEBULA_SETTINGS_CHANGE,      /* arg: -1 or 1, the selected row's value; -2 or 2 the same, going round at its ends */
    NEBULA_SETTINGS_APPLY,
    NEBULA_SETTINGS_REVERT,
    NEBULA_SETTINGS_PRESS,       /* arg: the selected row's button */
    NEBULA_SETTINGS_MOVE_MOD,    /* the selected mod dropped: arg >> 16 the list (1 off, 2 on), its low 16 bits the place */
    NEBULA_SETTINGS_SET_VALUE,   /* arg: the step the selected setting's slider is dragged to */
    NEBULA_SETTINGS_PICK = 12,   /* arg: a press on the colour picker's picture (nebula_color::pack_press) */
    NEBULA_SETTINGS_GRID = 13,   /* arg: the picker's grid as drawn, its columns | lines in sight << 8 */
};

/* A Mii as the game draws it (the Mii library's character info): every part, colour, scale and position as a number,
   names UTF-16 (host byte order, 10 characters, unused ones 0), the create ID as a Mii file stores it. */
typedef struct NebulaMii {
    uint8_t sex, birth_month, birth_day, favorite_color, favorite, local_only, height, build;
    uint8_t face_type, face_color, face_texture;
    uint8_t hair_type, hair_color, hair_flip;
    uint8_t eye_type, eye_color, eye_scale, eye_rotate, eye_x, eye_y;
    uint8_t eyebrow_type, eyebrow_color, eyebrow_scale, eyebrow_rotate, eyebrow_x, eyebrow_y;
    uint8_t nose_type, nose_scale, nose_y;
    uint8_t mouth_type, mouth_color, mouth_scale, mouth_y;
    uint8_t mustache, beard_type, beard_color, beard_scale, beard_y;
    uint8_t glass_type, glass_color, glass_scale, glass_y;
    uint8_t mole_type, mole_scale, mole_x, mole_y;
    uint16_t name[10];
    uint16_t creator[10];
    uint8_t create_id[8];
} NebulaMii;

/* The channels a target pass's picture carries for the textures that sample it (NEBULA_PASS_DRAW's target). */
typedef enum NebulaTargetChannels {
    NEBULA_TARGET_RGBA = 0,  /* colour and alpha */
    NEBULA_TARGET_ALPHA = 1, /* alpha, read in every channel */
    NEBULA_TARGET_RED = 2,   /* red, read in every channel */
    NEBULA_TARGET_RGB = 3    /* colour, alpha read as one */
} NebulaTargetChannels;

/* What the calling thread has spent so far on a load's file and registration work (load_cost; --diagnostics
   scene-loads reads the difference over each measured phase). */
typedef struct NebulaLoadCost {
    uint64_t page_reads;     /* major page faults: pages the system read from the drive (0 where it does not count them
                                per thread) */
    uint64_t register_ns;    /* inside model_register, mesh_register and texture_register; counted only under
                                --diagnostics scene-loads */
    uint32_t registers;      /* those calls */
    uint32_t reserved;
    uint64_t convert_ns;     /* of register_ns: images turned on the CPU into a format the GPU samples (BC1 blocks
                                where the GPU has no BC1); counted only under --diagnostics scene-loads */
} NebulaLoadCost;

/* device_sign's index for the other line the host puts over the picture: why the headset could not be used
   (NebulaDeviceSign::drawNotice). 0 while there is none. (A screenshot's own words were here too, until its card had
   them: screenshot_notice.) */
#define NEBULA_SIGN_SCREENSHOT 0x80000000u

/* What became of a screenshot (screenshot_notice). */
#define NEBULA_SCREENSHOT_SAVED 1u  /* `file` was written; else the picture could not be saved */
#define NEBULA_SCREENSHOT_FOLDER 2u /* its folder can be opened from the card (a computer, and the folder is there) */
#define NEBULA_SCREENSHOT_OPENED 4u /* the card was clicked and the folder opened: it leaves */
typedef struct NebulaScreenshotNotice {
    uint32_t id; /* another for each screenshot, never 0 */
    uint32_t flags;
    char file[64]; /* the file's name, UTF-8; empty when none was written */
} NebulaScreenshotNotice;

/* svc.xr: what the host's OpenXR session located last (galaxy/render/xr_bridge.h). Metres, in the runtime's local space:
   x right, y up, z back; orientations x, y, z, w; fov radians, all positive: left, right, up, down. */
typedef struct NebulaXrEye {
    float position[3];
    float orientation[4];
    float fov[4];
} NebulaXrEye;

typedef struct NebulaXrHand {
    float position[3];
    float orientation[4];
    float stick[2];
    float trigger, grip;
    uint32_t buttons; /* LUMA_XR_BUTTON_* */
    uint32_t tracked;
} NebulaXrHand;

typedef struct NebulaXrSample {
    uint32_t serial; /* of the located frame; a frame list's eye pictures name it */
    uint32_t ready;  /* 0: the session has located nothing yet */
    float head_position[3];
    float head_orientation[4];
    NebulaXrEye eyes[2];
    NebulaXrHand hands[2];
} NebulaXrSample;

/* What RetroAchievements reads of the game (retro_frame), as the game holds it at the end of a step. The host lays it out
   as the Wii's memory would hold it (runtime/src/retro_achievements_memory.cpp). */
#define NEBULA_RETRO_GALAXIES 64u
#define NEBULA_RETRO_FLAG_BYTES 64u
#define NEBULA_RETRO_VALUES 64u
typedef struct NebulaRetroGalaxy {
    char name[48];
    int32_t star_num;
    uint8_t stars_owned;   /* a bit for each scenario, bit n for scenario n */
    uint8_t visited;
    uint8_t pad[2];
    uint16_t max_coins[8];
} NebulaRetroGalaxy;
typedef struct NebulaRetroState {
    uint32_t in_play;          /* 1: a save file is in play on a stage that has finished loading */
    uint32_t file_generation;  /* changes whenever another file, or another copy of one, is in play */
    char scene[32];
    char stage[32];
    int32_t scenario;
    int32_t selected_scenario;
    uint8_t mario;             /* 1 Mario, 0 Luigi */
    uint8_t story_progress;
    uint16_t lives;
    uint32_t star_bits;        /* stored in the save */
    int32_t stage_star_bits;   /* collected in the stage in play */
    int32_t stage_coins;
    uint32_t galaxy_count;
    uint32_t flag_bits;        /* the game event flags' count */
    uint32_t value_count;
    uint8_t flags[NEBULA_RETRO_FLAG_BYTES];
    uint16_t values[NEBULA_RETRO_VALUES];
    NebulaRetroGalaxy galaxies[NEBULA_RETRO_GALAXIES];
} NebulaRetroState;

/* ---- svc.display's outputs (NebulaHostServices.output_*) ---- */
#define NEBULA_OUTPUTS_MOST 3u
#define NEBULA_OUTPUT_NAME_MOST 128u

typedef struct NebulaOutputScreen {
    uint64_t id;             /* the same while it stays connected; never 0 */
    uint32_t width, height;  /* pixels, as it is turned now */
    float hz;                /* 0: not known */
    float dpi_scale;
    uint32_t orientation;    /* LUMA_DISPLAY_LANDSCAPE to PORTRAIT_FLIPPED */
    float safe[4];           /* pixels: left, top, right, bottom */
    uint32_t primary;        /* the one the game's own window is on */
    uint32_t touch;
    char name[NEBULA_OUTPUT_NAME_MOST];  /* UTF-8 */
} NebulaOutputScreen;

enum {
    NEBULA_OUTPUT_SECONDARY = 0,  /* fills a second screen */
    NEBULA_OUTPUT_WINDOW = 1,
    /* NebulaOutputDesc.flags */
    NEBULA_OUTPUT_RESIZABLE = 1,
    NEBULA_OUTPUT_BORDERLESS = 2,
    NEBULA_OUTPUT_ON_TOP = 4,
    /* output_open's errors */
    NEBULA_OUTPUT_NO_SCREEN = -1,  /* no second screen, or no screen of that id */
    NEBULA_OUTPUT_BUSY = -2,       /* another output fills that screen */
    NEBULA_OUTPUT_NO_WINDOWS = -3, /* the system has none, or there is no renderer */
    NEBULA_OUTPUT_MOST_OPEN = -4,
};

typedef struct NebulaOutputDesc {
    uint32_t kind;
    uint32_t flags;
    uint64_t screen;         /* 0: as LumaDisplayDesc.screen */
    uint32_t width, height;  /* a window's picture, pixels; 0: half the screen's */
    char title[NEBULA_OUTPUT_NAME_MOST];
} NebulaOutputDesc;

typedef struct NebulaOutputState {
    uint32_t kind;
    uint32_t width, height;  /* pixels; 0 before it first shows */
    float hz;
    float dpi_scale;
    uint32_t orientation;
    float safe[4];
    uint32_t showing;        /* it has a surface and is not minimized */
    uint32_t focused;
    uint64_t screen;
    uint64_t pictures;       /* pictures presented on it */
} NebulaOutputState;

/* NebulaOutputEvent.kind has LUMA_DISPLAY_EVENT_*'s values (luma_display.h). */
typedef struct NebulaOutputEvent {
    uint32_t kind;
    uint32_t output;         /* NEBULA_OUTPUTS_MOST for a screen's */
    uint64_t value;          /* as LumaEvent.value there */
    float x, y;              /* a pointer's place, 0 to 1 */
    float pressure;
    uint32_t finger;
    uint32_t buttons;        /* down after it */
    uint32_t flags;          /* NEBULA_OUTPUT_POINTER_* */
    float wheel_x, wheel_y;  /* notches */
} NebulaOutputEvent;

enum {
    NEBULA_OUTPUT_POINTER_INSIDE = 1,
    NEBULA_OUTPUT_POINTER_DOWN = 2,
    NEBULA_OUTPUT_POINTER_ERASER = 4,
    NEBULA_OUTPUT_POINTER_CANCELLED = 8,
    /* Moves the game folds into its own state and no mod's function is called for (kind values past the interface's). */
    NEBULA_OUTPUT_EVENT_MOUSE_MOVE = 256,  /* flags INSIDE: over it now */
    NEBULA_OUTPUT_EVENT_PEN_HOVER = 257,   /* flags INSIDE: in reach now */
};

typedef struct NebulaOutputPicture {
    float resolution_scale;  /* the scene's, 0.25 to 2 */
    uint32_t clear;          /* 0xRRGGBBAA */
    uint32_t width, height;  /* the output's size the list was built for (NebulaOutputState): shown whole, centred, in any other */
} NebulaOutputPicture;

typedef struct NebulaHostServices {
    uint32_t version;
    uint32_t size;
    void* user;

    /* One line of the game's log, without a trailing newline. */
    void (*log)(void* user, const char* text);
    /* The game cannot go on (a failed load or check, a native-layer error): the host reports `text` with
       its own diagnostics and ends the process. Does not return. */
    void (*fatal)(void* user, const char* text);
    /* The module's own bookkeeping memory, outside its arenas. */
    void* (*heap_alloc)(void* user, size_t size);
    void* (*heap_realloc)(void* user, void* data, size_t size);
    void (*heap_free)(void* user, void* data);

    /* The game's files: the file or folder at `path` ("/StageData/EggStarGalaxy", an archive's folder: from the root, '/' at a name's start
       returning to it, "." and ".." steps, letters in either case, a name followed by '/' a folder): 0 when there is
       none. */
    int (*asset_find)(void* user, const char* path, NebulaAssetEntry* entry);
    /* As asset_find, the game's own file or folder under any mod's: 0 when the game has none. */
    int (*asset_find_game)(void* user, const char* path, NebulaAssetEntry* entry);
    /* The entry with file-table index `index`: 0 when there is none. */
    int (*asset_entry)(void* user, int32_t index, NebulaAssetEntry* entry);
    /* The `child`-th entry of the folder `folder`, in the table's order: 0 past the last. */
    int (*asset_child)(void* user, int32_t folder, uint32_t child, NebulaAssetEntry* entry);
    /* Reads `size` bytes at `offset` of a file into dst, before it returns: the bytes read, or -1. */
    int32_t (*asset_read)(void* user, int32_t file, uint64_t offset, uint32_t size, void* dst);
    /* The game's memory (NebulaArena): addresses to itself, null if there are none; memory for part of them, zeroed; given back
       with the addresses kept; all of it given back. */
    void* (*memory_reserve)(void* user, uint64_t size);
    int (*memory_commit)(void* user, void* start, uint64_t size);
    void (*memory_decommit)(void* user, void* start, uint64_t size);
    void (*memory_release)(void* user, void* start, uint64_t size);
    /* A file's bytes in the mapped store, read-only, for the process's life, on their way into memory when this returns
       (call it where a wait for the drive does no harm); null if there is no such file. */
    const void* (*asset_map)(void* user, int32_t file);
    /* A file's bytes as the game's own memory: writes stay in this process. Null if it cannot be had (read the file then).
       Each ends with asset_unmap. */
    void* (*asset_map_private)(void* user, int32_t file);
    void (*asset_unmap)(void* user, void* data, uint64_t size);
    /* The game's id ("RMGE01", "RMGP01", "RMGJ01" or "RMGK01", NUL-terminated), valid for the process's life: the release
       whose few differences the module follows (NebulaRegion.hpp) and whose folder holds its saves. */
    const char* (*game_id)(void* user);

    /* Blocks the game's main loop until its next frame is due: 60 a second, on the display's own refresh where the host
       has one; a frame that ran long starts at once. */
    void (*frame_wait)(void* user);
    /* The next frame has begun: whether the output is black, and the frames so far. The newest picture goes to the screen. */
    void (*frame_begun)(void* user, int black, uint32_t frames);

    /* Starts a save file operation without blocking; the request's name, buffer, length and status stay valid until
       its status leaves NEBULA_SAVE_PENDING (the host writes it from its own thread). */
    void (*save_request)(void* user, const NebulaSaveRequest* request);

    /* A setting of the player's system (NEBULA_SETTING_*). */
    uint32_t (*system_setting)(void* user, uint32_t item);

    /* Input. `device` gets player `player`'s controller; with `max` > 0 `samples` gets its samples since the last
       read, oldest first, one taken now and one every 10 ms before it (at most `max`, the newest kept): the count. */
    uint32_t (*input_read)(void* user, uint32_t player, NebulaInputDevice* device, NebulaInputSample* sample);
    void (*input_control)(void* user, uint32_t player, uint32_t what, uint32_t value);
    /* Player `player`'s remote speaker: `count` 16-bit samples at 6 kHz, as the game mixes them. */
    void (*speaker_samples)(void* user, uint32_t player, const int16_t* samples, uint32_t count);

    /* Audio, on the host's audio clock (nebula_game_sound_frame). voices_setup hands over the voices and the four effect lines (they stay the
       game's; the mixer reads and advances them in voices_mix).
       voices_mix mixes one subframe at `gain`; voices_frame ends a frame: the subframes mixed since the last call, with
       the movie's sound for them, go to the output. */
    void (*voices_setup)(void* user, NebulaVoice* voices, uint32_t count, const NebulaEffectLine* effects);
    void (*voices_mix)(void* user, float gain, uint32_t used); /* `used`: voices past this have never played */
    void (*voices_frame)(void* user);
    /* The game's voices grew, on the audio clock between two voices_mix calls: the first `count` of the old array copied to
       the start of `voices`, which the mixer reads from now on (the device stays open). */
    void (*voices_grow)(void* user, NebulaVoice* voices, uint32_t count);
    /* The movie player's sound, on the game thread. movie_audio_open: a movie with sound opens, its samples at `rate` Hz
       (NEBULA_MOVIE_AUDIO_LOWEST_RATE to NEBULA_MOVIE_AUDIO_HIGHEST_RATE; the mixer resamples them to the output's), `mono` 1
       for mono output (both sides their mean at -3 dB); the gain is 1. movie_audio queues one frame's audio record (its stereo
       sample count, u32, then the samples, PCM16, left and right in turn, of the track played) for the mixer: 1, or 0 when
       NEBULA_MOVIE_AUDIO_QUEUE_FRAMES already wait or the record is malformed (nothing taken); a null record returns the
       frames there is room for. movie_audio_gain: the sound's gain (linear, 0 to 1), reached in a straight line over
       `milliseconds` (at most 60000). movie_audio_control: NEBULA_MOVIE_AUDIO_*. movie_audio_position: where the output has
       reached in the sound since the movie opened or was reset, in frames and the fraction of the one being heard. */
    void (*movie_audio_open)(void* user, uint32_t rate, uint32_t mono);
    int (*movie_audio)(void* user, const void* record, uint32_t size);
    void (*movie_audio_gain)(void* user, float gain, uint32_t milliseconds);
    void (*movie_audio_control)(void* user, uint32_t what);
    double (*movie_audio_position)(void* user);
    void (*sound_clock)(void* user, uint32_t what, uint32_t value);

    /* The HOME Menu (NEBULA_HOME_MENU_*). */
    int (*home_menu)(void* user, uint32_t what, uint32_t value);



    /* Game state the host's controls follow (NEBULA_CONTEXT_*), reported when it changes. */
    void (*game_context)(void* user, uint32_t what, int32_t value);

    /* The game closes, or starts again from its boot, with pending saves written. Do not return. */
    void (*app_exit)(void* user);
    void (*app_restart)(void* user);
    /* The game's memory is ready, and nothing of it has run: the mods' code starts. */
    void (*mods_start)(void* user);
    /* What the mods add to a folder the game has: asset_child doesn't list these. */
    int (*asset_added_child)(void* user, const char* path, uint32_t child, NebulaAssetEntry* out);

    /* Once per game scene frame (before its 3D): a travel the player asked for in the settings' galaxy select
       (NEBULA_GALAXY_TRAVEL_*), with `stage` (`capacity` bytes) and `star` filled, or NEBULA_GALAXY_TRAVEL_NONE. */
    int (*galaxy_travel)(void* user, char* stage, uint32_t capacity, int32_t* star);

    /* The output's shape latched at this frame, after frame_begun: width << 16 | height (only the ratio counts), or 0
       for 16:9. */
    uint32_t (*display_extent)(void* user);
    /* A Nebula option (NEBULA_OPTION_*), read when the game needs it. */
    uint32_t (*option)(void* user, uint32_t what);
    /* The stage being played (MR::getCurrentStageName), before each 3D scene's begin marker. */
    void (*game_stage)(void* user, const char* name);
    /* A movie (MovieStream): its disc path and NEBULA_MOVIE_OPENING when it opens (with its cooked file, NMOV, as
       mapped, once the game has it), each frame it draws (the frame within the movie, its frame rate, the file, the
       picture's `width` x `height`), NEBULA_MOVIE_NONE when it closes. The host decodes the frame (or a replacement
       video's frame of the same time) into the planes NEBULA_TEXTURE_MOVIE_Y, _U and _V the movie quad samples. */
    void (*movie_frame)(void* user, const char* name, int32_t frame, float frame_rate, const void* data, uint64_t size,
                        uint32_t width, uint32_t height);
    /* What the player is doing, for Discord: the galaxy and the star (UTF-16, the game's own text in the played
       language; either may be NULL) and the Power Stars collected (-1: not in a file). Reported when it changes. */
    void (*presence)(void* user, const uint16_t* galaxy, const uint16_t* star, int32_t power_stars);
    /* An achievement the save data meets (galaxy::achievements' id): 1 when it was not unlocked before, with its
       English name (UTF-16, NUL-terminated, at most `capacity` units; `name` may be NULL); else 0. */
    int (*achievement)(void* user, const char* id, uint16_t* name, uint32_t capacity);
    /* The day an achievement was unlocked in the player's time zone (year * 10000 + month * 100 + day); 0 when it is
       locked; 1 when it is unlocked on a day that cannot be read. */
    int32_t (*achievement_date)(void* user, const char* id);
    /* The achievements the running mods add (their luma.json "achievements"): how many, for this run. */
    int32_t (*mod_achievement_count)(void* user);
    /* One of them by its place: its key for achievement_date ("mod:<mod>/<id>"), its name, what earns it and its mod's
       name (UTF-8, in the played language, kept for the run), and in `hidden` 1 when the board lists it only once
       unlocked. 0 past the last. */
    int32_t (*mod_achievement)(void* user, int32_t index, const char** key, const char** name, const char** description,
                               const char** mod, int32_t* hidden);
    /* A mod achievement unlocked since the last call (a plugin's unlock_achievement, or the event it waits for), for
       its pop-up: its place; -1 when none. */
    int32_t (*mod_achievement_unlocked)(void* user);
    /* Nebula's all-time counters across save files (galaxy::stats: "jumps", "spins", "deaths"...): `delta` added, or
       the count. */
    void (*stat_add)(void* user, const char* name, uint64_t delta);
    uint64_t (*stat_get)(void* user, const char* name);
    /* The settings menu as it stands (NebulaSettingsView); while the game draws it, the host draws none of its own. */
    void (*settings_view)(void* user, NebulaSettingsView* view);
    /* The pointer's input to the settings menu (NEBULA_SETTINGS_*). */
    void (*settings_input)(void* user, uint32_t action, int32_t arg);
    /* 1 while a Nebula screen with small text shows (the settings menu, the achievement board): the 2D layer at the
       window's resolution whatever the HUD's; 0 after. */
    void (*sharp_2d)(void* user, uint32_t on);
    /* The button icons as the player's controller and the setting have them now (NebulaButtonIcons). */
    void (*button_icons)(void* user, NebulaButtonIcons* icons);
    /* The lines of the 2D layer as last drawn (the window's while sharp_2d is on); 0 before the first frame. */
    uint32_t (*layer_2d_lines)(void* user);
    /* The mouse wheel's turn since the last call, in 120ths of a notch (positive away from the player), while no screen
       of the host's takes it: the achievement board scrolls by it. */
    int32_t (*pointer_wheel)(void* user);
    /* The settings' galaxy select (ADVANCED page): its galaxy `index` (the game's stage name in `id`, `capacity` bytes,
       and its enterable stars in `stars`): 1, or 0 past the last. */
    int (*galaxy_select_stage)(void* user, uint32_t index, char* id, uint32_t capacity, uint32_t* stars);
    /* 1 while the galaxy select waits for its names (galaxy_select_name), else 0. */
    int (*galaxy_select_names_wanted)(void* user);
    /* A name for the galaxy select in the game's own words in the played language (UTF-16, NUL-terminated): galaxy
       `index`'s (`star` 0) or its star's. */
    void (*galaxy_select_name)(void* user, uint32_t index, uint32_t star, const uint16_t* name);
    /* The Miis in the player's Mii library (any number; nebula_game_mii_changed says when it changed). */
    uint32_t (*mii_count)(void* user);
    /* The library's Mii at `place` (0 to mii_count - 1): 1 when there is one (`mii` filled when not NULL), 0 past
       its Miis. */
    int32_t (*mii_record)(void* user, uint32_t place, NebulaMii* mii);
    /* Nanoseconds on a steady clock from an arbitrary start (never 0): the game's durations and pacing. */
    uint64_t (*clock_ns)(void* user);
    /* The local date and time now: nanoseconds from 2000-01-01 00:00 local time (the game's clock counts from
       there; the game's saves store times in its unit). */
    int64_t (*calendar_ns)(void* user);
    /* Deterministic test mode only (NULL otherwise; GALAXY_TEST_DETERMINISTIC): the game's time is its frames. The host
       takes one frame's audio ticks and clock and returns, so frames follow the game's own pace and every run of a build is the same. The
       game's clock advances one frame per call. */
    void (*test_frame_step)(void* user);
    /* A model file (NMDL) the game loaded: its meshes get ids `*first_mesh` on, in file order. The file stays mapped
       until model_free. Returns the model's id. */
    uint32_t (*model_register)(void* user, const void* file, uint32_t* first_mesh);
    void (*model_free)(void* user, uint32_t model);
    /* Vertices and indices a site built once. The renderer takes a copy. */
    uint32_t (*mesh_register)(void* user, const NebulaFrameMesh* mesh);
    void (*mesh_free)(void* user, uint32_t mesh);
    /* An image as the game has it. The renderer takes a copy before this returns. */
    uint32_t (*texture_register)(void* user, const NebulaTextureImage* image);
    /* The image's bytes changed: the renderer takes a copy before this returns. */
    void (*texture_update)(void* user, uint32_t texture, const void* bytes, uint32_t size);
    void (*texture_free)(void* user, uint32_t texture);
    /* A texture a pass draws into: empty until then. Its id has NEBULA_TEXTURE_TARGET set. */
    uint32_t (*texture_target)(void* user);
    /* The textures a draw reads and how, by what they are. */
    uint32_t (*texture_table)(void* user, const NebulaFrameTexture* list, uint32_t count);
    /* A material's constants that do not change; the renderer takes a copy. */
    uint32_t (*material_register)(void* user, const float (*rows)[4], uint32_t vertex_rows, uint32_t pixel_rows);
    /* A material form's block and each row's source (CBLK and CROW, FRAME-MODEL 2.11): the slot step 3's new path names,
       its rows taking the values the list carries where `sources` names them. The renderer takes copies of both. */
    uint32_t (*material_form_register)(void* user, const float (*rows)[4], const struct NebulaModelRowSource* sources,
                                       uint32_t vertex_rows, uint32_t pixel_rows);
    /* `desc->input_count` NebulaLayoutInput at `inputs` (any count); the renderer takes copies of both. */
    uint32_t (*pipeline_register)(void* user, const NebulaPipelineDesc* desc, const NebulaLayoutInput* inputs);
    /* The frame's list. The renderer owns it until it sets `released`; nothing waits. */
    void (*submit_frame)(void* user, NebulaFrameList* list);
    /* The players input_read serves (0 to this - 1), fixed for the session. */
    uint32_t (*input_players)(void* user);
    /* The player chose to pause the game when its window loses focus (runtime settings, focus_loss) and the window has: 1 once
       per loss, then 0. The game asks only while it could open its pause menu, and opens it as the pause button does. A
       request the game did not take (a cutscene, a wipe) lapses when the window is in front again. */
    int (*take_pause_request)(void* user);
    /* draw.post (services/draw.md): a mod's post program compiled for this device. `text` is the cooked program's text
       (LumaLink's part: its params over post_params, the mod's `float4 post(PostIn i)`), `size` bytes, not NUL-ended;
       the host adds its prelude (PostIn, scene, scene_texel, depth, motion, post_params, the bindings) and its entry.
       `reads`: LUMA_DRAW_POST_READS_*. NEBULA_POST_* and *program; `error` holds the compiler's first error, NUL-ended
       within `error_capacity`. Game thread. */
    int32_t (*post_register)(void* user, const void* text, uint32_t size, uint32_t reads, uint32_t* program, char* error,
                             uint32_t error_capacity);
    /* The program freed, after the lists that name it are released. Game thread. */
    void (*post_free)(void* user, uint32_t program);
    /* While a benchmark runs (Nebula --benchmark 1): `state` filled, 1; else 0 and nothing written. The game shows its
       run panel from it; the host takes the stop (Escape, a controller's B, Android's back). Game thread. */
    int32_t (*benchmark_state)(void* user, NebulaBenchmarkState* state);
    /* Once as a game scene is made, before any of its actors: not 0 when a benchmark run in the running game asked for this
       very scene (its stage and star, made for the first time, under the run's black). The scene then starts in play: no
       opening tour, no flight in, no welcome. Game thread. */
    uint32_t (*benchmark_arrival)(void* user, const char* stage, int32_t scenario);
    /* The finger on a touch screen, for Nebula's menus (NebulaMenuFinger): 1 and `finger` filled while a finger is the
       pointer, 0 while a mouse moved last or none has touched. Game thread. */
    int32_t (*menu_finger)(void* user, NebulaMenuFinger* finger);
    /* The picture interval in nanoseconds: how often the display takes a picture as the frame pacer leaves it (the
       vblank grid's slot, or one over the pacer's rate where its own clock runs); 0 with no slot clock (no in-between
       pictures, an unlimited rate), and on a host with no display. Any thread. */
    uint64_t (*picture_interval_ns)(void* user);
    /* The calling thread's load costs so far (NebulaLoadCost). Any thread. */
    void (*load_cost)(void* user, NebulaLoadCost* cost);
    /* Reads `size` bytes at `offset` of a file into dst without waiting: returns at once, from any thread, with no lock.
       The host's own reader thread reads it and then stores *status with release ordering: the bytes read, or
       NEBULA_READ_FAILED (no such file, past its end, the drive failed). Until then *status is NEBULA_READ_PENDING and dst
       is the reader's. Reads finish in the order they were made. Load *status with acquire ordering. Returns (and stores)
       NEBULA_READ_PENDING when the read is queued, NEBULA_READ_BUSY when too many reads wait (nothing is read: ask again
       later). */
    int32_t (*asset_read_async)(void* user, int32_t file, uint64_t offset, uint32_t size, void* dst, int32_t* status);
    /* The language folder the game plays this session, fixed at the first call: the player's language setting as the
       data holds it (UsEnglish, EuGerman, JpJapanese, a language pack's EuPortuguese). Written into `folder` with its 0;
       returns its length, 0 when it does not fit in `capacity` bytes. Game thread. */
    uint32_t (*language_folder)(void* user, char* folder, uint32_t capacity);
    /* The column of localization/NebulaText.tsv Nebula's own words are in this session (UsEnglish, KrKorean, CnSimpChinese),
       fixed with language_folder: the player's language, which the disc need not have. Written and returned as
       language_folder's. Game thread. */
    uint32_t (*text_column)(void* user, char* column, uint32_t capacity);
    /* The sign of the microphone or camera number `index` a mod has open now, in the player's language with the mod's own
       name, UTF-8 ("Voice Chat is using the microphone"), written with its terminator; its length, 0 past the last (and
       for one that does not fit). Asked each picture (NebulaDeviceSign). Game thread. */
    uint32_t (*device_sign)(void* user, uint32_t index, char* text, uint32_t capacity);
    /* The game step's worker threads (P-040): work(context, first, last) over items [0, count) in ranges of `grain`
       items (the last may be shorter; a range may also be several of them, or the whole pass), each starting at a multiple
       of `grain`, on the host's worker threads and on the calling thread, each item once; returns once every item is
       done, with their writes visible to the caller. Items must be independent: work writes only its own items'
       results, never allocates, never calls the host and never runs game code with effects (the game applies the
       results in its own order after). One pass is apart (G3.6 part 2c-3): the frame list's category runs, each
       recorded by its own writer, whose draws allocate (the game's memory, then under its lock) and call the host's
       heap and registries (texture, material, pipeline), which take their own locks. A host may run it all on the
       caller. Game thread. */
    void (*parallel_for)(void* user, uint32_t count, uint32_t grain,
                         void (*work)(void* context, uint32_t first, uint32_t last), void* context);
    /* A file the game will load soon: the host reads its bytes into the system's file cache on its own thread and
       returns at once, so the later asset_map, asset_map_private or asset_read of it does not wait for the drive. It
       changes nothing the game reads; a file that is not there is passed over. Any thread. */
    void (*asset_read_ahead)(void* user, int32_t file);
    /* A mod's input action (a key option of its luma.json, services/input.md) as the player presses it now, for its
       keycap: on the controller the button icons show, the player's first binding there, else its default there (the
       keyboard's key, or its game controls joined by '+'). Short names as Controls shows them ("F5", "W",
       "MouseMiddle", "Minus+Plus"). Written with its 0 into `text`; returns its length, 0 when the mod has no such
       action, it has nothing on that controller, or it does not fit in `capacity` bytes. Game thread. */
    uint32_t (*mod_action_keys)(void* user, const char* mod_id, const char* action, char* text, uint32_t capacity);
    /* save.session (galaxy/session_saves.h), game thread: where the save requests that follow go. No request may be
       pending. NEBULA_SAVE_SESSION_MEMORY starts from no files. 0, nothing changed: a benchmark runs on its own files. */
    uint32_t (*save_session)(void* user, uint32_t mode);
    /* svc.achievements, game thread. achievement_register: a mod's achievement ("mod:<mod_id>/<id>") from now to the
       run's end, listed with the manifests' (mod_achievement); a key already listed takes the new words. 0: the host
       keeps none, or the mod has its most. achievement_mod_unlock: 1 newly unlocked (its pop-up follows,
       mod_achievement_unlocked), 0 already, -1 no such achievement. achievement_by: who gave an unlocked one. */
    uint32_t (*achievement_register)(void* user, const char* mod_id, const char* id, const char* name,
                                     const char* description, uint32_t hidden);
    int32_t (*achievement_mod_unlock)(void* user, const char* key);
    void (*achievement_by)(void* user, const char* id, const char* by);

    /* ---- draw.view 1.4 ---- */
    /* The graphics card's memory still free of what the system gives this process (the test's budget where one is set),
       in bytes; UINT64_MAX where the renderer cannot say. Game thread. Read only when size reaches past it. */
    uint64_t (*video_free_bytes)(void* user);

    /* svc.xr (luma_xr.h): the player's OpenXR runtime. Game thread. xr_present: a runtime is registered (nothing is
       loaded). xr_start: 0 when the runtime has started and has a headset. xr_sample: 0 when the runtime ended or failed
       the session. */
    int32_t (*xr_present)(void* user);
    int32_t (*xr_start)(void* user);
    void (*xr_stop)(void* user);
    int32_t (*xr_sample)(void* user, NebulaXrSample* sample);
    void (*xr_haptic)(void* user, uint32_t hand, float amplitude, float seconds);
    /* A Wii Mii record (74 bytes, as a .mii file) and a NebulaMii, each made from the other (the mii service 1.1).
       mii_decode takes any 74 bytes, applies what a Wii fixes before it keeps a Mii and checks nothing else: the game
       checks the Mii (Mii::isValid) before it uses one. Any thread. */
    void (*mii_decode)(void* user, const uint8_t* record, NebulaMii* mii);
    void (*mii_encode)(void* user, const NebulaMii* mii, uint8_t* record);
    /* The memory all save states together may take (svc.state; nebula_state_budget.h), 0: no limit. Game thread. */
    uint64_t (*state_budget)(void* user);
    /* What became of the player's last screenshot, for its card (NebulaScreenshotToast): 0 and nothing written while there
       is none, or another one is on its way. The same one is given until the next: its id tells them apart. Asked each
       frame. Game thread. */
    uint32_t (*screenshot_notice)(void* user, NebulaScreenshotNotice* notice);
    /* Before the card is drawn into a frame: its left, top, right and bottom sides across and down the picture, 0 to 1;
       `opens` 1 when a click on it is to open the pictures' folder. 0: not now, a screenshot is about to be taken, and none
       may show the card. `sides` null: the card is off the screen. Game thread. */
    uint32_t (*screenshot_card)(void* user, const float* sides, uint32_t opens);
    /* RetroAchievements (off unless the player turns it on). Game thread. retro_wanted: 1 while the game is to give
       retro_frame each step. retro_unlocked: an unlock not yet shown, its title as UTF-8 with its 0 into `title`, taken
       once; 0 when none waits. */
    uint32_t (*retro_wanted)(void* user);
    void (*retro_frame)(void* user, const NebulaRetroState* state);
    int32_t (*retro_unlocked)(void* user, char* title, uint32_t capacity);

    /* svc.display (luma_display.h): second screens and windows, "outputs". Game thread; none of these waits for the
       render thread, a window or the graphics card. Before the first call nothing of it runs.
       output_screens: the system's screens, the game's own first, up to `capacity` of them written; returns how many there are.
       output_open: an output 0 to NEBULA_OUTPUTS_MOST - 1 from now to its NEBULA_OUTPUT_EVENT_CLOSED or output_close, or a
       NEBULA_OUTPUT_* error below 0; its window comes later (NebulaOutputState.showing).
       output_state: 0 and nothing written for one that is not open.
       output_change: a window's title, size and flags as `desc` has them (its kind and screen are not read); 0 for a second screen.
       output_event: the oldest event not yet taken; 0: none.
       output_submit: the picture of `output` as a frame list of its own, after the step's own list (submit_frame); the
       host releases it (nebula_frame_list_release), shown or not. */
    uint32_t (*output_screens)(void* user, NebulaOutputScreen* out, uint32_t capacity);
    int32_t (*output_open)(void* user, const NebulaOutputDesc* desc);
    void (*output_close)(void* user, uint32_t output);
    int32_t (*output_state)(void* user, uint32_t output, NebulaOutputState* out);
    int32_t (*output_change)(void* user, uint32_t output, const NebulaOutputDesc* desc);
    int32_t (*output_event)(void* user, NebulaOutputEvent* out);
    void (*output_submit)(void* user, uint32_t output, const NebulaOutputPicture* picture, struct NebulaFrameList* list);
} NebulaHostServices;

/* asset_read_async's status while the read waits, and its errors (a done read's status is its bytes, 0 or more). */
enum {
    NEBULA_READ_PENDING = -1,
    NEBULA_READ_FAILED = -2,
    NEBULA_READ_BUSY = -3,
};


enum {
    NEBULA_MOVIE_NONE = -1,
    NEBULA_MOVIE_OPENING = -2,
};

/* The movie quad's planes (movie_frame), ids no image has: images number from 1 up, render targets have the top bit. */
#define NEBULA_TEXTURE_MOVIE_Y 0x7FFFFF00u
#define NEBULA_TEXTURE_MOVIE_U 0x7FFFFF01u
#define NEBULA_TEXTURE_MOVIE_V 0x7FFFFF02u

enum {
    NEBULA_CONTEXT_STAR_POINTER_MODE = 1, /* StarPointerOnOffController's mode (-1 none): menus and play */
    NEBULA_CONTEXT_TILT_SECTION,          /* 0 none, 1 Mario on a Star Ball, 2 on a Ray: tilt steers */
    NEBULA_CONTEXT_FRAME_GENERATION,      /* each frame: 1 while the game shows play (no menu, window or full-screen
                                             page): DLSS Frame Generation may add frames (NebulaFrameGen) */
    NEBULA_CONTEXT_TOUCH_TARGET,          /* each frame, on a touch screen, for each thing in reach the pointer grabs (a pull
                                             star): its circle on the screen, bits 0-11 x and 12-23 y (0..4095 across), bits
                                             24-31 the radius (255: the screen's height) */
    NEBULA_CONTEXT_SCREEN_COVERED,        /* each frame: 1 while a system or scene wipe is fully closed (MR::isScreenCoveredByWipe)
                                             or a reset has faded the screen to black: the host holds the controls' context through what changes under it */
    NEBULA_CONTEXT_CORNER_BUTTONS,        /* each frame, on a touch screen, while the game shows its own buttons in the screen's
                                             top corners (the save select's Quit and Settings), for each: its bottom edge, 0..4095
                                             down the screen. The on-screen controls keep their HOME under them */
    NEBULA_CONTEXT_SCENE_PLAY,            /* each frame: 1 while the scene shows play (its opening tour and Mario's arrival
                                             over, no movie), whatever is over it */
    NEBULA_CONTEXT_SCENE_LOADING,         /* each frame: 1 while the scene controller loads a scene (from the old scene's end
                                             to the new one's start, the title to galaxy load among them), 0 while a scene
                                             plays: the host's display lead moves only then (render/present_clock.h) */
    NEBULA_CONTEXT_DEV_TEXT_READ,         /* the NEBULA_OPTION_DEV_TEXT_RELOAD number whose messages the game has read again */
};

#define NEBULA_MOVIE_AUDIO_QUEUE_FRAMES 20

/* Returns NEBULA_GAME_API_VERSION, or 0 if the host's services are too old. */
NEBULA_GAME_API uint32_t nebula_game_attach(const NebulaHostServices* host);
/* Runs the game on the calling thread, the game thread. Does not return. */
NEBULA_GAME_API void nebula_game_run(void);
/* The game's half of the plugin interface. */
NEBULA_GAME_API const struct NebulaModApi* nebula_game_mod_api(void);
/* The audio clock, while started (NEBULA_AUDIO_START): the game mixes its next frame (voices_mix, voices_frame). */
NEBULA_GAME_API void nebula_game_sound_frame(void);
/* Whether the game takes a Mii into its database (its parts and values in range); the host keeps only these. Pure, any
   thread. */
NEBULA_GAME_API uint32_t nebula_game_mii_valid(const NebulaMii* mii);
/* The host's Mii database changed (Miis imported while the game runs): the game reads its slots again. */
NEBULA_GAME_API void nebula_game_mii_changed(void);
/* The module's type rows as JSON (language/game-description.md; the host's --luma-describe), given to `write` in
   pieces in order. Needs no attach; reads only the rows. */
typedef void (*NebulaDescribeWrite)(void* user, const char* text, uint32_t length);
NEBULA_GAME_API void nebula_game_luma_describe(NebulaDescribeWrite write, void* user);
#ifdef __cplusplus
}
#endif

#endif

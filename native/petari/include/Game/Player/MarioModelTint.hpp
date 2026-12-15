#pragma once

#include <NebulaGpu.h>
#include <nebula_frame_list.h>

class MaterialDraw;

// What a Mario model's materials take for one draw: an opacity, its lighting or a blur ghost's colour.
struct MarioModelTint {
    enum Kind {
        Kind_None,
        Kind_Alpha,         // opacity in colour 2, blended, back faces culled
        Kind_ConstantAlpha, // the picture's alpha takes `alpha`
        Kind_ReflectAlpha,  // opacity in colour 2, the reflection's program
        Kind_Light,         // ambient and material colours, and fog when `hasFog`; a solid faded by `fade`
        Kind_Ghost,         // the ghost's colour in colour 0
    };

    MarioModelTint()
        : kind(Kind_None), alpha(0), fade(NEBULA_ITEM_FADE_STEPS), hasFog(false), fogStart(0.0f), fogEnd(0.0f), fogNear(0.0f), fogFar(0.0f), fogStrength(0.0f) {
        fogAnchor[0] = fogAnchor[1] = fogAnchor[2] = 0.0f;
        color0.r = color0.g = color0.b = color0.a = 0;
        color1 = color0;
        fogColor = color0;
    }

    void send(MaterialDraw& rDraw) const;

    u8 kind;
    u8 alpha;
    u8 fade;  // its share of the pixels, in steps (LookChoices::fadeSteps), NEBULA_ITEM_FADE_STEPS whole
    bool hasFog;
    NebulaColor8 color0;
    NebulaColor8 color1;
    NebulaColor8 fogColor;
    f32 fogStart;
    f32 fogEnd;
    f32 fogNear;
    f32 fogFar;
    f32 fogAnchor[3];  // the place the fog's range is made from in each picture's view, at `fogStrength`
    f32 fogStrength;
};

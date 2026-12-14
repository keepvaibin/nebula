#pragma once

#include <nebula_types.h>

class LayoutActor;

// The marks the ACCESSIBILITY settings put on the game's pictures (PlayOptions), each a shape the GPU draws
// (IconShapes::comet, IconShapes::pointer) on the pane's own picture. Called every step they may show, so a setting
// changed meanwhile shows at once.
namespace AssistMarks {
    // COMET SHAPES: the comet's shape (MR::CometNameId_*) on an "IconComet" layout, or none.
    void comet(LayoutActor* pIcon, s32 cometId);
    // HIGH-CONTRAST POINTER: the star and the hand of a pointer's layout in yellow and black, a quarter larger.
    void pointer(LayoutActor* pPointer);
}  // namespace AssistMarks

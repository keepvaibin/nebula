#pragma once

#include "Game/Ui/UiData.hpp"

// A cooked layout, layout animation or layout texture file is checked once, when it is loaded, as the cook checked it
// before writing it (P-230): every count, offset and index its readers follow lies inside the file and its lists. A file
// that fails is refused, the first problem found written to rProblem; the readers then follow it without checks.
struct UiProblem {
    char mText[192];
};

bool uiCheckLayout(const void* pFile, u32 bytes, UiProblem& rProblem);
bool uiCheckAnimation(const void* pFile, u32 bytes, UiProblem& rProblem);
// A layout texture file ("NTPL"): its header, each image's texture info and the record the info names.
bool uiCheckTextureFile(const void* pFile, u32 bytes, UiProblem& rProblem);

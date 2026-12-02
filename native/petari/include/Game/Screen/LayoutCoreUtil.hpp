#pragma once

#include <nebula_geometry.hpp>
#include <Game/Ui/Pane.hpp>
#include <Game/Ui/TextBox.hpp>

namespace LayoutCoreUtil {
    // The pane's user data from its layout, whole; empty when it has none.
    const char* getPaneUserData(const Ui::Pane*);
    // A message set as the game sets one: its first page with the player's name, race times and the player's picture
    // written in (ReplaceTagProcessor::ReplaceRuns). A box that takes text holds it whole, its room grown to its
    // characters; one with no room takes none.
    void setTextBoxMessage(Ui::TextBox* pTextBox, const TextRuns& rText);
    // No message (pStr null or not found): the game's placeholder XXXXXXXX in a room of allocSize, or with keepLayoutText
    // the box as its layout file made it (its room and its text).
    void initTextBoxPane(Ui::TextBox* pTextBox, const char* pStr, u32 allocSize, bool keepLayoutText = false);
    void reallocateTextBoxMessage(Ui::TextBox* pTextBox, u32 allocSize);
};  // namespace LayoutCoreUtil

namespace MR {
    void convertScreenPosToLayoutPos(Vec2f*, const Vec2f&);
    void convertLayoutPosToScreenPos(Vec2f*, const Vec2f&);
    void convertPaneLocalPosToScreenPos(Vec2f*, const Ui::Pane*, const Vec2f&);
};  // namespace MR

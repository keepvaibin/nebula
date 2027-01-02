#pragma once

#include "Game/Screen/LayoutActor.hpp"

namespace Ui {
    class Pane;
}  // namespace Ui

class OpenSoundtrack : public LayoutActor {
public:
    explicit OpenSoundtrack(const char* pName);

    virtual void init(const TableIter& rIter) override;
    virtual void appear() override;
    virtual void control() override;

    void disappear();
    bool isPointing() const;
    bool isSelected() const;
    const Ui::Pane* getButtonPane() const;

    void exeHidden();
    void exeAppear();
    void exeWait();
    void exePress();
    void exeEnd();

private:
    const Ui::Pane* mButtonPane;
    bool mIsPointing;
    bool mIsSelected;
};

#pragma once

#include "Game/Screen/LayoutActor.hpp"

class AssistNotification : public LayoutActor {
public:
    AssistNotification();

    virtual void init(const TableIter& rIter) override;
    virtual void appear() override;

    void exeWatch();
    void exeAppear();
    void exeStay();
    void exeEnd();

    bool mHasLayout;
    bool mShownThisStage;
};

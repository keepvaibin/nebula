#pragma once

class EmitterCore;

class EmitterCallBack {
public:
    virtual ~EmitterCallBack() = 0;
    virtual void execute(EmitterCore*) {
    }
    virtual void executeAfter(EmitterCore*) {
    }
    virtual void draw(EmitterCore*) {
    }
    virtual void drawAfter(EmitterCore*) {
    }
    virtual void init(EmitterCore*) {
    }
    // Whether its calc callbacks read only what does not change while particles calculate (its host's placement, its
    // effect's settings) and write only the emitter they are given: then the emitter calculates on a worker (G3.5).
    // Game code that asks or changes more says false, the default.
    virtual bool isOwnEmitterOnly() const {
        return false;
    }
};

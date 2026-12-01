#pragma once


class GameDataHolder;
struct GameEventFlag;
class GameEventFlagStorage;

class GameEventFlagChecker {
public:
    GameEventFlagChecker(GameDataHolder*);
    bool canOn(const char*) const;
    bool isOn(const char*) const;
    bool tryOn(const char*);
    void reset();
    GameEventFlagStorage* getChunk();
    bool isOnGalaxy(const char*) const;
    bool isOnGalaxyDepended(const char*) const;
    bool isOnComet(const GameEventFlag*) const;

    GameDataHolder* mDataHolder;
    GameEventFlagStorage* mFlagStorage;
    // Each story-event flag's progress, by its row in the flag table, read when the checker is made (P-189).
    u32* mStoryEventProgress;
};

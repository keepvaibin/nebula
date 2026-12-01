#pragma once

class NameObj;
class LiveActor;
struct StageEffectCameraData;
struct StageEffectPadData;
struct StageEffectSoundData;

namespace MR {
    // An object's rows in the stage-effect tables, found by its name once (StageEffect::find) and kept by the object, so
    // nothing compares names as it moves (P-189); null where the object has none.
    struct StageEffectData {
        const StageEffectCameraData* mCamera = nullptr;
        const StageEffectPadData* mPad = nullptr;
        const StageEffectSoundData* mSound = nullptr;
    };

    class StageEffect {
    public:
        static StageEffectData find(const char* pObjectName);

        static const char* getStartSe(const StageEffectData& rData);
        static const char* getMovingSe(const StageEffectData& rData);
        static const char* getStopSe(const StageEffectData& rData);
        static s32 getStopSeSteps(const StageEffectData& rData);
        static bool isRiddleSeTypeStop(const StageEffectData& rData);

        static bool isExistStageEffectSeData(const StageEffectData& rData);
        static bool isExistStageEffectData(const StageEffectData& rData);

        static void shakeStopCamera(LiveActor* pActor, const StageEffectData& rData);
        static void shakeCameraMoving(NameObj* pActor, const StageEffectData& rData);
        static void stopShakingCameraMoving(NameObj* pActor, const StageEffectData& rData);

        static void rumblePadStart(LiveActor* pActor, const StageEffectData& rData);
        static void rumblePadStop(LiveActor* pActor, const StageEffectData& rData);
        static void rumblePadMoving(LiveActor* pActor, const StageEffectData& rData);

        static bool tryStageEffectStart(LiveActor* pActor, const StageEffectData& rData);
        static bool tryStageEffectMoving(LiveActor* pActor, const StageEffectData& rData);
        static bool tryStageEffectStop(LiveActor* pActor, const StageEffectData& rData);
    };
};  // namespace MR

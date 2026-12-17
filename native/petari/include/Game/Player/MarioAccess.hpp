#pragma once

#include <nebula_geometry.hpp>

class BckCtrlData;
class CubeCameraArea;
class HitSensor;
class LiveActor;
class MarioActor;
class RushEndInfo;
class Triangle;

namespace MarioAccess {
    void getTakePos(Vec3f*);
    bool isOnActor(const LiveActor*);
    bool isOnGround(u32);
    bool isHipDropFalling();
    bool isHipDropLand();
    bool isSwingAction();
    bool isInRush();
    bool isSquat();
    bool isParalyzing();
    bool isTeresaDisappear();
    bool isFlying();
    bool isNeedBrakingCamera();
    CubeCameraArea* getCameraCubeCode();
    bool isSwimming();
    bool isSkating();
    Triangle* getGroundingPolygon(u32);
    Triangle* getShadowingPolygon();
    f32 getShadowHeight();
    void forceKill(u32, u32);
    bool isOnPress();
    bool isDisableFpView();
    bool isFpViewChangingFailure();
    void stopFpView();
    void noticeDashChance();
    void setWalkingResist(f32);
    void forceFly(const Vec3f&, const Vec3f&, s32);
    void setJumpVec(const Vec3f&);
    void forceJump(const Vec3f&, u32);
    void freeJump(const Vec3f&, u32);
    void tornadoJump();
    void tornadoJumpMini();
    void becomeNormalJumpStatus();
    void setFrontVecKeepUp(const Vec3f&, u16);
    void setFrontVecTarget(const Vec3f&, u16);
    void getThrowVec(Vec3f*);
    void setTrans(const Vec3f&, u16);
    void endRush(const RushEndInfo*);
    void incLife(u32);
    bool isConfrontDeath();
    void addStarPiece();
    void getStarPieceDirect();
    MtxPtr getJointMtx(const char*);
    Vec3f* getVelocity();
    Vec3f* getLastMove();
    void hide();
    void show();
    HitSensor* getTakingSensor();
    void dropTakingActor();
    void killTakingActor();
    f32 getAnimationFrameMax();
    void changeAnimationJ(const char*);
    void changeAnimationE(const char*, s32);
    void changeAnimationE(const char*, const char*);
    void changeAnimationE(const char*, const BckCtrlData&);
    void keepCurrentAnimation();
    void progressAnimation();
    const char* getCurrentBckName();
    void setAnimationBlendWeight(const f32*);
    void offControl();
    bool isOffControl();
    void onControl(bool);
    void setStateWait();
    void startTalk(const LiveActor*);
    void endTalk();
    void readyRemoteDemo();
    void onFollowDemo();
    void setBaseMtx(MtxPtr);
    MtxPtr getBaseMtx();
    bool calcSpinPullVelocity(Vec3f*, const Vec3f&);
    void tryCoinPull();
    void addVelocity(const Vec3f&);
    void addVelocityFromArea(const Vec3f&);
    bool isOnWaterSurface();
    void calcWorldPadDir(Vec3f*, f32, f32);
    void preventRush();
    // The player the running code acts for: an extra player (LumaPlayer.hpp) while an object that holds it runs
    // (ActingPlayer), else the scene's. Null while there is no player.
    MarioActor* getPlayerActor();
    MarioActor* getScenePlayerActor();
    // The extra player acted for; null: the scene's.
    MarioActor* getActingExtra();
    // For the scope the game's player functions mean pExtra, its controller in player 1's place; null: the scene's.
    class ActingPlayer {
    public:
        explicit ActingPlayer(MarioActor* pExtra);
        ~ActingPlayer();
        ActingPlayer(const ActingPlayer&) = delete;
        ActingPlayer& operator=(const ActingPlayer&) = delete;

    private:
        MarioActor* mBefore;
        s32 mChannelBefore;
    };
    void validateSensor();
    void incOxygen(u32);
    void scatterStarPiece(u32);
    void startDownWipe();
    void readyDemo();
    void endRemoteDemo(const RushEndInfo*);
    bool isInWaterMode();
    void changeItemStatus(s32);
};  // namespace MarioAccess

#pragma once

#include "Game/Map/LightDataHolder.hpp"
#include "Game/Map/LightZoneDataHolder.hpp"

class Table;
class LightAreaHolder;
struct PointLightInfo;
class ResourceHolder;
class ActorLightCtrl;
struct AreaFindMemo;

class LightFunction {
public:
    static void initLightData();
    static ResourceHolder* loadLightArchive();
    static s32 createLightDataParser(Table**);
    static s32 createZoneDataParser(const char*, Table**);
    static void getAreaLightLightData(Table*, int, AreaLightInfo*);
    static const char* getDefaultAreaLightName();
    static s32 getDefaultStepInterpolate();
    static void registerPlayerLightCtrl(const ActorLightCtrl*);
    static void registerLightAreaHolder(LightAreaHolder*);
    static bool tryFindNewAreaLightID(const Vec3f&, ZoneLightID*, AreaFindMemo* pMemo = nullptr);
    static AreaLightInfo* getAreaLightInfo(const ZoneLightID&);
    static void blendActorLightInfo(ActorLightInfo*, const ActorLightInfo&, const ActorLightInfo&, f32);
    // A load only takes the records (lights 0 to 2 and ambient 0; the coin's lights 0 and 3). The records are made where
    // the values change, on the game thread: the light data's load (LightDataHolder::initLightData) and an actor's own
    // blend (ActorLightCtrl). A load in a draw writes nothing (G3.6, FRAME-MODEL 2.17).
    static void loadActorLightInfo(const ActorLightInfo*);
    static void loadLightInfoCoin(const LightInfoCoin*);
    static void recordActorLightInfo(const ActorLightInfo*);
    static void recordLightInfoCoin(const LightInfoCoin*);
    // The white lights' record (loadAllLightWhite), made once at the game's start (GameSystem::init).
    static void initFixedLights();
    // The record holds the point light `rInfo` (in the world).
    static void recordPointLight(Frame::LightRecord* pRecord, const PointLightInfo& rInfo);
    // A spotlight's angle terms, by the cosine off its axis; `cone` degrees from the axis to the edge, 1 to 89.
    static void spotAttn(f32 cone, f32 pOut[3]);
    // draw.light set_sun (1.1): while set, every actor light load takes its light 0 and ambient from it.
    struct ModSun {
        const Frame::LightRecord* light;
        NebulaColor8 ambient;
    };
    static void setModSun(const ModSun* pSun);
    static void loadAllLightWhite();
    static void calcLightWorldPos(Vec3f*, const LightInfo&);
};

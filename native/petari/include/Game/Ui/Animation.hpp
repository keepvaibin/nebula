#pragma once

#include "Game/Ui/UiCommon.hpp"
#include "Game/Ui/Material.hpp"

namespace Ui {
    class Pane;
    class Material;
    class AnimationLink;
    class ResourceAccessor;
    class Group;
    class Layout;

    class AnimTransform {
    public:
        AnimTransform();

        virtual ~AnimTransform();
        virtual void SetResource(const UiAnimationHeader*, ResourceAccessor*) = 0;
        virtual void SetResource(const UiAnimationHeader*, ResourceAccessor*, u32) = 0;
        virtual void Bind(Pane*, bool) = 0;
        virtual void Bind(Material*) = 0;
        virtual void Animate(u32, Pane*) = 0;
        virtual void Animate(u32, Material*) = 0;

        u32 GetFrameSize() const;
        bool IsLoopData() const;

        UiLink< AnimTransform > mLink;
        const UiAnimationHeader* mpRes;
        f32 mFrame;
    };

    class AnimTransformBasic : public AnimTransform {
    public:
        AnimTransformBasic();

        virtual ~AnimTransformBasic() override;
        virtual void SetResource(const UiAnimationHeader*, ResourceAccessor*) override;
        virtual void SetResource(const UiAnimationHeader*, ResourceAccessor*, u32) override;
        virtual void Bind(Pane*, bool) override;
        virtual void Bind(Material*) override;
        virtual void Animate(u32, Pane*) override;
        virtual void Animate(u32, Material*) override;

        template < typename T >
        AnimationLink* Bind(T* target, AnimationLink* link, u32 idx);
        AnimationLink* FindUnbindLink(AnimationLink* link) const;
        // The texture-pattern images: each a layout texture file uiCheckTextureFile passed, or null when it is missing.
        const void** mpFileResAry;
        AnimationLink* mAnimLinkAry;
        u32 mAnimLinkNum;
    };

    // A cooked layout animation (UiData.hpp) of `bytes` bytes, or none when uiCheckAnimation refuses it.
    class AnimResource {
    public:
        AnimResource(const void* anmResBuf, u32 bytes);

        const UiAnimationHeader* GetResourceBlock() const {
            return mpResBlock;
        }

        const UiAnimationHeader* mpResBlock;
    };

    namespace detail {
        AnimationLink* FindAnimationLink(AnimationList* pAnimList, AnimTransform* pAnimTrans);
        void UnbindAnimationLink(AnimationList* pAnimList, AnimTransform* pAnimTrans);
    };  // namespace detail
}  // namespace Ui

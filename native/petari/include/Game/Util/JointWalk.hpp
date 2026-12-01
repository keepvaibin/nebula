#pragma once

namespace MR {
    /// @brief A joint and every joint under it, each once, a joint before its children (P-238): a joint's children are
    /// its mChild and that child's mYounger chain. Apart from the models so a test drives it.
    template < typename J, typename Visit >
    void walkJointTree(J* pJoint, Visit& rVisit) {
        rVisit(pJoint);
        for (J* pChild = pJoint->mChild; pChild != nullptr; pChild = pChild->mYounger) {
            walkJointTree(pChild, rVisit);
        }
    }
}  // namespace MR

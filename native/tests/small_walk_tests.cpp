// SPDX-License-Identifier: GPL-3.0-only
// The step's small searches against the walks they replace: a pool's first dead member (P-137), a joint's subtree
// (P-238) and the ocean ring's nearest center point (P-240). Each gives what the walk of every member gives.
#include "Game/LiveActor/DeadSearch.hpp"
#include "Game/Map/NearestPointBlocks.hpp"
#include "Game/Util/JointWalk.hpp"

#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include <vector>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) {
            printf("FAILED: %s\n", what);
            sFailures++;
        }
    }

    uint32_t sSeed = 12345;

    uint32_t randomU32() {
        sSeed = sSeed * 1664525u + 1013904223u;
        return sSeed >> 8;
    }

    f32 random01() {
        return static_cast< f32 >(randomU32()) / 16777216.0f;
    }

    s32 below(s32 n) {
        return static_cast< s32 >(randomU32() % static_cast< uint32_t >(n));
    }

    // A pool as the game uses one: members join at the end, dead or alive; a death counts; a member taken is made
    // alive. After every change, the search gives the walk's first dead member.
    void testDeadSearch() {
        u32 searches = 0;
        u32 mismatches = 0;
        for (int round = 0; round < 200; round++) {
            std::vector< bool > dead;
            u64 deaths = 0;
            DeadSearch search;
            const int joined = 1 + below(40);
            for (int i = 0; i < joined; i++) {
                dead.push_back(random01() < 0.5f);
            }
            for (int op = 0; op < 400; op++) {
                const f32 pick = random01();
                const s32 num = static_cast< s32 >(dead.size());
                if (pick < 0.3f) {
                    // A member dies (makeActorDead counts every call, dead or not).
                    dead[below(num)] = true;
                    deaths++;
                } else if (pick < 0.4f) {
                    // A member appears by itself (not through the pool).
                    dead[below(num)] = false;
                } else if (pick < 0.45f) {
                    dead.push_back(random01() < 0.7f);
                } else {
                    s32 walk = -1;
                    for (s32 i = 0; i < num; i++) {
                        if (dead[i]) {
                            walk = i;
                            break;
                        }
                    }
                    const s32 found = search.find(num, deaths, [&dead](s32 i) { return static_cast< bool >(dead[i]); });
                    searches++;
                    if (found != walk) {
                        mismatches++;
                    }
                    // The member taken appears, or a pool with none dead grows one, as the holders do.
                    if (found >= 0 && random01() < 0.8f) {
                        dead[found] = false;
                    } else if (found < 0) {
                        dead.push_back(true);
                    }
                }
            }
        }
        printf("dead search: %u searches, %u not the walk's\n", searches, mismatches);
        expect(mismatches == 0, "the search gives the first dead member, as the walk of every member does");
    }

    struct TestJoint {
        TestJoint* mChild;
        TestJoint* mYounger;
        int mId;
    };

    // Trees of every shape, each joint added as the last child of an earlier one: the walk visits each joint once, a
    // joint before its children and the children in order, as a walk by a stack does.
    void testJointWalk() {
        u32 joints = 0;
        u32 wrong = 0;
        for (int round = 0; round < 300; round++) {
            const int num = 1 + below(round < 20 ? 4 : 200);
            std::vector< TestJoint > tree(num);
            for (int i = 0; i < num; i++) {
                tree[i].mChild = nullptr;
                tree[i].mYounger = nullptr;
                tree[i].mId = i;
            }
            for (int i = 1; i < num; i++) {
                // Mostly a parent near it (deep chains), sometimes any (wide joints).
                TestJoint* pParent = &tree[random01() < 0.6f ? i - 1 - below(i < 3 ? i : 3) : below(i)];
                TestJoint** ppLast = &pParent->mChild;
                while (*ppLast != nullptr) {
                    ppLast = &(*ppLast)->mYounger;
                }
                *ppLast = &tree[i];
            }

            std::vector< int > expected;
            std::vector< TestJoint* > stack(1, &tree[0]);
            while (!stack.empty()) {
                TestJoint* pJoint = stack.back();
                stack.pop_back();
                expected.push_back(pJoint->mId);
                std::vector< TestJoint* > children;
                for (TestJoint* pChild = pJoint->mChild; pChild != nullptr; pChild = pChild->mYounger) {
                    children.push_back(pChild);
                }
                for (size_t c = children.size(); c > 0; c--) {
                    stack.push_back(children[c - 1]);
                }
            }

            std::vector< int > visited;
            auto visit = [&visited](TestJoint* pJoint) { visited.push_back(pJoint->mId); };
            MR::walkJointTree(&tree[0], visit);
            joints += static_cast< u32 >(num);
            if (visited != expected || static_cast< int >(visited.size()) != num) {
                wrong++;
            }
        }
        printf("joint walk: %u joints, %u trees walked otherwise\n", joints, wrong);
        expect(wrong == 0, "the walk visits every joint of the subtree once, in order");
    }

    // Rings and rails of every length, some with repeated points (the first of equal ones wins); places near the
    // points, on them, inside the ring and far off: the blocks give the walk's first nearest point.
    void testNearestPoint() {
        u32 queries = 0;
        u32 mismatches = 0;
        for (int round = 0; round < 200; round++) {
            const s32 count = round < 10 ? 2 + below(70) : 2 + below(600);
            std::vector< Vec3f > points;
            const bool ring = random01() < 0.6f;
            const f32 radius = 500.0f + 20000.0f * random01();
            Vec3f at(0.0f, 0.0f, 0.0f);
            for (s32 i = 0; i < count; i++) {
                if (i > 0 && random01() < 0.05f) {
                    points.push_back(points[below(i)]);
                    continue;
                }
                if (ring) {
                    const f32 angle = 6.2831853f * static_cast< f32 >(i) / static_cast< f32 >(count);
                    points.push_back(Vec3f(radius * cosf(angle) + 50.0f * random01(), 300.0f * (random01() - 0.5f),
                                           radius * sinf(angle) + 50.0f * random01()));
                } else {
                    at.add(Vec3f(400.0f * (random01() - 0.3f), 200.0f * (random01() - 0.5f), 400.0f * (random01() - 0.5f)));
                    points.push_back(at);
                }
            }
            auto point = [&points](s32 i) -> const Vec3f& { return points[i]; };
            NearestPointBlocks blocks;
            blocks.init(count, point);

            for (int q = 0; q < 200; q++) {
                Vec3f pos;
                const f32 kind = random01();
                const Vec3f& base = points[below(count)];
                if (kind < 0.1f) {
                    pos = base;
                } else if (kind < 0.5f) {
                    pos = Vec3f(base.x + 600.0f * (random01() - 0.5f), base.y + 600.0f * (random01() - 0.5f),
                                base.z + 600.0f * (random01() - 0.5f));
                } else if (kind < 0.8f) {
                    pos = Vec3f(radius * 2.0f * (random01() - 0.5f), 500.0f * (random01() - 0.5f), radius * 2.0f * (random01() - 0.5f));
                } else {
                    pos = Vec3f(radius * 20.0f * (random01() - 0.5f), radius * 20.0f * (random01() - 0.5f),
                                radius * 20.0f * (random01() - 0.5f));
                }

                s32 walk = 0;
                f32 walkDist = points[0].distance(pos);
                for (s32 i = 1; i < count; i++) {
                    const f32 dist = points[i].distance(pos);
                    if (dist < walkDist) {
                        walkDist = dist;
                        walk = i;
                    }
                }
                queries++;
                if (blocks.find(count, point, pos) != walk) {
                    mismatches++;
                }
            }
            delete[] blocks.mBlocks;
        }
        printf("nearest point: %u places, %u not the walk's\n", queries, mismatches);
        expect(mismatches == 0, "the blocks give the first nearest point, as the walk of every point does");
    }
}  // namespace

int main() {
    testDeadSearch();
    testJointWalk();
    testNearestPoint();
    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("small walks: ok\n");
    return 0;
}

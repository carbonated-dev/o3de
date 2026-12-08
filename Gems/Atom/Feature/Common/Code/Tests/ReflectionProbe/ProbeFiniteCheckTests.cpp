/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

// CARBONATED: tests for ReflectionProbe/ProbeFiniteCheck.h, using the real AzCore Vector3 / Quaternion / Obb / Transform types.
// Plain TEST (no engine fixture), so the file also builds standalone with gtest: clang -O2 -ffast-math -fsanitize=address matches the
// Android math flags. Bad values are built from bit patterns, because a NaN/Inf literal is undefined under -ffast-math.

#include <AzCore/Math/Obb.h>
#include <AzCore/Math/Quaternion.h>
#include <AzCore/Math/Transform.h>
#include <AzCore/Math/Vector3.h>
#include <ReflectionProbe/ProbeFiniteCheck.h>
#include <ReflectionProbe/ProbeVolumeSort.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace UnitTest
{
    namespace ProbeFiniteTest
    {
        using namespace AZ;
        using namespace AZ::Render;

        float FloatFromBits(uint32_t bits)
        {
            float value = 0.0f;
            memcpy(&value, &bits, sizeof(value));
            return value;
        }

        constexpr uint32_t BadBits[] = {
            0x7FC00000u, // quiet NaN
            0xFFC00001u, // negative NaN
            0x7F800001u, // signaling NaN
            0x7F800000u, // +Inf
            0xFF800000u, // -Inf
            0x7149F2CAu, // 1e30
            0x53800000u, // 2^40, the first rejected magnitude
            0xD3800000u, // -2^40
        };
        constexpr uint32_t GoodBits[] = {
            0x00000000u, // 0
            0x80000000u, // -0
            0x00000001u, // denormal
            0x3F800000u, // 1
            0xBF800000u, // -1
            0x537FFFFFu, // largest accepted magnitude, just below 2^40
            0xD37FFFFFu,
        };

        Obb MakeObb(const Vector3& position, const Quaternion& rotation, const Vector3& halfLengths)
        {
            Obb obb;
            obb.SetPosition(position);
            obb.SetRotation(rotation);
            obb.SetHalfLengths(halfLengths);
            return obb;
        }

        Quaternion QuaternionFromValues(float x, float y, float z, float w)
        {
            const float values[4] = { x, y, z, w };
            return Quaternion::CreateFromFloat4(values);
        }

        TEST(ProbeFiniteCheckTests, StoredFloats)
        {
            for (uint32_t bits : GoodBits)
            {
                const float value = FloatFromBits(bits);
                EXPECT_TRUE(ProbeFinite::IsFloatFinite(value)) << std::hex << bits;
            }
            for (uint32_t bits : BadBits)
            {
                const float value = FloatFromBits(bits);
                EXPECT_FALSE(ProbeFinite::IsFloatFinite(value)) << std::hex << bits;
            }
        }

        TEST(ProbeFiniteCheckTests, Vector3AndQuaternionRejectBadInAnyComponent)
        {
            for (uint32_t badBits : BadBits)
            {
                const float bad = FloatFromBits(badBits);
                for (int component = 0; component < 4; ++component)
                {
                    float values[4] = { 1.0f, 2.0f, 3.0f, 1.0f };
                    values[component] = bad;
                    if (component < 3)
                    {
                        EXPECT_FALSE(ProbeFinite::IsVector3Finite(Vector3::CreateFromFloat3(values))) << std::hex << badBits << " " << component;
                    }
                    EXPECT_FALSE(ProbeFinite::IsQuaternionFinite(Quaternion::CreateFromFloat4(values))) << std::hex << badBits << " " << component;
                }
            }
            EXPECT_TRUE(ProbeFinite::IsVector3Finite(Vector3(1.0f, -2.0f, 3.0f)));
            EXPECT_TRUE(ProbeFinite::IsQuaternionFinite(Quaternion::CreateIdentity()));
            EXPECT_TRUE(ProbeFinite::IsVector3Finite(Vector3::CreateZero()));
        }

        TEST(ProbeFiniteCheckTests, ObbAndTransformRejectBadInAnyPart)
        {
            const Obb good = MakeObb(Vector3(1, 2, 3), Quaternion::CreateIdentity(), Vector3(1, 1, 1));
            EXPECT_TRUE(ProbeFinite::IsObbFinite(good));

            for (uint32_t badBits : BadBits)
            {
                const float bad = FloatFromBits(badBits);
                EXPECT_FALSE(ProbeFinite::IsObbFinite(MakeObb(
                    Vector3(bad, 2, 3), Quaternion::CreateIdentity(), Vector3(1, 1, 1))));
                EXPECT_FALSE(ProbeFinite::IsObbFinite(MakeObb(
                    Vector3(1, 2, 3), QuaternionFromValues(0.0f, bad, 0.0f, 1.0f), Vector3(1, 1, 1))));
                EXPECT_FALSE(ProbeFinite::IsObbFinite(MakeObb(
                    Vector3(1, 2, 3), Quaternion::CreateIdentity(), Vector3(1, bad, 1))));

                Transform transform = Transform::CreateIdentity();
                EXPECT_TRUE(ProbeFinite::IsTransformFinite(transform));
                transform.SetUniformScale(bad);
                EXPECT_FALSE(ProbeFinite::IsTransformFinite(transform)) << std::hex << badBits;
                transform = Transform::CreateTranslation(Vector3(0, bad, 0));
                EXPECT_FALSE(ProbeFinite::IsTransformFinite(transform)) << std::hex << badBits;
            }
        }

        // The probe sort functions use these checks: a bad probe must sort last and compare equal, a good one must stay largest-first.
        float InnerVolume(const Obb& obb)
        {
            const Vector3& h = obb.GetHalfLengths();
            return h.GetX() * h.GetZ() * h.GetY();
        }

        TEST(ProbeFiniteCheckTests, VolumeSortKeepsBadProbesOutAndGoodOnesOrdered)
        {
            std::vector<Obb> inner;
            std::vector<Obb> outer;
            for (int i = 0; i < 40; ++i)
            {
                const float half = 1.0f + static_cast<float>(i % 7);
                const Vector3 halfLengths(half, half, half);
                const bool makeBad = (i % 5) == 0;
                const float bad = FloatFromBits(BadBits[static_cast<size_t>(i) % (sizeof(BadBits) / sizeof(BadBits[0]))]);
                inner.push_back(MakeObb(
                    Vector3::CreateZero(), Quaternion::CreateIdentity(), makeBad ? Vector3(bad, half, half) : halfLengths));
                outer.push_back(MakeObb(
                    Vector3::CreateZero(), Quaternion::CreateIdentity(), halfLengths * 2.0f));
            }

            std::vector<size_t> order(inner.size());
            for (size_t i = 0; i < order.size(); ++i)
            {
                order[i] = i;
            }
            std::sort(
                order.begin(),
                order.end(),
                [&inner, &outer](size_t lhs, size_t rhs)
                {
                    return LargerFiniteProbeVolumeFirst(inner[lhs], outer[lhs], inner[rhs], outer[rhs]);
                });

            bool seenBad = false;
            for (size_t index : order)
            {
                const bool bindable = ProbeObbsAreBindable(inner[index], outer[index]);
                EXPECT_EQ(bindable, (index % 5) != 0) << index;
                if (!bindable)
                {
                    seenBad = true;
                }
                else
                {
                    EXPECT_FALSE(seenBad) << "a bindable probe sorted after a non-bindable one: " << index;
                }
            }
            // Good probes are largest-first by inner volume.
            float previousVolume = -1.0f;
            bool first = true;
            for (size_t index : order)
            {
                if (!ProbeObbsAreBindable(inner[index], outer[index]))
                {
                    continue;
                }
                const float volume = InnerVolume(inner[index]);
                if (!first)
                {
                    ASSERT_TRUE(volume <= previousVolume) << "good probes are not largest-first";
                }
                previousVolume = volume;
                first = false;
            }
        }
    } // namespace ProbeFiniteTest
} // namespace UnitTest

/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include <AzCore/Math/Obb.h>
#include <AzCore/Math/Quaternion.h>
#include <AzCore/UnitTest/TestTypes.h>
#include <ReflectionProbe/ProbeVolumeSort.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace UnitTest
{
    using namespace AZ;
    using namespace AZ::Render;

    class ProbeVolumeSortTests
        : public UnitTest::LeakDetectionFixture
    {
    public:
        static float FromBits(uint32_t bits)
        {
            float value;
            memcpy(&value, &bits, sizeof(value));
            return value;
        }

        static Obb Box(const Vector3& halfLengths)
        {
            return Obb::CreateFromPositionRotationAndHalfLengths(
                Vector3::CreateZero(), Quaternion::CreateIdentity(), halfLengths);
        }

        static Obb FiniteBox(float half)
        {
            return Box(Vector3(half, half, half));
        }
    };

    TEST_F(ProbeVolumeSortTests, MostInfluentialBackIsSmallestFiniteProbe)
    {
        const float nan = ProbeVolumeSortTests::FromBits(0x7fc00000u);
        // Inner volumes 8, 1, and NaN. The NaN probe's outer OBB is finite, so Contains/Overlaps
        // on the outer box would still accept it. Mesh binding uses .back() after this sort.
        const Obb inner[] = {
            ProbeVolumeSortTests::FiniteBox(2.0f),
            ProbeVolumeSortTests::FiniteBox(1.0f),
            ProbeVolumeSortTests::Box(Vector3(nan, 1.0f, 1.0f)),
        };
        const Obb outer[] = {
            ProbeVolumeSortTests::FiniteBox(4.0f),
            ProbeVolumeSortTests::FiniteBox(3.0f),
            ProbeVolumeSortTests::FiniteBox(3.0f),
        };

        // Sorting alone puts the NaN inner volume last, which is the probe .back() would bind.
        std::vector<size_t> unfiltered = { 0, 1, 2 };
        std::sort(
            unfiltered.begin(),
            unfiltered.end(),
            [&](size_t lhs, size_t rhs)
            {
                return LargerFiniteProbeVolumeFirst(inner[lhs], outer[lhs], inner[rhs], outer[rhs]);
            });
        EXPECT_EQ(unfiltered.back(), 2u);

        // FindReflectionProbes drops a probe unless both OBBs are finite, then sorts.
        // .back() is the smallest remaining probe, which is what mesh binding selects.
        std::vector<size_t> bindable;
        for (size_t index = 0; index < 3; ++index)
        {
            if (ProbeObbsAreBindable(inner[index], outer[index]))
            {
                bindable.push_back(index);
            }
        }
        std::sort(
            bindable.begin(),
            bindable.end(),
            [&](size_t lhs, size_t rhs)
            {
                return LargerFiniteProbeVolumeFirst(inner[lhs], outer[lhs], inner[rhs], outer[rhs]);
            });
        ASSERT_EQ(bindable.size(), 2u);
        EXPECT_EQ(bindable.front(), 0u);
        EXPECT_EQ(bindable.back(), 1u);
        EXPECT_EQ(std::find(bindable.begin(), bindable.end(), 2u), bindable.end());
    }

    TEST_F(ProbeVolumeSortTests, FiniteProbesStayLargestFirst)
    {
        const Obb inner[] = {
            ProbeVolumeSortTests::FiniteBox(1.0f),
            ProbeVolumeSortTests::FiniteBox(2.0f),
            ProbeVolumeSortTests::Box(Vector3(0.5f, 0.5f, 0.5f)),
        };
        const Obb outer[] = {
            ProbeVolumeSortTests::FiniteBox(3.0f),
            ProbeVolumeSortTests::FiniteBox(4.0f),
            ProbeVolumeSortTests::FiniteBox(2.0f),
        };

        std::vector<size_t> bindable;
        for (size_t index = 0; index < 3; ++index)
        {
            if (ProbeObbsAreBindable(inner[index], outer[index]))
            {
                bindable.push_back(index);
            }
        }
        std::sort(
            bindable.begin(),
            bindable.end(),
            [&](size_t lhs, size_t rhs)
            {
                return LargerFiniteProbeVolumeFirst(inner[lhs], outer[lhs], inner[rhs], outer[rhs]);
            });
        const size_t expect[] = { 1, 0, 2 };
        ASSERT_EQ(bindable.size(), 3u);
        EXPECT_TRUE(std::equal(bindable.begin(), bindable.end(), std::begin(expect)));
        EXPECT_EQ(bindable.back(), 2u);
    }

    TEST_F(ProbeVolumeSortTests, BothObbsMustBeFinite)
    {
        const float nan = ProbeVolumeSortTests::FromBits(0x7fc00000u);
        const Obb finite = ProbeVolumeSortTests::FiniteBox(1.0f);
        const Obb broken = ProbeVolumeSortTests::Box(Vector3(nan, 1.0f, 1.0f));
        EXPECT_TRUE(ProbeObbsAreBindable(finite, finite));
        EXPECT_FALSE(ProbeObbsAreBindable(broken, finite));
        EXPECT_FALSE(ProbeObbsAreBindable(finite, broken));
        EXPECT_FALSE(LargerFiniteProbeVolumeFirst(broken, finite, broken, finite));
    }
} // namespace UnitTest

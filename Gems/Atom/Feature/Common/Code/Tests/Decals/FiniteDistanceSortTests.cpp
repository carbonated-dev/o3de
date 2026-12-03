/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include <AzCore/UnitTest/TestTypes.h>
#include <FiniteDistanceSort.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <vector>

namespace UnitTest
{
    using namespace AZ;
    using namespace AZ::Render;

    struct StoredVec3
    {
        float c[3];
    };

    struct StoredVec4
    {
        float c[4];
    };

    class FiniteDistanceSortTests
        : public UnitTest::LeakDetectionFixture
    {
    public:
        static float FromBits(uint32_t bits)
        {
            float value;
            memcpy(&value, &bits, sizeof(value));
            return value;
        }

        static StoredVec3 Vec(float x, float y, float z)
        {
            return StoredVec3{ { x, y, z } };
        }

        static std::vector<uint32_t> SortIndices(const std::vector<StoredVec3>& positions, const Vector3& viewPos)
        {
            std::vector<uint32_t> sorted(positions.size());
            std::iota(sorted.begin(), sorted.end(), 0u);
            std::sort(
                sorted.begin(),
                sorted.end(),
                [&](uint32_t lhs, uint32_t rhs)
                {
                    return FinitePositionNearer(positions[lhs].c, positions[rhs].c, viewPos);
                });
            return sorted;
        }

        // Same scan CullDecals uses: Include uploads, Skip continues, Stop ends the list.
        static std::vector<uint32_t> CullDecals(
            const std::vector<StoredVec3>& positions,
            const std::vector<StoredVec3>& halfSizes,
            const std::vector<StoredVec4>& orientations,
            const Vector3& viewPos,
            size_t budget)
        {
            const std::vector<uint32_t> sorted = SortIndices(positions, viewPos);
            std::vector<uint32_t> visible;
            visible.reserve(budget);
            for (uint32_t index : sorted)
            {
                if (visible.size() >= budget)
                {
                    break;
                }
                switch (DecalDistanceCullAction(positions[index].c, halfSizes[index].c, orientations[index].c))
                {
                case DistanceCullAction::Stop:
                    return visible;
                case DistanceCullAction::Skip:
                    continue;
                case DistanceCullAction::Include:
                    visible.push_back(index);
                    break;
                }
            }
            return visible;
        }
    };

    TEST_F(FiniteDistanceSortTests, FinitePositionsStayNearestFirst)
    {
        const Vector3 view = Vector3::CreateZero();
        const std::vector<StoredVec3> positions = {
            Vec(5.0f, 0.0f, 0.0f),
            Vec(0.0f, 1.0f, 0.0f),
            Vec(0.0f, 0.0f, 3.0f),
            Vec(0.0f, 0.0f, 0.0f),
        };

        const std::vector<uint32_t> sorted = FiniteDistanceSortTests::SortIndices(positions, view);
        const uint32_t expect[] = { 3, 1, 2, 0 };
        ASSERT_EQ(sorted.size(), 4u);
        EXPECT_TRUE(std::equal(sorted.begin(), sorted.end(), std::begin(expect)));
    }

    TEST_F(FiniteDistanceSortTests, NonFinitePositionsSortLastAndCompareEqual)
    {
        const Vector3 view = Vector3::CreateZero();
        const float nan = FiniteDistanceSortTests::FromBits(0x7fc00000u);
        const float inf = FiniteDistanceSortTests::FromBits(0x7f800000u);
        const std::vector<StoredVec3> positions = {
            Vec(5.0f, 0.0f, 0.0f),
            Vec(nan, 0.0f, 0.0f),
            Vec(0.0f, 1.0f, 0.0f),
            Vec(inf, 0.0f, 0.0f),
            Vec(0.0f, 0.0f, 0.0f),
        };

        const std::vector<uint32_t> sorted = FiniteDistanceSortTests::SortIndices(positions, view);
        const uint32_t finiteOrder[] = { 4, 2, 0 };
        ASSERT_EQ(sorted.size(), 5u);
        EXPECT_TRUE(std::equal(sorted.begin(), sorted.begin() + 3, std::begin(finiteOrder)));
        EXPECT_FALSE(IsStoredFloat3Finite(positions[sorted[3]].c));
        EXPECT_FALSE(IsStoredFloat3Finite(positions[sorted[4]].c));

        EXPECT_FALSE(FinitePositionNearer(positions[1].c, positions[1].c, view));
        EXPECT_FALSE(FinitePositionNearer(positions[1].c, positions[3].c, view));
        EXPECT_FALSE(FinitePositionNearer(positions[3].c, positions[1].c, view));
    }

    TEST_F(FiniteDistanceSortTests, CullStopsBeforeNonFiniteAndDoesNotUploadIt)
    {
        const Vector3 view = Vector3::CreateZero();
        const float nan = FiniteDistanceSortTests::FromBits(0x7fc00000u);
        const float negInf = FiniteDistanceSortTests::FromBits(0xff800000u);
        const std::vector<StoredVec3> positions = {
            Vec(5.0f, 0.0f, 0.0f),
            Vec(0.0f, 1.0f, 0.0f),
            Vec(nan, 0.0f, 0.0f),
            Vec(0.0f, 0.0f, 3.0f),
            Vec(0.0f, 0.0f, 0.0f),
            Vec(negInf, 0.0f, 0.0f),
        };
        const StoredVec3 halfSize = Vec(0.5f, 0.5f, 0.5f);
        const StoredVec4 orientation{ { 0.0f, 0.0f, 0.0f, 1.0f } };
        const std::vector<StoredVec3> halfSizes(positions.size(), halfSize);
        const std::vector<StoredVec4> orientations(positions.size(), orientation);

        // Budget is larger than the finite count, so a loop that still called Overlaps
        // and treated it as true would upload the NaN and -Inf indices.
        const std::vector<uint32_t> visible =
            FiniteDistanceSortTests::CullDecals(positions, halfSizes, orientations, view, positions.size());
        const uint32_t expect[] = { 4, 1, 3, 0 };
        ASSERT_EQ(visible.size(), 4u);
        EXPECT_TRUE(std::equal(visible.begin(), visible.end(), std::begin(expect)));
        EXPECT_EQ(std::find(visible.begin(), visible.end(), 2u), visible.end());
        EXPECT_EQ(std::find(visible.begin(), visible.end(), 5u), visible.end());
    }

    TEST_F(FiniteDistanceSortTests, BadHalfSizeIsSkippedWithoutStoppingTheScan)
    {
        const Vector3 view = Vector3::CreateZero();
        const float nan = FiniteDistanceSortTests::FromBits(0x7fc00000u);
        const std::vector<StoredVec3> positions = {
            Vec(2.0f, 0.0f, 0.0f),
            Vec(1.0f, 0.0f, 0.0f),
            Vec(3.0f, 0.0f, 0.0f),
        };
        std::vector<StoredVec3> halfSizes(3, Vec(0.5f, 0.5f, 0.5f));
        halfSizes[1] = Vec(nan, 0.5f, 0.5f);
        const std::vector<StoredVec4> orientations(3, StoredVec4{ { 0.0f, 0.0f, 0.0f, 1.0f } });

        EXPECT_EQ(DecalDistanceCullAction(positions[1].c, halfSizes[1].c, orientations[1].c), DistanceCullAction::Skip);

        const std::vector<uint32_t> visible = FiniteDistanceSortTests::CullDecals(positions, halfSizes, orientations, view, 3);
        const uint32_t expect[] = { 0, 2 };
        ASSERT_EQ(visible.size(), 2u);
        EXPECT_TRUE(std::equal(visible.begin(), visible.end(), std::begin(expect)));
    }

    TEST_F(FiniteDistanceSortTests, UnsortedLightListSkipsNonFiniteInsteadOfStopping)
    {
        const float nan = FiniteDistanceSortTests::FromBits(0x7fc00000u);
        const StoredVec3 finite = Vec(1.0f, 0.0f, 0.0f);
        const StoredVec3 invalid = Vec(nan, 0.0f, 0.0f);
        EXPECT_EQ(LightDistanceCullAction(finite.c, false), DistanceCullAction::Include);
        EXPECT_EQ(LightDistanceCullAction(invalid.c, false), DistanceCullAction::Skip);
        EXPECT_EQ(LightDistanceCullAction(invalid.c, true), DistanceCullAction::Stop);
    }

    TEST_F(FiniteDistanceSortTests, FloatProductOverflowsOnlyForNonFiniteProducts)
    {
        EXPECT_FALSE(FloatProductOverflows(2.0f, 3.0f));
        EXPECT_FALSE(FloatProductOverflows(0.0f, std::numeric_limits<float>::max()));
        EXPECT_FALSE(FloatProductOverflows(1.0f, std::numeric_limits<float>::max()));
        EXPECT_TRUE(FloatProductOverflows(1.0e30f, 1.0e30f));
        EXPECT_TRUE(FloatProductOverflows(FiniteDistanceSortTests::FromBits(0x7fc00000u), 1.0f));
    }
} // namespace UnitTest

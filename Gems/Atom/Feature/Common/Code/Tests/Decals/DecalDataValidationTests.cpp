/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

// CARBONATED: tests for the decal culling validation in Decals/DecalDataValidation.h. They don't depend on the engine runtime, so they
// also build standalone with plain gtest, e.g. clang -O2 -ffast-math -fsanitize=address to match the Android math flags.
// Bad values are built from bit patterns: under -ffast-math a NaN/Inf literal is itself undefined and would be warned about.

#include <Decals/DecalDataValidation.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

namespace UnitTest
{
    namespace DecalValidationTest
    {
        using namespace AZ::Render::DecalValidation;

        // Same field names and types as AZ::Render::DecalData for the fields the validation reads.
        struct TestDecal
        {
            std::array<float, 3> m_position = { { 0.0f, 0.0f, 0.0f } };
            std::array<float, 4> m_quaternion = { { 0.0f, 0.0f, 0.0f, 1.0f } };
            std::array<float, 3> m_halfSize = { { 0.5f, 0.5f, 0.5f } };
        };

        float FloatFromBits(uint32_t bits)
        {
            float value = 0.0f;
            memcpy(&value, &bits, sizeof(value));
            return value;
        }

        constexpr uint32_t QuietNanBits = 0x7FC00000u;
        constexpr uint32_t NegativeNanBits = 0xFFC00001u;
        constexpr uint32_t SignalingNanBits = 0x7F800001u;
        constexpr uint32_t PositiveInfBits = 0x7F800000u;
        constexpr uint32_t NegativeInfBits = 0xFF800000u;
        constexpr uint32_t OneE30Bits = 0x7149F2CAu; // 1e30f
        constexpr uint32_t TwoPow62Bits = 0x5E800000u; // first rejected magnitude
        constexpr uint32_t BelowTwoPow62Bits = 0x5E7FFFFFu; // largest accepted magnitude
        constexpr uint32_t NegativeZeroBits = 0x80000000u;
        constexpr uint32_t DenormalBits = 0x00000001u;

        // Takes a pointer: a float passed by value may be assumed finite under -ffast-math, which would make this check vacuous.
        bool IsStoredFloatFinite(const float* pValue)
        {
            return (LoadFloatBitsOpaque(pValue) & 0x7F800000u) != 0x7F800000u;
        }

        // Independent reference: classify through integers only, no float compares.
        bool ReferenceUsable(const TestDecal& decal)
        {
            const float* pFields[3] = { decal.m_position.data(), decal.m_halfSize.data(), decal.m_quaternion.data() };
            const size_t counts[3] = { 3, 3, 4 };
            for (size_t f = 0; f < 3; ++f)
            {
                for (size_t i = 0; i < counts[f]; ++i)
                {
                    uint32_t bits = 0;
                    memcpy(&bits, pFields[f] + i, sizeof(bits));
                    if (((bits >> 23) & 0xFFu) >= 0xBDu)
                    {
                        return false;
                    }
                }
            }
            return true;
        }

        TEST(DecalDataValidationTests, StoredFloatRange_AcceptsFiniteAndRejectsNanInfAndHuge)
        {
            const uint32_t accepted[] = { 0x00000000u, NegativeZeroBits, DenormalBits, 0x3F800000u /*1*/, 0xBF800000u /*-1*/,
                                          BelowTwoPow62Bits, BelowTwoPow62Bits | 0x80000000u };
            for (uint32_t bits : accepted)
            {
                const float value = FloatFromBits(bits);
                EXPECT_TRUE(AreStoredFloatsUsable(&value, 1)) << std::hex << bits;
            }

            const uint32_t rejected[] = { QuietNanBits, NegativeNanBits, SignalingNanBits, PositiveInfBits, NegativeInfBits,
                                          OneE30Bits, OneE30Bits | 0x80000000u, TwoPow62Bits, TwoPow62Bits | 0x80000000u };
            for (uint32_t bits : rejected)
            {
                const float value = FloatFromBits(bits);
                EXPECT_FALSE(AreStoredFloatsUsable(&value, 1)) << std::hex << bits;
            }

            // One bad component anywhere rejects the array.
            float values[4] = { 1.0f, 2.0f, 3.0f, 4.0f };
            EXPECT_TRUE(AreStoredFloatsUsable(values, 4));
            values[3] = FloatFromBits(QuietNanBits);
            EXPECT_FALSE(AreStoredFloatsUsable(values, 4));
            EXPECT_TRUE(AreStoredFloatsUsable(values, 3));
        }

        TEST(DecalDataValidationTests, Collect_DropsBadDecalsBeforeSortAndKeepsNearestFirst)
        {
            std::vector<TestDecal> decals(12);
            for (size_t i = 0; i < decals.size(); ++i)
            {
                decals[i].m_position = { { static_cast<float>(10 - static_cast<int>(i)), 0.0f, 0.0f } };
            }
            decals[1].m_position[0] = FloatFromBits(QuietNanBits);
            decals[2].m_position[1] = FloatFromBits(PositiveInfBits);
            decals[3].m_position[2] = FloatFromBits(NegativeInfBits);
            decals[4].m_position[0] = FloatFromBits(OneE30Bits);
            decals[5].m_position = { { FloatFromBits(NegativeZeroBits), FloatFromBits(NegativeZeroBits), FloatFromBits(NegativeZeroBits) } };
            decals[6].m_halfSize[1] = FloatFromBits(NegativeNanBits);
            decals[7].m_quaternion[3] = FloatFromBits(PositiveInfBits);
            decals[8].m_position[0] = FloatFromBits(TwoPow62Bits);
            decals[9].m_position = decals[0].m_position; // tie with index 0

            const float viewPosition[3] = { 0.0f, 0.0f, 0.0f };
            std::vector<SortEntry> scratch;
            std::vector<uint32_t> sorted = { 99u, 98u }; // must be cleared
            const CollectResult result = CollectUsableDecalsNearestFirst(decals.data(), decals.size(), viewPosition, scratch, sorted);

            EXPECT_TRUE(result.m_viewPositionUsable);
            EXPECT_EQ(result.m_skippedCount, 7u);
            EXPECT_EQ(result.m_firstBadIndex, 1u);
            // Usable: 0 (x=10), 5 (-0 -> distance 0), 9 (x=10, ties with 0), 10 (x=0), 11 (x=-1).
            const std::vector<uint32_t> expected = { 5u, 10u, 11u, 0u, 9u };
            EXPECT_EQ(sorted, expected);
        }

        TEST(DecalDataValidationTests, Collect_LargestAcceptedValuesKeepTheKeyFinite)
        {
            const float big = FloatFromBits(BelowTwoPow62Bits);
            std::vector<TestDecal> decals(2);
            decals[0].m_position = { { big, big, big } };
            decals[1].m_position = { { -big, -big, -big } };
            const float viewPosition[3] = { -big, -big, -big };

            std::vector<SortEntry> scratch;
            std::vector<uint32_t> sorted;
            const CollectResult result = CollectUsableDecalsNearestFirst(decals.data(), decals.size(), viewPosition, scratch, sorted);
            EXPECT_EQ(result.m_skippedCount, 0u);
            ASSERT_EQ(scratch.size(), 2u);
            for (const SortEntry& entry : scratch)
            {
                EXPECT_TRUE(IsStoredFloatFinite(&entry.m_distanceSq)) << entry.m_index;
            }
            const std::vector<uint32_t> expected = { 1u, 0u };
            EXPECT_EQ(sorted, expected);
        }

        TEST(DecalDataValidationTests, Collect_BadViewPositionKeepsIndexOrder)
        {
            std::vector<TestDecal> decals(4);
            for (size_t i = 0; i < decals.size(); ++i)
            {
                decals[i].m_position = { { static_cast<float>(decals.size() - i), 0.0f, 0.0f } };
            }
            decals[2].m_position[0] = FloatFromBits(PositiveInfBits);
            const float viewPosition[3] = { FloatFromBits(QuietNanBits), 0.0f, 0.0f };

            std::vector<SortEntry> scratch;
            std::vector<uint32_t> sorted;
            const CollectResult result = CollectUsableDecalsNearestFirst(decals.data(), decals.size(), viewPosition, scratch, sorted);
            EXPECT_FALSE(result.m_viewPositionUsable);
            EXPECT_EQ(result.m_skippedCount, 1u);
            const std::vector<uint32_t> expected = { 0u, 1u, 3u };
            EXPECT_EQ(sorted, expected);
        }

        TEST(DecalDataValidationTests, Collect_EmptyInput)
        {
            const float viewPosition[3] = { 0.0f, 0.0f, 0.0f };
            std::vector<SortEntry> scratch;
            std::vector<uint32_t> sorted = { 1u };
            const CollectResult result =
                CollectUsableDecalsNearestFirst(static_cast<const TestDecal*>(nullptr), 0, viewPosition, scratch, sorted);
            EXPECT_EQ(result.m_skippedCount, 0u);
            EXPECT_EQ(result.m_firstBadIndex, NoIndex);
            EXPECT_TRUE(sorted.empty());
        }

        // Many decals, a fifth of them bad in every way, lots of equal distances. Under ASan a comparator that breaks strict weak
        // ordering would show up as a read outside the range; here the result must be exactly the usable set in order.
        TEST(DecalDataValidationTests, Collect_RandomizedSortIsSoundAndMatchesReference)
        {
            const uint32_t badPatterns[] = { QuietNanBits, NegativeNanBits, SignalingNanBits, PositiveInfBits, NegativeInfBits, OneE30Bits,
                                             TwoPow62Bits };
            std::mt19937 rng(0xDECA1u);
            std::uniform_int_distribution<int> coordinate(-50, 50);
            std::uniform_int_distribution<int> percent(0, 99);
            std::uniform_int_distribution<int> field(0, 9);
            std::uniform_int_distribution<int> pattern(0, static_cast<int>(sizeof(badPatterns) / sizeof(badPatterns[0])) - 1);

            for (int round = 0; round < 20; ++round)
            {
                std::vector<TestDecal> decals(5000);
                for (TestDecal& decal : decals)
                {
                    decal.m_position = { { static_cast<float>(coordinate(rng)), static_cast<float>(coordinate(rng)), 0.0f } };
                    if (percent(rng) < 20)
                    {
                        const int which = field(rng);
                        const float bad = FloatFromBits(badPatterns[pattern(rng)]);
                        if (which < 3)
                        {
                            decal.m_position[which] = bad;
                        }
                        else if (which < 6)
                        {
                            decal.m_halfSize[which - 3] = bad;
                        }
                        else
                        {
                            decal.m_quaternion[which - 6] = bad;
                        }
                    }
                }

                const float viewPosition[3] = { 1.0f, -2.0f, 3.0f };
                std::vector<SortEntry> scratch;
                std::vector<uint32_t> sorted;
                const CollectResult result = CollectUsableDecalsNearestFirst(decals.data(), decals.size(), viewPosition, scratch, sorted);

                std::vector<uint32_t> usable;
                for (size_t i = 0; i < decals.size(); ++i)
                {
                    if (ReferenceUsable(decals[i]))
                    {
                        usable.push_back(static_cast<uint32_t>(i));
                    }
                }
                ASSERT_EQ(result.m_skippedCount, decals.size() - usable.size());
                ASSERT_EQ(sorted.size(), usable.size());
                ASSERT_EQ(scratch.size(), usable.size());

                std::vector<bool> seen(decals.size(), false);
                for (size_t i = 0; i < scratch.size(); ++i)
                {
                    const SortEntry& entry = scratch[i];
                    ASSERT_LT(entry.m_index, decals.size());
                    ASSERT_TRUE(ReferenceUsable(decals[entry.m_index]));
                    ASSERT_FALSE(seen[entry.m_index]);
                    seen[entry.m_index] = true;
                    ASSERT_TRUE(IsStoredFloatFinite(&entry.m_distanceSq));
                    ASSERT_EQ(sorted[i], entry.m_index);
                    if (i > 0)
                    {
                        const SortEntry& previous = scratch[i - 1];
                        ASSERT_TRUE(
                            previous.m_distanceSq < entry.m_distanceSq ||
                            (previous.m_distanceSq == entry.m_distanceSq && previous.m_index < entry.m_index));
                    }
                }
            }
        }
    } // namespace DecalValidationTest
} // namespace UnitTest

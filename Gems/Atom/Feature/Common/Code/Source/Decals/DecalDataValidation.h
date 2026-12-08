/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#pragma once

// CARBONATED: validation and nearest-first ordering for decal culling that stays correct under -ffast-math (Android).
//
// Under -ffast-math (-ffinite-math-only) clang assumes no float is ever NaN or Inf. That assumption reaches far: float parameters
// and return values get nofpclass(nan inf), and an exponent-bits test on any float *value* (isnan, isfinite, x != x, a union or
// memcpy pun, AzCore's fast-math azisfinite) can fold to "always finite". So these helpers never test a float value. They read the
// stored floats out of memory as integers, then pass the bits through an empty asm statement the optimizer can't see into, so no
// fast-math fact can reach the test. The helpers take pointers on purpose; do not add overloads that take a float by value.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace AZ
{
    namespace Render
    {
        namespace DecalValidation
        {
            //! Stored floats with a biased exponent at or above this are rejected. 0xBD is 2^62: every accepted value has a magnitude
            //! below 2^62, so a difference of two accepted values is below 2^63, its square is below 2^126, and the sum of three
            //! squares is below 3 * 2^126 < FLT_MAX. The squared view distance therefore can't overflow to Inf. NaN and Inf
            //! (exponent 0xFF) are rejected by the same test. Zero, -0.0 and denormals (exponent 0) are accepted.
            constexpr uint32_t RejectBiasedExponentFrom = 0xBDu;

            //! Never-valid index, used as "no bad decal seen".
            constexpr uint32_t NoIndex = 0xFFFFFFFFu;

            //! Reads a stored float as its raw bits, opaque to the optimizer.
            inline uint32_t LoadFloatBitsOpaque(const float* pValue)
            {
                uint32_t bits = 0;
                static_assert(sizeof(bits) == sizeof(float), "float must be 32 bits");
                memcpy(&bits, pValue, sizeof(bits));
#if defined(__clang__) || defined(__GNUC__)
                // Empty asm with the bits as an in/out operand: the compiler must assume any value comes out, so a no-nans/no-infs
                // assumption about the float that was stored there can't fold the range test below.
                __asm__("" : "+r"(bits));
#endif
                return bits;
            }

            //! Returns true if every stored float is finite and its magnitude is below 2^62.
            inline bool AreStoredFloatsUsable(const float* pValues, size_t count)
            {
                for (size_t i = 0; i < count; ++i)
                {
                    const uint32_t biasedExponent = (LoadFloatBitsOpaque(pValues + i) >> 23) & 0xFFu;
                    if (biasedExponent >= RejectBiasedExponentFrom)
                    {
                        return false;
                    }
                }
                return true;
            }

            //! Position, half size and orientation are the fields culling and the shader do math with.
            template<typename TDecalData>
            inline bool IsDecalTransformUsable(const TDecalData& decal)
            {
                return AreStoredFloatsUsable(decal.m_position.data(), 3) && AreStoredFloatsUsable(decal.m_halfSize.data(), 3) &&
                    AreStoredFloatsUsable(decal.m_quaternion.data(), 4);
            }

            //! Sort key for one usable decal.
            struct SortEntry
            {
                float m_distanceSq;
                uint32_t m_index;
            };

            //! What CollectUsableDecalsNearestFirst dropped, for logging.
            struct CollectResult
            {
                uint32_t m_skippedCount = 0;
                uint32_t m_firstBadIndex = NoIndex;
                bool m_viewPositionUsable = true;
            };

            //! Writes the indices of the usable decals to outSortedIndices, nearest to the view first, ties broken by index.
            //! Decals whose position, half size or orientation fail IsDecalTransformUsable are left out, before the sort, so every
            //! key that reaches the comparator is finite and "<" is a strict weak order (a total order with the index tie-break).
            //! If the view position itself is unusable, every key is 0 and the usable decals keep their index order.
            //! scratch and outSortedIndices are cleared first. Works with AZStd::vector and std::vector.
            template<typename TDecalData, typename TEntryVector, typename TIndexVector>
            inline CollectResult CollectUsableDecalsNearestFirst(
                const TDecalData* pDecals, size_t decalCount, const float* pViewPosition, TEntryVector& scratch, TIndexVector& outSortedIndices)
            {
                CollectResult result;
                result.m_viewPositionUsable = AreStoredFloatsUsable(pViewPosition, 3);

                scratch.clear();
                scratch.reserve(decalCount);
                for (size_t i = 0; i < decalCount; ++i)
                {
                    const TDecalData& decal = pDecals[i];
                    if (!IsDecalTransformUsable(decal))
                    {
                        if (result.m_firstBadIndex == NoIndex)
                        {
                            result.m_firstBadIndex = static_cast<uint32_t>(i);
                        }
                        ++result.m_skippedCount;
                        continue;
                    }

                    float distanceSq = 0.0f;
                    if (result.m_viewPositionUsable)
                    {
                        for (size_t axis = 0; axis < 3; ++axis)
                        {
                            const float delta = decal.m_position[axis] - pViewPosition[axis];
                            distanceSq += delta * delta;
                        }
                    }
                    scratch.push_back(SortEntry{ distanceSq, static_cast<uint32_t>(i) });
                }

                std::sort(
                    scratch.begin(),
                    scratch.end(),
                    [](const SortEntry& lhs, const SortEntry& rhs)
                    {
                        if (lhs.m_distanceSq != rhs.m_distanceSq)
                        {
                            return lhs.m_distanceSq < rhs.m_distanceSq;
                        }
                        return lhs.m_index < rhs.m_index;
                    });

                outSortedIndices.clear();
                outSortedIndices.reserve(scratch.size());
                for (const SortEntry& entry : scratch)
                {
                    outSortedIndices.push_back(entry.m_index);
                }
                return result;
            }
        } // namespace DecalValidation
    } // namespace Render
} // namespace AZ

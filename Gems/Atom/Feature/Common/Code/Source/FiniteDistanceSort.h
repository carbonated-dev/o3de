/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#pragma once

#include <AzCore/Math/Vector3.h>
#include <cstdint>
#include <cstring>

namespace AZ
{
    namespace Render
    {
        // Exponent-bit tests. Safe under -ffast-math, which deletes `x == x` and `x != x`.

        inline bool IsStoredFloat3Finite(const float* pValues)
        {
            return IsFiniteFloat(pValues[0]) && IsFiniteFloat(pValues[1]) && IsFiniteFloat(pValues[2]);
        }

        inline bool IsStoredFloat4Finite(const float* pValues)
        {
            return IsStoredFloat3Finite(pValues) && IsFiniteFloat(pValues[3]);
        }

        // Nearest finite position first. Non-finite positions sort last and compare equal,
        // so the comparator stays a strict weak order when a stored position is NaN or Inf.
        inline bool FinitePositionNearer(const float* pLhsPos, const float* pRhsPos, const Vector3& viewPos)
        {
            const bool lhsFinite = IsStoredFloat3Finite(pLhsPos);
            const bool rhsFinite = IsStoredFloat3Finite(pRhsPos);
            if (lhsFinite != rhsFinite)
            {
                return lhsFinite;
            }
            if (!lhsFinite)
            {
                return false;
            }

            const float d1 = (Vector3::CreateFromFloat3(pLhsPos) - viewPos).GetLengthSq();
            const float d2 = (Vector3::CreateFromFloat3(pRhsPos) - viewPos).GetLengthSq();
            return d1 < d2;
        }

        enum class DistanceCullAction
        {
            Include,
            Skip,
            Stop
        };

        // Non-finite positions are a suffix of a FinitePositionNearer sort, so Stop ends the scan.
        // A finite position with a bad half-size or orientation is not in that suffix, so Skip.
        inline DistanceCullAction DecalDistanceCullAction(
            const float* pPosition, const float* pHalfSize, const float* pOrientation)
        {
            if (!IsStoredFloat3Finite(pPosition))
            {
                return DistanceCullAction::Stop;
            }
            if (!IsStoredFloat3Finite(pHalfSize) || !IsStoredFloat4Finite(pOrientation))
            {
                return DistanceCullAction::Skip;
            }
            return DistanceCullAction::Include;
        }

        // Lights have no half-size key. Stop only when the index list was distance-sorted.
        inline DistanceCullAction LightDistanceCullAction(const float* pPosition, bool sortedByDistance)
        {
            if (IsStoredFloat3Finite(pPosition))
            {
                return DistanceCullAction::Include;
            }
            return sortedByDistance ? DistanceCullAction::Stop : DistanceCullAction::Skip;
        }

        // True when factor * scale is Inf or NaN. Integer exponent math, so -ffast-math cannot
        // delete it the way it can delete IsFiniteFloat on a product it assumes is finite.
        inline bool FloatProductOverflows(float factor, float scale)
        {
            uint32_t factorBits = 0;
            uint32_t scaleBits = 0;
            std::memcpy(&factorBits, &factor, sizeof(factorBits));
            std::memcpy(&scaleBits, &scale, sizeof(scaleBits));
            const uint32_t factorExp = (factorBits >> 23) & 0xffu;
            const uint32_t scaleExp = (scaleBits >> 23) & 0xffu;
            if (factorExp == 0 || scaleExp == 0)
            {
                return false;
            }
            if (factorExp == 0xffu || scaleExp == 0xffu)
            {
                return true;
            }

            const uint32_t expSum = factorExp + scaleExp;
            if (expSum >= 382u)
            {
                return true;
            }
            if (expSum < 381u)
            {
                return false;
            }

            const uint32_t factorMan = (factorBits & 0x7fffffu) | 0x800000u;
            const uint32_t scaleMan = (scaleBits & 0x7fffffu) | 0x800000u;
            const uint64_t product = static_cast<uint64_t>(factorMan) * static_cast<uint64_t>(scaleMan);
            return product >= (uint64_t{ 1 } << 47);
        }
    } // namespace Render
} // namespace AZ

/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#pragma once

// CARBONATED: finite checks for reflection probes that survive -ffast-math (Android).
//
// Under -ffast-math (-ffinite-math-only) clang assumes no float is NaN or Inf. AzCore's azisfinite / IsFiniteFloat (a union pun on a
// float value) then folds to "return true", and so do Vector3::IsFinite, Quaternion::IsFinite and Obb::IsFinite, which are built on
// it (verified with clang 19 -O2 -ffast-math for x86-64 and aarch64-linux-android24). These helpers don't test a float value: they
// copy the stored floats to memory, read them as integers and pass the bits through an empty asm statement the optimizer can't see
// into. Same technique as Decals/DecalDataValidation.h. It is kept local on purpose so the two gems modules don't depend on each
// other and AzCore's azisfinite stays unchanged.
//
// "Finite" here also means a magnitude below 2^40 (biased exponent < 0xA7). A probe volume is the product of three half-lengths:
// with each below 2^40 the product stays below 2^120, so a finite input can't overflow to Inf and then turn into NaN (Inf * 0) in the
// sort key. No real probe is anywhere near that size.

#include <AzCore/Math/Obb.h>
#include <AzCore/Math/Quaternion.h>
#include <AzCore/Math/Transform.h>
#include <AzCore/Math/Vector3.h>
#include <AzCore/Debug/Trace.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace AZ
{
    namespace Render
    {
        namespace ProbeFinite
        {
            //! Biased exponents at or above this are rejected: NaN and Inf (0xFF), and magnitudes >= 2^40.
            constexpr uint32_t RejectBiasedExponentFrom = 0x7Fu + 40u;

            //! Reads a stored float as its raw bits, opaque to the optimizer. Takes a pointer on purpose: a float passed by value
            //! can carry a "not NaN/Inf" attribute under -ffast-math.
            inline uint32_t LoadFloatBitsOpaque(const float* pValue)
            {
                uint32_t bits = 0;
                static_assert(sizeof(bits) == sizeof(float), "float must be 32 bits");
                memcpy(&bits, pValue, sizeof(bits));
#if defined(__clang__) || defined(__GNUC__)
                __asm__("" : "+r"(bits));
#endif
                return bits;
            }

            inline bool AreStoredFloatsFinite(const float* pValues, size_t count)
            {
                for (size_t i = 0; i < count; ++i)
                {
                    if (((LoadFloatBitsOpaque(pValues + i) >> 23) & 0xFFu) >= RejectBiasedExponentFrom)
                    {
                        return false;
                    }
                }
                return true;
            }

            //! Takes a reference so the value is read from memory, not passed in a register.
            inline bool IsFloatFinite(const float& value)
            {
                return AreStoredFloatsFinite(&value, 1);
            }

            inline bool IsVector3Finite(const Vector3& vector)
            {
                float values[3] = { 0.0f, 0.0f, 0.0f };
                vector.StoreToFloat3(values);
                return AreStoredFloatsFinite(values, 3);
            }

            inline bool IsQuaternionFinite(const Quaternion& quaternion)
            {
                float values[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                quaternion.StoreToFloat4(values);
                return AreStoredFloatsFinite(values, 4);
            }

            //! Position, rotation and half-lengths, like Obb::IsFinite but fast-math proof.
            inline bool IsObbFinite(const Obb& obb)
            {
                return IsVector3Finite(obb.GetPosition()) && IsQuaternionFinite(obb.GetRotation()) &&
                    IsVector3Finite(obb.GetHalfLengths());
            }

            //! Translation, rotation and uniform scale.
            inline bool IsTransformFinite(const Transform& transform)
            {
                const float scale = transform.GetUniformScale();
                return IsVector3Finite(transform.GetTranslation()) && IsQuaternionFinite(transform.GetRotation()) && IsFloatFinite(scale);
            }

            //! Rate-limited log that also exists in Release (AZ_Warning/AZ_Error compile out there): the first occurrence, then every
            //! 600th. The caller owns the counter. Returns true when it logged.
            inline bool ShouldLogOccurrence(uint64_t occurrence)
            {
                return occurrence == 1 || (occurrence % 600u) == 0;
            }
        } // namespace ProbeFinite
    } // namespace Render
} // namespace AZ

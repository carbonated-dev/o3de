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

            //! Rate-limited log decision (first occurrence, then every 600th). The caller owns the counter; the probe keeps one per
            //! probe and log kind, so one noisy probe can't use up the budget of the others.
            inline bool ShouldLogOccurrence(uint64_t occurrence)
            {
                return occurrence == 1 || (occurrence % 600u) == 0;
            }

            //! A probe scale at or below this is rejected: zero, a denormal, a tiny scale and a negative one. Dividing or multiplying
            //! the extents by such a scale gives 0 or Inf.
            constexpr float MinProbeScale = 1e-4f;

            //! Which part of a probe failed a check. None means everything passed.
            enum class Problem : uint8_t
            {
                None,
                NoValidTransform, // no SetTransform has succeeded yet
                Collapsed, // the last SetTransform had a finite scale <= MinProbeScale: the probe is disabled until a valid scale
                Translation,
                Rotation,
                Scale,
                ScaleTooSmall,
                InnerExtents,
                OuterExtents,
                InnerObb,
                OuterObb,
            };

            inline const char* GetProblemName(Problem problem)
            {
                switch (problem)
                {
                case Problem::None:
                    return "none";
                case Problem::NoValidTransform:
                    return "transform (no valid SetTransform yet)";
                case Problem::Collapsed:
                    return "scale collapsed (<= 1e-4, probe disabled until a valid scale)";
                case Problem::Translation:
                    return "translation";
                case Problem::Rotation:
                    return "rotation";
                case Problem::Scale:
                    return "scale";
                case Problem::ScaleTooSmall:
                    return "scale (<= 1e-4)";
                case Problem::InnerExtents:
                    return "inner extents";
                case Problem::OuterExtents:
                    return "outer extents";
                case Problem::InnerObb:
                    return "inner obb";
                case Problem::OuterObb:
                    return "outer obb";
                }
                return "unknown";
            }

            //! The failing part, the index of the first bad float inside it and that float's raw bits (for the log).
            struct Diagnosis
            {
                Problem m_problem = Problem::None;
                uint32_t m_index = 0;
                uint32_t m_bits = 0;

                bool IsOk() const
                {
                    return m_problem == Problem::None;
                }
            };

            //! Fills the diagnosis for the first bad float in a stored array. Returns true if one was found.
            inline bool DiagnoseFloats(const float* pValues, size_t count, Problem problem, Diagnosis& outDiagnosis)
            {
                for (size_t i = 0; i < count; ++i)
                {
                    const uint32_t bits = LoadFloatBitsOpaque(pValues + i);
                    if (((bits >> 23) & 0xFFu) >= RejectBiasedExponentFrom)
                    {
                        outDiagnosis.m_problem = problem;
                        outDiagnosis.m_index = static_cast<uint32_t>(i);
                        outDiagnosis.m_bits = bits;
                        return true;
                    }
                }
                return false;
            }

            inline bool DiagnoseVector3(const Vector3& vector, Problem problem, Diagnosis& outDiagnosis)
            {
                float values[3] = { 0.0f, 0.0f, 0.0f };
                vector.StoreToFloat3(values);
                return DiagnoseFloats(values, 3, problem, outDiagnosis);
            }

            inline bool DiagnoseQuaternion(const Quaternion& quaternion, Problem problem, Diagnosis& outDiagnosis)
            {
                float values[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                quaternion.StoreToFloat4(values);
                return DiagnoseFloats(values, 4, problem, outDiagnosis);
            }

            inline bool DiagnoseObb(const Obb& obb, Problem problem, Diagnosis& outDiagnosis)
            {
                return DiagnoseVector3(obb.GetPosition(), problem, outDiagnosis) ||
                    DiagnoseQuaternion(obb.GetRotation(), problem, outDiagnosis) ||
                    DiagnoseVector3(obb.GetHalfLengths(), problem, outDiagnosis);
            }

            //! Translation, rotation and scale: finite, in range, and a scale above MinProbeScale.
            inline Diagnosis DiagnoseTransform(const Transform& transform)
            {
                Diagnosis diagnosis;
                if (DiagnoseVector3(transform.GetTranslation(), Problem::Translation, diagnosis) ||
                    DiagnoseQuaternion(transform.GetRotation(), Problem::Rotation, diagnosis))
                {
                    return diagnosis;
                }
                const float scale = transform.GetUniformScale();
                if (DiagnoseFloats(&scale, 1, Problem::Scale, diagnosis))
                {
                    return diagnosis;
                }
                if (scale <= MinProbeScale)
                {
                    diagnosis.m_problem = Problem::ScaleTooSmall;
                    diagnosis.m_bits = LoadFloatBitsOpaque(&scale);
                    return diagnosis;
                }
                return diagnosis;
            }

            //! base * scale into outScaled, validated before anything is committed: the base must be finite, and so must the result
            //! (a finite base times a large scale can reach 2^40 or more). outScaled is only meaningful when the result is OK.
            inline Diagnosis ScaleExtents(const Vector3& base, float scale, Problem problem, Vector3& outScaled)
            {
                Diagnosis diagnosis;
                if (DiagnoseVector3(base, problem, diagnosis))
                {
                    return diagnosis;
                }
                const Vector3 scaled = base * scale;
                if (DiagnoseVector3(scaled, problem, diagnosis))
                {
                    return diagnosis;
                }
                outScaled = scaled;
                return diagnosis;
            }

            //! Everything SetTransform commits, computed and validated first: the transform, and the outer and inner extents rescaled
            //! from their unscaled bases. Nothing is written to the probe unless the result is OK, so a rejected write leaves the
            //! probe exactly as it was. The bases are stored unscaled, so a probe that was left with a bad stored extent still
            //! recovers with the next valid transform.
            inline Diagnosis ComputeTransformWrite(
                const Transform& transform,
                const Vector3& outerBase,
                const Vector3& innerBase,
                Vector3& outScaledOuter,
                Vector3& outScaledInner)
            {
                Diagnosis diagnosis = DiagnoseTransform(transform);
                if (!diagnosis.IsOk())
                {
                    return diagnosis;
                }
                const float scale = transform.GetUniformScale();
                Vector3 newOuter = Vector3::CreateZero();
                Vector3 newInner = Vector3::CreateZero();
                diagnosis = ScaleExtents(outerBase, scale, Problem::OuterExtents, newOuter);
                if (!diagnosis.IsOk())
                {
                    return diagnosis;
                }
                diagnosis = ScaleExtents(innerBase, scale, Problem::InnerExtents, newInner);
                if (!diagnosis.IsOk())
                {
                    return diagnosis;
                }
                outScaledOuter = newOuter;
                outScaledInner = newInner;
                return diagnosis;
            }

            //! What SetTransform does with a requested transform.
            enum class TransformWriteOutcome : uint8_t
            {
                Apply, // everything valid: commit the transform and the rescaled extents
                Collapse, // translation and rotation valid, scale finite but <= MinProbeScale (zero, denormal, tiny, negative)
                Reject, // NaN/Inf/out-of-range translation, rotation or scale, or bad rescaled extents: commit nothing
            };

            struct TransformWritePlan
            {
                TransformWriteOutcome m_outcome = TransformWriteOutcome::Reject;
                Diagnosis m_diagnosis; // why it collapsed or was rejected
                Transform m_transform = Transform::CreateIdentity(); // the transform to commit (Apply, Collapse)
                Vector3 m_outerExtents = Vector3::CreateZero(); // the scaled extents to commit (Apply, Collapse)
                Vector3 m_innerExtents = Vector3::CreateZero();
            };

            //! Plans a SetTransform without touching the probe.
            //! - Apply: the requested transform, extents = base * new scale.
            //! - Collapse: a scale of 0 used to collapse the extents so the probe disappeared, and scripts/animation rely on that.
            //!   Keep that visible behavior without poisoning the stored state: commit the requested translation and rotation, keep
            //!   the current (valid) scale so the extents setters still work, and let the caller mark the probe collapsed, which
            //!   makes it skipped by Simulate and FindReflectionProbes. The next valid scale recomputes the extents from the bases.
            //! - Reject: commit nothing.
            //! currentScale is the scale of the committed transform, always > MinProbeScale (1 for a new probe).
            inline TransformWritePlan PlanTransformWrite(
                const Transform& requested, float currentScale, const Vector3& outerBase, const Vector3& innerBase)
            {
                TransformWritePlan plan;
                plan.m_diagnosis = ComputeTransformWrite(requested, outerBase, innerBase, plan.m_outerExtents, plan.m_innerExtents);
                if (plan.m_diagnosis.IsOk())
                {
                    plan.m_outcome = TransformWriteOutcome::Apply;
                    plan.m_transform = requested;
                    return plan;
                }
                if (plan.m_diagnosis.m_problem != Problem::ScaleTooSmall)
                {
                    plan.m_outcome = TransformWriteOutcome::Reject;
                    return plan;
                }

                Transform collapsed = requested;
                collapsed.SetUniformScale(currentScale);
                Vector3 outer = Vector3::CreateZero();
                Vector3 inner = Vector3::CreateZero();
                const Diagnosis keptScaleDiagnosis = ComputeTransformWrite(collapsed, outerBase, innerBase, outer, inner);
                if (!keptScaleDiagnosis.IsOk())
                {
                    // The kept scale or the bases are bad (shouldn't happen: both were validated when committed). Reject.
                    plan.m_outcome = TransformWriteOutcome::Reject;
                    plan.m_diagnosis = keptScaleDiagnosis;
                    return plan;
                }
                plan.m_outcome = TransformWriteOutcome::Collapse;
                plan.m_transform = collapsed;
                plan.m_outerExtents = outer;
                plan.m_innerExtents = inner;
                return plan;
            }

            //! Whether a probe can be simulated and bound, and if not, which part is bad.
            inline Diagnosis DiagnoseProbeBounds(
                bool hasValidTransform,
                bool isCollapsed,
                const Transform& transform,
                const Vector3& innerExtents,
                const Vector3& outerExtents,
                const Obb& innerObb,
                const Obb& outerObb)
            {
                Diagnosis diagnosis;
                if (!hasValidTransform)
                {
                    diagnosis.m_problem = Problem::NoValidTransform;
                    return diagnosis;
                }
                if (isCollapsed)
                {
                    diagnosis.m_problem = Problem::Collapsed;
                    return diagnosis;
                }
                diagnosis = DiagnoseTransform(transform);
                if (!diagnosis.IsOk())
                {
                    return diagnosis;
                }
                diagnosis = Diagnosis();
                // Each Diagnose* call fills the diagnosis and returns true on the first bad part; the || stops there.
                DiagnoseVector3(innerExtents, Problem::InnerExtents, diagnosis) ||
                    DiagnoseVector3(outerExtents, Problem::OuterExtents, diagnosis) ||
                    DiagnoseObb(innerObb, Problem::InnerObb, diagnosis) || DiagnoseObb(outerObb, Problem::OuterObb, diagnosis);
                return diagnosis;
            }
        } // namespace ProbeFinite
    } // namespace Render
} // namespace AZ

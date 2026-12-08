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
//
// What these tests can and can't catch:
//  - They catch a helper that tests a float *value* (isnan/isfinite, x != x, AzCore's azisfinite on a by-value or computed float):
//    under -ffast-math that folds to "always finite" and the NaN/Inf/huge cases fail. A mutant like that fails here.
//  - The inputs are not constants the compiler can see through: RandomBitPatternsMatchIntegerReference classifies 200000 bit
//    patterns from a runtime-seeded generator behind a noinline function, and ComputedOverflowIsRejected builds Inf at run time by
//    overflowing a product of volatile values. A helper that only works on constant-folded inputs fails there.
//  - They can NOT tell the barrier version from a mutant that loads the float from memory and then type-puns it (union or memcpy)
//    without the asm barrier, because on x86-64 and aarch64 clang 19 keeps that load-and-integer-compare form correct. That form
//    is fragile rather than wrong, so it needs an assembly check, not a unit test: compile ProbeFiniteCheck.h with
//    -O2 -ffast-math -S and confirm the exponent compare (and 0x7f800000 / cmp 0x53000000) and the empty asm markers are present.
//    The PR comment records that check for x86-64 and aarch64-linux-android24.
//  - ReflectionProbe itself needs the Atom/RPI tree, so the SetTransform/extents commit logic is tested through the pure
//    helpers it calls (PlanTransformWrite, ComputeTransformWrite, ScaleExtents, DiagnoseProbeBounds) and a small model of its state.

#include <AzCore/Math/Obb.h>
#include <AzCore/Math/Quaternion.h>
#include <AzCore/Math/Transform.h>
#include <AzCore/Math/Vector3.h>
#include <AzCore/std/containers/array.h>
#include <ReflectionProbe/ProbeFiniteCheck.h>
#include <ReflectionProbe/ProbeVolumeSort.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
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
                EXPECT_TRUE(ProbeFinite::DiagnoseTransform(transform).IsOk());
                transform.SetUniformScale(bad);
                EXPECT_FALSE(ProbeFinite::DiagnoseTransform(transform).IsOk()) << std::hex << badBits;
                transform = Transform::CreateTranslation(Vector3(0, bad, 0));
                EXPECT_FALSE(ProbeFinite::DiagnoseTransform(transform).IsOk()) << std::hex << badBits;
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

        // ---- values the compiler can't see -------------------------------------------------------------------------------------

        bool ReferenceFiniteBits(uint32_t bits)
        {
            return ((bits >> 23) & 0xFFu) < ProbeFinite::RejectBiasedExponentFrom;
        }

        __attribute__((noinline)) uint32_t NextOpaqueBits(std::mt19937& rng)
        {
            return static_cast<uint32_t>(rng());
        }

        TEST(ProbeFiniteCheckTests, RandomBitPatternsMatchIntegerReference)
        {
            std::mt19937 rng(0x591u);
            for (int i = 0; i < 200000; ++i)
            {
                const uint32_t bits = NextOpaqueBits(rng);
                const float value = FloatFromBits(bits);
                ASSERT_EQ(ProbeFinite::IsFloatFinite(value), ReferenceFiniteBits(bits)) << std::hex << bits;
                const Vector3 vector = Vector3::CreateFromFloat3(AZStd::array<float, 3>{ { 1.0f, value, 2.0f } }.data());
                ASSERT_EQ(ProbeFinite::IsVector3Finite(vector), ReferenceFiniteBits(bits)) << std::hex << bits;
            }
        }

        TEST(ProbeFiniteCheckTests, ComputedOverflowIsRejected)
        {
            // Overflows to Inf at run time (undefined under -ffast-math, but it is what the hardware does), so the compiler can't
            // have folded the result. The stored result must be rejected whatever the optimizer assumed about the product.
            volatile float huge = FloatFromBits(0x7E800000u); // 2^126
            volatile float factor = 8.0f;
            float product = huge * factor;
            float stored[3] = { product, 1.0f, 1.0f };
            EXPECT_FALSE(ProbeFinite::AreStoredFloatsFinite(stored, 3));
            volatile float zero = 0.0f;
            float nanValue = zero * product;
            float storedNan[3] = { 1.0f, nanValue, 1.0f };
            EXPECT_FALSE(ProbeFinite::AreStoredFloatsFinite(storedNan, 3));
        }

        // ---- scale, extents, commit and recovery -------------------------------------------------------------------------------

        Transform TransformWithScale(float scale)
        {
            Transform transform = Transform::CreateIdentity();
            transform.SetUniformScale(scale);
            return transform;
        }

        // A small model of ReflectionProbe's committed state, driven only through the pure helpers the probe calls. Same commit
        // rule as ReflectionProbe::SetTransform / SetInnerExtents / SetOuterExtents: validate into locals, then write everything.
        struct ProbeModel
        {
            Transform m_transform = Transform::CreateIdentity();
            Vector3 m_outerBase = Vector3::CreateZero();
            Vector3 m_innerBase = Vector3::CreateZero();
            Vector3 m_outer = Vector3::CreateZero();
            Vector3 m_inner = Vector3::CreateZero();
            bool m_hasValidTransform = false;
            bool m_isCollapsed = false;

            // Same steps as ReflectionProbe::SetTransform: plan, then commit on Apply or Collapse.
            bool SetTransform(const Transform& transform)
            {
                const ProbeFinite::TransformWritePlan plan =
                    ProbeFinite::PlanTransformWrite(transform, m_transform.GetUniformScale(), m_outerBase, m_innerBase);
                if (plan.m_outcome == ProbeFinite::TransformWriteOutcome::Reject)
                {
                    return false;
                }
                m_transform = plan.m_transform;
                m_hasValidTransform = true;
                m_isCollapsed = plan.m_outcome == ProbeFinite::TransformWriteOutcome::Collapse;
                m_outer = plan.m_outerExtents;
                m_inner = plan.m_innerExtents;
                return true;
            }

            // Same as ReflectionProbe::HasFiniteBounds, with the OBBs built the way the probe builds them.
            ProbeFinite::Diagnosis Bounds() const
            {
                const Obb outerObb = MakeObb(m_transform.GetTranslation(), m_transform.GetRotation(), m_outer / 2.0f);
                const Obb innerObb = MakeObb(m_transform.GetTranslation(), m_transform.GetRotation(), m_inner / 2.0f);
                return ProbeFinite::DiagnoseProbeBounds(m_hasValidTransform, m_isCollapsed, m_transform, m_inner, m_outer, innerObb, outerObb);
            }

            bool SetOuter(const Vector3& extents)
            {
                Vector3 scaled = Vector3::CreateZero();
                ProbeFinite::Diagnosis diagnosis = ProbeFinite::DiagnoseTransform(m_transform);
                if (diagnosis.IsOk())
                {
                    diagnosis = ProbeFinite::ScaleExtents(extents, m_transform.GetUniformScale(), ProbeFinite::Problem::OuterExtents, scaled);
                }
                if (!diagnosis.IsOk())
                {
                    return false;
                }
                m_outerBase = extents;
                m_outer = scaled;
                return true;
            }

            bool SetInner(const Vector3& extents)
            {
                Vector3 scaled = Vector3::CreateZero();
                ProbeFinite::Diagnosis diagnosis = ProbeFinite::DiagnoseTransform(m_transform);
                if (diagnosis.IsOk())
                {
                    diagnosis = ProbeFinite::ScaleExtents(extents, m_transform.GetUniformScale(), ProbeFinite::Problem::InnerExtents, scaled);
                }
                if (!diagnosis.IsOk())
                {
                    return false;
                }
                m_innerBase = extents;
                m_inner = scaled;
                return true;
            }
        };

        // ComputeTransformWrite (the plain validate-and-rescale step) refuses all of these. PlanTransformWrite then turns the finite
        // ones (ScaleTooSmall) into a collapse; see ScaleZeroCollapsesTheProbeAndAValidScaleRestoresIt.
        TEST(ProbeFiniteCheckTests, ZeroDenormalTinyAndNegativeScaleAreNotWrittenAsScale)
        {
            const uint32_t badScaleBits[] = {
                0x00000000u, // 0
                0x80000000u, // -0
                0x00000001u, // smallest denormal
                0x007FFFFFu, // largest denormal
                0x00800000u, // smallest normal, 1.2e-38
                0x38D1B717u, // 1e-4f exactly: rejected (<= 1e-4)
                0x3F800000u | 0x80000000u, // -1
                0x7FC00000u, // NaN
                0x7F800000u, // Inf
            };
            for (uint32_t bits : badScaleBits)
            {
                Vector3 outer = Vector3(7, 7, 7);
                Vector3 inner = Vector3(8, 8, 8);
                const ProbeFinite::Diagnosis diagnosis = ProbeFinite::ComputeTransformWrite(
                    TransformWithScale(FloatFromBits(bits)), Vector3(1, 2, 3), Vector3(1, 1, 1), outer, inner);
                EXPECT_FALSE(diagnosis.IsOk()) << std::hex << bits;
                EXPECT_TRUE(diagnosis.m_problem == ProbeFinite::Problem::Scale || diagnosis.m_problem == ProbeFinite::Problem::ScaleTooSmall)
                    << std::hex << bits;
                EXPECT_EQ(diagnosis.m_bits, bits);
                // Nothing was written to the outputs.
                EXPECT_TRUE(outer.IsClose(Vector3(7, 7, 7)));
                EXPECT_TRUE(inner.IsClose(Vector3(8, 8, 8)));
            }
            // Just above the limit is accepted.
            Vector3 outer = Vector3::CreateZero();
            Vector3 inner = Vector3::CreateZero();
            EXPECT_TRUE(ProbeFinite::ComputeTransformWrite(TransformWithScale(1.1e-4f), Vector3(1, 1, 1), Vector3(1, 1, 1), outer, inner).IsOk());
        }

        TEST(ProbeFiniteCheckTests, ScaledExtentsReaching2Pow40AreRejectedBeforeCommit)
        {
            // Finite input and finite scale, but base * scale >= 2^40.
            const float base = FloatFromBits(0x4E800000u);  // 2^30
            const float scale = FloatFromBits(0x49800000u); // 2^20
            Vector3 scaled = Vector3(5, 5, 5);
            const ProbeFinite::Diagnosis diagnosis =
                ProbeFinite::ScaleExtents(Vector3(base, 1.0f, 1.0f), scale, ProbeFinite::Problem::InnerExtents, scaled);
            EXPECT_FALSE(diagnosis.IsOk());
            EXPECT_EQ(diagnosis.m_problem, ProbeFinite::Problem::InnerExtents);
            EXPECT_EQ(diagnosis.m_index, 0u);
            EXPECT_TRUE(scaled.IsClose(Vector3(5, 5, 5)));

            // Through the model: the extents setter keeps the previous value.
            ProbeModel probe;
            ASSERT_TRUE(probe.SetTransform(TransformWithScale(FloatFromBits(0x49800000u))));
            EXPECT_FALSE(probe.SetInner(Vector3(base, 1.0f, 1.0f)));
            EXPECT_TRUE(probe.m_inner.IsClose(Vector3::CreateZero()));
            EXPECT_TRUE(probe.SetInner(Vector3(1.0f, 1.0f, 1.0f)));
            EXPECT_TRUE(probe.m_inner.IsClose(Vector3(scale, scale, scale)));
        }

        TEST(ProbeFiniteCheckTests, ScaleZeroCollapsesTheProbeAndAValidScaleRestoresIt)
        {
            ProbeModel probe;
            ASSERT_TRUE(probe.SetTransform(TransformWithScale(2.0f)));
            ASSERT_TRUE(probe.SetOuter(Vector3(10, 10, 10)));
            ASSERT_TRUE(probe.SetInner(Vector3(4, 4, 4)));
            EXPECT_TRUE(probe.m_outer.IsClose(Vector3(20, 20, 20)));
            EXPECT_TRUE(probe.Bounds().IsOk());

            // Scale 0 at a new position: a collapse. Returns true (meshes rebind), the position and rotation are applied, the last
            // valid scale is kept, nothing becomes 0 or Inf, and the probe is disabled (skipped by Simulate and Find).
            Transform hidden = Transform::CreateTranslation(Vector3(5, 6, 7));
            hidden.SetRotation(Quaternion::CreateRotationZ(0.5f));
            hidden.SetUniformScale(0.0f);
            EXPECT_TRUE(probe.SetTransform(hidden));
            EXPECT_TRUE(probe.m_isCollapsed);
            EXPECT_TRUE(probe.m_transform.GetTranslation().IsClose(Vector3(5, 6, 7)));
            EXPECT_TRUE(probe.m_transform.GetRotation().IsClose(Quaternion::CreateRotationZ(0.5f)));
            EXPECT_EQ(probe.m_transform.GetUniformScale(), 2.0f);
            EXPECT_TRUE(probe.m_outer.IsClose(Vector3(20, 20, 20)));
            EXPECT_TRUE(ProbeFinite::IsVector3Finite(probe.m_inner));
            EXPECT_EQ(probe.Bounds().m_problem, ProbeFinite::Problem::Collapsed);

            // Extents written while collapsed apply against the kept scale and keep their base for the restore.
            EXPECT_TRUE(probe.SetInner(Vector3(3, 3, 3)));
            EXPECT_TRUE(probe.m_isCollapsed);

            // A valid scale restores it: not collapsed, extents recomputed from the bases.
            EXPECT_TRUE(probe.SetTransform(TransformWithScale(1.0f)));
            EXPECT_FALSE(probe.m_isCollapsed);
            EXPECT_TRUE(probe.m_outer.IsClose(Vector3(10, 10, 10)));
            EXPECT_TRUE(probe.m_inner.IsClose(Vector3(3, 3, 3)));
            EXPECT_TRUE(probe.Bounds().IsOk());
            EXPECT_TRUE(probe.SetTransform(TransformWithScale(3.0f)));
            EXPECT_TRUE(probe.m_outer.IsClose(Vector3(30, 30, 30)));
            EXPECT_TRUE(probe.m_inner.IsClose(Vector3(9, 9, 9)));
        }

        TEST(ProbeFiniteCheckTests, DenormalTinyAndNegativeScalesCollapseButNanInfScaleOrPoseAreRejected)
        {
            const uint32_t collapseBits[] = { 0x00000000u, 0x80000000u, 0x00000001u, 0x007FFFFFu, 0x38D1B717u /*1e-4*/, 0xBF800000u /*-1*/ };
            for (uint32_t bits : collapseBits)
            {
                ProbeModel probe;
                ASSERT_TRUE(probe.SetTransform(TransformWithScale(2.0f)));
                ASSERT_TRUE(probe.SetOuter(Vector3(1, 1, 1)));
                EXPECT_TRUE(probe.SetTransform(TransformWithScale(FloatFromBits(bits)))) << std::hex << bits;
                EXPECT_TRUE(probe.m_isCollapsed) << std::hex << bits;
                EXPECT_EQ(probe.m_transform.GetUniformScale(), 2.0f) << std::hex << bits;
                EXPECT_TRUE(probe.m_outer.IsClose(Vector3(2, 2, 2))) << std::hex << bits;
                EXPECT_EQ(probe.Bounds().m_problem, ProbeFinite::Problem::Collapsed) << std::hex << bits;
                EXPECT_TRUE(probe.SetTransform(TransformWithScale(2.0f)));
                EXPECT_FALSE(probe.m_isCollapsed);
            }

            const float nan = FloatFromBits(0x7FC00000u);
            const float inf = FloatFromBits(0x7F800000u);
            ProbeModel probe;
            ASSERT_TRUE(probe.SetTransform(Transform::CreateTranslation(Vector3(1, 2, 3))));
            const Transform before = probe.m_transform;
            // NaN/Inf scale: rejected, nothing committed, not collapsed.
            EXPECT_FALSE(probe.SetTransform(TransformWithScale(nan)));
            EXPECT_FALSE(probe.SetTransform(TransformWithScale(inf)));
            // A zero scale with a bad position or rotation is a rejection too (the pose is checked first).
            Transform badPose = Transform::CreateTranslation(Vector3(nan, 0, 0));
            badPose.SetUniformScale(0.0f);
            EXPECT_FALSE(probe.SetTransform(badPose));
            Transform badRotation = Transform::CreateIdentity();
            badRotation.SetRotation(QuaternionFromValues(inf, 0.0f, 0.0f, 1.0f));
            badRotation.SetUniformScale(0.0f);
            EXPECT_FALSE(probe.SetTransform(badRotation));
            EXPECT_FALSE(probe.m_isCollapsed);
            EXPECT_TRUE(probe.m_transform.GetTranslation().IsClose(before.GetTranslation()));
            EXPECT_TRUE(probe.Bounds().IsOk());
        }

        TEST(ProbeFiniteCheckTests, FirstTransformWithScaleZeroCollapsesAndRestores)
        {
            ProbeModel probe;
            Transform first = Transform::CreateTranslation(Vector3(4, 0, 0));
            first.SetUniformScale(0.0f);
            EXPECT_TRUE(probe.SetTransform(first));
            EXPECT_TRUE(probe.m_hasValidTransform);
            EXPECT_TRUE(probe.m_isCollapsed);
            EXPECT_EQ(probe.m_transform.GetUniformScale(), 1.0f);
            EXPECT_EQ(probe.Bounds().m_problem, ProbeFinite::Problem::Collapsed);
            ASSERT_TRUE(probe.SetOuter(Vector3(6, 6, 6)));
            EXPECT_TRUE(probe.SetTransform(TransformWithScale(0.5f)));
            EXPECT_FALSE(probe.m_isCollapsed);
            EXPECT_TRUE(probe.m_outer.IsClose(Vector3(3, 3, 3)));
            EXPECT_TRUE(probe.Bounds().IsOk());
        }

        TEST(ProbeFiniteCheckTests, ProbeAlreadyLeftWithBadStoredExtentsRecovers)
        {
            // A probe state as the first PR head could leave it: stored (scaled) extents 0 and Inf, previous scale 0. The unscaled
            // bases are intact, and the next valid transform recomputes everything from them, with no division by the old scale.
            ProbeModel probe;
            probe.m_transform = TransformWithScale(0.0f);
            probe.m_hasValidTransform = true;
            probe.m_outerBase = Vector3(10, 10, 10);
            probe.m_innerBase = Vector3(4, 4, 4);
            probe.m_outer = Vector3::CreateZero();
            const float inf = FloatFromBits(0x7F800000u);
            probe.m_inner = Vector3(inf, 1.0f, 1.0f);
            EXPECT_FALSE(ProbeFinite::DiagnoseProbeBounds(
                probe.m_hasValidTransform, false, probe.m_transform, probe.m_inner, probe.m_outer, MakeObb(Vector3::CreateZero(), Quaternion::CreateIdentity(), Vector3::CreateZero()),
                MakeObb(Vector3::CreateZero(), Quaternion::CreateIdentity(), Vector3::CreateZero())).IsOk());

            EXPECT_TRUE(probe.SetTransform(TransformWithScale(1.5f)));
            EXPECT_TRUE(probe.m_outer.IsClose(Vector3(15, 15, 15)));
            EXPECT_TRUE(probe.m_inner.IsClose(Vector3(6, 6, 6)));
        }

        TEST(ProbeFiniteCheckTests, RejectedFirstTransformKeepsProbeSkippedUntilRecovered)
        {
            // AddReflectionProbe keeps the probe when its first transform is rejected: default transform, zero extents, skipped.
            ProbeModel probe;
            const float nan = FloatFromBits(0x7FC00000u);
            EXPECT_FALSE(probe.SetTransform(Transform::CreateTranslation(Vector3(nan, 0, 0))));
            EXPECT_FALSE(probe.m_hasValidTransform);
            const Obb zeroObb = MakeObb(Vector3::CreateZero(), Quaternion::CreateIdentity(), Vector3::CreateZero());
            const ProbeFinite::Diagnosis skipped = ProbeFinite::DiagnoseProbeBounds(
                probe.m_hasValidTransform, probe.m_isCollapsed, probe.m_transform, probe.m_inner, probe.m_outer, zeroObb, zeroObb);
            EXPECT_EQ(skipped.m_problem, ProbeFinite::Problem::NoValidTransform);

            EXPECT_TRUE(probe.SetTransform(Transform::CreateTranslation(Vector3(1, 2, 3))));
            EXPECT_TRUE(ProbeFinite::DiagnoseProbeBounds(
                probe.m_hasValidTransform, probe.m_isCollapsed, probe.m_transform, probe.m_inner, probe.m_outer, zeroObb, zeroObb).IsOk());
        }

        TEST(ProbeFiniteCheckTests, DiagnosisNamesThePartAndTheRawBits)
        {
            const float nan = FloatFromBits(0x7FC00000u);
            ProbeFinite::Diagnosis diagnosis = ProbeFinite::DiagnoseTransform(Transform::CreateTranslation(Vector3(1, nan, 3)));
            EXPECT_EQ(diagnosis.m_problem, ProbeFinite::Problem::Translation);
            EXPECT_EQ(diagnosis.m_index, 1u);
            EXPECT_EQ(diagnosis.m_bits, 0x7FC00000u);

            Transform badRotation = Transform::CreateIdentity();
            badRotation.SetRotation(QuaternionFromValues(0.0f, 0.0f, FloatFromBits(0xFF800000u), 1.0f));
            diagnosis = ProbeFinite::DiagnoseTransform(badRotation);
            EXPECT_EQ(diagnosis.m_problem, ProbeFinite::Problem::Rotation);
            EXPECT_EQ(diagnosis.m_index, 2u);
            EXPECT_EQ(diagnosis.m_bits, 0xFF800000u);

            diagnosis = ProbeFinite::DiagnoseTransform(TransformWithScale(0.0f));
            EXPECT_EQ(diagnosis.m_problem, ProbeFinite::Problem::ScaleTooSmall);

            const Obb good = MakeObb(Vector3::CreateZero(), Quaternion::CreateIdentity(), Vector3(1, 1, 1));
            const Obb badObb = MakeObb(Vector3::CreateZero(), Quaternion::CreateIdentity(), Vector3(1, 1, nan));
            diagnosis = ProbeFinite::DiagnoseProbeBounds(true, false, Transform::CreateIdentity(), Vector3(1, 1, 1), Vector3(2, 2, 2), good, badObb);
            EXPECT_EQ(diagnosis.m_problem, ProbeFinite::Problem::OuterObb);
            EXPECT_EQ(diagnosis.m_index, 2u);
            EXPECT_EQ(diagnosis.m_bits, 0x7FC00000u);
        }

        // ---- deterministic ties ------------------------------------------------------------------------------------------------

        TEST(ProbeFiniteCheckTests, EqualVolumesAndNonBindableProbesOrderByKeyInEveryInputOrder)
        {
            const float nan = FloatFromBits(0x7FC00000u);
            struct Entry
            {
                Obb m_inner;
                Obb m_outer;
                uint32_t m_key;
            };
            std::vector<Entry> entries;
            for (uint32_t key = 0; key < 8; ++key)
            {
                const bool bad = (key % 4) == 3;
                const float half = (key % 2) == 0 ? 1.0f : 2.0f;
                entries.push_back({ MakeObb(Vector3::CreateZero(), Quaternion::CreateIdentity(), bad ? Vector3(nan, 1, 1) : Vector3(half, half, half)),
                                    MakeObb(Vector3::CreateZero(), Quaternion::CreateIdentity(), Vector3(4, 4, 4)), key });
            }
            auto less = [](const Entry& lhs, const Entry& rhs)
            {
                return LargerFiniteProbeVolumeFirstWithTieBreak(lhs.m_inner, lhs.m_outer, lhs.m_key, rhs.m_inner, rhs.m_outer, rhs.m_key);
            };

            std::vector<uint32_t> reference;
            std::mt19937 rng(7u);
            for (int round = 0; round < 50; ++round)
            {
                std::vector<Entry> shuffled = entries;
                std::shuffle(shuffled.begin(), shuffled.end(), rng);
                std::sort(shuffled.begin(), shuffled.end(), less);
                std::vector<uint32_t> keys;
                for (const Entry& entry : shuffled)
                {
                    keys.push_back(entry.m_key);
                }
                if (round == 0)
                {
                    reference = keys;
                }
                EXPECT_EQ(keys, reference);
            }
            // Volume 8 probes (odd keys 1, 5) first by key, then volume 1 (0, 2, 4 -> 4 is even, 6), then the bad ones (3, 7).
            const std::vector<uint32_t> expected = { 1u, 5u, 0u, 2u, 4u, 6u, 3u, 7u };
            EXPECT_EQ(reference, expected);
        }
    } // namespace ProbeFiniteTest
} // namespace UnitTest

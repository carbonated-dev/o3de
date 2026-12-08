/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#pragma once

#include <AzCore/Math/Obb.h>
#include <ReflectionProbe/ProbeFiniteCheck.h>

namespace AZ
{
    namespace Render
    {
        // ProbeFinite::IsObbFinite covers position, rotation, and half-lengths (Obb::IsFinite folds to true under -ffast-math,
        // so it isn't used). Both boxes must pass.
        // A finite outer OBB with a NaN inner volume is not bindable.
        inline bool ProbeObbsAreBindable(const Obb& innerObb, const Obb& outerObb)
        {
            return ProbeFinite::IsObbFinite(innerObb) && ProbeFinite::IsObbFinite(outerObb);
        }

        // Descending inner-volume order. Non-finite inner or outer OBBs sort last and compare
        // equal, so the comparator stays a strict weak order under -ffast-math. The product
        // runs only after both probes are bindable. Finite probes stay largest-first.
        inline bool LargerFiniteProbeVolumeFirst(
            const Obb& lhsInner, const Obb& lhsOuter, const Obb& rhsInner, const Obb& rhsOuter)
        {
            const bool lhsFinite = ProbeObbsAreBindable(lhsInner, lhsOuter);
            const bool rhsFinite = ProbeObbsAreBindable(rhsInner, rhsOuter);
            if (lhsFinite != rhsFinite)
            {
                return lhsFinite;
            }
            if (!lhsFinite)
            {
                return false;
            }

            const float lhsSize = lhsInner.GetHalfLengthX() * lhsInner.GetHalfLengthZ() * lhsInner.GetHalfLengthY();
            const float rhsSize = rhsInner.GetHalfLengthX() * rhsInner.GetHalfLengthZ() * rhsInner.GetHalfLengthY();
            return lhsSize > rhsSize;
        }

        // Same order, with ties broken by a stable per-probe key (the probe UUID). AZStd::sort is unstable, so without a key two
        // probes with the same inner volume (or two non-bindable probes) could swap places from frame to frame, which changes which
        // probe is handles.back() and the draw sort key. With the key the order is total and deterministic. TKey needs operator<.
        template<typename TKey>
        inline bool LargerFiniteProbeVolumeFirstWithTieBreak(
            const Obb& lhsInner, const Obb& lhsOuter, const TKey& lhsKey, const Obb& rhsInner, const Obb& rhsOuter, const TKey& rhsKey)
        {
            if (LargerFiniteProbeVolumeFirst(lhsInner, lhsOuter, rhsInner, rhsOuter))
            {
                return true;
            }
            if (LargerFiniteProbeVolumeFirst(rhsInner, rhsOuter, lhsInner, lhsOuter))
            {
                return false;
            }
            return lhsKey < rhsKey;
        }
    } // namespace Render
} // namespace AZ

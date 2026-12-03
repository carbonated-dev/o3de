/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */
#pragma once

#include <AzCore/std/parallel/atomic.h>

#include <cstdint>

namespace AZ::Android
{
    //! Bumped when APP_CMD_TERM_WINDOW drops the ANativeWindow. Android can hand the
    //! next resume the same address, so pointer equality is not a new window.
    inline AZStd::atomic<uint64_t>& WindowGenerationCounter()
    {
        static AZStd::atomic<uint64_t> generation{ 1 };
        return generation;
    }

    inline uint64_t GetWindowGeneration()
    {
        return WindowGenerationCounter().load(AZStd::memory_order_acquire);
    }

    inline uint64_t BumpWindowGeneration()
    {
        return WindowGenerationCounter().fetch_add(1, AZStd::memory_order_acq_rel) + 1;
    }
} // namespace AZ::Android

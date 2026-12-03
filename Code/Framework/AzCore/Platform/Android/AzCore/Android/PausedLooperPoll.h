/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */
#pragma once

namespace AZ::Android
{
    //! Values from android/looper.h. Launcher_Android.cpp static_asserts they match the NDK.
    inline constexpr int LooperPollWake = -1;
    inline constexpr int LooperPollCallback = -2;
    inline constexpr int LooperPollTimeout = -3;
    inline constexpr int LooperPollError = -4;

    //! While the activity is stopped, ALooper_pollOnce(-1) also returns for Swappy's
    //! choreographer callback. Those wakes are not lifecycle commands. Keep polling.
    //! A real command is an identifier >= 0. Errors and timeouts are not retried.
    inline constexpr bool PausedLooperShouldRepoll(int pollResult)
    {
        return pollResult == LooperPollWake || pollResult == LooperPollCallback;
    }
} // namespace AZ::Android

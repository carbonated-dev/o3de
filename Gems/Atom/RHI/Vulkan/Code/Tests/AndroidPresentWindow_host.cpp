/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

// Host-side checks for the paused looper and the present guard. No NDK and no Vulkan.
//
// g++ -std=c++17 -Wall -Wextra -Werror -Wshadow
//     -I Code/Framework/AzCore/Platform/Android
//     -I Gems/Atom/RHI/Vulkan/Code/Source
//     Gems/Atom/RHI/Vulkan/Code/Tests/AndroidPresentWindow_host.cpp
//     -o /tmp/android_present_window_host

#include <AzCore/Android/PausedLooperPoll.h>
#include <RHI/AndroidPresentGuard.h>

#include <cstdio>
#include <cstdlib>

namespace
{
    int g_failures = 0;

    void Expect(bool condition, const char* message)
    {
        if (!condition)
        {
            std::fprintf(stderr, "FAIL: %s\n", message);
            ++g_failures;
        }
    }
}

int main()
{
    using AZ::Android::LooperPollCallback;
    using AZ::Android::LooperPollError;
    using AZ::Android::LooperPollTimeout;
    using AZ::Android::LooperPollWake;
    using AZ::Android::PausedLooperShouldRepoll;
    using AZ::Vulkan::AndroidPresentShouldDefer;

    Expect(LooperPollWake == -1, "wake is -1");
    Expect(LooperPollCallback == -2, "callback is -2");
    Expect(PausedLooperShouldRepoll(LooperPollWake), "WAKE keeps the paused poll parked");
    Expect(PausedLooperShouldRepoll(LooperPollCallback), "CALLBACK keeps the paused poll parked");
    Expect(!PausedLooperShouldRepoll(LooperPollTimeout), "TIMEOUT is not retried");
    Expect(!PausedLooperShouldRepoll(LooperPollError), "ERROR is not retried");
    Expect(!PausedLooperShouldRepoll(0), "identifier 0 is a real event");
    Expect(!PausedLooperShouldRepoll(1), "identifier 1 is a real event");
    Expect(!PausedLooperShouldRepoll(4), "a positive fd identifier is a real event");

    Expect(!AndroidPresentShouldDefer(true, true), "swapchain and window present");
    Expect(AndroidPresentShouldDefer(false, true), "null swapchain defers");
    Expect(AndroidPresentShouldDefer(true, false), "null window defers");
    Expect(AndroidPresentShouldDefer(false, false), "both missing defers");

    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }

    std::printf("ALL PASS PausedLooperShouldRepoll AndroidPresentShouldDefer\n");
    return EXIT_SUCCESS;
}

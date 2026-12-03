/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */
#pragma once

namespace AZ::Vulkan
{
    //! Skip acquire and present when the swapchain or the ANativeWindow is already gone.
    inline constexpr bool AndroidPresentShouldDefer(bool hasNativeSwapChain, bool hasNativeWindow)
    {
        return !hasNativeSwapChain || !hasNativeWindow;
    }
} // namespace AZ::Vulkan

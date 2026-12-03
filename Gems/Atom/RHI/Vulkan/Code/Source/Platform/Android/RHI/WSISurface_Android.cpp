/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */
#include <Atom/RHI.Reflect/Vulkan/Conversion.h>
#include <RHI/Instance.h>
#include <RHI/WSISurface.h>

#include <android/native_window.h>
#include <Atom/RHI.Reflect/VkAllocator.h>
#if defined(CARBONATED)
#include <AzCore/Android/AndroidEnv.h>
#include <AzCore/Android/AndroidWindowGeneration.h>
#endif

namespace AZ
{
    namespace Vulkan
    {
        RHI::ResultCode WSISurface::BuildNativeSurface()
        {
            Instance& instance = Instance::GetInstance();

            ANativeWindow* pWindow = reinterpret_cast<ANativeWindow*>(m_descriptor.m_windowHandle.GetIndex());
#if defined(CARBONATED)
            // The RHI window handle is the bus id from the first ANativeWindow*.
            // APP_CMD_INIT_WINDOW stores the live one on AndroidEnv.
            uint64_t windowGeneration = 0;
            if (m_requestedNativeWindow != nullptr)
            {
                pWindow = static_cast<ANativeWindow*>(m_requestedNativeWindow);
                windowGeneration = m_requestedWindowGeneration;
            }
            else if (AZ::Android::AndroidEnv* pEnv = AZ::Android::AndroidEnv::Get())
            {
                if (ANativeWindow* pCurrent = pEnv->GetWindow())
                {
                    pWindow = pCurrent;
                    windowGeneration = AZ::Android::GetWindowGeneration();
                }
            }
            if (pWindow == nullptr)
            {
                return RHI::ResultCode::InvalidArgument;
            }
            m_boundNativeWindow = pWindow;
            m_boundWindowGeneration = windowGeneration;
#endif

            VkAndroidSurfaceCreateInfoKHR createInfo{};
            createInfo.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
            createInfo.pNext = nullptr;
            createInfo.flags = 0;
            createInfo.window = pWindow;
            const VkResult result = instance.GetContext().CreateAndroidSurfaceKHR(instance.GetNativeInstance(), &createInfo, VkSystemAllocator::Get(), &m_nativeSurface);
            AssertSuccess(result);

            return ConvertResult(result);
        }

#if defined(CARBONATED)
        RHI::ResultCode WSISurface::RebuildForWindow(void* pNativeWindow, uint64_t windowGeneration, bool forceRebuild)
        {
            if (pNativeWindow == nullptr)
            {
                return RHI::ResultCode::InvalidArgument;
            }
            // Android can reuse an ANativeWindow* after TERM_WINDOW. The generation
            // is bumped there, so a same pointer still rebuilds. SURFACE_LOST forces
            // a rebuild even when the generation did not move.
            if (!forceRebuild && m_nativeSurface != VK_NULL_HANDLE && m_boundWindowGeneration == windowGeneration)
            {
                return RHI::ResultCode::Success;
            }

            if (m_nativeSurface != VK_NULL_HANDLE)
            {
                Instance& instance = Instance::GetInstance();
                instance.GetContext().DestroySurfaceKHR(instance.GetNativeInstance(), m_nativeSurface, VkSystemAllocator::Get());
                m_nativeSurface = VK_NULL_HANDLE;
            }

            m_requestedNativeWindow = pNativeWindow;
            m_requestedWindowGeneration = windowGeneration;
            const RHI::ResultCode result = BuildNativeSurface();
            m_requestedNativeWindow = nullptr;
            m_requestedWindowGeneration = 0;
            return result;
        }
#endif
    }
}

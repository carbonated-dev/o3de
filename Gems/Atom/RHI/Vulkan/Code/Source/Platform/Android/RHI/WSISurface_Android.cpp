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
            // The RHI window handle is the bus id and can still be the ANativeWindow* from
            // the previous resume. The live window is whichever APP_CMD_INIT_WINDOW last stored.
            if (m_requestedNativeWindow != nullptr)
            {
                pWindow = static_cast<ANativeWindow*>(m_requestedNativeWindow);
            }
            else if (AZ::Android::AndroidEnv* pEnv = AZ::Android::AndroidEnv::Get())
            {
                if (ANativeWindow* pCurrent = pEnv->GetWindow())
                {
                    pWindow = pCurrent;
                }
            }
            if (pWindow == nullptr)
            {
                return RHI::ResultCode::InvalidArgument;
            }
            m_boundNativeWindow = pWindow;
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
        RHI::ResultCode WSISurface::RebuildForWindow(void* pNativeWindow)
        {
            if (pNativeWindow == nullptr)
            {
                return RHI::ResultCode::InvalidArgument;
            }
            if (m_nativeSurface != VK_NULL_HANDLE && m_boundNativeWindow == pNativeWindow)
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
            const RHI::ResultCode result = BuildNativeSurface();
            m_requestedNativeWindow = nullptr;
            return result;
        }
#endif
    }
}

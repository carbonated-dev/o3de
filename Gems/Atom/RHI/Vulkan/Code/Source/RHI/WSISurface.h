/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */
#pragma once

#include <Atom_RHI_Vulkan_Platform.h>
#include <Atom/RHI/Object.h>
#include <cstdint>
#include <Atom/RHI.Reflect/SwapChainDescriptor.h>
#include <RHI/WindowSurfaceBus.h>

namespace AZ
{
    namespace Vulkan
    {
        class Instance;

        class WSISurface 
            : public RHI::Object
            , public WindowSurfaceRequestsBus::Handler
        {
            using Base = RHI::Object;

        public:
            AZ_CLASS_ALLOCATOR(WSISurface, AZ::SystemAllocator);
            AZ_RTTI(WSISurface, "BFA18BB9-5BDA-46E7-AAAA-CEC9F965F1B8", Base);

            struct Descriptor
            {
                RHI::WindowHandle m_windowHandle;
            };

            static RHI::Ptr<WSISurface> Create();
            virtual RHI::ResultCode Init(const Descriptor& descriptor);
            ~WSISurface();

            // WindowSurfaceRequestsBus::Handler overrides...
            VkSurfaceKHR GetNativeSurface() const override;

            //! Native window the current VkSurfaceKHR was created with. Null before the first create.
            //! Android stores an ANativeWindow* here. Other platforms leave it null.
            void* GetBoundNativeWindow() const { return m_boundNativeWindow; }

            //! Generation of the ANativeWindow this surface was created for. 0 off Android.
            uint64_t GetBoundWindowGeneration() const { return m_boundWindowGeneration; }

            //! Destroy VkSurfaceKHR and create another for pNativeWindow.
            //! The WindowSurfaceRequestsBus id stays the original window handle.
            //! Implemented on Android. Other platforms do not call it.
            //! A matching generation is not enough when forceRebuild is set (VK_ERROR_SURFACE_LOST_KHR).
            RHI::ResultCode RebuildForWindow(void* pNativeWindow, uint64_t windowGeneration, bool forceRebuild);

        protected:
            WSISurface() = default;

            RHI::ResultCode BuildNativeSurface();

            Descriptor m_descriptor;
            VkSurfaceKHR m_nativeSurface = VK_NULL_HANDLE;
            void* m_boundNativeWindow = nullptr;
            void* m_requestedNativeWindow = nullptr;
            uint64_t m_boundWindowGeneration = 0;
            uint64_t m_requestedWindowGeneration = 0;
        };
    }
}

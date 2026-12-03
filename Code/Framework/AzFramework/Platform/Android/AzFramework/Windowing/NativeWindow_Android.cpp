/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include <AzFramework/Components/NativeUISystemComponent.h>
#include <AzFramework/Windowing/NativeWindow.h>
#include <AzCore/Android/Utils.h>
#include <android/native_window.h>
#if defined(CARBONATED)
#include <AzCore/Android/AndroidEnv.h>
#include <AzFramework/API/ApplicationAPI_Platform.h>
#endif

namespace AzFramework
{
    class NativeWindowImpl_Android final
        : public NativeWindow::Implementation
    {
    public:
        AZ_CLASS_ALLOCATOR(NativeWindowImpl_Android, AZ::SystemAllocator);
#if defined(CARBONATED)
        NativeWindowImpl_Android();
        ~NativeWindowImpl_Android() override;
#else
        NativeWindowImpl_Android() = default;
        ~NativeWindowImpl_Android() override = default;
#endif

        // NativeWindow::Implementation overrides...
        void InitWindowInternal(const AZStd::string& title,
                        const WindowGeometry& geometry,
                        const WindowStyleMasks& styleMasks) override;
        NativeWindowHandle GetWindowHandle() const override;
        uint32_t GetDisplayRefreshRate() const override;
        void SetRenderResolution(WindowSize resolution) override;

#if defined(CARBONATED)
        void AdoptNativeWindow(ANativeWindow* pWindow);
#endif

    private:
        ANativeWindow* m_nativeWindow = nullptr;
#if defined(CARBONATED)
        //! WindowRequestBus id. The ANativeWindow* this object was created with.
        //! Later APP_CMD_INIT_WINDOW values are stored in m_nativeWindow only, so
        //! buses that already connected with this id do not move.
        NativeWindowHandle m_windowId = nullptr;
#endif
    };

#if defined(CARBONATED)
    NativeWindowImpl_Android*& CurrentNativeWindowImpl()
    {
        static NativeWindowImpl_Android* s_impl = nullptr;
        return s_impl;
    }

    //! Outlives the NativeWindow. Disconnecting the window impl from this bus inside
    //! APP_CMD_TERM_WINDOW would unlink a handler while that bus is being enumerated,
    //! because Bootstrap destroys the NativeWindow from OnWindowDestroy.
    class AndroidNativeWindowTracker final
        : public AndroidLifecycleEvents::Bus::Handler
    {
    public:
        AZ_CLASS_ALLOCATOR(AndroidNativeWindowTracker, AZ::SystemAllocator);

        AndroidNativeWindowTracker()
        {
            BusConnect();
        }

        ~AndroidNativeWindowTracker() override
        {
            BusDisconnect();
        }

        void OnWindowInit() override
        {
            NativeWindowImpl_Android* pImpl = CurrentNativeWindowImpl();
            if (pImpl == nullptr)
            {
                return;
            }
            AZ::Android::AndroidEnv* pEnv = AZ::Android::AndroidEnv::Get();
            pImpl->AdoptNativeWindow(pEnv != nullptr ? pEnv->GetWindow() : nullptr);
        }
    };

    void EnsureAndroidNativeWindowTracker()
    {
        // Intentionally leaked. Destroying it from a function-static destructor runs during
        // process teardown, after the EBus context is gone.
        static AndroidNativeWindowTracker* s_tracker = aznew AndroidNativeWindowTracker();
        (void)s_tracker;
    }

    NativeWindowImpl_Android::NativeWindowImpl_Android()
    {
        CurrentNativeWindowImpl() = this;
        EnsureAndroidNativeWindowTracker();
    }

    NativeWindowImpl_Android::~NativeWindowImpl_Android()
    {
        if (CurrentNativeWindowImpl() == this)
        {
            CurrentNativeWindowImpl() = nullptr;
        }
    }
#endif

    void NativeWindowImpl_Android::InitWindowInternal(
        [[maybe_unused]] const AZStd::string& title,
        const WindowGeometry& geometry,
        [[maybe_unused]]const WindowStyleMasks& styleMasks)
    {
        m_nativeWindow = AZ::Android::Utils::GetWindow();

        int windowWidth = 0;
        int windowHeight = 0;
        // Window size is determinate by the OS. We cannot set it like in other systems.
        if (AZ::Android::Utils::GetWindowSize(windowWidth, windowHeight))
        {
            // Use the size returned by the OS (most likely the fullscreen size).
            m_width = static_cast<uint32_t>(windowWidth);
            m_height = static_cast<uint32_t>(windowHeight);
        }
        else
        {
            AZ_Error("NativeWindow", false, "Failed to get native window size");
            m_width = geometry.m_width;
            m_height = geometry.m_height;
        }

        if (m_nativeWindow)
        {
            // Set the resolution to the same size of the window.
            ANativeWindow_setBuffersGeometry(m_nativeWindow, m_width, m_height, ANativeWindow_getFormat(m_nativeWindow));
        }
#if defined(CARBONATED)
        if (m_windowId == nullptr)
        {
            m_windowId = reinterpret_cast<NativeWindowHandle>(m_nativeWindow);
        }
#endif
    }

    NativeWindowHandle NativeWindowImpl_Android::GetWindowHandle() const
    {
#if defined(CARBONATED)
        return m_windowId;
#else
        return reinterpret_cast<NativeWindowHandle>(m_nativeWindow);
#endif
    }

#if defined(CARBONATED)
    void NativeWindowImpl_Android::AdoptNativeWindow(ANativeWindow* pWindow)
    {
        if (pWindow == nullptr || pWindow == m_nativeWindow)
        {
            return;
        }

        m_nativeWindow = pWindow;
        const int32_t width = ANativeWindow_getWidth(pWindow);
        const int32_t height = ANativeWindow_getHeight(pWindow);
        if (width > 0 && height > 0)
        {
            m_width = static_cast<uint32_t>(width);
            m_height = static_cast<uint32_t>(height);
        }
        // InitWindowInternal has not filled the size yet when this runs from the
        // first APP_CMD_INIT_WINDOW. That path sets the buffer geometry itself.
        if (m_width > 0 && m_height > 0)
        {
            ANativeWindow_setBuffersGeometry(
                pWindow, static_cast<int32_t>(m_width), static_cast<int32_t>(m_height), ANativeWindow_getFormat(pWindow));
        }
    }
#endif

    uint32_t NativeWindowImpl_Android::GetDisplayRefreshRate() const
    {
        // [GFX TODO][GHI - 2678]
        // Using 60 for now until proper support is added
        return 60;
    }

    void NativeWindowImpl_Android::SetRenderResolution(WindowSize resolution)
    {
        WindowSize newResolution = resolution;
        if (m_nativeWindow)
        {
            // Fit the aspect ratio of the resolution so it matches the aspect ratio of the window
            // so when the window image is scaled by the OS compositor, it doesn't look stretched in any direction.
            float aspectRatio = static_cast<float>(m_width) / m_height;
            if (aspectRatio > 1.0f)
            {
                newResolution.m_width = AZStd::max(resolution.m_width, resolution.m_height);
                newResolution.m_height = newResolution.m_width / aspectRatio;
            }
            else
            {
                newResolution.m_height = AZStd::max(resolution.m_width, resolution.m_height);
                newResolution.m_width = newResolution.m_height * aspectRatio;
            }
            ANativeWindow_setBuffersGeometry(
                m_nativeWindow, newResolution.m_width, newResolution.m_height, ANativeWindow_getFormat(m_nativeWindow));
        }
        NativeWindow::Implementation::SetRenderResolution(newResolution);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////
    class AndroidNativeWindowFactory 
        : public NativeWindow::ImplementationFactory
    {
    public:
        AZStd::unique_ptr<NativeWindow::Implementation> Create() override
        {
            return AZStd::make_unique<NativeWindowImpl_Android>();
        }
    };

    ////////////////////////////////////////////////////////////////////////////////////////////////
    void NativeUISystemComponent::InitializeNativeWindowImplementationFactory()
    {
        m_nativeWindowImplFactory = AZStd::make_unique<AndroidNativeWindowFactory>();
        AZ::Interface<NativeWindow::ImplementationFactory>::Register(m_nativeWindowImplFactory.get());
    }
} // namespace AzFramework

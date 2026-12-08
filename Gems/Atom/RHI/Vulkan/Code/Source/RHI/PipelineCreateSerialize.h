/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */
#pragma once

#include <cstdint>

namespace AZ::Vulkan
{
    //! PCI vendor id for ARM (Mali). Matches RHI::VendorId::ARM.
    inline constexpr uint32_t ArmVendorId = 0x13B5;

    //! Mali's compiler (cmpbe deserialize_mbs2) is not thread-safe across vkCreate*Pipelines.
    //! Adreno (Qualcomm 0x5143) and every other vendor stay parallel.
    inline constexpr bool PipelineCreateRequiresSerialization(uint32_t vendorId)
    {
        return vendorId == ArmVendorId;
    }
} // namespace AZ::Vulkan

#if !defined(O3DE_PIPELINE_CREATE_SERIALIZE_LOGIC_ONLY)

#include <Atom/RHI.Reflect/PhysicalDeviceDescriptor.h>
#include <AzCore/Debug/Trace.h>
#include <AzCore/std/chrono/chrono.h>
#include <AzCore/std/parallel/mutex.h>

namespace AZ::Vulkan
{
    static_assert(
        static_cast<uint32_t>(RHI::VendorId::ARM) == ArmVendorId,
        "ArmVendorId must match RHI::VendorId::ARM");

    //! Holds a process-wide mutex around one Mali compiler entry.
    //! Construction is a vendor compare on every other GPU, and does not lock.
    //! On ARM it records wait and hold time and prints one line per burst.
    class PipelineCreateSerializeScope
    {
    public:
        explicit PipelineCreateSerializeScope(RHI::VendorId vendorId)
            : m_locked(PipelineCreateRequiresSerialization(static_cast<uint32_t>(vendorId)))
        {
            if (m_locked)
            {
                const AZStd::chrono::steady_clock::time_point waitStart = AZStd::chrono::steady_clock::now();
                GetMutex().lock();
                const AZStd::chrono::steady_clock::time_point acquired = AZStd::chrono::steady_clock::now();
                m_acquired = acquired;
                NoteWait(acquired - waitStart, acquired);
            }
        }

        ~PipelineCreateSerializeScope()
        {
            if (m_locked)
            {
                const AZStd::chrono::steady_clock::time_point released = AZStd::chrono::steady_clock::now();
                NoteHold(released - m_acquired, released);
                GetMutex().unlock();
            }
        }

        PipelineCreateSerializeScope(const PipelineCreateSerializeScope&) = delete;
        PipelineCreateSerializeScope& operator=(const PipelineCreateSerializeScope&) = delete;
        PipelineCreateSerializeScope(PipelineCreateSerializeScope&&) = delete;
        PipelineCreateSerializeScope& operator=(PipelineCreateSerializeScope&&) = delete;

    private:
        using Clock = AZStd::chrono::steady_clock;

        struct Stats
        {
            uint64_t m_count = 0;
            uint64_t m_totalHoldNs = 0;
            uint64_t m_maxHoldNs = 0;
            uint64_t m_maxWaitNs = 0;
            Clock::time_point m_lastRelease{};
            bool m_hasRelease = false;
        };

        static AZStd::mutex& GetMutex()
        {
            static AZStd::mutex mutex;
            return mutex;
        }

        static Stats& GetStats()
        {
            static Stats stats;
            return stats;
        }

        static uint64_t ToNs(Clock::duration duration)
        {
            return static_cast<uint64_t>(AZStd::chrono::duration_cast<AZStd::chrono::nanoseconds>(duration).count());
        }

        static void LogAndReset(Stats& stats)
        {
            AZ_Printf(
                "Vulkan",
                "Mali pipeline serialize burst: count=%llu totalHoldMs=%.2f maxHoldMs=%.2f maxWaitMs=%.2f\n",
                static_cast<unsigned long long>(stats.m_count),
                static_cast<double>(stats.m_totalHoldNs) / 1.0e6,
                static_cast<double>(stats.m_maxHoldNs) / 1.0e6,
                static_cast<double>(stats.m_maxWaitNs) / 1.0e6);
            stats = {};
        }

        static void NoteWait(Clock::duration wait, Clock::time_point now)
        {
            Stats& stats = GetStats();
            if (stats.m_hasRelease && stats.m_count > 0 && now - stats.m_lastRelease >= AZStd::chrono::seconds(1))
            {
                LogAndReset(stats);
            }
            const uint64_t waitNs = ToNs(wait);
            if (waitNs > stats.m_maxWaitNs)
            {
                stats.m_maxWaitNs = waitNs;
            }
        }

        static void NoteHold(Clock::duration hold, Clock::time_point now)
        {
            Stats& stats = GetStats();
            const uint64_t holdNs = ToNs(hold);
            stats.m_totalHoldNs += holdNs;
            if (holdNs > stats.m_maxHoldNs)
            {
                stats.m_maxHoldNs = holdNs;
            }
            ++stats.m_count;
            stats.m_lastRelease = now;
            stats.m_hasRelease = true;
            // A long first load may not go idle. Print every 32 serialized calls as well.
            if (stats.m_count >= 32)
            {
                LogAndReset(stats);
            }
        }

        bool m_locked = false;
        Clock::time_point m_acquired{};
    };
} // namespace AZ::Vulkan

#endif // !O3DE_PIPELINE_CREATE_SERIALIZE_LOGIC_ONLY

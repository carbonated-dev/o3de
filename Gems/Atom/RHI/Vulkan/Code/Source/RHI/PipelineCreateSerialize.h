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
#include <AzCore/std/parallel/mutex.h>

namespace AZ::Vulkan
{
    static_assert(
        static_cast<uint32_t>(RHI::VendorId::ARM) == ArmVendorId,
        "ArmVendorId must match RHI::VendorId::ARM");

    //! Holds a process-wide mutex around one vkCreate*Pipelines call on ARM Mali.
    //! Construction is a vendor compare on every other GPU, and does not lock.
    class PipelineCreateSerializeScope
    {
    public:
        explicit PipelineCreateSerializeScope(RHI::VendorId vendorId)
            : m_locked(PipelineCreateRequiresSerialization(static_cast<uint32_t>(vendorId)))
        {
            if (m_locked)
            {
                GetMutex().lock();
            }
        }

        ~PipelineCreateSerializeScope()
        {
            if (m_locked)
            {
                GetMutex().unlock();
            }
        }

        PipelineCreateSerializeScope(const PipelineCreateSerializeScope&) = delete;
        PipelineCreateSerializeScope& operator=(const PipelineCreateSerializeScope&) = delete;
        PipelineCreateSerializeScope(PipelineCreateSerializeScope&&) = delete;
        PipelineCreateSerializeScope& operator=(PipelineCreateSerializeScope&&) = delete;

    private:
        static AZStd::mutex& GetMutex()
        {
            static AZStd::mutex mutex;
            return mutex;
        }

        bool m_locked = false;
    };
} // namespace AZ::Vulkan

#endif // !O3DE_PIPELINE_CREATE_SERIALIZE_LOGIC_ONLY

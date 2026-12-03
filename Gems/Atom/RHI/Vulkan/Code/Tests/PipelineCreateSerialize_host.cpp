/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

// Host-side check for the ARM vendor gate. No Vulkan driver and no AzCore.
//
// g++ -std=c++17 -Wall -Wextra -Werror -Wshadow -I Gems/Atom/RHI/Vulkan/Code/Source
//     Gems/Atom/RHI/Vulkan/Code/Tests/PipelineCreateSerialize_host.cpp -o /tmp/pipeline_create_serialize_host

#define O3DE_PIPELINE_CREATE_SERIALIZE_LOGIC_ONLY
#include <RHI/PipelineCreateSerialize.h>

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
    using AZ::Vulkan::ArmVendorId;
    using AZ::Vulkan::PipelineCreateRequiresSerialization;

    Expect(ArmVendorId == 0x13B5u, "ARM vendor id is 0x13B5");
    Expect(PipelineCreateRequiresSerialization(0x13B5u), "Mali (ARM) serializes");
    Expect(!PipelineCreateRequiresSerialization(0x5143u), "Adreno (Qualcomm) stays parallel");
    Expect(!PipelineCreateRequiresSerialization(0x8086u), "Intel stays parallel");
    Expect(!PipelineCreateRequiresSerialization(0x10DEu), "NVIDIA stays parallel");
    Expect(!PipelineCreateRequiresSerialization(0x1002u), "AMD stays parallel");
    Expect(!PipelineCreateRequiresSerialization(0u), "unknown vendor stays parallel");

    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }

    std::printf("ALL PASS PipelineCreateRequiresSerialization\n");
    return EXIT_SUCCESS;
}

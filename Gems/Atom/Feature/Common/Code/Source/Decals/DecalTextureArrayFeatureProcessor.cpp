/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include <Decals/DecalTextureArrayFeatureProcessor.h>
#include <Atom/Feature/CoreLights/LightCommon.h>
#include <Atom/Feature/Mesh/MeshCommon.h>
#include <Atom/Feature/Mesh/MeshFeatureProcessor.h>
#include <Atom/RHI/Factory.h>
#include <Atom/RPI.Public/Image/ImageSystemInterface.h>
#include <Atom/RPI.Public/RPISystemInterface.h>
#include <Atom/RPI.Public/Material/Material.h>
#include <Atom/RPI.Public/RenderPipeline.h>
#include <Atom/RPI.Public/Scene.h>
#include <Atom/RPI.Public/View.h>
#include <Atom/RPI.Reflect/Asset/AssetUtils.h>
#include <Atom/RPI.Reflect/Image/StreamingImageAssetHandler.h>
#include <AtomCore/Instance/InstanceDatabase.h>
#include <AzCore/Math/Frustum.h>
#include <AzCore/Math/Quaternion.h>
#include <AzCore/Math/ShapeIntersection.h>
#include <AzCore/std/containers/span.h>
#include <numeric>
#if defined(CARBONATED)
#include <Decals/DecalDataValidation.h>
#endif

//! If modified, ensure that r_maxVisibleDecals is equal to or lower than ENABLE_DECALS_CAP which is the limit set by the shader on GPU.
AZ_CVAR(int, r_maxVisibleDecals, -1, nullptr, AZ::ConsoleFunctorFlags::DontReplicate, "Maximum number of visible decals to use when culling is not available. -1 means no limit");

#if defined(CARBONATED)
AZ_CVAR(bool, r_logDecals, false, nullptr, AZ::ConsoleFunctorFlags::DontReplicate, "Print out logs when decals are added to the o3de decal list or removed from this list");
#endif

namespace AZ
{
    namespace Render
    {
        namespace
        {
#if defined(CARBONATED)
            //! Rate limit for the decal logs: log the first occurrence, then every 600th, so a bad decal that persists for many
            //! frames can't flood the log, and a long-lived one still shows up again.
            constexpr uint64_t DecalLogEveryNth = 600;

            static bool ShouldLogOccurrence(uint64_t occurrence)
            {
                return occurrence == 1 || (occurrence % DecalLogEveryNth) == 0;
            }

            //! Logs what CullDecals dropped. AZ_Printf stays in Release, unlike AZ_Warning/AZ_Assert.
            static void LogCullSkip(
                const DecalValidation::CollectResult& collectResult,
                const DecalData* pDecals,
                size_t decalCount,
                const float* pViewPosition,
                uint64_t occurrence)
            {
                const char* viewNote = collectResult.m_viewPositionUsable
                    ? ""
                    : " The view position is non-finite or out of range, so the usable decals were kept in index order.";
                if (pDecals != nullptr && collectResult.m_firstBadIndex < decalCount)
                {
                    const DecalData& firstBad = pDecals[collectResult.m_firstBadIndex];
                    AZ_Printf(
                        "DecalTextureArrayFeatureProcessor",
                        "CullDecals skipped %u of %zu decals with a non-finite or out-of-range (|x| >= 2^62) position, half size or "
                        "orientation (occurrence %llu, logging the first and every %lluth). First bad index %u: position (%g, %g, %g) "
                        "bits (0x%08x, 0x%08x, 0x%08x), half size (%g, %g, %g) bits (0x%08x, 0x%08x, 0x%08x), quaternion (%g, %g, %g, %g) "
                        "bits (0x%08x, 0x%08x, 0x%08x, 0x%08x); view position (%g, %g, %g).%s",
                        collectResult.m_skippedCount,
                        decalCount,
                        static_cast<unsigned long long>(occurrence),
                        static_cast<unsigned long long>(DecalLogEveryNth),
                        collectResult.m_firstBadIndex,
                        static_cast<double>(firstBad.m_position[0]),
                        static_cast<double>(firstBad.m_position[1]),
                        static_cast<double>(firstBad.m_position[2]),
                        DecalValidation::LoadFloatBitsOpaque(&firstBad.m_position[0]),
                        DecalValidation::LoadFloatBitsOpaque(&firstBad.m_position[1]),
                        DecalValidation::LoadFloatBitsOpaque(&firstBad.m_position[2]),
                        static_cast<double>(firstBad.m_halfSize[0]),
                        static_cast<double>(firstBad.m_halfSize[1]),
                        static_cast<double>(firstBad.m_halfSize[2]),
                        DecalValidation::LoadFloatBitsOpaque(&firstBad.m_halfSize[0]),
                        DecalValidation::LoadFloatBitsOpaque(&firstBad.m_halfSize[1]),
                        DecalValidation::LoadFloatBitsOpaque(&firstBad.m_halfSize[2]),
                        static_cast<double>(firstBad.m_quaternion[0]),
                        static_cast<double>(firstBad.m_quaternion[1]),
                        static_cast<double>(firstBad.m_quaternion[2]),
                        static_cast<double>(firstBad.m_quaternion[3]),
                        DecalValidation::LoadFloatBitsOpaque(&firstBad.m_quaternion[0]),
                        DecalValidation::LoadFloatBitsOpaque(&firstBad.m_quaternion[1]),
                        DecalValidation::LoadFloatBitsOpaque(&firstBad.m_quaternion[2]),
                        DecalValidation::LoadFloatBitsOpaque(&firstBad.m_quaternion[3]),
                        static_cast<double>(pViewPosition[0]),
                        static_cast<double>(pViewPosition[1]),
                        static_cast<double>(pViewPosition[2]),
                        viewNote);
                }
                else
                {
                    AZ_Printf(
                        "DecalTextureArrayFeatureProcessor",
                        "CullDecals: view position (%g, %g, %g) is unusable for %zu decals (occurrence %llu, logging the first and every "
                        "%lluth).%s",
                        static_cast<double>(pViewPosition[0]),
                        static_cast<double>(pViewPosition[1]),
                        static_cast<double>(pViewPosition[2]),
                        decalCount,
                        static_cast<unsigned long long>(occurrence),
                        static_cast<unsigned long long>(DecalLogEveryNth),
                        viewNote);
                }
#if defined(AZ_DEBUG_BUILD)
                // Dev-only: stop once in a debugger on the first bad frame. Release and profile builds rely on the log above.
                AZ_Assert(occurrence != 1, "CullDecals dropped decals with invalid data. See the DecalTextureArrayFeatureProcessor log.");
#endif
            }
#endif

            static AZ::RHI::Size GetTextureSizeFromMaterialAsset(AZ::RPI::MaterialAsset* materialAsset)
            {
                for (const auto& elem : materialAsset->GetPropertyValues())
                {
                    if (elem.Is<Data::Asset<RPI::ImageAsset>>())
                    {
                        const auto& imageBinding = elem.GetValue<Data::Asset<RPI::ImageAsset>>();
                        if (imageBinding && imageBinding.IsReady())
                        {
                            return imageBinding->GetImageDescriptor().m_size;
                        }
                    }
                }

                AZ_Error(
                    "DecalTextureFeatureProcessor",
                    false,
                    "GetSizeFromMaterial() unable to load image in material ID '%s'",
                    materialAsset->GetId().ToString<AZStd::string>().c_str()
                );

                return {};
            }

            static AZ::Data::Asset<AZ::RPI::MaterialAsset> QueueMaterialAssetLoad(const AZ::Data::AssetId material)
            {
                auto asset = AZ::Data::AssetManager::Instance().GetAsset<AZ::RPI::MaterialAsset>(material, AZ::Data::AssetLoadBehavior::QueueLoad);
                return asset;
            }
        }

        void DecalTextureArrayFeatureProcessor::Reflect(ReflectContext* context)
        {
            if (auto* serializeContext = azrtti_cast<SerializeContext*>(context))
            {
                serializeContext
                    ->Class<DecalTextureArrayFeatureProcessor, RPI::FeatureProcessor>()
                    ->Version(0);
            }
        }

        void DecalTextureArrayFeatureProcessor::Activate()
        {
            GpuBufferHandler::Descriptor desc;
            desc.m_bufferName = "DecalBuffer";
            desc.m_bufferSrgName = "m_decals";
            desc.m_elementCountSrgName = "m_decalCount";
            desc.m_elementSize = sizeof(DecalData);
            desc.m_srgLayout = RPI::RPISystemInterface::Get()->GetViewSrgLayout().get();

            m_decalBufferHandler = GpuBufferHandler(desc);

            CacheShaderIndices();

            EnableSceneNotification();
        }

        void DecalTextureArrayFeatureProcessor::Deactivate()
        {
            DisableSceneNotification();
            AZ::Data::AssetBus::MultiHandler::BusDisconnect();

#if defined(CARBONATED)
            // CullDecals reads m_decalData under the shared lock, so clearing it (and the buffers) takes the write lock.
            AZStd::unique_lock<AZStd::shared_mutex> writeLock(m_decalDataMutex);
#endif
            m_decalData.Clear();
            m_decalBufferHandler.Release();
            for (auto& handler : m_visibleDecalBufferHandlers)
            {
                handler.Release();
            }
            m_visibleDecalBufferHandlers.clear();
        }

#if defined(CARBONATED)
        DecalTextureArrayFeatureProcessor::DecalHandle DecalTextureArrayFeatureProcessor::AcquireDecalInternal()
        {
            // NO LOCK HERE. This is only called by functions that already hold a lock.
            const uint16_t id = m_decalData.GetFreeSlotIndex();

            if (id == IndexedDataVector<DecalData>::NoFreeSlot)
            {
                return DecalHandle(DecalHandle::NullIndex);
            }
            else
            {
                m_deviceBufferNeedsUpdate = true;
                DecalData& decalData = m_decalData.GetData<0>(id);
                decalData.m_textureArrayIndex = DecalData::UnusedIndex;
                return DecalHandle(id);
            }
        }
#endif

        DecalTextureArrayFeatureProcessor::DecalHandle DecalTextureArrayFeatureProcessor::AcquireDecal()
        {
#if defined(CARBONATED)
            AZStd::unique_lock<AZStd::shared_mutex> writeLock(m_decalDataMutex);
            // we are already locked so call the internal version that doesn't lock again to avoid deadlock.
            return AcquireDecalInternal();
#else

            const uint16_t id = m_decalData.GetFreeSlotIndex();

            if (id == IndexedDataVector<DecalData>::NoFreeSlot)
            {
                return DecalHandle(DecalHandle::NullIndex);
            }
            else
            {
                m_deviceBufferNeedsUpdate = true;
                DecalData& decalData = m_decalData.GetData<0>(id);
                decalData.m_textureArrayIndex = DecalData::UnusedIndex;
                return DecalHandle(id);
            }
#endif
        }

        bool DecalTextureArrayFeatureProcessor::ReleaseDecal(const DecalHandle decal)
        {
#if defined(CARBONATED)
            AZStd::unique_lock<AZStd::shared_mutex> writeLock(m_decalDataMutex);
#endif

            if (decal.IsValid())
            {
                if (m_materialLoadTracker.IsAssetLoading(decal))
                {
                    m_materialLoadTracker.RemoveHandle(decal);
                }

                DecalLocation decalLocation;
                decalLocation.textureArrayIndex = m_decalData.GetData<0>(decal.GetIndex()).m_textureArrayIndex;
                decalLocation.textureIndex = m_decalData.GetData<0>(decal.GetIndex()).m_textureIndex;
                RemoveDecalFromTextureArrays(decalLocation);

                m_decalData.RemoveIndex(decal.GetIndex());
                m_deviceBufferNeedsUpdate = true;
                return true;
            }
            return false;
        }

        DecalTextureArrayFeatureProcessor::DecalHandle DecalTextureArrayFeatureProcessor::CloneDecal(const DecalHandle sourceDecal)
        {
            AZ_Assert(sourceDecal.IsValid(), "Invalid DecalHandle passed to DecalTextureArrayFeatureProcessor::CloneDecal().");

#if defined(CARBONATED)
            // Lock once for the entire cloning process.
            AZStd::unique_lock<AZStd::shared_mutex> writeLock(m_decalDataMutex);

            // AZ_Assert above compiles out in Release, where an invalid source would read m_decalData out of range. Log and
            // return a null handle instead, which callers already handle (it's what AcquireDecal returns when full).
            if (!sourceDecal.IsValid())
            {
                LogDecalWriteProblem("CloneDecal", sourceDecal.GetIndex(), "rejected: invalid source handle, returning a null handle");
                return DecalHandle(DecalHandle::NullIndex);
            }

            // Call the internal version that DOES NOT lock, preventing a deadlock.
            const DecalHandle decal = AcquireDecalInternal();
#else
            const DecalHandle decal = AcquireDecal();
#endif

            if (decal.IsValid())
            {
                m_decalData.GetData<0>(decal.GetIndex()) = m_decalData.GetData<0>(sourceDecal.GetIndex());

#if defined(CARBONATED)
                if (!DecalValidation::IsDecalTransformUsable(m_decalData.GetData<0>(decal.GetIndex())))
                {
                    // Keep the clone (callers expect a handle) but say so: CullDecals skips it until a valid transform is set.
                    LogDecalWriteProblem(
                        "CloneDecal",
                        decal.GetIndex(),
                        "source decal has a non-finite or out-of-range transform; the clone is skipped by culling until it gets a valid one");
                }

                const auto materialAsset = GetMaterialUsedByDecal(sourceDecal);
                if (materialAsset.IsValid())
                {
                    // Carbonated build: safer lookup for multi-threading
                    auto iter = m_materialToTextureArrayLookupTable.find(materialAsset);
                    if (iter != m_materialToTextureArrayLookupTable.end())
                    {
                        iter->second.m_useCount++;
                    }
                }
                else
                {
                    AZ_Warning("DecalTextureArrayFeatureProcessor", false, "CloneDecal called on a decal with no material set.");
                }
#else
                const auto materialAsset = GetMaterialUsedByDecal(sourceDecal);
                if (materialAsset.IsValid())
                {
                    m_materialToTextureArrayLookupTable.at(materialAsset).m_useCount++;
                }
                else
                {
                    AZ_Warning("DecalTextureArrayFeatureProcessor", false, "CloneDecal called on a decal with no material set.");
                }
#endif

                m_deviceBufferNeedsUpdate = true;
            }
            return decal;
        }

        void DecalTextureArrayFeatureProcessor::Simulate(const RPI::FeatureProcessor::SimulatePacket& packet)
        {
            AZ_PROFILE_SCOPE(AzRender, "DecalTextureArrayFeatureProcessor: Simulate");
            AZ_UNUSED(packet);

            if (m_deviceBufferNeedsUpdate)
            {
                m_decalBufferHandler.UpdateBuffer(m_decalData.GetDataVector<0>());
                m_deviceBufferNeedsUpdate = false;
            }

            if (r_enablePerMeshShaderOptionFlags)
            {
                auto decalFilter = [&](const AZ::Aabb& aabb) -> bool
                {
                    DecalHandle::IndexType index = m_decalData.GetIndexForData<1>(&aabb);
                    return index != IndexedDataVector<int>::NoFreeSlot;
                };

                // Mark meshes that have decals
                MeshCommon::MarkMeshesWithFlag(
                    GetParentScene(), AZStd::span(m_decalData.GetDataVector<1>()), m_decalMeshFlag.GetIndex(), decalFilter);
            }
        }

        void DecalTextureArrayFeatureProcessor::Render(const RPI::FeatureProcessor::RenderPacket& packet)
        {
            // Note that decals are rendered as part of the forward shading pipeline. We only need to bind the decal buffers/textures in here.
            AZ_PROFILE_SCOPE(AzRender, "DecalTextureArrayFeatureProcessor: Render");
            m_visibleDecalBufferUsedCount = 0;
            for (const RPI::ViewPtr& view : packet.m_views)
            {
                m_decalBufferHandler.UpdateSrg(view->GetShaderResourceGroup().get());
                SetPackedTexturesToSrg(view);
                CullDecals(view);
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalData(const DecalHandle handle, const DecalData& data)
        {
#if defined(CARBONATED)
            AZStd::unique_lock<AZStd::shared_mutex> writeLock(m_decalDataMutex);
#endif
            if (handle.IsValid())
            {
#if defined(CARBONATED)
                DecalData& target = m_decalData.GetData<0>(handle.GetIndex());
                if (DecalValidation::IsDecalTransformUsable(data))
                {
                    target = data;
                }
                else
                {
                    // Fallback: apply everything else, keep the previous (valid) position, half size and orientation.
                    const AZStd::array<float, 3> previousPosition = target.m_position;
                    const AZStd::array<float, 3> previousHalfSize = target.m_halfSize;
                    const AZStd::array<float, 4> previousQuaternion = target.m_quaternion;
                    target = data;
                    target.m_position = previousPosition;
                    target.m_halfSize = previousHalfSize;
                    target.m_quaternion = previousQuaternion;
                    LogDecalWriteProblem(
                        "SetDecalData",
                        handle.GetIndex(),
                        "non-finite or out-of-range position, half size or orientation; kept the previous transform, applied the other fields");
                }
#else
                m_decalData.GetData<0>(handle.GetIndex()) = data;
#endif
                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", false, "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalData().");
            }
        }

        const Data::Instance<RPI::Buffer> DecalTextureArrayFeatureProcessor::GetDecalBuffer() const
        {
            return m_decalBufferHandler.GetBuffer();
        }

        uint32_t DecalTextureArrayFeatureProcessor::GetDecalCount() const
        {
            return m_decalBufferHandler.GetElementCount();
        }

        void DecalTextureArrayFeatureProcessor::SetDecalPosition(const DecalHandle handle, const AZ::Vector3& position)
        {
#if defined(CARBONATED)
            // setting the lock here to prevent potential tearing issues with the position being read for culling while it's being updated.
            AZStd::unique_lock<AZStd::shared_mutex> writeLock(m_decalDataMutex);
#endif
            if (handle.IsValid())
            {
#if defined(CARBONATED)
                if (!IsVectorValid(position))
                {
                    LogDecalWriteProblem("SetDecalPosition", handle.GetIndex(), "rejected: non-finite or out-of-range position, kept the previous one");
                    return;
                }
#endif
                AZStd::array<float, 3>& writePos = m_decalData.GetData<0>(handle.GetIndex()).m_position;
                position.StoreToFloat3(writePos.data());
                UpdateBounds(handle);
                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", false, "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalPosition().");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalOrientation(DecalHandle handle, const AZ::Quaternion& orientation)
        {
            if (handle.IsValid())
            {
#if defined(CARBONATED)
                AZStd::unique_lock<AZStd::shared_mutex> writeLock(m_decalDataMutex);
                if (!IsQuaternionValid(orientation))
                {
                    LogDecalWriteProblem(
                        "SetDecalOrientation", handle.GetIndex(), "rejected: non-finite or out-of-range orientation, kept the previous one");
                    return;
                }
#endif
                orientation.StoreToFloat4(m_decalData.GetData<0>(handle.GetIndex()).m_quaternion.data());
                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", false, "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalOrientation().");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalColor(const DecalHandle handle, const AZ::Vector3& color)
        {
            if (handle.IsValid())
            {
                AZStd::array<float, 3>& writeColor = m_decalData.GetData<0>(handle.GetIndex()).m_decalColor;
                color.StoreToFloat3(writeColor.data());
                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning(
                    "DecalTextureArrayFeatureProcessor",
                    false,
                    "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalColor().");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalColorFactor(const DecalHandle handle, float colorFactor)
        {
            if (handle.IsValid())
            {
                m_decalData.GetData<0>(handle.GetIndex()).m_decalColorFactor = colorFactor;
                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning(
                    "DecalTextureArrayFeatureProcessor",
                    false,
                    "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalColorFactor().");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalHalfSize(DecalHandle handle, const Vector3& halfSize)
        {
#if defined(CARBONATED)
            AZStd::unique_lock<AZStd::shared_mutex> writeLock(m_decalDataMutex);
#endif
            if (handle.IsValid())
            {
#if defined(CARBONATED)
                if (!IsVectorValid(halfSize))
                {
                    LogDecalWriteProblem(
                        "SetDecalHalfSize", handle.GetIndex(), "rejected: non-finite or out-of-range half size, kept the previous one");
                    return;
                }
#endif
                halfSize.StoreToFloat3(m_decalData.GetData<0>(handle.GetIndex()).m_halfSize.data());
                UpdateBounds(handle);
                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", false, "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalHalfSize().");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalAttenuationAngle(const DecalHandle handle, float angleAttenuation)
        {
            if (handle.IsValid())
            {
                m_decalData.GetData<0>(handle.GetIndex()).m_angleAttenuation = angleAttenuation;
                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", handle.IsValid(), "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalAttenuationAngle().");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalOpacity(const DecalHandle handle, float opacity)
        {
            if (handle.IsValid())
            {
                m_decalData.GetData<0>(handle.GetIndex()).m_opacity = opacity;

                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", false, "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalOpacity().");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalNormalMapOpacity(const DecalHandle handle, float opacity)
        {
            if (handle.IsValid())
            {
                m_decalData.GetData<0>(handle.GetIndex()).m_normalMapOpacity = opacity;

                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning(
                    "DecalTextureArrayFeatureProcessor", false,
                    "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalOpacity().");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalSortKey(DecalHandle handle, uint8_t sortKey)
        {
            if (handle.IsValid())
            {
                m_decalData.GetData<0>(handle.GetIndex()).m_sortKey = sortKey;
                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", false, "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalSortKey().");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalTransform(DecalHandle handle, const AZ::Transform& world)
        {
            SetDecalTransform(handle, world, AZ::Vector3::CreateOne());
        }

        void DecalTextureArrayFeatureProcessor::SetDecalTransform(DecalHandle handle, const AZ::Transform& world,
            const AZ::Vector3& nonUniformScale)
        {
            if (handle.IsValid())
            {
#if defined(CARBONATED)
                // We don't lock SetDecalTransform, the other SetDecal functions used will handle their own locks.
                // Validate all three parts first and write nothing if any is bad, so the decal never ends up with a mix of the
                // previous and the new transform.
                const AZ::Vector3 newHalfSize = nonUniformScale * world.GetUniformScale();
                const bool translationValid = IsVectorValid(world.GetTranslation());
                const bool halfSizeValid = IsVectorValid(newHalfSize);
                const bool rotationValid = IsQuaternionValid(world.GetRotation());
                if (!translationValid || !halfSizeValid || !rotationValid)
                {
                    LogDecalWriteProblem(
                        "SetDecalTransform",
                        handle.GetIndex(),
                        !translationValid ? "rejected: non-finite or out-of-range world translation, kept the previous transform"
                            : !halfSizeValid ? "rejected: non-finite or out-of-range half size (scale), kept the previous transform"
                                             : "rejected: non-finite or out-of-range rotation, kept the previous transform");
                    return;
                }
#endif
#if defined(CARBONATED)
                SetDecalHalfSize(handle, newHalfSize);
#else
                SetDecalHalfSize(handle, nonUniformScale * world.GetUniformScale());
#endif
                SetDecalPosition(handle, world.GetTranslation());
                SetDecalOrientation(handle, world.GetRotation());

                m_deviceBufferNeedsUpdate = true;
            }
            else
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", false, "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalTransform().");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetDecalMaterial(const DecalHandle handle, const AZ::Data::AssetId material)
        {
            AZ_PROFILE_SCOPE(AzRender, "DecalTextureArrayFeatureProcessor: SetDecalMaterial");
            if (handle.IsNull())
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", false, "Invalid handle passed to DecalTextureArrayFeatureProcessor::SetDecalMaterial().");
                return;
            }

            if (GetMaterialUsedByDecal(handle) == material)
            {
                return;
            }

            const auto decalIndex = handle.GetIndex();

            const bool isValidMaterialBeingUsedCurrently = m_decalData.GetData<0>(decalIndex).m_textureArrayIndex != DecalData::UnusedIndex;
            if (isValidMaterialBeingUsedCurrently)
            {
                RemoveMaterialFromDecal(decalIndex);
            }

            if (!material.IsValid())
            {
                return;
            }

            const auto iter = m_materialToTextureArrayLookupTable.find(material);
            if (iter != m_materialToTextureArrayLookupTable.end())
            {
                // This material is already loaded and registered with this feature processor
                iter->second.m_useCount++;
                SetDecalTextureLocation(handle, iter->second.m_location);
                return;
            }

            // Material not loaded so queue it up for loading.
            QueueMaterialLoadForDecal(material, handle);
        }

        void DecalTextureArrayFeatureProcessor::OnRenderPipelinePersistentViewChanged(
            RPI::RenderPipeline* renderPipeline, [[maybe_unused]] RPI::PipelineViewTag viewTag, RPI::ViewPtr newView, RPI::ViewPtr previousView)
        {
            Render::LightCommon::CacheCPUCulledPipelineInfo(renderPipeline, newView, previousView, m_cpuCulledPipelinesPerView);
        }

        void DecalTextureArrayFeatureProcessor::RemoveMaterialFromDecal(const uint16_t decalIndex)
        {
            auto& decalData = m_decalData.GetData<0>(decalIndex);

            DecalLocation decalLocation;
            decalLocation.textureArrayIndex = decalData.m_textureArrayIndex;
            decalLocation.textureIndex = decalData.m_textureIndex;
            RemoveDecalFromTextureArrays(decalLocation);

            decalData.m_textureArrayIndex = DecalData::UnusedIndex;
            decalData.m_textureIndex = DecalData::UnusedIndex;

            m_deviceBufferNeedsUpdate = true;
        }

        void DecalTextureArrayFeatureProcessor::CacheShaderIndices()
        {
            // The azsl shader should define several texture arrays such as:
            // Texture2DArray<float4> m_decalTextureArrayDiffuse0;
            // Texture2DArray<float4> m_decalTextureArrayDiffuse1;
            // Texture2DArray<float4> m_decalTextureArrayDiffuse2;
            // and
            // Texture2DArray<float2> m_decalTextureArrayNormalMaps0;
            // Texture2DArray<float2> m_decalTextureArrayNormalMaps1;
            // Texture2DArray<float2> m_decalTextureArrayNormalMaps2;
            static constexpr AZStd::array<AZStd::string_view, DecalMapType_Num> ShaderNames = { "m_decalTextureArrayDiffuse",
                                                                                       "m_decalTextureArrayNormalMaps" };

            const RHI::ShaderResourceGroupLayout* viewSrgLayout = RPI::RPISystemInterface::Get()->GetViewSrgLayout().get();
            for (int mapType = 0; mapType < DecalMapType_Num; ++mapType)
            {
                for (int texArrayIdx = 0; texArrayIdx < NumTextureArrays; ++texArrayIdx)
                {
                    const AZStd::string baseName = AZStd::string(ShaderNames[mapType]) + AZStd::to_string(texArrayIdx);

                    m_decalTextureArrayIndices[texArrayIdx][mapType] = viewSrgLayout->FindShaderInputImageIndex(Name(baseName.c_str()));
                    AZ_Warning(
                        "DecalTextureArrayFeatureProcessor", m_decalTextureArrayIndices[texArrayIdx][mapType].IsValid(),
                        "Unable to find %s in decal shader.",
                        baseName.c_str());
                }
            }

            MeshFeatureProcessor* meshFeatureProcessor = GetParentScene()->GetFeatureProcessor<MeshFeatureProcessor>();
            if (meshFeatureProcessor)
            {
                m_decalMeshFlag = meshFeatureProcessor->GetShaderOptionFlagRegistry()->AcquireTag(AZ::Name("o_enableDecals"));
            }
        }

        AZStd::optional<AZ::Render::DecalTextureArrayFeatureProcessor::DecalLocation> DecalTextureArrayFeatureProcessor::AddMaterialToTextureArrays(AZ::RPI::MaterialAsset* materialAsset)
        {
            const RHI::Size textureSize = GetTextureSizeFromMaterialAsset(materialAsset);

            int textureArrayIndex = FindTextureArrayWithSize(textureSize);
            const bool wasExistingTextureArrayFoundForGivenSize = textureArrayIndex != -1;
            if (m_textureArrayList.size() == NumTextureArrays && !wasExistingTextureArrayFoundForGivenSize)
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", false, "Unable to add decal with size %u %u. There are no more texture arrays left to accept a decal with this size permutation.", textureSize.m_width, textureSize.m_height);
                return AZStd::nullopt;
            }

            int textureIndex;
            if (!wasExistingTextureArrayFoundForGivenSize)
            {
                DecalTextureArray decalTextureArray;
                textureIndex = decalTextureArray.AddMaterial(materialAsset->GetId());
                textureArrayIndex = m_textureArrayList.push_front(AZStd::make_pair(textureSize, decalTextureArray));
            }
            else
            {
                textureIndex = m_textureArrayList[textureArrayIndex].second.AddMaterial(materialAsset->GetId());
            }

            DecalLocation result;
            result.textureArrayIndex = textureArrayIndex;
            result.textureIndex = textureIndex;
#if defined(CARBONATED)
            if (r_logDecals)
            {
                LogDecalDebugInfo("Added", result);
            }
#endif
            return result;
        }

        void DecalTextureArrayFeatureProcessor::OnAssetReady(const Data::Asset<Data::AssetData> asset)
        {
            AZ_PROFILE_SCOPE(AzRender, "DecalTextureArrayFeatureProcessor: OnAssetReady");
            const Data::AssetId& assetId = asset->GetId();
            const auto decalsThatUseThisMaterial = m_materialLoadTracker.GetHandlesByAsset(assetId);
            m_materialLoadTracker.RemoveAllHandlesWithAsset(assetId);
            SetMaterialToDecals(asset.GetAs<AZ::RPI::MaterialAsset>(), decalsThatUseThisMaterial);
            AZ::Data::AssetBus::MultiHandler::BusDisconnect(assetId);
        }

        void DecalTextureArrayFeatureProcessor::SetDecalTextureLocation(const DecalHandle& handle, const DecalLocation location)
        {
            AZ_Assert(handle.IsValid(), "SetDecalTextureLocation called with invalid handle");
            m_decalData.GetData<0>(handle.GetIndex()).m_textureArrayIndex = location.textureArrayIndex;
            m_decalData.GetData<0>(handle.GetIndex()).m_textureIndex = location.textureIndex;
            m_deviceBufferNeedsUpdate = true;
        }

        void DecalTextureArrayFeatureProcessor::SetPackedTexturesToSrg(const RPI::ViewPtr& view)
        {
            for (int mapType = 0; mapType < DecalMapType_Num; ++mapType)
            {
                AZStd::bitset<NumTextureArrays> usedTextureArrayIndices;
                int iter = m_textureArrayList.begin();
                while (iter != -1)
                {
                    const auto& packedTexture = m_textureArrayList[iter].second.GetPackedTexture(aznumeric_cast<DecalMapType>(mapType));
                    view->GetShaderResourceGroup()->SetImage(m_decalTextureArrayIndices[iter][mapType], packedTexture);
                    usedTextureArrayIndices.set(iter);
                    iter = m_textureArrayList.next(iter);
                }

                // Need to set to null all the not used texture shader inputs in case the texture array was destroyed
                // but the SRG cached a copy of it.
                for (uint32_t i = 0; i < usedTextureArrayIndices.size(); ++i)
                {
                    if (!usedTextureArrayIndices[i])
                    {
                        view->GetShaderResourceGroup()->SetImage(m_decalTextureArrayIndices[i][mapType], nullptr);
                    }
                }
            }
        }

        int DecalTextureArrayFeatureProcessor::FindTextureArrayWithSize(const RHI::Size& size) const
        {
            int iter = m_textureArrayList.begin();
            while (iter != -1)
            {
                if (m_textureArrayList[iter].first == size)
                {
                    return iter;
                }

                iter = m_textureArrayList.next(iter);
            }
            return -1;
        }

        bool DecalTextureArrayFeatureProcessor::RemoveDecalFromTextureArrays(const DecalLocation decalLocation)
        {
            if (decalLocation.textureArrayIndex != DecalData::UnusedIndex)
            {
                auto& textureArray = m_textureArrayList[decalLocation.textureArrayIndex].second;

                const AZ::Data::AssetId material = textureArray.GetMaterialAssetId(decalLocation.textureIndex);
                auto iter = m_materialToTextureArrayLookupTable.find(material);
                AZ_Assert(iter != m_materialToTextureArrayLookupTable.end(), "Bad state");
                DecalLocationAndUseCount& decalInformation = iter->second;
                decalInformation.m_useCount--;

                if (decalInformation.m_useCount == 0)
                {
#if defined(CARBONATED)
                    if (r_logDecals)
                    {
                        LogDecalDebugInfo("Removed", decalLocation);
                    }
#endif
                    m_materialToTextureArrayLookupTable.erase(iter);
                    textureArray.RemoveMaterial(decalLocation.textureIndex);
                }

                if (textureArray.NumMaterials() == 0)
                {
                    // Need to "destroy" the DecalTextureArray since erase only free up the space to be reused
                    m_textureArrayList[decalLocation.textureArrayIndex] = {};
                    m_textureArrayList.erase(decalLocation.textureArrayIndex);
                }
            }
            return false;
        }

        void DecalTextureArrayFeatureProcessor::PackTexureArrays()
        {
            int iter = m_textureArrayList.begin();
            while (iter != -1)
            {
                m_textureArrayList[iter].second.Pack();
                iter = m_textureArrayList.next(iter);
            }
        }

        void DecalTextureArrayFeatureProcessor::CullDecals(const RPI::ViewPtr& view)
        {
            if (!AZ::RHI::CheckBitsAll(view->GetUsageFlags(), RPI::View::UsageFlags::UsageCamera) ||
                !Render::LightCommon::NeedsCPUCulling(view, m_cpuCulledPipelinesPerView))
            {
                return;
            }

#if defined(CARBONATED)
            // Acquire a shared lock to prevent the Main thread from resizing m_decalData
            // while we are sorting and iterating over it.
            AZStd::shared_lock<AZStd::shared_mutex> readLock(m_decalDataMutex);
#endif

            const auto& dataVector = m_decalData.GetDataVector<0>();
            size_t numVisibleDecals =
                r_maxVisibleDecals < 0 ? dataVector.size() : AZStd::min(dataVector.size(), static_cast<size_t>(r_maxVisibleDecals));
#if defined(CARBONATED)
            // Sort always due to the render pipeline can have its own limit for visible decals. And that limit can be much less than
            // numVisibleDecals.
            //
            // Decals with a non-finite or out-of-range position, half size or orientation are dropped before the sort: their stored
            // floats are checked as integers, which -ffast-math can't fold (see DecalDataValidation.h). Every key that reaches the
            // comparator is then finite, so the sort is a strict weak order and can't run past the range. Valid decals keep the
            // same nearest-first order; ties now break by index.
            AZStd::vector<uint32_t> sortedDecals;
            {
                float viewPosition[3] = { 0.0f, 0.0f, 0.0f };
                view->GetViewToWorldMatrix().GetTranslation().StoreToFloat3(viewPosition);

                AZStd::vector<DecalValidation::SortEntry> sortEntries;
                const DecalValidation::CollectResult collectResult = DecalValidation::CollectUsableDecalsNearestFirst(
                    dataVector.data(), dataVector.size(), viewPosition, sortEntries, sortedDecals);

                if (collectResult.m_skippedCount > 0 || !collectResult.m_viewPositionUsable)
                {
                    const uint64_t occurrence = ++m_cullSkipOccurrences;
                    if (ShouldLogOccurrence(occurrence))
                    {
                        LogCullSkip(collectResult, dataVector.data(), dataVector.size(), viewPosition, occurrence);
                    }
                }
            }
#else
            AZStd::vector<uint32_t> sortedDecals(dataVector.size());
            // Initialize with all the decals indices
            std::iota(sortedDecals.begin(), sortedDecals.end(), 0);

            // Only sort if we are going to limit the number of visible decals
            if (numVisibleDecals < dataVector.size())
            {
                AZ::Vector3 viewPos = view->GetViewToWorldMatrix().GetTranslation();
                AZStd::sort(
                    sortedDecals.begin(),
                    sortedDecals.end(),
                    [&dataVector, &viewPos](uint32_t lhs, uint32_t rhs)
                    {
                        float d1 = (AZ::Vector3::CreateFromFloat3(dataVector[lhs].m_position.data()) - viewPos).GetLengthSq();
                        float d2 = (AZ::Vector3::CreateFromFloat3(dataVector[rhs].m_position.data()) - viewPos).GetLengthSq();
                        return d1 < d2;
                    });
            }
#endif

            const AZ::Frustum viewFrustum = AZ::Frustum::CreateFromMatrixColumnMajor(view->GetWorldToClipMatrix());
            AZStd::vector<uint32_t> visibilityBuffer;
            visibilityBuffer.reserve(numVisibleDecals);
#if defined(CARBONATED)
            const uint32_t gpuDecalCount = m_decalBufferHandler.GetElementCount();
            uint32_t staleIndexCount = 0;
            uint32_t firstStaleIndex = DecalValidation::NoIndex;
#endif
            for (uint32_t i = 0; i < sortedDecals.size() && visibilityBuffer.size() < numVisibleDecals; ++i)
            {
                uint32_t dataIndex = sortedDecals[i];
#if defined(CARBONATED)
                // The GPU decal buffer was uploaded in Simulate with GetElementCount() entries, and Decals.azsli indexes m_decals
                // with this index unchecked. A decal acquired after that upload has an index the GPU buffer doesn't hold yet: skip
                // it this frame (Simulate uploads it next frame) instead of handing the shader an out-of-range index.
                if (dataIndex >= gpuDecalCount)
                {
                    if (firstStaleIndex == DecalValidation::NoIndex)
                    {
                        firstStaleIndex = dataIndex;
                    }
                    ++staleIndexCount;
                    continue;
                }
#endif
                const auto& decalData = dataVector[dataIndex];

#if defined(CARBONATED) && defined(CARBONATED_DECAL_VISTOGGLE)
                // In lieu of a visibility toggle, prevent sending decals to the GPU that are not visible
                if (decalData.m_opacity <= 0.0f)
                {
                    continue;
                }
#endif

                AZ::Obb obb = AZ::Obb::CreateFromPositionRotationAndHalfLengths(
                    AZ::Vector3::CreateFromFloat3(decalData.m_position.data()),
                    AZ::Quaternion::CreateFromFloat4(decalData.m_quaternion.data()),
                    AZ::Vector3::CreateFromFloat3(decalData.m_halfSize.data()));
                // Do the actual culling per decal and only add the indices for the visible ones.
                if (AZ::ShapeIntersection::Overlaps(viewFrustum, obb))
                {
                    visibilityBuffer.push_back(dataIndex);
                }
            }

#if defined(CARBONATED)
            if (staleIndexCount > 0)
            {
                const uint64_t occurrence = ++m_staleIndexOccurrences;
                if (ShouldLogOccurrence(occurrence))
                {
                    AZ_Printf(
                        "DecalTextureArrayFeatureProcessor",
                        "CullDecals skipped %u decals whose index is not in the GPU decal buffer yet (first index %u, GPU decal count %u, "
                        "CPU decal count %zu; occurrence %llu, logging the first and every %lluth). They are uploaded on the next Simulate.",
                        staleIndexCount,
                        firstStaleIndex,
                        gpuDecalCount,
                        dataVector.size(),
                        static_cast<unsigned long long>(occurrence),
                        static_cast<unsigned long long>(DecalLogEveryNth));
                }
            }
#endif

            // Create the appropriate buffer handlers for the visibility data
            Render::LightCommon::UpdateVisibleBuffers(
                "DecalVisibilityBuffer",
                "m_visibleDecalIndices",
                "m_visibleDecalCount",
                m_visibleDecalBufferUsedCount,
                m_visibleDecalBufferHandlers);

            // Update buffer and View SRG
            GpuBufferHandler& bufferHandler = m_visibleDecalBufferHandlers[m_visibleDecalBufferUsedCount++];
            bufferHandler.UpdateBuffer(visibilityBuffer);
            bufferHandler.UpdateSrg(view->GetShaderResourceGroup().get());
        }

#if defined(CARBONATED)
        void DecalTextureArrayFeatureProcessor::LogDecalWriteProblem(const char* functionName, uint32_t handleIndex, const char* detail)
        {
            const uint64_t occurrence = ++m_decalWriteProblemOccurrences;
            if (ShouldLogOccurrence(occurrence))
            {
                AZ_Printf(
                    "DecalTextureArrayFeatureProcessor",
                    "%s: %s (handle %u; occurrence %llu, logging the first and every %lluth).",
                    functionName,
                    detail,
                    handleIndex,
                    static_cast<unsigned long long>(occurrence),
                    static_cast<unsigned long long>(DecalLogEveryNth));
            }
        }
#endif

        AZ::Data::AssetId DecalTextureArrayFeatureProcessor::GetMaterialUsedByDecal(const DecalHandle handle) const
        {
            AZ::Data::AssetId material;
            if (handle.IsValid())
            {
                const DecalData& decalData = m_decalData.GetData<0>(handle.GetIndex());
                if (decalData.m_textureArrayIndex != DecalData::UnusedIndex)
                {
                    const DecalTextureArray& textureArray = m_textureArrayList[decalData.m_textureArrayIndex].second;
                    material = textureArray.GetMaterialAssetId(decalData.m_textureIndex);
                }
            }
            return material;
        }

        void DecalTextureArrayFeatureProcessor::QueueMaterialLoadForDecal(const AZ::Data::AssetId materialId, const DecalHandle handle)
        {
            const auto materialAsset = QueueMaterialAssetLoad(materialId);

            if (materialAsset.IsLoading())
            {
                m_materialLoadTracker.TrackAssetLoad(handle, materialAsset);
                AZ::Data::AssetBus::MultiHandler::BusConnect(materialId);
            }
            else if (materialAsset.IsReady())
            {
                SetMaterialToDecals(materialAsset.GetAs<AZ::RPI::MaterialAsset>(), { handle });
            }
            else if (materialAsset.IsError())
            {
                AZ_Warning("DecalTextureArrayFeatureProcessor", false, "Unable to load material for decal. Asset ID: %s", materialId.ToString<AZStd::string>().c_str());
            }
            else
            {
                AZ_Assert(false, "DecalTextureArrayFeatureProcessor::QueueMaterialLoadForDecal is in an unhandled state.");
            }
        }

        void DecalTextureArrayFeatureProcessor::SetMaterialToDecals(
            RPI::MaterialAsset* materialAsset, const AZStd::vector<DecalHandle>& decalsThatUseThisMaterial)
        {
            if (!materialAsset)
            {
                return;
            }

            const Data::AssetId& assetId = materialAsset->GetId();
            const bool validDecalMaterial = materialAsset && DecalTextureArray::IsValidDecalMaterial(*materialAsset);
            if (validDecalMaterial)
            {
                const auto& decalLocation = AddMaterialToTextureArrays(materialAsset);
                if (decalLocation)
                {
                    for (const auto& decal : decalsThatUseThisMaterial)
                    {
                        m_materialToTextureArrayLookupTable[assetId].m_useCount++;
                        SetDecalTextureLocation(decal, *decalLocation);
                    }
                    m_materialToTextureArrayLookupTable[assetId].m_location = *decalLocation;
                }
            }
            else
            {
                AZ_Warning(
                    "DecalTextureArrayFeatureProcessor",
                    false,
                    "DecalTextureArray::IsValidDecalMaterial() failed, unable to add this material to the decal");
            }

            if (!m_materialLoadTracker.AreAnyLoadsInFlight())
            {
                PackTexureArrays();
            }
        }
        
        void DecalTextureArrayFeatureProcessor::UpdateBounds(const DecalHandle handle)
        {
            const DecalData& data = m_decalData.GetData<0>(handle.GetIndex());
            m_decalData.GetData<1>(handle.GetIndex()) = Aabb::CreateCenterHalfExtents(
                AZ::Vector3(data.m_position[0], data.m_position[1], data.m_position[2]),
                AZ::Vector3(data.m_halfSize[0], data.m_halfSize[1], data.m_halfSize[2]));
        }

#if defined(CARBONATED)
        void DecalTextureArrayFeatureProcessor::LogDecalDebugInfo(const AZStd::string& infoPrefix, const DecalLocation& decalLocation) const
        {
            const auto& textureArray =  m_textureArrayList[decalLocation.textureArrayIndex];
            const AZ::Data::AssetId& materialAssetId = textureArray.second.GetMaterialAssetId(decalLocation.textureIndex);
            auto asset = AZ::Data::AssetManager::Instance().FindAsset<AZ::RPI::MaterialAsset>(materialAssetId, AZ::Data::AssetLoadBehavior::QueueLoad);
            const AZStd::string assetHint = asset.GetId().IsValid() ? asset.GetHint() : "";

            AZ_Printf("DecalTextureArrayFeatureProcessor", "%s decal: size=%ux%u hint='%s' id='%s' depth=%u",
                infoPrefix.c_str(),
                textureArray.first.m_width,
                textureArray.first.m_height,
                assetHint.c_str(),
                materialAssetId.ToString<AZStd::string>().c_str(),
                textureArray.first.m_depth
            );
        }
#endif
    } // namespace Render
} // namespace AZ

// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Shared HairStrands Groom GPU VRAM readback & differential hair visibility implementation.
// Compiled either inline in ADO_Groom.cpp (when ADO_WITH_GROOM=1, e.g., vendored builds)
// or inside the optional LoadingPhase=None AgentDataOpticsGroom adapter module.

#pragma once

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_Types.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "AssetCompilingManager.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "FXSystem.h"
#include "GameFramework/Actor.h"
#include "GroomAsset.h"
#include "GroomAssetCards.h"
#include "GroomAssetInterpolation.h"
#include "GroomBindingAsset.h"
#include "StaticMeshResources.h"
#include "GroomBindingBuilder.h"
#include "GroomComponent.h"
#include "GroomDeformerBuilder.h"
#include "GroomInstance.h"
#include "GroomResources.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HairAttributes.h"
#include "HairDescription.h"
#include "HairStrandsDatas.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"
#include "PipelineStateCache.h"
#include "RHI.h"
#include "RHIGPUReadback.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "SceneInterface.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/GCObjectScopeGuard.h"
#include "UObject/Package.h"
#if WITH_EDITOR
#include "UObject/SavePackage.h"
#endif
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

#include <cmath>
#include <limits>

namespace ADO_NS
{
	namespace GroomImpl
	{
		inline bool ReadActualGpuGroomStrandsInternal(
			UPrimitiveComponent* InComp,
			FActualGpuGroomReadbackData& OutData,
			bool* OutReadFromDeformedVram = nullptr,
			TArray<float>* OutPointGroupLengthScales = nullptr,
			bool bJustRenderedViaSceneCapture = false)
		{
			OutData = FActualGpuGroomReadbackData();
			if (OutReadFromDeformedVram) *OutReadFromDeformedVram = false;
			if (OutPointGroupLengthScales) OutPointGroupLengthScales->Reset();
			UGroomComponent* GroomComp = Cast<UGroomComponent>(InComp);
			if (!GroomComp) return false;

			const bool bHasHardwareRhi = !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender();
			const uint32 NumGroups = GroomComp->GetGroupCount();
			if (bHasHardwareRhi && NumGroups > 0)
			{
				struct FGroomGroupReadbackReq
				{
					int32 GroupIndex = 0;
					uint32 PointCount = 0;
					FRHIBuffer* PosRhiBuffer = nullptr;
					uint32 PosBufferBytes = 0;
					FRHIBuffer* OffsetRhiBuffer = nullptr;
					FVector FallbackOffset = FVector::ZeroVector;
					FTransform LocalToWorld = FTransform::Identity;
					float HairLengthScale = 1.0f;
					bool bFromDeformedVram = false;
				};

				// Synchronize with render thread before inspecting RT-owned FHairStrandsDeformedResource buffers
				FlushRenderingCommands();

				const IConsoleVariable* SwapTypeCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.HairStrands.SwapType"));
				const int32 HairSwapType = SwapTypeCVar ? SwapTypeCVar->GetInt() : 2;
				// Match UE 5.9 GroomManager.cpp:120-129 & SceneView.cpp:3131,3179-3192:
				// SwapType==1 or out-of-range (<0 or >3) resolves to EndOfFrame.
				// Under WITH_EDITOR, FSceneViewFamily's constructor sets bWorldIsPaused from
				// !(World->IsCameraMoveable() || bDebugFrameStepExecutedThisFrame || bToggledBetweenPIEandSIEThisFrame),
				// whereas in non-editor builds SceneCapture ViewFamily leaves bWorldIsPaused == false.
				const bool bIsEndOfFrameSwap = (HairSwapType == 1 || HairSwapType < 0 || HairSwapType > 3);
				UWorld* GroomWorld = GroomComp->GetWorld();
				bool bWorldPaused = false;
				if (GroomWorld)
				{
					if (bJustRenderedViaSceneCapture)
					{
#if WITH_EDITOR
						bWorldPaused = !(GroomWorld->IsCameraMoveable() ||
							GroomWorld->bDebugFrameStepExecutedThisFrame ||
							GroomWorld->bToggledBetweenPIEandSIEThisFrame);
#else
						bWorldPaused = false;
#endif
					}
					else
					{
						bWorldPaused = GroomWorld->IsPaused();
					}
				}
				const bool bSwappedAtEndOfFrame = (bIsEndOfFrameSwap && !bWorldPaused);

				TArray<FGroomGroupReadbackReq> Reqs;
				for (uint32 g = 0; g < NumGroups; ++g)
				{
					const FHairGroupInstance* Inst = GroomComp->GetGroupInstance(static_cast<int32>(g));
					if (!Inst || !Inst->Strands.IsValid() || !Inst->Strands.RestResource) continue;
					const uint32 RestPtCount = Inst->Strands.RestResource->GetPointCount();
					if (RestPtCount == 0) continue;

					FGroomGroupReadbackReq Req;
					Req.GroupIndex = static_cast<int32>(g);
					Req.PointCount = RestPtCount;
					Req.LocalToWorld = GroomComp->GetComponentTransform();
					Req.HairLengthScale = Inst->Strands.Modifier.HairLengthScale;

					// Only read Strands.DeformedResource when this group actually rendered as Strands, has active
					// points written by RunHairStrandsInterpolation_Strands, AND the target ping-pong frame has a
					// non-zero UniqueViewID (under default r.HairStrands.SwapType==2, TickComponent() swaps buffers
					// leaving Current with UniqueViewID==0 uninitialized VRAM while Frame 1's valid data is in Previous).
					const bool bCanUseDeformed =
						(Inst->Strands.DeformedResource != nullptr) &&
						(Inst->GeometryType == EHairGeometryType::Strands) &&
						(Inst->HairGroupPublicData != nullptr);
					if (bCanUseDeformed)
					{
						FHairStrandsDeformedResource::EFrameType DefFrame = bSwappedAtEndOfFrame
							? FHairStrandsDeformedResource::EFrameType::Previous
							: FHairStrandsDeformedResource::EFrameType::Current;
						bool bUsePreviousTransform = false;
						if (Inst->Strands.DeformedResource->GetUniqueViewID(DefFrame) == 0u &&
							!bJustRenderedViaSceneCapture &&
							(HairSwapType == 2 || HairSwapType == 3) &&
							Inst->Strands.DeformedResource->GetUniqueViewID(FHairStrandsDeformedResource::EFrameType::Previous) != 0u)
						{
							DefFrame = FHairStrandsDeformedResource::EFrameType::Previous;
							// Under both SwapType==2 (Tick, GroomComponent.cpp:3944) and SwapType==3 (RenderFrame,
							// GroomComponent.cpp:3984-4001), UE swaps SkinningCurrent/PreviousLocalToWorld alongside SwapBuffer().
							bUsePreviousTransform = true;
						}
						const uint32 ActivePts = Inst->HairGroupPublicData->ContinuousLODPointCount;
						const uint32 EffectivePtCount = (ActivePts > 0) ? FMath::Min(ActivePts, RestPtCount) : 0u;
						const bool bDefFrameInitialized = (Inst->Strands.DeformedResource->GetUniqueViewID(DefFrame) != 0u);
						const FRDGExternalBuffer& DefBuf = Inst->Strands.DeformedResource->GetBuffer(DefFrame);
						if (bDefFrameInitialized && EffectivePtCount > 0 && DefBuf.Buffer.IsValid() && DefBuf.Buffer->GetRHI() != nullptr)
						{
							Req.PointCount = EffectivePtCount;
							Req.PosRhiBuffer = DefBuf.Buffer->GetRHI();
							Req.PosBufferBytes = FMath::Min<uint32>(Req.PosRhiBuffer->GetSize(), EffectivePtCount * static_cast<uint32>(sizeof(FPackedHairVertex)));
							Req.FallbackOffset = Inst->Strands.DeformedResource->GetPositionOffset(DefFrame);
							Req.bFromDeformedVram = true;
							if (Inst->BindingType == EHairBindingType::Skinning)
							{
								// SkinningCurrent/PreviousLocalToWorld is always maintained from the bound mesh (including valid Identity at world origin!)
								Req.LocalToWorld = bUsePreviousTransform ? Inst->GetPreviousLocalToWorld() : Inst->GetCurrentLocalToWorld();
							}
							const FRDGExternalBuffer& OffBuf = Inst->Strands.DeformedResource->GetPositionOffsetBuffer(DefFrame);
							if (OffBuf.Buffer.IsValid() && OffBuf.Buffer->GetRHI() != nullptr && OffBuf.Buffer->GetRHI()->GetSize() >= sizeof(FVector4f))
							{
								Req.OffsetRhiBuffer = OffBuf.Buffer->GetRHI();
							}
						}
					}
					if (!Req.PosRhiBuffer && Inst->Strands.RestResource->PositionBuffer.Buffer.IsValid())
					{
						Req.PosRhiBuffer = Inst->Strands.RestResource->PositionBuffer.Buffer->GetRHI();
						if (Req.PosRhiBuffer)
						{
							Req.PosBufferBytes = FMath::Min<uint32>(Req.PosRhiBuffer->GetSize(), RestPtCount * static_cast<uint32>(sizeof(FPackedHairVertex)));
							Req.FallbackOffset = Inst->Strands.RestResource->GetPositionOffset();
							Req.bFromDeformedVram = false;
							if (Inst->Strands.RestResource->PositionOffsetBuffer.Buffer.IsValid() &&
								Inst->Strands.RestResource->PositionOffsetBuffer.Buffer->GetRHI() != nullptr &&
								Inst->Strands.RestResource->PositionOffsetBuffer.Buffer->GetRHI()->GetSize() >= sizeof(FVector4f))
							{
								Req.OffsetRhiBuffer = Inst->Strands.RestResource->PositionOffsetBuffer.Buffer->GetRHI();
							}
						}
					}
					if (Req.PosRhiBuffer && Req.PosBufferBytes >= sizeof(FPackedHairVertex))
					{
						Reqs.Add(Req);
					}
				}

				if (Reqs.Num() > 0)
				{
					TMap<FRHIBuffer*, TUniquePtr<FRHIGPUBufferReadback>> Readbacks;
					TMap<FRHIBuffer*, uint32> ReadbackSizes;
					ENQUEUE_RENDER_COMMAND(ADODataOpticsEnqueueGroomReadback)(
						[&Reqs, &Readbacks, &ReadbackSizes](FRHICommandListImmediate& RHICmdList)
						{
							TArray<FRHITransitionInfo> ToCopy;
							TArray<FRHITransitionInfo> Restore;
							auto QueueBuf = [&](FRHIBuffer* Buf, uint32 Bytes, const TCHAR* Name)
							{
								if (!Buf || Bytes == 0 || Readbacks.Contains(Buf)) return;
								ToCopy.Add(FRHITransitionInfo(Buf, ERHIAccess::Unknown, ERHIAccess::CopySrc));
								Restore.Add(FRHITransitionInfo(Buf, ERHIAccess::CopySrc, ERHIAccess::SRVMask));
								Readbacks.Add(Buf, MakeUnique<FRHIGPUBufferReadback>(Name));
								ReadbackSizes.Add(Buf, Bytes);
							};
							for (const FGroomGroupReadbackReq& Req : Reqs)
							{
								QueueBuf(Req.PosRhiBuffer, Req.PosBufferBytes, TEXT("ADO_GroomPosRB"));
								QueueBuf(Req.OffsetRhiBuffer, sizeof(FVector4f), TEXT("ADO_GroomOffRB"));
							}
							if (ToCopy.Num() > 0)
							{
								RHICmdList.Transition(ToCopy, ERHITransitionCreateFlags::AllowDecayPipelines);
								for (auto& Pair : Readbacks)
								{
									const uint32 Bytes = ReadbackSizes.FindRef(Pair.Key);
									if (Pair.Key && Pair.Value.IsValid() && Bytes > 0)
									{
										Pair.Value->EnqueueCopy(RHICmdList, Pair.Key, Bytes);
									}
								}
								RHICmdList.Transition(Restore, ERHIPipeline::Graphics, ERHIPipeline::All);
							}
						});
					FlushRenderingCommands();

					TMap<FRHIBuffer*, TArray<uint8>> CopiedBytes;
					ENQUEUE_RENDER_COMMAND(ADODataOpticsLockGroomReadback)(
						[&Readbacks, &ReadbackSizes, &CopiedBytes](FRHICommandListImmediate& RHICmdList)
						{
							RHICmdList.SubmitAndBlockUntilGPUIdle();
							for (auto& Pair : Readbacks)
							{
								const uint32 Bytes = ReadbackSizes.FindRef(Pair.Key);
								if (Pair.Value && Bytes > 0)
								{
									if (const void* Ptr = Pair.Value->Lock(Bytes))
									{
										TArray<uint8>& Dst = CopiedBytes.Add(Pair.Key);
										Dst.SetNumUninitialized(static_cast<int32>(Bytes));
										FMemory::Memcpy(Dst.GetData(), Ptr, Bytes);
										Pair.Value->Unlock();
									}
								}
							}
							Readbacks.Empty();
						});
					FlushRenderingCommands();

					bool bAnyDeformed = false;
					bool bAllDeformed = true;
					for (const FGroomGroupReadbackReq& Req : Reqs)
					{
						const TArray<uint8>* PosBytes = CopiedBytes.Find(Req.PosRhiBuffer);
						if (!PosBytes || PosBytes->Num() < static_cast<int32>(sizeof(FPackedHairVertex))) continue;

						FVector OffsetVec = Req.FallbackOffset;
						if (Req.OffsetRhiBuffer)
						{
							if (const TArray<uint8>* OffBytes = CopiedBytes.Find(Req.OffsetRhiBuffer))
							{
								if (OffBytes->Num() >= static_cast<int32>(sizeof(FVector4f)))
								{
									const FVector4f* Off4 = reinterpret_cast<const FVector4f*>(OffBytes->GetData());
									if (FMath::IsFinite(Off4->X) && FMath::IsFinite(Off4->Y) && FMath::IsFinite(Off4->Z))
									{
										OffsetVec = FVector(Off4->X, Off4->Y, Off4->Z);
									}
								}
							}
						}

						const int32 UnpackCount = PosBytes->Num() / static_cast<int32>(sizeof(FPackedHairVertex));
						const FPackedHairVertex* Verts = reinterpret_cast<const FPackedHairVertex*>(PosBytes->GetData());
						OutData.WorldPoints.Reserve(OutData.WorldPoints.Num() + UnpackCount);
						OutData.PointTypes.Reserve(OutData.PointTypes.Num() + UnpackCount);
						OutData.PointUCoords.Reserve(OutData.PointUCoords.Num() + UnpackCount);
						if (OutPointGroupLengthScales)
						{
							OutPointGroupLengthScales->Reserve(OutPointGroupLengthScales->Num() + UnpackCount);
						}

						for (int32 i = 0; i < UnpackCount; ++i)
						{
							const FPackedHairVertex& V = Verts[i];
							const float RawX = static_cast<float>(V.X);
							const float RawY = static_cast<float>(V.Y);
							const float RawZ = static_cast<float>(V.Z);
							const bool bRawPosInfTrim = Req.bFromDeformedVram &&
								(std::isinf(RawX) && RawX > 0.0f) &&
								(std::isinf(RawY) && RawY > 0.0f) &&
								(std::isinf(RawZ) && RawZ > 0.0f);
							if (bRawPosInfTrim)
							{
								// Bypass LocalToWorld.TransformPosition: quaternion rotation computes 0 * (+Inf) = NaN even for Identity!
								const double PosInf = std::numeric_limits<double>::infinity();
								OutData.WorldPoints.Add(FVector(PosInf, PosInf, PosInf));
							}
							else
							{
								const FVector LocalPos(
									static_cast<double>(RawX) + OffsetVec.X,
									static_cast<double>(RawY) + OffsetVec.Y,
									static_cast<double>(RawZ) + OffsetVec.Z);
								OutData.WorldPoints.Add(Req.LocalToWorld.TransformPosition(LocalPos));
							}
							OutData.PointTypes.Add(V.Type);
							OutData.PointUCoords.Add(V.UCoord);
							if (OutPointGroupLengthScales)
							{
								OutPointGroupLengthScales->Add(Req.HairLengthScale);
							}
						}
						bAnyDeformed = bAnyDeformed || Req.bFromDeformedVram;
						bAllDeformed = bAllDeformed && Req.bFromDeformedVram;
						++OutData.GroupCount;
					}
					if (OutData.WorldPoints.Num() > 0)
					{
						OutData.bReadFromGpuVram = true;
						if (OutReadFromDeformedVram)
						{
							*OutReadFromDeformedVram = (bAnyDeformed && bAllDeformed);
						}
						return true;
					}
				}
			}

			// Deterministic CPU / HairDescriptionGroups fallback (under -NullRHI or pending DDC)
			UGroomAsset* Asset = GroomComp->GroomAsset.Get();
			if (!Asset)
			{
				if (const FObjectPropertyBase* PendingProp = CastField<FObjectPropertyBase>(UGroomComponent::StaticClass()->FindPropertyByName(TEXT("GroomAssetBeingLoaded"))))
				{
					Asset = Cast<UGroomAsset>(PendingProp->GetObjectPropertyValue_InContainer(GroomComp));
				}
			}
			if (Asset)
			{
#if WITH_EDITORONLY_DATA
				const FTransform CompToWorld = GroomComp->GetComponentTransform();
				if (Asset->CanRebuildFromDescription())
				{
					const FHairDescriptionGroups& DescGroups = Asset->GetHairDescriptionGroups();
					for (const FHairDescriptionGroup& Group : DescGroups.HairGroups)
					{
						const TArray<FVector3f>& Pts = Group.Strands.StrandsPoints.PointsPosition;
						const TArray<uint16>& CurveCounts = Group.Strands.StrandsCurves.CurvesCount;
						if (Pts.Num() == 0) continue;
						OutData.WorldPoints.Reserve(OutData.WorldPoints.Num() + Pts.Num());
						OutData.PointTypes.Reserve(OutData.PointTypes.Num() + Pts.Num());
						OutData.PointUCoords.Reserve(OutData.PointUCoords.Num() + Pts.Num());

						int32 Offset = 0;
						for (uint16 Cnt : CurveCounts)
						{
							for (uint16 k = 0; k < Cnt && (Offset + k) < Pts.Num(); ++k)
							{
								OutData.WorldPoints.Add(CompToWorld.TransformPosition(FVector(Pts[Offset + k])));
								OutData.PointTypes.Add(k == 0 ? 1u : (k + 1 == Cnt ? 2u : 0u));
								OutData.PointUCoords.Add(Cnt > 1 ? static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(255.0f * static_cast<float>(k) / static_cast<float>(Cnt - 1)), 0, 255)) : 0u);
							}
							Offset += Cnt;
						}
						++OutData.GroupCount;
					}
				}
#endif
				return OutData.WorldPoints.Num() > 0;
			}
			return false;
		}

		inline bool ReadActualGpuGroomStrandsImpl(
			UPrimitiveComponent* InComp,
			FActualGpuGroomReadbackData& OutData)
		{
			return ReadActualGpuGroomStrandsInternal(InComp, OutData, nullptr);
		}

		inline void ResolveBoundParentSkinnedComponents(
			UGroomComponent* GroomComp,
			TArray<USkinnedMeshComponent*>& OutParents)
		{
			OutParents.Reset();
			if (!GroomComp) return;
			// Match UE 5.9 GroomComponent.cpp:2832-2869: walk attachment ancestry to find bound
			// USkinnedMeshComponent (and any LeaderPoseComponent driving it) so FGPUSkinCache::Dispatch()
			// populates SceneProxy->GetCachedGeometry() BEFORE RunHairBindingSurfaceUpdate reads it!
			for (USceneComponent* Curr = GroomComp->GetAttachParent(); Curr != nullptr; Curr = Curr->GetAttachParent())
			{
				if (USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Curr))
				{
					if (Skinned->GetSkinnedAsset() != nullptr)
					{
						OutParents.AddUnique(Skinned);
						if (USkinnedMeshComponent* Leader = Cast<USkinnedMeshComponent>(Skinned->LeaderPoseComponent.Get()))
						{
							if (Leader->GetSkinnedAsset() != nullptr)
							{
								OutParents.AddUnique(Leader);
							}
						}
					}
				}
			}
		}

		inline void CollectReadyGroomGuideGroups(UGroomComponent* GroomComp, TArray<bool>& OutGroupReady)
		{
			OutGroupReady.Reset();
			if (!IsValid(GroomComp)) return;
			FlushRenderingCommands();
			const uint32 NumGroups = GroomComp->GetGroupCount();
			OutGroupReady.SetNumZeroed(static_cast<int32>(NumGroups));
			for (uint32 g = 0; g < NumGroups; ++g)
			{
				const FHairGroupInstance* Inst = GroomComp->GetGroupInstance(static_cast<int32>(g));
				OutGroupReady[static_cast<int32>(g)] =
					(Inst != nullptr) &&
					Inst->Guides.IsValid() &&
					(Inst->Guides.DeformedResource != nullptr) &&
					Inst->Guides.DeformedResource->bIsInitialized &&
					Inst->Guides.DeformedResource->GetBuffer(FHairStrandsDeformedResource::EFrameType::Current).Buffer.IsValid();
			}
		}

		// Forward declaration for pre-flight zero-RBF guard before primary HairStrands view dispatch.
		inline bool HasZeroRbfGlobalInterpolationRdgCrashHazard(
			const UGroomComponent* GroomComp,
			TArray<int32>* OutAffectedGroups = nullptr);

		// Mirror Guides.DeformedResource::Current -> Previous for specified groups so multi-pass SceneCapture AOVs
		// never swap onto stale/un-primed Previous buffers under r.HairStrands.SwapType==0 (BeginOfFrame) or 1 (EndOfFrame).
		inline void MirrorGroomGuideCurrentToPrevious(
			UGroomComponent* GroomComp,
			TArrayView<const int32> GroupIndices)
		{
			if (!IsValid(GroomComp) || GroupIndices.IsEmpty()) return;
			const bool bHasHardwareRhi = !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender();
			if (!bHasHardwareRhi) return;

			struct FGuideMirrorCopy
			{
				TRefCountPtr<FRDGPooledBuffer> Src;
				TRefCountPtr<FRDGPooledBuffer> Dst;
			};
			TArray<FGuideMirrorCopy> MirrorCopies;
			const uint32 LiveGroupCount = GroomComp->GetGroupCount();
			for (int32 GroupIndex : GroupIndices)
			{
				if (GroupIndex < 0 || static_cast<uint32>(GroupIndex) >= LiveGroupCount) continue;
				const FHairGroupInstance* Inst = GroomComp->GetGroupInstance(GroupIndex);
				if (!Inst || !Inst->Guides.IsValid() || !Inst->Guides.DeformedResource || !Inst->Guides.DeformedResource->bIsInitialized) continue;
				FHairStrandsDeformedResource* DefRes = Inst->Guides.DeformedResource;
				DefRes->SetPositionOffset(
					FHairStrandsDeformedResource::EFrameType::Previous,
					DefRes->GetPositionOffset(FHairStrandsDeformedResource::EFrameType::Current));

				auto QueueMirror = [&MirrorCopies](const FRDGExternalBuffer& SrcExt, const FRDGExternalBuffer& DstExt)
				{
					if (SrcExt.Buffer.IsValid() && DstExt.Buffer.IsValid() && SrcExt.Buffer != DstExt.Buffer)
					{
						const uint64 CopyBytes = FMath::Min<uint64>(SrcExt.Buffer->GetSize(), DstExt.Buffer->GetSize());
						if (CopyBytes > 0)
						{
							MirrorCopies.Add({ SrcExt.Buffer, DstExt.Buffer });
						}
					}
				};
				QueueMirror(
					DefRes->GetBuffer(FHairStrandsDeformedResource::EFrameType::Current),
					DefRes->GetBuffer(FHairStrandsDeformedResource::EFrameType::Previous));
				QueueMirror(
					DefRes->GetPositionOffsetBuffer(FHairStrandsDeformedResource::EFrameType::Current),
					DefRes->GetPositionOffsetBuffer(FHairStrandsDeformedResource::EFrameType::Previous));
			}
			if (!MirrorCopies.IsEmpty())
			{
				ENQUEUE_RENDER_COMMAND(ADODataOpticsMirrorPrimedGroomGuides)(
					[Copies = MoveTemp(MirrorCopies)](FRHICommandListImmediate& RHICmdList)
					{
						FRDGBuilder GraphBuilder(RHICmdList);
						for (const FGuideMirrorCopy& Copy : Copies)
						{
							if (!Copy.Src.IsValid() || !Copy.Dst.IsValid()) continue;
							const uint64 CopyBytes = FMath::Min<uint64>(Copy.Src->GetSize(), Copy.Dst->GetSize());
							if (CopyBytes == 0) continue;
							FRDGBufferRef SrcBuf = GraphBuilder.RegisterExternalBuffer(Copy.Src);
							FRDGBufferRef DstBuf = GraphBuilder.RegisterExternalBuffer(Copy.Dst);
							AddCopyBufferPass(GraphBuilder, DstBuf, 0, SrcBuf, 0, CopyBytes);
							GraphBuilder.SetBufferAccessFinal(SrcBuf, ERHIAccess::SRVMask);
							GraphBuilder.SetBufferAccessFinal(DstBuf, ERHIAccess::SRVMask);
						}
						GraphBuilder.Execute();
					});
				FlushRenderingCommands();
			}
		}

		// Dispatches a lightweight 64x64 non-SceneCapture primary FSceneViewFamily pass (AllowGPUParticleUpdate()==true)
		// for GroomComp + its bound parent skeletal meshes so UE 5.9 executes EHairStrandsBookmark::ProcessGuideInterpolation
		// (populating Guides.DeformedRootResource triangles & RBF sample weights) BEFORE Niagara HairStrands DI executes.
		inline void DispatchPrimaryGuideInterpolationForBoundGroom(UGroomComponent* GroomComp)
		{
			if (!IsValid(GroomComp) || !GroomComp->IsRegistered() || IsRunningCommandlet()) return;
			if (!GroomComp->BindingAsset) return;
			if (HasZeroRbfGlobalInterpolationRdgCrashHazard(GroomComp, nullptr)) return;
			UWorld* World = GroomComp->GetWorld();
			if (!IsValid(World)) return;

			TArray<USkinnedMeshComponent*> BoundParents;
			ResolveBoundParentSkinnedComponents(GroomComp, BoundParents);
			TArray<UPrimitiveComponent*> ShowOnlyComps;
			ShowOnlyComps.Add(GroomComp);
			for (USkinnedMeshComponent* Parent : BoundParents)
			{
				if (IsValid(Parent) && Parent->IsRegistered())
				{
					ShowOnlyComps.AddUnique(Parent);
				}
			}
			const FBox GBox = GroomComp->Bounds.GetBox().IsValid
				? GroomComp->Bounds.GetBox()
				: FBox(GroomComp->GetComponentLocation() - FVector(25.0), GroomComp->GetComponentLocation() + FVector(25.0));
			const FVector Center = GBox.GetCenter();
			const double Dist = FMath::Max(GBox.GetSize().GetMax() * 2.2, 85.0);
			const FVector CamLoc = Center + FVector(0.0, Dist, 12.0);
			const FRotator CamRot = (Center - CamLoc).Rotation();
			DispatchOffscreenPrimaryViewForHairAndParticles(World, ShowOnlyComps, CamLoc, CamRot, 40.0f);
		}

		// Synchronously compile and prime any Niagara simulation components owned by UGroomComponent
		// (e.g. /HairStrands/Emitters/StableSpringsSystem or StableRodsSystem) with zero Niagara link dependency.
		// UE 5.9 UNiagaraSystem is not registered with FAssetCompilingManager, so a freshly spawned simulated groom
		// can leave NiagaraComponents in bAwaitingActivationDueToNotReady while WarmupVirtualTextures allocates
		// uninitialized Guides.DeformedResource VRAM (GroomResources.cpp:1415) and SceneCapture skips GPU particle
		// ticks (SceneView.h:1971), causing RunHairStrandsInterpolation_Strands to read garbage guide positions.
		inline void FlushAndPrimeGroomNiagaraSimulation(
			UGroomComponent* GroomComp,
			const TArray<bool>& GroupGuidesReadyBeforeWarmup)
		{
			if (!IsValid(GroomComp) || IsRunningCommandlet()) return;
			const bool bHasHardwareRhi = !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender();
			if (!bHasHardwareRhi) return;
			UWorld* World = GroomComp->GetWorld();
			if (!World) return;

			// Respect hidden groom components (GroomComponent.cpp:3830-3842 intentionally deactivates their Niagara sim).
			const AActor* Owner = GroomComp->GetOwner();
			bool bGroomHidden = !GroomComp->IsVisible() || (Owner && Owner->IsHidden());
#if WITH_EDITOR
			bGroomHidden |= (Owner && Owner->IsHiddenEd());
#endif
			if (bGroomHidden) return;

			// Populate Guides.DeformedRootResource (triangles + RBF weights) via a non-SceneCapture primary pass BEFORE
			// Niagara HairStrands DI primes guide buffers — SceneCapture2D sets bIsSceneCapture=true which skips
			// EHairStrandsBookmark::ProcessGuideInterpolation (SceneVisibility.cpp:5080) and leaves DeformedRootResource zeroed!
			DispatchPrimaryGuideInterpolationForBoundGroom(GroomComp);
			if (!IsValid(GroomComp)) return;

			const FArrayProperty* NiagaraArrProp = CastField<FArrayProperty>(
				UGroomComponent::StaticClass()->FindPropertyByName(TEXT("NiagaraComponents")));
			const FObjectPropertyBase* ElemObjProp = NiagaraArrProp ? CastField<FObjectPropertyBase>(NiagaraArrProp->Inner) : nullptr;
			if (!NiagaraArrProp || !ElemObjProp) return;

			struct FSimCompEntry
			{
				int32 GroupIndex = INDEX_NONE;
				TWeakObjectPtr<UPrimitiveComponent> Comp;
			};
			TArray<FSimCompEntry> SimComps;
			FScriptArrayHelper ArrHelper(NiagaraArrProp, NiagaraArrProp->ContainerPtrToValuePtr<void>(GroomComp));
			for (int32 i = 0; i < ArrHelper.Num(); ++i)
			{
				UPrimitiveComponent* NC = Cast<UPrimitiveComponent>(ElemObjProp->GetObjectPropertyValue(ArrHelper.GetRawPtr(i)));
				if (!IsValid(NC) || !NC->IsRegistered() || NC->GetWorld() != World) continue;
				const FObjectPropertyBase* AssetProp = FindFProperty<FObjectPropertyBase>(NC->GetClass(), TEXT("Asset"));
				if (!AssetProp || AssetProp->GetObjectPropertyValue_InContainer(NC) == nullptr) continue;
				if (NC->FindFunction(TEXT("AdvanceSimulation")) == nullptr) continue;
				SimComps.Add({ i, NC });
			}
			if (SimComps.IsEmpty()) return;

			TWeakObjectPtr<UGroomComponent> WeakGroom(GroomComp);
			// Capture bInitSimulation up front: CreateResources() and ResetSimulation() set it true and
			// UGroomComponent::TickComponent clears it false on settled live PIE grooms (GroomComponent.cpp:2056,2759,3888),
			// catching freshly spawned or reset grooms even if an earlier SceneCapture already allocated Guides.DeformedResource.
			const bool bGroomInitSimulation = GroomComp->bInitSimulation;

			// Override Niagara compile-wait, PSO precache, and GPU tick-flush CVars across activation and priming.
			// Note: UGroomComponent::CreateHairSimulation sets NiagaraComponent->SetVisibility(false) by default
			// (GroomComponent.cpp:1614), so never gate groom simulation flushing on NC->IsVisible().
			FScopedIntCVarOverrides ScopedSimCVars(/*bInFlushBeforeAndAfter=*/true);
			ScopedSimCVars.OverrideIntIf(TEXT("fx.Niagara.ForceWaitForCompilationOnActivate"), 0, 1);
			ScopedSimCVars.OverrideIntIfNotEqual(TEXT("r.PSOPrecaching"), 0);
			ScopedSimCVars.OverrideInt(TEXT("fx.Niagara.Batcher.TickFlush.Mode"), 1);
			ScopedSimCVars.OverrideInt(TEXT("fx.Niagara.Batcher.TickFlush.MaxQueuedFrames"), 1);

			struct FAdvanceSimParams
			{
				int32 TickCount;
				float TickDeltaSeconds;
			};

			bool bHasAnyActiveSim = false;
			TArray<int32> PrimedGroupIndices;
			for (const FSimCompEntry& Entry : SimComps)
			{
				UPrimitiveComponent* NC = Entry.Comp.Get();
				if (!IsValid(NC)) continue;

				const FBoolProperty* AutoDestroyProp = FindFProperty<FBoolProperty>(NC->GetClass(), TEXT("bAutoDestroy"));
				const bool bSavedAutoDestroy = AutoDestroyProp ? AutoDestroyProp->GetPropertyValue_InContainer(NC) : false;
				if (AutoDestroyProp && bSavedAutoDestroy)
				{
					AutoDestroyProp->SetPropertyValue_InContainer(NC, false);
				}
				ON_SCOPE_EXIT
				{
					if (AutoDestroyProp && bSavedAutoDestroy)
					{
						if (UPrimitiveComponent* LiveNC = Entry.Comp.Get(); IsValid(LiveNC))
						{
							AutoDestroyProp->SetPropertyValue_InContainer(LiveNC, true);
						}
					}
				};

				bool bJustActivated = false;
				// When StableSpringsSystem/StableRodsSystem was still compiling during CreateHairSimulation(),
				// UNiagaraComponent::ActivateInternal left the component inactive with ComponentTickEnabled == true
				// (bAwaitingActivationDueToNotReady). Ticking once with ForceWaitForCompilationOnActivate=1 calls
				// UNiagaraSystem::WaitForCompilationComplete(true) for both CPU VM and GPU compute shaders.
				// Suppress bAutoActivate around TickComponent so intentionally inactive solo components do not
				// spuriously re-activate via NiagaraComponent.cpp:960 while bAwaitingActivationDueToNotReady (line 933) still activates.
				if (!NC->IsActive() && NC->IsComponentTickEnabled())
				{
					const bool bSavedAutoActivate = NC->bAutoActivate;
					NC->bAutoActivate = false;
					ON_SCOPE_EXIT
					{
						if (UPrimitiveComponent* LiveNC = Entry.Comp.Get(); IsValid(LiveNC))
						{
							LiveNC->bAutoActivate = bSavedAutoActivate;
						}
					};
					FAssetCompilingManager::Get().FinishAllCompilation();
					PipelineStateCache::WaitForAllTasks();
					NC->TickComponent(1.0f / 60.0f, LEVELTICK_All, nullptr);
					FAssetCompilingManager::Get().FinishAllCompilation();
					PipelineStateCache::WaitForAllTasks();
					NC = Entry.Comp.Get();
					if (!IsValid(NC)) continue;
					bJustActivated = NC->IsActive();
				}

				if (NC->IsActive())
				{
					bHasAnyActiveSim = true;
					// Treat any group lacking an initialized Guides.DeformedResource GPU buffer prior to warmup
					// (including null DeformedResource or GroupCount==0 before lazy warmup allocation) as needing priming.
					const bool bGroupGuidesReadyBeforeWarmup =
						GroupGuidesReadyBeforeWarmup.IsValidIndex(Entry.GroupIndex) &&
						GroupGuidesReadyBeforeWarmup[Entry.GroupIndex];
					// Prime newly-activated, freshly-allocated, or un-ticked/reset simulated guide buffers (2 ticks under
					// initial ResetSimulation populates Guides.DeformedResource cleanly without resetting settled live sims).
					if (bJustActivated || !bGroupGuidesReadyBeforeWarmup || bGroomInitSimulation)
					{
						if (UFunction* AdvFn = NC->FindFunction(TEXT("AdvanceSimulation")))
						{
							if (AdvFn->ParmsSize == sizeof(FAdvanceSimParams) && AdvFn->GetReturnProperty() == nullptr)
							{
								FAdvanceSimParams Params{ 2, 1.0f / 60.0f };
								NC->ProcessEvent(AdvFn, &Params);
								NC = Entry.Comp.Get();
								if (IsValid(NC))
								{
									NC->MarkRenderDynamicDataDirty();
								}
								PrimedGroupIndices.AddUnique(Entry.GroupIndex);
							}
						}
					}
				}
			}

			if ((!PrimedGroupIndices.IsEmpty() || bHasAnyActiveSim) && WeakGroom.IsValid())
			{
				if (UWorld* LiveWorld = WeakGroom->GetWorld())
				{
					LiveWorld->SendAllEndOfFrameUpdates();
					// Flush queued GPUComputeSim Niagara ticks directly (dt=0.0f is a no-op when PendingTicks is empty).
					if (LiveWorld->FXSystem != nullptr)
					{
						static const FName NiagaraBatcherName(TEXT("FNiagaraGpuComputeDispatch"));
						if (FFXSystemInterface* NiagaraBatcher = LiveWorld->FXSystem->GetInterface(NiagaraBatcherName))
						{
							NiagaraBatcher->Tick(LiveWorld, 0.0f);
						}
					}
				}
				FlushRenderingCommands();

				// Live Niagara simulation writes only Guides.DeformedResource::Current (NiagaraDataInterfaceHairStrands.cpp:350).
				// Mirror Current -> Previous for every primed group so multi-pass SceneCapture AOVs (Depth/HDR, Normal, BaseColor)
				// never swap onto un-primed Previous buffers under r.HairStrands.SwapType==0 (BeginOfFrame) or 1 (EndOfFrame).
				if (!PrimedGroupIndices.IsEmpty() && WeakGroom.IsValid())
				{
					MirrorGroomGuideCurrentToPrevious(WeakGroom.Get(), PrimedGroupIndices);
				}
			}
		}

		// UE 5.9 Fatal D3D12 RDG Crash Pre-Flight (RenderGraphValidation.cpp:519 via GroomResources.cpp:1825 + GroomComponent.cpp:3036 + GroomManager.cpp:1030):
		// When a SkeletalMesh UGroomBindingAsset has NumInterpolationPoints <= 0 (or any built SimRootBulkDatas slot has SampleCount == 0),
		// DeformedSamplePositionsBuffer & MeshSampleWeightsBuffer remain nullptr, while GroomComponent.cpp:3036 sets LODGlobalInterpolations[LODIt] = true
		// across ALL LODs (even !LODSettings.bVisible!) whenever BindingType == Skinning && IsGlobalInterpolationEnable(GroupIt, LODIt).
		inline bool HasZeroRbfGlobalInterpolationRdgCrashHazard(
			const UGroomComponent* GroomComp,
			TArray<int32>* OutAffectedGroups)
		{
			if (OutAffectedGroups) OutAffectedGroups->Reset();
			if (!IsValid(GroomComp)) return false;

			UGroomAsset* GroomAsset = GroomComp->GroomAsset.Get();
			if (!GroomAsset)
			{
				if (const FObjectPropertyBase* PendingGroom = CastField<FObjectPropertyBase>(UGroomComponent::StaticClass()->FindPropertyByName(TEXT("GroomAssetBeingLoaded"))))
				{
					GroomAsset = Cast<UGroomAsset>(PendingGroom->GetObjectPropertyValue_InContainer(GroomComp));
				}
			}
			UGroomBindingAsset* BindingAsset = GroomComp->BindingAsset.Get();
			if (!BindingAsset)
			{
				if (const FObjectPropertyBase* PendingBind = CastField<FObjectPropertyBase>(UGroomComponent::StaticClass()->FindPropertyByName(TEXT("BindingAssetBeingLoaded"))))
				{
					BindingAsset = Cast<UGroomBindingAsset>(PendingBind->GetObjectPropertyValue_InContainer(GroomComp));
				}
			}
			if (!IsValid(GroomAsset) || !IsValid(BindingAsset)) return false;
			if (BindingAsset->GetGroomBindingType() != EGroomBindingMeshType::SkeletalMesh) return false;

			const bool bZeroRequestedPoints = (BindingAsset->GetNumInterpolationPoints() <= 0);
			const int32 MinBuiltMeshLod = FMath::Max(0, BindingAsset->GetTargetMeshUsedMinLOD());
			const int32 NumGroups = FMath::Max3(
				GroomAsset->GetNumHairGroups(),
				GroomAsset->GetHairGroupsInterpolation().Num(),
				GroomAsset->GetHairGroupsLOD().Num());
			const TArray<FHairGroupsLOD>& LodGroups = GroomAsset->GetHairGroupsLOD();

			bool bAnyGroupHazard = false;
			for (int32 g = 0; g < NumGroups; ++g)
			{
				bool bAnyLodSkinningGlobalInterp = false;
				if (LodGroups.IsValidIndex(g) && LodGroups[g].LODs.Num() > 0)
				{
					for (int32 LodIt = 0; LodIt < LodGroups[g].LODs.Num(); ++LodIt)
					{
						// Intentionally do NOT skip !LODs[LodIt].bVisible — GroomComponent.cpp:3036 registers ALL LODs!
						// Check LodSet.BindingType directly alongside GetBindingType() so -NullRHI matches D3D12 when IsHairStrandsBindingEnable() is false.
						const FHairLODSettings& LodSet = LodGroups[g].LODs[LodIt];
						if ((LodSet.BindingType == EGroomBindingType::Skinning || GroomAsset->GetBindingType(g, LodIt) == EGroomBindingType::Skinning) &&
							GroomAsset->IsGlobalInterpolationEnable(g, LodIt))
						{
							bAnyLodSkinningGlobalInterp = true;
							break;
						}
					}
				}
				else if (GroomAsset->GetEnableGlobalInterpolation())
				{
					bAnyLodSkinningGlobalInterp = true;
				}
				if (!bAnyLodSkinningGlobalInterp) continue;

				bool bGroupHasZeroSampleLod = bZeroRequestedPoints;
				if (!bGroupHasZeroSampleLod && BindingAsset->GetHairGroupsPlatformData().IsValidIndex(g))
				{
					const UGroomBindingAsset::FHairGroupPlatformData& BindGroup = BindingAsset->GetHairGroupsPlatformData()[g];
					bool bSawBuiltSimRoot = false;
					for (const FHairStrandsRootBulkData& SimRoot : BindGroup.SimRootBulkDatas)
					{
						if ((SimRoot.Header.LODIndex < 0 || SimRoot.Header.LODIndex < MinBuiltMeshLod) &&
							SimRoot.Header.RootCount == 0 && SimRoot.Header.SampleCount == 0)
						{
							continue;
						}
						bSawBuiltSimRoot = true;
						if (SimRoot.Header.SampleCount == 0)
						{
							bGroupHasZeroSampleLod = true;
							break;
						}
					}
					if (!bSawBuiltSimRoot && BindGroup.SimRootBulkDatas.IsEmpty())
					{
						bGroupHasZeroSampleLod = true;
					}
				}

				if (bGroupHasZeroSampleLod)
				{
					bAnyGroupHazard = true;
					if (OutAffectedGroups) OutAffectedGroups->AddUnique(g);
				}
			}
			return bAnyGroupHazard;
		}

		inline bool HasZeroRbfGlobalInterpolationRdgCrashHazardImpl(
			const UPrimitiveComponent* InGroomComp,
			TArray<int32>* OutAffectedGroups)
		{
			return HasZeroRbfGlobalInterpolationRdgCrashHazard(Cast<const UGroomComponent>(InGroomComp), OutAffectedGroups);
		}

		inline bool RebuildGroomBindingAndRefreshComponentImpl(
			UObject* BindingAssetObj,
			UActorComponent* GroomComponentObj)
		{
#if WITH_EDITOR
			bool bDidWork = false;
			if (UGroomBindingAsset* Binding = Cast<UGroomBindingAsset>(BindingAssetObj); IsValid(Binding))
			{
				Binding->Modify();
				Binding->Build();
				FAssetCompilingManager::Get().FinishCompilationForObjects({ Binding });
				Binding->MarkPackageDirty();
				bDidWork = true;
			}
			if (UGroomComponent* GroomComp = Cast<UGroomComponent>(GroomComponentObj);
				IsValid(GroomComp) && GroomComp->IsRegistered())
			{
				GroomComp->InvalidateAndRecreate();
				bDidWork = true;
			}
			return bDidWork;
#else
			(void)BindingAssetObj;
			(void)GroomComponentObj;
			return false;
#endif
		}

		inline FGroomValidationReport InspectGroomDataOpticsImpl(
			UPrimitiveComponent* InGroomComp,
			UPrimitiveComponent* OptionalHeadgearComponent,
			int32 Resolution,
			const FString& OptionalDiagnosticStripPngPath)
		{
			FGroomValidationReport Report;
			UGroomComponent* GroomComponent = Cast<UGroomComponent>(InGroomComp);
			if (!IsValid(GroomComponent))
			{
				Report.bPassed = false;
				Report.FailureCodes.AddUnique(TEXT("GROOM_INVALID_COMPONENT"));
				Report.SummaryLog = InGroomComp
					? FString::Printf(TEXT("[AgentDataOptics — Groom] Failed: %s is not a valid UGroomComponent."), *InGroomComp->GetName())
					: TEXT("[AgentDataOptics — Groom] Failed: GroomComponent is null.");
				return Report;
			}

			FGCObjectScopeGuard GroomGuard(GroomComponent);
			TWeakObjectPtr<UGroomComponent> WeakGroom(GroomComponent);
			TWeakObjectPtr<UPrimitiveComponent> WeakHeadgear(OptionalHeadgearComponent);
			const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);

			FCaptureSession Session(GroomComponent->GetWorld(), SafeRes);
			FAovFrame WithHairAov, WithoutHairAov;

			TArray<USkinnedMeshComponent*> BoundParentSkinnedComps;
			ResolveBoundParentSkinnedComponents(GroomComponent, BoundParentSkinnedComps);
			TArray<TWeakObjectPtr<USkinnedMeshComponent>> WeakBoundParents;
			WeakBoundParents.Reserve(BoundParentSkinnedComps.Num());
			for (USkinnedMeshComponent* ParentSkinned : BoundParentSkinnedComps)
			{
				WeakBoundParents.Add(ParentSkinned);
			}

			TArray<UPrimitiveComponent*> ShowComps;
			TArray<UPrimitiveComponent*> PrepComps;
			auto RebuildValidComponentLists = [&]()
			{
				ShowComps.Reset();
				PrepComps.Reset();
				if (UGroomComponent* LiveGroom = WeakGroom.Get(); IsValid(LiveGroom))
				{
					ShowComps.Add(LiveGroom);
					PrepComps.Add(LiveGroom);
				}
				if (OptionalHeadgearComponent)
				{
					if (UPrimitiveComponent* LiveHeadgear = WeakHeadgear.Get(); IsValid(LiveHeadgear))
					{
						ShowComps.Add(LiveHeadgear);
						PrepComps.Add(LiveHeadgear);
					}
					else
					{
						OptionalHeadgearComponent = nullptr;
					}
				}
				for (const TWeakObjectPtr<USkinnedMeshComponent>& WeakParent : WeakBoundParents)
				{
					if (USkinnedMeshComponent* LiveParent = WeakParent.Get(); IsValid(LiveParent))
					{
						PrepComps.AddUnique(LiveParent);
					}
				}
			};
			RebuildValidComponentLists();

			// Pass 1 (read-only usage flags) BEFORE FinishAllCompilation() and PrepareFrameForComponents():
			// UE 5.9 FGroomBindingCompilingManager::PostCompilation() -> FinishCacheDerivedDatas() synchronously calls
			// RecreateRenderState_Concurrent() -> CreateSceneProxy() -> CheckHairStrandsUsage() -> SetMaterialUsage(),
			// and global shader compilation completion does the same via PropagateGlobalShadersToAllPrimitives().
			bool bPrePrepareFallback = CheckComponentHasFallbackOrInvalidMaterial(GroomComponent, /*bVerifyRuntimeShaderMap=*/false);
			if (Session.HasHardwareRhi())
			{
				FAssetCompilingManager::Get().FinishAllCompilation();
				if (!IsValid(GroomComponent))
				{
					Report.SummaryLog = TEXT("[AgentDataOptics — Groom] Failed: GroomComponent became invalid during asset compilation.");
					return Report;
				}
				RebuildValidComponentLists();
				bPrePrepareFallback = bPrePrepareFallback || CheckComponentHasFallbackOrInvalidMaterial(GroomComponent, /*bVerifyRuntimeShaderMap=*/false);
				GroomComponent->UpdateBounds();
				Session.PrepareFrameForComponents(PrepComps);
				if (!IsValid(GroomComponent))
				{
					Report.SummaryLog = TEXT("[AgentDataOptics — Groom] Failed: GroomComponent became invalid during frame preparation.");
					return Report;
				}
				RebuildValidComponentLists();
				// Pre-dispatch FGPUSkinCache on bound parent skeletal meshes BEFORE HairStrands capture;
				// otherwise GroomManager.cpp:736 reads an undispatched all-zero SkinCache vertex buffer
				// and HairStrandsInterpolation.usf writes NaN to 100% of deformed strand points!
				for (const TWeakObjectPtr<USkinnedMeshComponent>& WeakParent : WeakBoundParents)
				{
					if (USkinnedMeshComponent* LiveParent = WeakParent.Get(); IsValid(LiveParent))
					{
						Session.GetOrReadGeometry(LiveParent);
					}
				}
				if (!IsValid(GroomComponent))
				{
					Report.SummaryLog = TEXT("[AgentDataOptics — Groom] Failed: GroomComponent became invalid during parent SkinCache dispatch.");
					return Report;
				}
				RebuildValidComponentLists();
			}
			Report.bHairMaterialValid = !bPrePrepareFallback && !CheckComponentHasFallbackOrInvalidMaterial(GroomComponent, Session.HasHardwareRhi());

			FActualGpuGroomReadbackData GroomData;
			TArray<float> PointGroupLengthScales;
			bool bReadFromDeformedVram = false;
			const bool bReadGroomInitial = ReadActualGpuGroomStrandsInternal(GroomComponent, GroomData, &bReadFromDeformedVram, &PointGroupLengthScales);
			FBox StrandBounds(ForceInit);
			if (bReadGroomInitial)
			{
				for (const FVector& Pt : GroomData.WorldPoints)
				{
					if (!Pt.ContainsNaN() && FMath::IsFinite(Pt.X) && FMath::IsFinite(Pt.Y) && FMath::IsFinite(Pt.Z))
					{
						StrandBounds += Pt;
					}
				}
			}

			const bool bZeroRbfRdgCrashHazard = HasZeroRbfGlobalInterpolationRdgCrashHazard(GroomComponent);
			if (bZeroRbfRdgCrashHazard)
			{
				Report.FailureCodes.AddUnique(TEXT("GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD"));
			}

			// 1. Audit Cross-Mesh UGroomBindingAsset Source vs Target RefPose offset & Multi-LOD Strands ClusterBulkData MaxLOD.
			UGroomAsset* LiveGroomAsset = GroomComponent->GroomAsset.Get();
			if (UGroomBindingAsset* BindingAsset = GroomComponent->BindingAsset.Get())
			{
				const USkeletalMesh* SrcMesh = BindingAsset->GetSourceSkeletalMesh();
				const USkeletalMesh* TgtMesh = BindingAsset->GetTargetSkeletalMesh();
				if (SrcMesh && TgtMesh && SrcMesh != TgtMesh)
				{
					struct FHeadRefTierLoc { int32 Tier = 0; FVector Loc = FVector::ZeroVector; };
					auto EvalHeadRefPoseOrigin = [](const USkeletalMesh* Skel, int32 ForceTier) -> FHeadRefTierLoc
					{
						if (!Skel) return {};
						const FReferenceSkeleton& RefSkel = Skel->GetRefSkeleton();
						auto EvalBoneCS = [&](int32 BoneIdx) -> FVector
						{
							const TArray<FTransform>& Pose = RefSkel.GetRefBonePose();
							FTransform Acc = FTransform::Identity;
							int32 Cur = BoneIdx;
							int32 Guard = 0;
							while (Cur != INDEX_NONE && Pose.IsValidIndex(Cur) && Guard++ < 256)
							{
								Acc = Acc * Pose[Cur];
								Cur = RefSkel.GetParentIndex(Cur);
							}
							return Acc.GetLocation();
						};
						auto FindLastAlphaTokenBone = [&](const TCHAR* TargetTok, const TCHAR* ExcludeSub) -> int32
						{
							for (int32 b = 0; b < RefSkel.GetRawBoneNum(); ++b)
							{
								const FString Raw = RefSkel.GetBoneName(b).ToString();
								if (Raw.Equals(TargetTok, ESearchCase::IgnoreCase)) return b;
							}
							int32 MatchIdx = INDEX_NONE;
							int32 MatchCount = 0;
							for (int32 b = 0; b < RefSkel.GetRawBoneNum(); ++b)
							{
								const FString Lower = RefSkel.GetBoneName(b).ToString().ToLower();
								if (ExcludeSub && Lower.Contains(ExcludeSub)) continue;
								FString LastTok;
								FString CurTok;
								for (int32 ci = 0; ci <= Lower.Len(); ++ci)
								{
									const TCHAR Ch = (ci < Lower.Len()) ? Lower[ci] : TEXT('\0');
									if (FChar::IsAlpha(Ch)) CurTok.AppendChar(Ch);
									else if (!CurTok.IsEmpty()) { LastTok = CurTok; CurTok.Reset(); }
								}
								if (LastTok == TargetTok) { MatchIdx = b; ++MatchCount; }
							}
							return (MatchCount == 1) ? MatchIdx : INDEX_NONE;
						};

						if (ForceTier == 0 || ForceTier == 1)
						{
							const int32 HeadIdx = FindLastAlphaTokenBone(TEXT("head"), TEXT("end"));
							if (HeadIdx != INDEX_NONE) return { 1, EvalBoneCS(HeadIdx) };
						}
						if (ForceTier == 0 || ForceTier == 2)
						{
							int32 NeckIdx = RefSkel.FindBoneIndex(FName(TEXT("neck_02")));
							if (NeckIdx == INDEX_NONE) NeckIdx = RefSkel.FindBoneIndex(FName(TEXT("neck_01")));
							if (NeckIdx == INDEX_NONE) NeckIdx = FindLastAlphaTokenBone(TEXT("neck"), TEXT("end"));
							if (NeckIdx != INDEX_NONE) return { 2, EvalBoneCS(NeckIdx) };
						}
						if (ForceTier == 0 || ForceTier == 3)
						{
							const FBox ImpBox = Skel->GetImportedBounds().GetBox();
							if (ImpBox.IsValid)
							{
								return { 3, FVector(ImpBox.GetCenter().X, ImpBox.GetCenter().Y, ImpBox.Max.Z) };
							}
						}
						return {};
					};
					FHeadRefTierLoc SrcHead = EvalHeadRefPoseOrigin(SrcMesh, 0);
					FHeadRefTierLoc TgtHead = EvalHeadRefPoseOrigin(TgtMesh, 0);
					if (SrcHead.Tier > 0 && TgtHead.Tier > 0 && SrcHead.Tier != TgtHead.Tier)
					{
						// Never compare a "head" bone against a "neck" bone or ImportedBounds Max.Z; fall back to matched Tier 3 bounds!
						SrcHead = EvalHeadRefPoseOrigin(SrcMesh, 3);
						TgtHead = EvalHeadRefPoseOrigin(TgtMesh, 3);
					}
					if (SrcHead.Tier > 0 && SrcHead.Tier == TgtHead.Tier)
					{
						Report.CrossMeshBindingRefPoseOffsetMm = static_cast<float>(FVector::Distance(SrcHead.Loc, TgtHead.Loc) * 10.0);
						if (Report.CrossMeshBindingRefPoseOffsetMm > 15.0f)
						{
							Report.FailureCodes.AddUnique(TEXT("GROOM_CROSS_MESH_BINDING_REFPOSE_OFFSET"));
						}
					}
				}
			}

			float MinConfiguredVisibleScreenSize = 1.0f;
			if (LiveGroomAsset)
			{
				const TArray<FHairGroupsLOD>& LodGroups = LiveGroomAsset->GetHairGroupsLOD();
				const TArray<FHairGroupPlatformData>& PlatDatas = LiveGroomAsset->GetHairGroupsPlatformData();
				for (int32 g = 0; g < LodGroups.Num(); ++g)
				{
					const int32 CookedClusterLods = (PlatDatas.IsValidIndex(g) && PlatDatas[g].Strands.ClusterBulkData.IsValid())
						? PlatDatas[g].Strands.ClusterBulkData.Header.LODInfos.Num()
						: INDEX_NONE;
					for (int32 l = 0; l < LodGroups[g].LODs.Num(); ++l)
					{
						const FHairLODSettings& LodSet = LodGroups[g].LODs[l];
						if (!LodSet.bVisible) continue;
						MinConfiguredVisibleScreenSize = FMath::Min(MinConfiguredVisibleScreenSize, LodSet.ScreenSize);
						if (LodSet.GeometryType == EGroomGeometryType::Strands && CookedClusterLods > 0 && l >= CookedClusterLods)
						{
							++Report.UncookedStrandsLodMismatchCount;
						}
					}
				}
				if (Report.UncookedStrandsLodMismatchCount > 0)
				{
					Report.FailureCodes.AddUnique(TEXT("GROOM_STRANDS_LOD_EXCEEDS_COOKED_CLUSTER_MAXLOD"));
				}
			}

			FBox GroomFocusBounds(ForceInit);
			float ActiveCamDist = 50.0f;
			float ActiveCamFov = 32.0f;

			if (Session.HasHardwareRhi() && !bZeroRbfRdgCrashHazard)
			{
				// Prefer live component bounds when pre-render readback was static RestResource (so animated/crouched
				// characters do not aim the camera at bind T-pose and frustum-cull the live groom!).
				const FBox CompBox = GroomComponent->Bounds.GetBox();
				FBox Bounds = (bReadFromDeformedVram && StrandBounds.IsValid)
					? StrandBounds
					: (CompBox.IsValid && CompBox.GetSize().Size() >= 1.0 ? CompBox : StrandBounds);
				if (!Bounds.IsValid || Bounds.GetSize().Size() < 1.0)
				{
					Bounds = FBox(GroomComponent->GetComponentLocation() - FVector(25.0), GroomComponent->GetComponentLocation() + FVector(25.0));
				}
				if (OptionalHeadgearComponent && OptionalHeadgearComponent->Bounds.GetBox().IsValid)
				{
					const FBox HelmB = OptionalHeadgearComponent->Bounds.GetBox();
					if (FVector::Distance(HelmB.GetCenter(), Bounds.GetCenter()) < 80.0)
					{
						Bounds += HelmB;
					}
				}
				FIntrinsicCharacterFrame GroomCamFrame;
				if (const USkinnedMeshComponent* AttachSk = Cast<USkinnedMeshComponent>(GroomComponent->GetAttachParent()))
				{
					GroomCamFrame = DeriveIntrinsicCharacterFrame(AttachSk, /*bAllowRefPoseFallback=*/true);
				}
				else if (GroomComponent->GetOwner())
				{
					GroomCamFrame = DeriveActorLookdevFrame(GroomComponent->GetOwner());
				}
				const FVector GCamLeft = !GroomCamFrame.LeftAxis.IsNearlyZero() ? GroomCamFrame.LeftAxis : FVector::ForwardVector;
				const FVector GCamFwd = !GroomCamFrame.FwdAxis.IsNearlyZero() ? GroomCamFrame.FwdAxis : FVector::RightVector;
				const FVector GCamUp = !GroomCamFrame.UpAxis.IsNearlyZero() ? GroomCamFrame.UpAxis : FVector::UpVector;

				auto ComputeGroomCam = [&](const FBox& InBounds, FVector& OutCamLoc, FRotator& OutCamRot, float& OutDist, float& OutFov)
				{
					const FVector C = InBounds.GetCenter();
					const float S = FMath::Max(static_cast<float>(InBounds.GetSize().GetMax()), 22.0f);
					OutFov = 32.0f;
					OutDist = (S * 0.68f) / FMath::Max(FMath::Tan(FMath::DegreesToRadians(OutFov * 0.5f)), 0.1f);
					OutCamLoc = C + GCamLeft * (OutDist * 0.45) + GCamFwd * (OutDist * 0.92) + GCamUp * (S * 0.12);
					OutCamRot = FRotationMatrix::MakeFromXZ((C - OutCamLoc).GetSafeNormal(), GCamUp).Rotator();
				};

				FVector CamLoc = FVector::ZeroVector;
				FRotator CamRot = FRotator::ZeroRotator;
				float Dist = 50.0f;
				float FovDeg = 32.0f;
				ComputeGroomCam(Bounds, CamLoc, CamRot, Dist, FovDeg);

				TArray<bool> GroupGuidesReadyBeforeWarmup;
				CollectReadyGroomGuideGroups(GroomComponent, GroupGuidesReadyBeforeWarmup);
				Session.WarmupVirtualTextures(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, 2, /*bEnableHairStrands=*/true);
				FlushAndPrimeGroomNiagaraSimulation(GroomComponent, GroupGuidesReadyBeforeWarmup);
				if (!IsValid(GroomComponent))
				{
					Report.SummaryLog = TEXT("[AgentDataOptics — Groom] Failed: GroomComponent became invalid during Niagara simulation warmup.");
					return Report;
				}
				RebuildValidComponentLists();

				bool bGotWithHair = Session.CaptureAovFrame(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/true, /*bHdr=*/true, WithHairAov, /*bEnableHair=*/true, /*bDisableEnvironmentBackdrop=*/true);

				// Always re-read GPU strand VRAM after HairStrands render so live DeformedResource
				// (skinning / simulation / RBF deformation) supersedes any pre-render static RestResource read.
				{
					FActualGpuGroomReadbackData PostRenderData;
					TArray<float> PostPointGroupLengthScales;
					bool bPostFromDeformedVram = false;
					if (ReadActualGpuGroomStrandsInternal(GroomComponent, PostRenderData, &bPostFromDeformedVram, &PostPointGroupLengthScales, /*bJustRenderedViaSceneCapture=*/true) &&
						PostRenderData.WorldPoints.Num() > 0 &&
						(bPostFromDeformedVram || !bReadFromDeformedVram))
					{
						GroomData = MoveTemp(PostRenderData);
						PointGroupLengthScales = MoveTemp(PostPointGroupLengthScales);
						bReadFromDeformedVram = bPostFromDeformedVram;

						// If live deformed strands shifted significantly from pre-render camera bounds, re-frame once!
						FBox LiveBounds(ForceInit);
						for (const FVector& Pt : GroomData.WorldPoints)
						{
							if (!Pt.ContainsNaN() && FMath::IsFinite(Pt.X) && FMath::IsFinite(Pt.Y) && FMath::IsFinite(Pt.Z))
							{
								LiveBounds += Pt;
							}
						}
						if (LiveBounds.IsValid && FVector::Distance(LiveBounds.GetCenter(), Bounds.GetCenter()) > FMath::Max(Bounds.GetSize().GetMax() * 0.35, 10.0))
						{
							if (OptionalHeadgearComponent && OptionalHeadgearComponent->Bounds.GetBox().IsValid &&
								FVector::Distance(OptionalHeadgearComponent->Bounds.GetBox().GetCenter(), LiveBounds.GetCenter()) < 80.0)
							{
								LiveBounds += OptionalHeadgearComponent->Bounds.GetBox();
							}
							Bounds = LiveBounds;
							ComputeGroomCam(Bounds, CamLoc, CamRot, Dist, FovDeg);
							bGotWithHair = Session.CaptureAovFrame(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/true, /*bHdr=*/true, WithHairAov, /*bEnableHair=*/true, /*bDisableEnvironmentBackdrop=*/true);
						}
					}
				}

				const bool bGotNoHair = Session.CaptureAovFrame(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/false, /*bHdr=*/true, WithoutHairAov, /*bEnableHair=*/false, /*bDisableEnvironmentBackdrop=*/true);
				const int32 ExpectedTotalPx = SafeRes * SafeRes;
				if (bGotWithHair && bGotNoHair &&
					WithHairAov.HdrColorPixels.Num() == ExpectedTotalPx &&
					WithoutHairAov.HdrColorPixels.Num() == ExpectedTotalPx &&
					WithHairAov.DepthPixels.Num() == ExpectedTotalPx &&
					WithoutHairAov.DepthPixels.Num() == ExpectedTotalPx)
				{
					Report.bReadDifferentialHairPass = true;
					const float MaxHairFgDepth = Dist * 3.0f;

					// Compute median lit foreground radiance in WithoutHairAov so specular blowout detection is
					// exposure-invariant across both dim negative-EV studio scenes and 50,000-lux unexposed SunSky maps
					// (UE 5.9 SCS_SceneColorSceneDepth forces PreExposure=1.0 without AutoExposure / EV100).
					TArray<float> FgRefLumas;
					FgRefLumas.Reserve(ExpectedTotalPx / 4);
					for (int32 i = 0; i < ExpectedTotalPx; ++i)
					{
						const float DB = WithoutHairAov.DepthPixels[i].R;
						if (FMath::IsFinite(DB) && DB > 0.5f && DB < MaxHairFgDepth)
						{
							const FLinearColor& B = WithoutHairAov.HdrColorPixels[i];
							if (FMath::IsFinite(B.R) && FMath::IsFinite(B.G) && FMath::IsFinite(B.B))
							{
								const float LumaB = 0.2126f * FMath::Max(B.R, 0.0f) + 0.7152f * FMath::Max(B.G, 0.0f) + 0.0722f * FMath::Max(B.B, 0.0f);
								if (LumaB > 0.01f)
								{
									FgRefLumas.Add(LumaB);
								}
							}
						}
					}
					float MedianFgLuma = 0.0f;
					if (FgRefLumas.Num() >= 16)
					{
						FgRefLumas.Sort();
						MedianFgLuma = FgRefLumas[FgRefLumas.Num() / 2];
					}
					// Continuous exposure-invariant floor (never discontinuous at low dark-helmet MedianFgLuma, and
					// scales smoothly on 50,000-lux unexposed SunSky maps: max(3.0 linear, 10x median lit foreground)).
					const float SpecularLumaThreshold = FMath::Max(3.0f, MedianFgLuma * 10.0f);
					const float SpecularMaxChThreshold = SpecularLumaThreshold * 1.25f;

					int32 HairOwnedPixelCount = 0;
					int32 BlownSpecularHairPx = 0;
					float PeakHairLuma = 0.0f;
					for (int32 i = 0; i < ExpectedTotalPx; ++i)
					{
						const FLinearColor& A = WithHairAov.HdrColorPixels[i];
						const FLinearColor& B = WithoutHairAov.HdrColorPixels[i];
						const float ColorDiff = FMath::Abs(A.R - B.R) + FMath::Abs(A.G - B.G) + FMath::Abs(A.B - B.B);
						const float DA = WithHairAov.DepthPixels[i].R;
						const float DB = WithoutHairAov.DepthPixels[i].R;
						const float DepthDiff = FMath::Abs(DA - DB);
						const bool bEmptyBg = (!FMath::IsFinite(DB) || DB >= MaxHairFgDepth);
						const bool bHairFgDepth = (FMath::IsFinite(DA) && DA > 0.5f && DA < MaxHairFgDepth);
						const bool bHairHitOverEmptyBg = bHairFgDepth && bEmptyBg;
						const bool bClearedEmptyBg = bEmptyBg &&
							FMath::IsFinite(B.R) && FMath::IsFinite(B.G) && FMath::IsFinite(B.B) &&
							(FMath::Abs(B.R) + FMath::Abs(B.G) + FMath::Abs(B.B)) <= 1.0e-4f;
						const float MinCloseColorDiff = bClearedEmptyBg ? 0.001f : 0.015f;
						if (ColorDiff > MinCloseColorDiff || bHairHitOverEmptyBg || (FMath::IsFinite(DepthDiff) && DepthDiff > 0.05f && DepthDiff < 500.0f))
						{
							++Report.DifferentialHairPixelCount;
							const bool bAFinite = FMath::IsFinite(A.R) && FMath::IsFinite(A.G) && FMath::IsFinite(A.B);
							const bool bBFinite = FMath::IsFinite(B.R) && FMath::IsFinite(B.G) && FMath::IsFinite(B.B);
							if (bAFinite && bBFinite)
							{
								const float AR = FMath::Max(A.R, 0.0f);
								const float AG = FMath::Max(A.G, 0.0f);
								const float AB = FMath::Max(A.B, 0.0f);
								const float BR = FMath::Max(B.R, 0.0f);
								const float BG = FMath::Max(B.G, 0.0f);
								const float BB = FMath::Max(B.B, 0.0f);
								const float PosColorDiff = FMath::Abs(AR - BR) + FMath::Abs(AG - BG) + FMath::Abs(AB - BB);
								const float MaxCh = FMath::Max3(AR, AG, AB);
								const float LumaA = 0.2126f * AR + 0.7152f * AG + 0.0722f * AB;
								const float LumaB = 0.2126f * BR + 0.7152f * BG + 0.0722f * BB;
								// Exclude hair-shadowed skin pixels, sky-dome far-plane depth mismatches, and low-coverage bright-background bleed.
								const bool bHairInFront = bHairFgDepth && FMath::IsFinite(DB) && DA < DB - 0.05f;
								const bool bHairBrightened = bHairFgDepth && (LumaA > LumaB + FMath::Max3(0.10f, MedianFgLuma * 0.35f, LumaB * 0.5f));
								const bool bVisibleHairCoverage = (LumaB <= 0.01f) || (PosColorDiff >= LumaB * 0.03f);
								if ((bHairHitOverEmptyBg || bHairInFront || bHairBrightened) && bVisibleHairCoverage)
								{
									++HairOwnedPixelCount;
									// By alpha compositing A = alpha*C_hair + (1-alpha)*B, LumaA > LumaB proves Luma_hair >= LumaA
									// with zero sky/backdrop bleed and zero threshold cliff; over cleared black backdrop (LumaB <= 0.01f)
									// hair radiance is directly observed with zero background contribution.
									const bool bHairAttributedLuma = (LumaB <= 0.01f) || (LumaA > LumaB * 1.05f + 0.05f);
									if (bHairAttributedLuma)
									{
										PeakHairLuma = FMath::Max(PeakHairLuma, LumaA);
										if (MaxCh >= SpecularMaxChThreshold && LumaA >= SpecularLumaThreshold)
										{
											++BlownSpecularHairPx;
										}
									}
								}
							}
						}
					}
					Report.PeakHairLinearLuminance = PeakHairLuma;
					Report.BlownSpecularHairPixelFraction = (HairOwnedPixelCount > 0)
						? (static_cast<float>(BlownSpecularHairPx) / static_cast<float>(HairOwnedPixelCount))
						: 0.0f;
					if (HairOwnedPixelCount >= 64 && Report.BlownSpecularHairPixelFraction > 0.15f)
					{
						Report.FailureCodes.AddUnique(TEXT("GROOM_HAIR_SPECULAR_BLOWOUT"));
					}
				}

				GroomFocusBounds = Bounds;
				ActiveCamDist = Dist;
				ActiveCamFov = FovDeg;

				if (Report.bReadDifferentialHairPass &&
					Report.bHairMaterialValid &&
					GroomData.WorldPoints.Num() > 0 &&
					Report.DifferentialHairPixelCount == 0)
				{
					Report.FailureCodes.AddUnique(TEXT("GROOM_BOUND_ZERO_VISIBLE_PIXELS"));
				}

				// Multi-distance wide-shot LOD probe (3.2x camera distance): detects ClusterBulkData MaxLOD culling / LOD 1+ bald collapse.
				if (Report.DifferentialHairPixelCount >= 24 && MinConfiguredVisibleScreenSize <= 0.20f)
				{
					const FVector Center = Bounds.GetCenter();
					const FVector OutDir = (CamLoc - Center).GetSafeNormal();
					const float WideDist = Dist * 3.2f;
					const FVector WideCamLoc = Center + (OutDir.IsNearlyZero() ? FVector(0.45, 0.92, 0.12).GetSafeNormal() : OutDir) * WideDist;
					const FRotator WideCamRot = (Center - WideCamLoc).Rotation();
					FAovFrame WideWithHair, WideNoHair;
					if (Session.CaptureAovFrame(ShowComps, WideCamLoc, WideCamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/false, /*bHdr=*/true, WideWithHair, /*bEnableHair=*/true, /*bDisableEnvironmentBackdrop=*/true) &&
						Session.CaptureAovFrame(ShowComps, WideCamLoc, WideCamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/false, /*bHdr=*/true, WideNoHair, /*bEnableHair=*/false, /*bDisableEnvironmentBackdrop=*/true) &&
						WideWithHair.HdrColorPixels.Num() == ExpectedTotalPx &&
						WideNoHair.HdrColorPixels.Num() == ExpectedTotalPx &&
						WideWithHair.DepthPixels.Num() == ExpectedTotalPx &&
						WideNoHair.DepthPixels.Num() == ExpectedTotalPx)
					{
						const float WideMaxFg = WideDist * 3.0f;
						for (int32 i = 0; i < ExpectedTotalPx; ++i)
						{
							const FLinearColor& A = WideWithHair.HdrColorPixels[i];
							const FLinearColor& B = WideNoHair.HdrColorPixels[i];
							const float ColorDiff = FMath::Abs(A.R - B.R) + FMath::Abs(A.G - B.G) + FMath::Abs(A.B - B.B);
							const float DA = WideWithHair.DepthPixels[i].R;
							const float DB = WideNoHair.DepthPixels[i].R;
							const bool bEmptyBg = (!FMath::IsFinite(DB) || DB >= WideMaxFg);
							const bool bWideHitOverBg = (FMath::IsFinite(DA) && DA > 0.5f && DA < WideMaxFg) && bEmptyBg;
							// With bDisableEnvironmentBackdrop=true, empty sky pixels clear to exact (0,0,0) with zero
							// VolumetricFog/VolumetricCloud temporal jitter. Require B itself to be cleared black (<= 1e-4f)
							// so lit depth-less translucent headgear/visors keep the full 0.015f noise margin while distant
							// dark depth-less translucent hair cards over cleared sky are still detected cleanly at 0.001f.
							const bool bClearedEmptyBg = bEmptyBg &&
								FMath::IsFinite(B.R) && FMath::IsFinite(B.G) && FMath::IsFinite(B.B) &&
								(FMath::Abs(B.R) + FMath::Abs(B.G) + FMath::Abs(B.B)) <= 1.0e-4f;
							const float MinWideColorDiff = bClearedEmptyBg ? 0.001f : 0.015f;
							if (ColorDiff > MinWideColorDiff || bWideHitOverBg || (FMath::IsFinite(DA - DB) && FMath::Abs(DA - DB) > 0.05f && FMath::Abs(DA - DB) < 500.0f))
							{
								++Report.WideShotHairPixelCount;
							}
						}
						const double Span = FMath::Max(Bounds.GetSize().GetMax(), 10.0);
						const double ApproxWideFootprintPx = (Span / FMath::Max(2.0 * WideDist * FMath::Tan(FMath::DegreesToRadians(FovDeg * 0.5)), 1.0)) * SafeRes;
						if (Report.WideShotHairPixelCount == 0 && ApproxWideFootprintPx >= 12.0)
						{
							Report.FailureCodes.AddUnique(TEXT("GROOM_DISTANCE_LOD_BALD_COLLAPSE"));
						}
					}
				}
			}

			if (GroomData.WorldPoints.Num() > 0)
			{
				Report.bReadActualGpuStrandVram = GroomData.bReadFromGpuVram;
				Report.EvaluatedGroupCount = GroomData.GroupCount;
				Report.TotalGpuControlPointCount = GroomData.WorldPoints.Num();

				// UE 5.9 HairStrandsInterpolation.usf:586, 809 intentionally writes +Inf on all 3 components for points
				// trimmed by that group's HairLengthScale < 1.0 (check per-point group scale so untrimmed groups never mask real explosions!).
				auto IsIntentionalLengthTrim = [&PointGroupLengthScales, &GroomData](int32 Idx, const FVector& P) -> bool
				{
					if (P.ContainsNaN() || !GroomData.PointUCoords.IsValidIndex(Idx)) return false;
					const float GroupLenScale = PointGroupLengthScales.IsValidIndex(Idx) ? PointGroupLengthScales[Idx] : 1.0f;
					if (GroupLenScale >= 1.0f) return false;
					const bool bAllPosInf =
						(std::isinf(P.X) && P.X > 0.0) &&
						(std::isinf(P.Y) && P.Y > 0.0) &&
						(std::isinf(P.Z) && P.Z > 0.0);
					if (!bAllPosInf) return false;
					const float U = static_cast<float>(GroomData.PointUCoords[Idx]) / 255.0f;
					return (U >= GroupLenScale - (1.0f / 255.0f));
				};

				FBox WorldBounds(ForceInit);
				for (int32 i = 0; i < GroomData.WorldPoints.Num(); ++i)
				{
					const FVector& Pt = GroomData.WorldPoints[i];
					const bool bPtFinite = !Pt.ContainsNaN() && FMath::IsFinite(Pt.X) && FMath::IsFinite(Pt.Y) && FMath::IsFinite(Pt.Z);
					if (bPtFinite)
					{
						WorldBounds += Pt;
					}
					else
					{
						if (!IsIntentionalLengthTrim(i, Pt))
						{
							++Report.ExplodedStrandSegmentCount;
						}
						continue;
					}
					const bool bIsCurveStart = (i == 0) || (GroomData.PointTypes[i] == 1u) || (GroomData.PointUCoords[i] < GroomData.PointUCoords[i - 1]);
					if (!bIsCurveStart)
					{
						const FVector& PrevPt = GroomData.WorldPoints[i - 1];
						const bool bPrevFinite = !PrevPt.ContainsNaN() && FMath::IsFinite(PrevPt.X) && FMath::IsFinite(PrevPt.Y) && FMath::IsFinite(PrevPt.Z);
						if (!bPrevFinite)
						{
							if (!IsIntentionalLengthTrim(i - 1, PrevPt))
							{
								++Report.ExplodedStrandSegmentCount;
							}
							continue;
						}
						const float StepCm = static_cast<float>(FVector::Distance(Pt, PrevPt));
						if (!FMath::IsFinite(StepCm) || StepCm > 25.0f)
						{
							++Report.ExplodedStrandSegmentCount;
						}
						if (FMath::IsFinite(StepCm))
						{
							Report.MaxStrandStepLengthCm = FMath::Max(Report.MaxStrandStepLengthCm, StepCm);
						}
					}
				}
				Report.GpuStrandsWorldBounds = WorldBounds;

				struct FGroomDefectMarker
				{
					FVector WorldPos = FVector::ZeroVector;
					uint8 Kind = 0; // 0=HelmetDomePoke(Red), 1=StrapPoke(Orange), 2=RimKink(Yellow), 3=SkullPenetration(Magenta)
				};
				TArray<FGroomDefectMarker> DefectMarkers;
				auto AddDefectMarkerCapped = [&DefectMarkers](const FVector& Pos, uint8 Kind)
				{
					if (DefectMarkers.Num() < 2048)
					{
						DefectMarkers.Add({ Pos, Kind });
					}
				};

				// Build common StrandRanges across all strands for skull SDF, strap obstacles, rim kinks, and direction checks.
				TArray<TPair<int32, int32>> AllStrandRanges;
				{
					int32 CurStart = 0;
					for (int32 i = 1; i < GroomData.WorldPoints.Num(); ++i)
					{
						const bool bStart = (GroomData.PointTypes[i] == 1u) || (GroomData.PointUCoords[i] < GroomData.PointUCoords[i - 1]);
						if (bStart)
						{
							AllStrandRanges.Add(TPair<int32, int32>(CurStart, i));
							CurStart = i;
						}
					}
					if (CurStart < GroomData.WorldPoints.Num())
					{
						AllStrandRanges.Add(TPair<int32, int32>(CurStart, GroomData.WorldPoints.Num()));
					}
				}

				// Resolve primary bound Head/Face parent component for Skull/Ear SDF & Headgear Seating audits.
				USkinnedMeshComponent* PrimaryHeadParent = nullptr;
				for (const TWeakObjectPtr<USkinnedMeshComponent>& WeakP : WeakBoundParents)
				{
					USkinnedMeshComponent* Cand = WeakP.Get();
					if (!IsValid(Cand)) continue;
					if (!PrimaryHeadParent) PrimaryHeadParent = Cand;
					const FString Lower = Cand->GetName().ToLower();
					if (Lower.Contains(TEXT("face")) || Lower.Contains(TEXT("head")))
					{
						PrimaryHeadParent = Cand;
						break;
					}
				}
				const FActualGpuMeshReadbackData* HeadGeom = PrimaryHeadParent ? Session.GetOrReadGeometry(PrimaryHeadParent) : nullptr;
				FTransform PosedHeadDeltaWorld = FTransform::Identity;
				bool bHasPosedHeadDelta = false;
				if (PrimaryHeadParent && PrimaryHeadParent->GetSkinnedAsset())
				{
					const FReferenceSkeleton& HRef = PrimaryHeadParent->GetSkinnedAsset()->GetRefSkeleton();
					int32 HBoneIdx = HRef.FindBoneIndex(FName(TEXT("head")));
					if (HBoneIdx == INDEX_NONE) HBoneIdx = HRef.FindBoneIndex(FName(TEXT("Head")));
					if (HBoneIdx != INDEX_NONE && HBoneIdx < PrimaryHeadParent->GetNumComponentSpaceTransforms())
					{
						const TArray<FTransform>& RefPoses = HRef.GetRefBonePose();
						FTransform RefHeadCS = FTransform::Identity;
						int32 CurB = HBoneIdx;
						int32 Guard = 0;
						while (CurB != INDEX_NONE && RefPoses.IsValidIndex(CurB) && Guard++ < 256)
						{
							RefHeadCS = RefHeadCS * RefPoses[CurB];
							CurB = HRef.GetParentIndex(CurB);
						}
						const FTransform ParentXf = PrimaryHeadParent->GetComponentTransform();
						const FTransform RefHeadWorld = RefHeadCS * ParentXf;
						const FTransform LiveHeadWorld = PrimaryHeadParent->GetBoneTransform(HBoneIdx, ParentXf);
						if (!RefHeadWorld.ContainsNaN() && !LiveHeadWorld.ContainsNaN())
						{
							PosedHeadDeltaWorld = RefHeadWorld.Inverse() * LiveHeadWorld;
							bHasPosedHeadDelta = !PosedHeadDeltaWorld.ContainsNaN();
						}
					}
				}
				FVector HeadUpAxis = PrimaryHeadParent
					? PrimaryHeadParent->GetComponentTransform().TransformVector(FVector::UpVector).GetSafeNormal()
					: GroomComponent->GetComponentTransform().TransformVector(FVector::UpVector).GetSafeNormal();
				if (HeadUpAxis.IsNearlyZero()) HeadUpAxis = FVector::UpVector;
				if (bHasPosedHeadDelta)
				{
					const FVector PosedUp = PosedHeadDeltaWorld.TransformVectorNoScale(HeadUpAxis).GetSafeNormal();
					if (!PosedUp.IsNearlyZero()) HeadUpAxis = PosedUp;
				}

				// 2a. Bound Skull / Ear welded-triangle SDF (catches p==0 scalp root detachment & interior cranium/ear penetration).
				if (HeadGeom && HeadGeom->WorldPositions.Num() >= 4 && HeadGeom->Indices.Num() >= 3 && WorldBounds.IsValid)
				{
					const FBox QueryHeadWindow = WorldBounds.ExpandBy(8.0);
					constexpr double SkullWeldCm = 0.05;
					constexpr double SkullWeldSq = SkullWeldCm * SkullWeldCm;
					const FVector SkullOrigin = QueryHeadWindow.GetCenter();

					TArray<int32> HeadToWeld;
					HeadToWeld.Init(INDEX_NONE, HeadGeom->WorldPositions.Num());
					TArray<FVector> SkullWeldPos;
					TMap<FInt64Vector, TArray<int32>> SkullWeldMap;
					for (int32 hv = 0; hv < HeadGeom->WorldPositions.Num(); ++hv)
					{
						if (HeadGeom->ValidSectionVertexMask.IsValidIndex(hv) && !HeadGeom->ValidSectionVertexMask[hv]) continue;
						const FVector& HP = HeadGeom->WorldPositions[hv];
						if (HP.ContainsNaN() || !QueryHeadWindow.IsInsideOrOn(HP)) continue;
						const FInt64Vector Key(
							FMath::FloorToInt64((HP.X - SkullOrigin.X) / SkullWeldCm),
							FMath::FloorToInt64((HP.Y - SkullOrigin.Y) / SkullWeldCm),
							FMath::FloorToInt64((HP.Z - SkullOrigin.Z) / SkullWeldCm));
						int32 Found = INDEX_NONE;
						for (int64 dz = -1; dz <= 1 && Found == INDEX_NONE; ++dz)
						{
							for (int64 dy = -1; dy <= 1 && Found == INDEX_NONE; ++dy)
							{
								for (int64 dx = -1; dx <= 1 && Found == INDEX_NONE; ++dx)
								{
									if (const TArray<int32>* B = SkullWeldMap.Find(Key + FInt64Vector(dx, dy, dz)))
									{
										for (int32 Cand : *B)
										{
											if (FVector::DistSquared(HP, SkullWeldPos[Cand]) <= SkullWeldSq)
											{
												Found = Cand;
												break;
											}
										}
									}
								}
							}
						}
						if (Found != INDEX_NONE) HeadToWeld[hv] = Found;
						else
						{
							const int32 NewW = SkullWeldPos.Add(HP);
							SkullWeldMap.FindOrAdd(Key).Add(NewW);
							HeadToWeld[hv] = NewW;
						}
					}

					struct FSkullTri
					{
						FVector P0, P1, P2, FaceN;
						int32 W0, W1, W2;
						bool bTouchesOpenRim = false;
					};
					TArray<FSkullTri> SkullTris;
					TArray<FVector> WeldPseudoN;
					WeldPseudoN.Init(FVector::ZeroVector, SkullWeldPos.Num());
					TMap<uint64, int32> SkullEdgeUse;
					auto MakeSkullEdge = [](int32 A, int32 B) -> uint64
					{
						return (static_cast<uint64>(static_cast<uint32>(FMath::Min(A, B))) << 32) | static_cast<uint32>(FMath::Max(A, B));
					};

					for (int32 t = 0; t + 2 < HeadGeom->Indices.Num(); t += 3)
					{
						const int32 I0 = static_cast<int32>(HeadGeom->Indices[t]);
						const int32 I1 = static_cast<int32>(HeadGeom->Indices[t + 1]);
						const int32 I2 = static_cast<int32>(HeadGeom->Indices[t + 2]);
						if (!HeadToWeld.IsValidIndex(I0) || !HeadToWeld.IsValidIndex(I1) || !HeadToWeld.IsValidIndex(I2)) continue;
						const int32 W0 = HeadToWeld[I0], W1 = HeadToWeld[I1], W2 = HeadToWeld[I2];
						if (W0 == INDEX_NONE || W1 == INDEX_NONE || W2 == INDEX_NONE || W0 == W1 || W1 == W2 || W2 == W0) continue;
						const FVector& P0 = HeadGeom->WorldPositions[I0];
						const FVector& P1 = HeadGeom->WorldPositions[I1];
						const FVector& P2 = HeadGeom->WorldPositions[I2];
						// UE left-handed outward cross product matches SoftwareRasterizeAovFrame & FBodyTriGrid
						const FVector RawCross = FVector::CrossProduct(P2 - P0, P1 - P0);
						const double Len = RawCross.Size();
						if (Len <= 1.0e-8) continue;
						const FVector FN = RawCross / Len;
						SkullTris.Add({ P0, P1, P2, FN, W0, W1, W2, false });
						WeldPseudoN[W0] += RawCross;
						WeldPseudoN[W1] += RawCross;
						WeldPseudoN[W2] += RawCross;
						++SkullEdgeUse.FindOrAdd(MakeSkullEdge(W0, W1));
						++SkullEdgeUse.FindOrAdd(MakeSkullEdge(W1, W2));
						++SkullEdgeUse.FindOrAdd(MakeSkullEdge(W2, W0));
					}
					for (FVector& PN : WeldPseudoN) PN = PN.GetSafeNormal();

					if (SkullTris.Num() >= 8)
					{
						TBitArray<> SkullBoundaryVert(false, SkullWeldPos.Num());
						for (const TPair<uint64, int32>& KV : SkullEdgeUse)
						{
							if (KV.Value == 1)
							{
								const int32 A = static_cast<int32>(KV.Key >> 32);
								const int32 B = static_cast<int32>(KV.Key & 0xFFFFFFFFu);
								if (SkullBoundaryVert.IsValidIndex(A)) SkullBoundaryVert[A] = true;
								if (SkullBoundaryVert.IsValidIndex(B)) SkullBoundaryVert[B] = true;
							}
						}

						constexpr double SkullCellCm = 3.5;
						TMap<FInt64Vector, TArray<int32>> SkullGrid;
						for (int32 ti = 0; ti < SkullTris.Num(); ++ti)
						{
							FSkullTri& ST = SkullTris[ti];
							ST.bTouchesOpenRim = SkullBoundaryVert[ST.W0] || SkullBoundaryVert[ST.W1] || SkullBoundaryVert[ST.W2];
							const FVector TMin = ST.P0.ComponentMin(ST.P1).ComponentMin(ST.P2);
							const FVector TMax = ST.P0.ComponentMax(ST.P1).ComponentMax(ST.P2);
							const int64 MinX = FMath::FloorToInt64((TMin.X - SkullOrigin.X) / SkullCellCm);
							const int64 MaxX = FMath::FloorToInt64((TMax.X - SkullOrigin.X) / SkullCellCm);
							const int64 MinY = FMath::FloorToInt64((TMin.Y - SkullOrigin.Y) / SkullCellCm);
							const int64 MaxY = FMath::FloorToInt64((TMax.Y - SkullOrigin.Y) / SkullCellCm);
							const int64 MinZ = FMath::FloorToInt64((TMin.Z - SkullOrigin.Z) / SkullCellCm);
							const int64 MaxZ = FMath::FloorToInt64((TMax.Z - SkullOrigin.Z) / SkullCellCm);
							if ((MaxX - MinX + 1) * (MaxY - MinY + 1) * (MaxZ - MinZ + 1) <= 128)
							{
								for (int64 cz = MinZ; cz <= MaxZ; ++cz)
									for (int64 cy = MinY; cy <= MaxY; ++cy)
										for (int64 cx = MinX; cx <= MaxX; ++cx)
											SkullGrid.FindOrAdd(FInt64Vector(cx, cy, cz)).Add(ti);
							}
						}

						const int32 SkullStrandStride = FMath::Max(1, AllStrandRanges.Num() / 2048);
						int32 SampledRootCount = 0;
						for (int32 sIdx = 0; sIdx < AllStrandRanges.Num(); sIdx += SkullStrandStride)
						{
							const int32 RStart = AllStrandRanges[sIdx].Key;
							const int32 REnd = AllStrandRanges[sIdx].Value;
							for (int32 p = RStart; p < REnd; ++p)
							{
								const FVector& SP = GroomData.WorldPoints[p];
								if (SP.ContainsNaN() || !FMath::IsFinite(SP.X) || !FMath::IsFinite(SP.Y) || !FMath::IsFinite(SP.Z)) continue;
								const FInt64Vector CKey(
									FMath::FloorToInt64((SP.X - SkullOrigin.X) / SkullCellCm),
									FMath::FloorToInt64((SP.Y - SkullOrigin.Y) / SkullCellCm),
									FMath::FloorToInt64((SP.Z - SkullOrigin.Z) / SkullCellCm));
								double BestD2 = DBL_MAX;
								int32 BestT = INDEX_NONE;
								FVector BestCP = FVector::ZeroVector;
								TArray<int32, TInlineAllocator<64>> LocalSkullTriCands;
								for (int64 dz = -1; dz <= 1; ++dz)
								{
									for (int64 dy = -1; dy <= 1; ++dy)
									{
										for (int64 dx = -1; dx <= 1; ++dx)
										{
											if (const TArray<int32>* Bucket = SkullGrid.Find(CKey + FInt64Vector(dx, dy, dz)))
											{
												for (int32 ti : *Bucket)
												{
													LocalSkullTriCands.AddUnique(ti);
													const FSkullTri& ST = SkullTris[ti];
													const FVector CP = FMath::ClosestPointOnTriangleToPoint(SP, ST.P0, ST.P1, ST.P2);
													const double D2 = FVector::DistSquared(SP, CP);
													if (D2 < BestD2)
													{
														BestD2 = D2;
														BestT = ti;
														BestCP = CP;
													}
												}
											}
										}
									}
								}
								if (p == RStart)
								{
									++SampledRootCount;
									const float RootDistMm = (BestT != INDEX_NONE) ? static_cast<float>(FMath::Sqrt(BestD2) * 10.0) : 50.0f;
									Report.MaxScalpRootDistanceMm = FMath::Max(Report.MaxScalpRootDistanceMm, RootDistMm);
									if (RootDistMm > 15.0f)
									{
										++Report.DetachedScalpRootCount;
									}
								}
								else if (BestT != INDEX_NONE && BestD2 <= 9.0) // <= 3.0 cm inside cranium/ear shell
								{
									const FSkullTri& ST = SkullTris[BestT];
									if (!ST.bTouchesOpenRim)
									{
										const FVector Bary = FMath::ComputeBaryCentric2D(BestCP, ST.P0, ST.P1, ST.P2);
										FVector InterpN = (WeldPseudoN[ST.W0] * Bary.X + WeldPseudoN[ST.W1] * Bary.Y + WeldPseudoN[ST.W2] * Bary.Z).GetSafeNormal();
										if (InterpN.IsNearlyZero()) InterpN = ST.FaceN;
										const double SignedCm = FVector::DotProduct(SP - BestCP, InterpN);
										if (SignedCm < -0.25) // > 2.5 mm inward penetration into closed cranium/ear
										{
											// 1D signed solid-winding confirmation along SP -> BestCP prevents strands sitting
											// OUTSIDE behind a thin ear pinna or in an ear-to-skull crevice from false-flagging!
											const FVector OutRayDir = (BestCP - SP).GetSafeNormal();
											const bool bConfirmedInsideSkull = ConfirmInteriorPointBySignedRayWinding(
												SP,
												OutRayDir,
												4.5,
												LocalSkullTriCands,
												[&SkullTris](int32 TIdx, FVector& OutP0, FVector& OutP1, FVector& OutP2, FVector& OutN) -> bool
												{
													const FSkullTri& Tri = SkullTris[TIdx];
													OutP0 = Tri.P0;
													OutP1 = Tri.P1;
													OutP2 = Tri.P2;
													OutN = Tri.FaceN;
													return !OutN.IsNearlyZero();
												});
											if (bConfirmedInsideSkull)
											{
												++Report.InteriorSkullPenetratingPointCount;
												Report.MaxInteriorSkullPenetrationMm = FMath::Max(
													Report.MaxInteriorSkullPenetrationMm,
													static_cast<float>(-SignedCm * 10.0));
												AddDefectMarkerCapped(SP, 3u);
											}
										}
									}
								}
							}
						}
						if (SampledRootCount >= 8 && Report.DetachedScalpRootCount > FMath::Max(4, SampledRootCount / 8))
						{
							Report.FailureCodes.AddUnique(TEXT("GROOM_SCALP_ROOT_DETACHMENT"));
						}
						if (Report.InteriorSkullPenetratingPointCount > 0)
						{
							Report.FailureCodes.AddUnique(TEXT("GROOM_INTERIOR_SKULL_OR_EAR_PENETRATION"));
						}
					}
				}

				// 2b. Updo-to-Mullet 180-degree root-to-tip vertical direction inversion vs Rest pose (when simulation is off).
				if (bReadFromDeformedVram && LiveGroomAsset && AllStrandRanges.Num() >= 8)
				{
					bool bAnySimActive = false;
					for (int32 g = 0; g < static_cast<int32>(GroomComponent->GetGroupCount()); ++g)
					{
						if (LiveGroomAsset->IsSimulationEnable(g, 0) || GroomComponent->IsSimulationEnable(g, 0))
						{
							bAnySimActive = true;
							break;
						}
					}
#if WITH_EDITORONLY_DATA
					if (!bAnySimActive && LiveGroomAsset->CanRebuildFromDescription())
					{
						const FHairDescriptionGroups& DescGroups = LiveGroomAsset->GetHairDescriptionGroups();
						TArray<FVector> RestRootToTipDirs;
						const bool bApplyHeadDeltaToRest = bHasPosedHeadDelta &&
							(GroomComponent->GetAttachParent() == PrimaryHeadParent) &&
							GroomComponent->GetAttachSocketName().IsNone();
						const FTransform GroomXf = bApplyHeadDeltaToRest
							? (GroomComponent->GetComponentTransform() * PosedHeadDeltaWorld)
							: GroomComponent->GetComponentTransform();
						for (const FHairDescriptionGroup& DG : DescGroups.HairGroups)
						{
							const TArray<FVector3f>& Pts = DG.Strands.StrandsPoints.PointsPosition;
							const TArray<uint16>& Counts = DG.Strands.StrandsCurves.CurvesCount;
							int32 Off = 0;
							for (uint16 Cnt : Counts)
							{
								if (Cnt >= 2 && (Off + Cnt) <= Pts.Num())
								{
									const FVector R0 = GroomXf.TransformPosition(FVector(Pts[Off]));
									const FVector R1 = GroomXf.TransformPosition(FVector(Pts[Off + Cnt - 1]));
									RestRootToTipDirs.Add(R1 - R0);
								}
								Off += Cnt;
							}
						}
						if (RestRootToTipDirs.Num() == AllStrandRanges.Num())
						{
							int32 UpdoStrandCount = 0;
							for (int32 s = 0; s < AllStrandRanges.Num(); ++s)
							{
								const FVector& RestVec = RestRootToTipDirs[s];
								const double RestUp = FVector::DotProduct(RestVec, HeadUpAxis);
								if (RestUp > 4.0) // Genuine upward-swept updo/bun strand (> 4 cm rise)
								{
									++UpdoStrandCount;
									const int32 RS = AllStrandRanges[s].Key;
									const int32 RE = AllStrandRanges[s].Value;
									if (RE - RS >= 2)
									{
										const FVector& L0 = GroomData.WorldPoints[RS];
										const FVector& L1 = GroomData.WorldPoints[RE - 1];
										if (FMath::IsFinite(L0.X) && FMath::IsFinite(L1.X))
										{
											const FVector LiveVec = L1 - L0;
											const double LiveUp = FVector::DotProduct(LiveVec, HeadUpAxis);
											if (LiveUp < -4.0 &&
												FVector::DotProduct(RestVec.GetSafeNormal(), LiveVec.GetSafeNormal()) < -0.5)
											{
												++Report.InvertedDirectionStrandCount;
											}
										}
									}
								}
							}
							if (UpdoStrandCount >= 8 && Report.InvertedDirectionStrandCount > FMath::Max(4, UpdoStrandCount / 6))
							{
								Report.FailureCodes.AddUnique(TEXT("GROOM_UPDO_MULLET_DIRECTION_INVERSION"));
							}
						}
					}
#endif
				}

				if (OptionalHeadgearComponent)
				{
					if (const FActualGpuMeshReadbackData* HelmetGeom = Session.GetOrReadGeometry(OptionalHeadgearComponent))
					{
						auto IsFiniteHelmetVec = [](const FVector& V) -> bool
						{
							return !V.ContainsNaN() && FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z);
						};

						// Use headgear's local Up axis (not hardcoded world Z) so tilted/prone characters evaluate accurately!
						FVector HelmetUpAxis = OptionalHeadgearComponent->GetComponentTransform().TransformVector(FVector::UpVector).GetSafeNormal();
						if (HelmetUpAxis.IsNearlyZero()) HelmetUpAxis = FVector::UpVector;

						FBox HelmetBox(ForceInit);
						double HelmetMinUp = DBL_MAX, HelmetMaxUp = -DBL_MAX;
						for (int32 hv = 0; hv < HelmetGeom->WorldPositions.Num(); ++hv)
						{
							if (!HelmetGeom->ValidSectionVertexMask.IsValidIndex(hv) || HelmetGeom->ValidSectionVertexMask[hv])
							{
								const FVector& HP = HelmetGeom->WorldPositions[hv];
								if (IsFiniteHelmetVec(HP))
								{
									HelmetBox += HP;
									const double UVal = FVector::DotProduct(HP, HelmetUpAxis);
									HelmetMinUp = FMath::Min(HelmetMinUp, UVal);
									HelmetMaxUp = FMath::Max(HelmetMaxUp, UVal);
								}
							}
						}
						if (HelmetBox.IsValid)
						{
							FVector HelmetCenter = HelmetBox.GetCenter();
							double HelmetMaxRad = HelmetBox.GetExtent().Size();
							double CrownMinUp = HelmetMinUp + (HelmetMaxUp - HelmetMinUp) * 0.25;

							// 27-neighbor spatial vertex weld (0.5 mm tolerance) so centerline UV seams at X==HelmetCenter.X never split!
							constexpr double WeldGridCm = 0.05;
							constexpr double WeldTolSq = WeldGridCm * WeldGridCm;
							TArray<int32> VertToWeldId;
							VertToWeldId.Init(INDEX_NONE, HelmetGeom->WorldPositions.Num());
							TArray<FVector> WeldRepPos;
							WeldRepPos.Reserve(HelmetGeom->WorldPositions.Num());
							TMap<FInt64Vector, TArray<int32>> WeldCellToIds;
							WeldCellToIds.Reserve(HelmetGeom->WorldPositions.Num());
							for (int32 hv = 0; hv < HelmetGeom->WorldPositions.Num(); ++hv)
							{
								if (HelmetGeom->ValidSectionVertexMask.IsValidIndex(hv) && !HelmetGeom->ValidSectionVertexMask[hv]) continue;
								const FVector& HP = HelmetGeom->WorldPositions[hv];
								if (!IsFiniteHelmetVec(HP)) continue;
								const FInt64Vector BaseKey(
									FMath::FloorToInt64((HP.X - HelmetCenter.X) / WeldGridCm),
									FMath::FloorToInt64((HP.Y - HelmetCenter.Y) / WeldGridCm),
									FMath::FloorToInt64((HP.Z - HelmetCenter.Z) / WeldGridCm));
								int32 FoundId = INDEX_NONE;
								for (int64 dz = -1; dz <= 1 && FoundId == INDEX_NONE; ++dz)
								{
									for (int64 dy = -1; dy <= 1 && FoundId == INDEX_NONE; ++dy)
									{
										for (int64 dx = -1; dx <= 1 && FoundId == INDEX_NONE; ++dx)
										{
											if (const TArray<int32>* Bucket = WeldCellToIds.Find(BaseKey + FInt64Vector(dx, dy, dz)))
											{
												for (int32 CandId : *Bucket)
												{
													if (FVector::DistSquared(HP, WeldRepPos[CandId]) <= WeldTolSq)
													{
														FoundId = CandId;
														break;
													}
												}
											}
										}
									}
								}
								if (FoundId != INDEX_NONE)
								{
									VertToWeldId[hv] = FoundId;
								}
								else
								{
									const int32 NewId = WeldRepPos.Add(HP);
									WeldCellToIds.FindOrAdd(BaseKey).Add(NewId);
									VertToWeldId[hv] = NewId;
								}
							}
							const int32 NextWeldId = WeldRepPos.Num();

							struct FHelmetTri
							{
								FVector P0 = FVector::ZeroVector;
								FVector P1 = FVector::ZeroVector;
								FVector P2 = FVector::ZeroVector;
								FVector FaceNormal = FVector::UpVector;
								int32 W0 = INDEX_NONE;
								int32 W1 = INDEX_NONE;
								int32 W2 = INDEX_NONE;
								uint8 BoundaryEdgeMask = 0; // bit 0: (0,1), bit 1: (1,2), bit 2: (2,0)
								uint8 BoundaryVertMask = 0; // bit 0: W0, bit 1: W1, bit 2: W2
							};

							auto MakeEdgeKey = [](int32 A, int32 B) -> uint64
							{
								const uint32 Lo = static_cast<uint32>(FMath::Min(A, B));
								const uint32 Hi = static_cast<uint32>(FMath::Max(A, B));
								return (static_cast<uint64>(Lo) << 32) | static_cast<uint64>(Hi);
							};

							TArray<FHelmetTri> HelmetTris;
							HelmetTris.Reserve(HelmetGeom->Indices.Num() / 3);
							TMap<uint64, int32> EdgeUseCount;
							EdgeUseCount.Reserve(HelmetGeom->Indices.Num());

							for (int32 t = 0; t + 2 < HelmetGeom->Indices.Num(); t += 3)
							{
								const int32 I0 = static_cast<int32>(HelmetGeom->Indices[t]);
								const int32 I1 = static_cast<int32>(HelmetGeom->Indices[t + 1]);
								const int32 I2 = static_cast<int32>(HelmetGeom->Indices[t + 2]);
								if (!HelmetGeom->WorldPositions.IsValidIndex(I0) || !HelmetGeom->WorldPositions.IsValidIndex(I1) || !HelmetGeom->WorldPositions.IsValidIndex(I2)) continue;
								const int32 W0 = VertToWeldId[I0];
								const int32 W1 = VertToWeldId[I1];
								const int32 W2 = VertToWeldId[I2];
								if (W0 == INDEX_NONE || W1 == INDEX_NONE || W2 == INDEX_NONE) continue;
								if (W0 == W1 || W1 == W2 || W2 == W0) continue;

								const FVector& P0 = HelmetGeom->WorldPositions[I0];
								const FVector& P1 = HelmetGeom->WorldPositions[I1];
								const FVector& P2 = HelmetGeom->WorldPositions[I2];
								const FVector FaceN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
								if (FaceN.IsNearlyZero()) continue;

								FHelmetTri& Tri = HelmetTris.AddDefaulted_GetRef();
								Tri.P0 = P0;
								Tri.P1 = P1;
								Tri.P2 = P2;
								Tri.FaceNormal = FaceN;
								Tri.W0 = W0;
								Tri.W1 = W1;
								Tri.W2 = W2;

								++EdgeUseCount.FindOrAdd(MakeEdgeKey(W0, W1));
								++EdgeUseCount.FindOrAdd(MakeEdgeKey(W1, W2));
								++EdgeUseCount.FindOrAdd(MakeEdgeKey(W2, W0));
							}

							// Isolate the primary helmet shell component(s) via connected-component Union-Find over welded vertices.
							// Real game helmets bundle the main double-walled Kevlar/plate dome with smaller disconnected sub-parts:
							// open-backed interior Velcro foam pads, side screw bolts, buckles, and dangling chinstraps.
							// Secondary exterior chinstraps/buckles/webbing extending below the crown are retained separately
							// in SecondaryStrapTris so cheek/chinstrap hair interpenetration is caught cleanly!
							TArray<FHelmetTri> SecondaryStrapTris;
							int32 OpenBoundaryEdgeCount = 0;
							{
								TArray<int32> DsuParent;
								DsuParent.SetNumUninitialized(NextWeldId);
								for (int32 wi = 0; wi < NextWeldId; ++wi)
								{
									DsuParent[wi] = wi;
								}
								auto FindDsuRoot = [&DsuParent](int32 X) -> int32
								{
									int32 R = X;
									while (DsuParent[R] != R) R = DsuParent[R];
									while (DsuParent[X] != R)
									{
										const int32 Next = DsuParent[X];
										DsuParent[X] = R;
										X = Next;
									}
									return R;
								};
								auto UnionDsu = [&DsuParent, &FindDsuRoot](int32 A, int32 B)
								{
									const int32 RA = FindDsuRoot(A);
									const int32 RB = FindDsuRoot(B);
									if (RA != RB) DsuParent[RB] = RA;
								};
								for (const FHelmetTri& Tri : HelmetTris)
								{
									UnionDsu(Tri.W0, Tri.W1);
									UnionDsu(Tri.W1, Tri.W2);
								}
								TMap<int32, int32> RootToComp;
								TArray<double> CompArea;
								TArray<int32> CompOpenEdges;
								double TotalHelmetArea = 0.0;
								for (const FHelmetTri& Tri : HelmetTris)
								{
									const int32 Root = FindDsuRoot(Tri.W0);
									int32* FoundComp = RootToComp.Find(Root);
									const int32 CompIdx = FoundComp ? *FoundComp : RootToComp.Add(Root, CompArea.Add(0.0));
									if (CompOpenEdges.Num() <= CompIdx) CompOpenEdges.SetNumZeroed(CompIdx + 1);
									const double TriArea = 0.5 * FVector::CrossProduct(Tri.P2 - Tri.P0, Tri.P1 - Tri.P0).Size();
									CompArea[CompIdx] += TriArea;
									TotalHelmetArea += TriArea;
								}
								for (const TPair<uint64, int32>& EdgePair : EdgeUseCount)
								{
									if (EdgePair.Value == 1)
									{
										const int32 A = static_cast<int32>(EdgePair.Key >> 32);
										if (DsuParent.IsValidIndex(A))
										{
											if (const int32* CompIdx = RootToComp.Find(FindDsuRoot(A)))
											{
												++CompOpenEdges[*CompIdx];
											}
										}
									}
								}
								int32 PrimaryCompIdx = INDEX_NONE;
								double PrimaryCompArea = 0.0;
								for (int32 c = 0; c < CompArea.Num(); ++c)
								{
									if (CompArea[c] > PrimaryCompArea)
									{
										PrimaryCompArea = CompArea[c];
										PrimaryCompIdx = c;
									}
								}
								if (PrimaryCompIdx != INDEX_NONE && CompArea.Num() > 1 && TotalHelmetArea > 1.0e-6)
								{
									const bool bPrimaryIsClosed = (CompOpenEdges[PrimaryCompIdx] == 0);
									TBitArray<> KeepComp(false, CompArea.Num());
									double SelectedArea = 0.0;
									int32 SelectedOpenEdges = 0;
									int32 KeptCompCount = 0;
									for (int32 c = 0; c < CompArea.Num(); ++c)
									{
										if (CompArea[c] >= PrimaryCompArea * 0.25 && (!bPrimaryIsClosed || CompOpenEdges[c] == 0))
										{
											KeepComp[c] = true;
											SelectedArea += CompArea[c];
											SelectedOpenEdges += CompOpenEdges[c];
											++KeptCompCount;
										}
									}
									// Require a substantive primary dome shell (>= 20% of total area, selected >= 35%) and at least
									// one dropped accessory sub-part before filtering — protects unwelded triangle-soup meshes and
									// multi-plate lamellar helmets while still stripping tiny open-backed bolts, interior pads, and straps.
									if (PrimaryCompArea >= TotalHelmetArea * 0.20 && SelectedArea >= TotalHelmetArea * 0.35 && KeptCompCount < CompArea.Num())
									{
										TArray<FHelmetTri> FilteredTris;
										FilteredTris.Reserve(HelmetTris.Num());
										FBox ShellBox(ForceInit);
										double ShellMinUp = DBL_MAX;
										double ShellMaxUp = -DBL_MAX;
										for (const FHelmetTri& Tri : HelmetTris)
										{
											const int32* CompIdx = RootToComp.Find(FindDsuRoot(Tri.W0));
											if (CompIdx && KeepComp[*CompIdx])
											{
												FilteredTris.Add(Tri);
												ShellBox += Tri.P0;
												ShellBox += Tri.P1;
												ShellBox += Tri.P2;
												ShellMinUp = FMath::Min(ShellMinUp, FMath::Min3(
													FVector::DotProduct(Tri.P0, HelmetUpAxis),
													FVector::DotProduct(Tri.P1, HelmetUpAxis),
													FVector::DotProduct(Tri.P2, HelmetUpAxis)));
												ShellMaxUp = FMath::Max(ShellMaxUp, FMath::Max3(
													FVector::DotProduct(Tri.P0, HelmetUpAxis),
													FVector::DotProduct(Tri.P1, HelmetUpAxis),
													FVector::DotProduct(Tri.P2, HelmetUpAxis)));
											}
										}
										if (FilteredTris.Num() > 0 && ShellBox.IsValid)
										{
											const double StrapCutoffUp = ShellMinUp + (ShellMaxUp - ShellMinUp) * 0.35;
											for (const FHelmetTri& Tri : HelmetTris)
											{
												const int32* CompIdx = RootToComp.Find(FindDsuRoot(Tri.W0));
												if (CompIdx && !KeepComp[*CompIdx])
												{
													const double TriMinU = FMath::Min3(
														FVector::DotProduct(Tri.P0, HelmetUpAxis),
														FVector::DotProduct(Tri.P1, HelmetUpAxis),
														FVector::DotProduct(Tri.P2, HelmetUpAxis));
													// Retain cheek/chin straps & exterior rim buckles while excluding high interior crown Velcro foam pads
													if (TriMinU <= StrapCutoffUp)
													{
														SecondaryStrapTris.Add(Tri);
													}
												}
											}
											HelmetTris = MoveTemp(FilteredTris);
											HelmetBox = ShellBox;
											HelmetMinUp = ShellMinUp;
											HelmetMaxUp = ShellMaxUp;
											HelmetCenter = HelmetBox.GetCenter();
											HelmetMaxRad = HelmetBox.GetExtent().Size();
											CrownMinUp = HelmetMinUp + (HelmetMaxUp - HelmetMinUp) * 0.25;
											OpenBoundaryEdgeCount = SelectedOpenEdges;
										}
										else
										{
											for (int32 Cnt : CompOpenEdges) OpenBoundaryEdgeCount += Cnt;
										}
									}
									else
									{
										for (int32 Cnt : CompOpenEdges) OpenBoundaryEdgeCount += Cnt;
									}
								}
								else
								{
									for (int32 Cnt : CompOpenEdges) OpenBoundaryEdgeCount += Cnt;
								}
							}

							TBitArray<> IsBoundaryWeldVert(false, NextWeldId);
							for (const TPair<uint64, int32>& EdgePair : EdgeUseCount)
							{
								if (EdgePair.Value == 1)
								{
									const int32 A = static_cast<int32>(EdgePair.Key >> 32);
									const int32 B = static_cast<int32>(EdgePair.Key & 0xFFFFFFFFu);
									if (IsBoundaryWeldVert.IsValidIndex(A)) IsBoundaryWeldVert[A] = true;
									if (IsBoundaryWeldVert.IsValidIndex(B)) IsBoundaryWeldVert[B] = true;
								}
							}

							// 3D uniform spatial grid with 6 cm cell size matching MaxQueryDist (6.0 cm)
							constexpr double GridCellCm = 6.0;
							constexpr double MaxQueryDistSq = 36.0; // FMath::Square(6.0)
							TMap<FInt64Vector, TArray<int32>> TriGrid;
							TArray<int32> OversizedTris;

							for (int32 TriIdx = 0; TriIdx < HelmetTris.Num(); ++TriIdx)
							{
								FHelmetTri& Tri = HelmetTris[TriIdx];
								if (EdgeUseCount.FindRef(MakeEdgeKey(Tri.W0, Tri.W1)) == 1) Tri.BoundaryEdgeMask |= 1u;
								if (EdgeUseCount.FindRef(MakeEdgeKey(Tri.W1, Tri.W2)) == 1) Tri.BoundaryEdgeMask |= 2u;
								if (EdgeUseCount.FindRef(MakeEdgeKey(Tri.W2, Tri.W0)) == 1) Tri.BoundaryEdgeMask |= 4u;
								if (IsBoundaryWeldVert.IsValidIndex(Tri.W0) && IsBoundaryWeldVert[Tri.W0]) Tri.BoundaryVertMask |= 1u;
								if (IsBoundaryWeldVert.IsValidIndex(Tri.W1) && IsBoundaryWeldVert[Tri.W1]) Tri.BoundaryVertMask |= 2u;
								if (IsBoundaryWeldVert.IsValidIndex(Tri.W2) && IsBoundaryWeldVert[Tri.W2]) Tri.BoundaryVertMask |= 4u;

								const FVector TriMin = Tri.P0.ComponentMin(Tri.P1).ComponentMin(Tri.P2);
								const FVector TriMax = Tri.P0.ComponentMax(Tri.P1).ComponentMax(Tri.P2);
								const int64 MinCx = FMath::FloorToInt64((TriMin.X - HelmetCenter.X) / GridCellCm);
								const int64 MaxCx = FMath::FloorToInt64((TriMax.X - HelmetCenter.X) / GridCellCm);
								const int64 MinCy = FMath::FloorToInt64((TriMin.Y - HelmetCenter.Y) / GridCellCm);
								const int64 MaxCy = FMath::FloorToInt64((TriMax.Y - HelmetCenter.Y) / GridCellCm);
								const int64 MinCz = FMath::FloorToInt64((TriMin.Z - HelmetCenter.Z) / GridCellCm);
								const int64 MaxCz = FMath::FloorToInt64((TriMax.Z - HelmetCenter.Z) / GridCellCm);

								const int64 SpanX = MaxCx - MinCx + 1;
								const int64 SpanY = MaxCy - MinCy + 1;
								const int64 SpanZ = MaxCz - MinCz + 1;
								if (SpanX > 16 || SpanY > 16 || SpanZ > 16 || (SpanX * SpanY * SpanZ) > 512)
								{
									OversizedTris.Add(TriIdx);
									continue;
								}

								for (int64 cz = MinCz; cz <= MaxCz; ++cz)
								{
									for (int64 cy = MinCy; cy <= MaxCy; ++cy)
									{
										for (int64 cx = MinCx; cx <= MaxCx; ++cx)
										{
											TriGrid.FindOrAdd(FInt64Vector(cx, cy, cz)).Add(TriIdx);
										}
									}
								}
							}

							// Detect whether helmet is an open single-sided shell vs closed/thickened double-walled mesh
							// (never flip FaceNormal radially on closed/double-walled helmets, which would invert inner cavity normals!).
							// Vent holes or minor UV/part seams on a thickened double-walled helmet also produce OpenBoundaryEdgeCount > 0,
							// so require one-sided radial normal consensus (<15% minority faces) before classifying as single-walled!
							int32 OutwardNormalVotes = 0, InwardNormalVotes = 0;
							for (const FHelmetTri& Tri : HelmetTris)
							{
								const FVector TriCenter = (Tri.P0 + Tri.P1 + Tri.P2) / 3.0;
								if (FVector::DotProduct(Tri.FaceNormal, TriCenter - HelmetCenter) >= 0.0) ++OutwardNormalVotes;
								else ++InwardNormalVotes;
							}
							const int32 MinorityNormalVotes = FMath::Min(OutwardNormalVotes, InwardNormalVotes);
							const int32 SingleWallMaxMinorityVotes = FMath::Max(1, (HelmetTris.Num() * 15) / 100);
							const bool bIsOpenSingleWalledHelmet = (OpenBoundaryEdgeCount > 0) && (MinorityNormalVotes < SingleWallMaxMinorityVotes);
							const bool bFlipOpenShellGlobally = bIsOpenSingleWalledHelmet && (InwardNormalVotes > OutwardNormalVotes);

							TArray<uint32> TriVisitStamp;
							TriVisitStamp.Init(0u, HelmetTris.Num());
							uint32 CurrentStamp = 0u;

							// Sample whole strands (rather than fixed point stride) so uniform-length strands (e.g. 16 verts/strand)
							// never alias onto vertex 0 (scalp roots) and skip all strand tips!
							TArray<TPair<int32, int32>> StrandRanges;
							const int32 TotalStrandPts = GroomData.WorldPoints.Num();
							{
								int32 CurStart = 0;
								for (int32 i = 1; i < TotalStrandPts; ++i)
								{
									const bool bStart = (GroomData.PointTypes[i] == 1u) || (GroomData.PointUCoords[i] < GroomData.PointUCoords[i - 1]);
									if (bStart)
									{
										StrandRanges.Add(TPair<int32, int32>(CurStart, i));
										CurStart = i;
									}
								}
								if (CurStart < TotalStrandPts)
								{
									StrandRanges.Add(TPair<int32, int32>(CurStart, TotalStrandPts));
								}
							}
							constexpr int32 MaxStrandSamplesForHelmetQuery = 32768;
							const int32 StrandStride = FMath::Max(1, (TotalStrandPts + MaxStrandSamplesForHelmetQuery - 1) / MaxStrandSamplesForHelmetQuery);

							// Helmet-local orthonormal horizontal frame (yaw-invariant, independent of HelmetBox AABB center).
							FVector HelmetRightAxis = OptionalHeadgearComponent->GetComponentTransform().TransformVector(FVector::RightVector);
							HelmetRightAxis -= HelmetUpAxis * FVector::DotProduct(HelmetRightAxis, HelmetUpAxis);
							HelmetRightAxis = HelmetRightAxis.GetSafeNormal();
							if (HelmetRightAxis.IsNearlyZero())
							{
								const FVector RefAxis = (FMath::Abs(HelmetUpAxis.Z) < 0.9) ? FVector::UpVector : FVector::ForwardVector;
								HelmetRightAxis = FVector::CrossProduct(HelmetUpAxis, RefAxis).GetSafeNormal();
							}
							const FVector HelmetFwdAxis = FVector::CrossProduct(HelmetUpAxis, HelmetRightAxis).GetSafeNormal();
							const FBox HelmetBoxExpanded = HelmetBox.ExpandBy(0.1);

							auto ClipRayToBox = [](const FVector& Origin, const FVector& Dir, double MinTCm, double MaxTCm, const FBox& Box, double& OutT0, double& OutT1) -> bool
							{
								double T0 = MinTCm;
								double T1 = MaxTCm;
								const double Orig[3] = { Origin.X, Origin.Y, Origin.Z };
								const double D[3] = { Dir.X, Dir.Y, Dir.Z };
								const double BMin[3] = { Box.Min.X, Box.Min.Y, Box.Min.Z };
								const double BMax[3] = { Box.Max.X, Box.Max.Y, Box.Max.Z };
								for (int32 Axis = 0; Axis < 3; ++Axis)
								{
									if (FMath::Abs(D[Axis]) < 1.0e-12)
									{
										if (Orig[Axis] < BMin[Axis] || Orig[Axis] > BMax[Axis])
										{
											return false;
										}
									}
									else
									{
										const double InvD = 1.0 / D[Axis];
										double Ta = (BMin[Axis] - Orig[Axis]) * InvD;
										double Tb = (BMax[Axis] - Orig[Axis]) * InvD;
										if (Ta > Tb) Swap(Ta, Tb);
										T0 = FMath::Max(T0, Ta);
										T1 = FMath::Min(T1, Tb);
										if (T0 > T1)
										{
											return false;
										}
									}
								}
								OutT0 = T0;
								OutT1 = T1;
								return true;
							};

							// Fast 3-slab AABB-clipped Amanatides-Woo DDA Möller-Trumbore raycast against the closed helmet shell.
							// Supports bAnyHit early-out (for unobstructed cavity line-of-sight tests) and closest-hit with
							// entering-normal tie-breaking at shared silhouette edges (prevents T_exit < T_enter inversions).
							auto RayCastHelmet = [&](const FVector& RayOrigin, const FVector& RayDir, double MinTCm, double MaxTCm, bool bAnyHit, double* OutFirstNormalDotDir) -> bool
							{
								if (MaxTCm <= MinTCm)
								{
									return false;
								}
								double ClipT0 = MinTCm;
								double ClipT1 = MaxTCm;
								if (!ClipRayToBox(RayOrigin, RayDir, MinTCm, MaxTCm, HelmetBoxExpanded, ClipT0, ClipT1))
								{
									return false;
								}

								++CurrentStamp;
								if (CurrentStamp == 0u)
								{
									if (TriVisitStamp.Num() > 0)
									{
										FMemory::Memzero(TriVisitStamp.GetData(), static_cast<SIZE_T>(TriVisitStamp.Num()) * sizeof(uint32));
									}
									CurrentStamp = 1u;
								}

								bool bFoundHit = false;
								double BestT = ClipT1;
								double BestNormalDotDir = 0.0;
								constexpr double EnterTieTolCm = 1.0e-4; // 1 micron: entering front-face beats grazed back-face at shared silhouette edges

								auto TestRayTri = [&](int32 TriIdx)
								{
									if (TriVisitStamp[TriIdx] == CurrentStamp) return;
									TriVisitStamp[TriIdx] = CurrentStamp;
									const FHelmetTri& Tri = HelmetTris[TriIdx];
									const FVector E1 = Tri.P1 - Tri.P0;
									const FVector E2 = Tri.P2 - Tri.P0;
									const FVector H = FVector::CrossProduct(RayDir, E2);
									const double Det = FVector::DotProduct(E1, H);
									if (FMath::Abs(Det) < 1.0e-9) return;
									const double InvDet = 1.0 / Det;
									const FVector S = RayOrigin - Tri.P0;
									const double U = InvDet * FVector::DotProduct(S, H);
									if (U < -1.0e-7 || U > 1.0 + 1.0e-7) return;
									const FVector Q = FVector::CrossProduct(S, E1);
									const double V = InvDet * FVector::DotProduct(RayDir, Q);
									if (V < -1.0e-7 || U + V > 1.0 + 1.0e-7) return;
									const double T = InvDet * FVector::DotProduct(E2, Q);
									if (T > MinTCm && T < MaxTCm)
									{
										const double DotN = FVector::DotProduct(Tri.FaceNormal, RayDir);
										if (bAnyHit)
										{
											BestT = T;
											BestNormalDotDir = DotN;
											bFoundHit = true;
											return;
										}
										const bool bStrictlyCloser = !bFoundHit || (T < BestT - EnterTieTolCm);
										const bool bCloserSameSign = bFoundHit && (T < BestT) && !((BestNormalDotDir < -1.0e-4) && (DotN >= -1.0e-4));
										const bool bEnteringWinsTie = bFoundHit && (FMath::Abs(T - BestT) <= EnterTieTolCm) && (DotN < -1.0e-4) && (BestNormalDotDir >= -1.0e-4);
										if (bStrictlyCloser || bCloserSameSign || bEnteringWinsTie)
										{
											BestT = T;
											BestNormalDotDir = DotN;
											bFoundHit = true;
										}
									}
								};

								for (int32 TriIdx : OversizedTris)
								{
									TestRayTri(TriIdx);
									if (bAnyHit && bFoundHit)
									{
										if (OutFirstNormalDotDir) *OutFirstNormalDotDir = BestNormalDotDir;
										return true;
									}
								}

								const FVector StartPos = RayOrigin + RayDir * ClipT0;
								const FVector RelStart = (StartPos - HelmetCenter) / GridCellCm;
								int64 Cx = FMath::FloorToInt64(RelStart.X);
								int64 Cy = FMath::FloorToInt64(RelStart.Y);
								int64 Cz = FMath::FloorToInt64(RelStart.Z);
								const int64 StepX = (RayDir.X > 1.0e-12) ? 1 : ((RayDir.X < -1.0e-12) ? -1 : 0);
								const int64 StepY = (RayDir.Y > 1.0e-12) ? 1 : ((RayDir.Y < -1.0e-12) ? -1 : 0);
								const int64 StepZ = (RayDir.Z > 1.0e-12) ? 1 : ((RayDir.Z < -1.0e-12) ? -1 : 0);
								const double TDeltaX = (StepX != 0) ? (GridCellCm / FMath::Abs(RayDir.X)) : DBL_MAX;
								const double TDeltaY = (StepY != 0) ? (GridCellCm / FMath::Abs(RayDir.Y)) : DBL_MAX;
								const double TDeltaZ = (StepZ != 0) ? (GridCellCm / FMath::Abs(RayDir.Z)) : DBL_MAX;
								double TMaxX = (StepX > 0) ? (ClipT0 + (static_cast<double>(Cx + 1) - RelStart.X) * TDeltaX)
									: ((StepX < 0) ? (ClipT0 + (RelStart.X - static_cast<double>(Cx)) * TDeltaX) : DBL_MAX);
								double TMaxY = (StepY > 0) ? (ClipT0 + (static_cast<double>(Cy + 1) - RelStart.Y) * TDeltaY)
									: ((StepY < 0) ? (ClipT0 + (RelStart.Y - static_cast<double>(Cy)) * TDeltaY) : DBL_MAX);
								double TMaxZ = (StepZ > 0) ? (ClipT0 + (static_cast<double>(Cz + 1) - RelStart.Z) * TDeltaZ)
									: ((StepZ < 0) ? (ClipT0 + (RelStart.Z - static_cast<double>(Cz)) * TDeltaZ) : DBL_MAX);

								const double ClippedSpanCells = FMath::Min((ClipT1 - ClipT0) / GridCellCm, 2500.0);
								const int32 MaxDdaSteps = FMath::Clamp(FMath::CeilToInt32(ClippedSpanCells) * 3 + 32, 64, 8192);
								double CurT = ClipT0;
								for (int32 Steps = 0; Steps < MaxDdaSteps && CurT <= BestT + EnterTieTolCm; ++Steps)
								{
									if (const TArray<int32>* Bucket = TriGrid.Find(FInt64Vector(Cx, Cy, Cz)))
									{
										for (int32 TriIdx : *Bucket)
										{
											TestRayTri(TriIdx);
											if (bAnyHit && bFoundHit)
											{
												if (OutFirstNormalDotDir) *OutFirstNormalDotDir = BestNormalDotDir;
												return true;
											}
										}
									}
									if (TMaxX <= TMaxY && TMaxX <= TMaxZ)
									{
										CurT = TMaxX;
										TMaxX += TDeltaX;
										Cx += StepX;
									}
									else if (TMaxY <= TMaxZ)
									{
										CurT = TMaxY;
										TMaxY += TDeltaY;
										Cy += StepY;
									}
									else
									{
										CurT = TMaxZ;
										TMaxZ += TDeltaZ;
										Cz += StepZ;
									}
								}
								if (bFoundHit && OutFirstNormalDotDir)
								{
									*OutFirstNormalDotDir = BestNormalDotDir;
								}
								return bFoundHit;
							};

							// Discover and verify a single anchor strictly inside the closed helmet's hollow head cavity
							// using the groom's actual scalp roots (immune to tall plumes/crests, long rear tails, curved
							// bills, or asymmetric 360-deg drooping brims that shift HelmetBox.GetCenter() out of the cavity!).
							const double CavityMaxRayDist = FMath::Max(HelmetMaxRad * 3.0, 30.0);
							bool bHasCavityAnchor = false;
							FVector CavityAnchor = FVector::ZeroVector;
							struct FCavitySliceProfile
							{
								double UpCoord = 0.0;
								double DirRadius[16] = {};
							};
							TArray<FCavitySliceProfile> CavitySlices;
							if (!bIsOpenSingleWalledHelmet)
							{
								// 16 helmet-local horizontal rays (every 22.5 deg) eliminate yaw cliffs on wide open-face helmets.
								FVector AnchorHorizDirs[16];
								for (int32 d = 0; d < 16; ++d)
								{
									const double Ang = (2.0 * UE_DOUBLE_PI * static_cast<double>(d)) / 16.0;
									AnchorHorizDirs[d] = (FMath::Cos(Ang) * HelmetRightAxis + FMath::Sin(Ang) * HelmetFwdAxis).GetSafeNormal();
								}

								// Graze-safe clustered wall-crossing counter (called ONLY during one-time anchor discovery,
								// never in the per-vertex loop). Cancels silhouette edge grazes (enter+exit within 1 micron)
								// while cleanly counting ultra-thin (< 0.1 mm) double-walled shells and rejecting annular
								// pockets under 360-deg drooping brims (where rays across the crown cross >= 3 walls).
								struct FAnchorRayHit { double T; double DotN; FVector Normal; };
								TArray<FAnchorRayHit> AnchorHits;
								AnchorHits.Reserve(16);
								auto CountAnchorRayWalls = [&](const FVector& RayOrigin, const FVector& RayDir, bool& bOutStartedInSolid, double* OutFirstEnterT = nullptr, FVector* OutFirstEnterNormal = nullptr) -> int32
								{
									bOutStartedInSolid = false;
									if (OutFirstEnterT) *OutFirstEnterT = 0.0;
									if (OutFirstEnterNormal) *OutFirstEnterNormal = FVector::ZeroVector;
									AnchorHits.Reset();
									double ClipT0 = 1.0e-4;
									double ClipT1 = CavityMaxRayDist;
									if (!ClipRayToBox(RayOrigin, RayDir, 1.0e-4, CavityMaxRayDist, HelmetBoxExpanded, ClipT0, ClipT1))
									{
										return 0;
									}
									++CurrentStamp;
									if (CurrentStamp == 0u)
									{
										if (TriVisitStamp.Num() > 0)
										{
											FMemory::Memzero(TriVisitStamp.GetData(), static_cast<SIZE_T>(TriVisitStamp.Num()) * sizeof(uint32));
										}
										CurrentStamp = 1u;
									}
									auto CollectTri = [&](int32 TriIdx)
									{
										if (TriVisitStamp[TriIdx] == CurrentStamp) return;
										TriVisitStamp[TriIdx] = CurrentStamp;
										const FHelmetTri& Tri = HelmetTris[TriIdx];
										const FVector E1 = Tri.P1 - Tri.P0;
										const FVector E2 = Tri.P2 - Tri.P0;
										const FVector H = FVector::CrossProduct(RayDir, E2);
										const double Det = FVector::DotProduct(E1, H);
										if (FMath::Abs(Det) < 1.0e-9) return;
										const double InvDet = 1.0 / Det;
										const FVector S = RayOrigin - Tri.P0;
										const double U = InvDet * FVector::DotProduct(S, H);
										if (U < -1.0e-7 || U > 1.0 + 1.0e-7) return;
										const FVector Q = FVector::CrossProduct(S, E1);
										const double V = InvDet * FVector::DotProduct(RayDir, Q);
										if (V < -1.0e-7 || U + V > 1.0 + 1.0e-7) return;
										const double T = InvDet * FVector::DotProduct(E2, Q);
										if (T > 1.0e-4 && T < CavityMaxRayDist)
										{
											AnchorHits.Add({ T, FVector::DotProduct(Tri.FaceNormal, RayDir), Tri.FaceNormal });
										}
									};
									for (int32 TriIdx : OversizedTris) CollectTri(TriIdx);
									const FVector StartPos = RayOrigin + RayDir * ClipT0;
									const FVector RelStart = (StartPos - HelmetCenter) / GridCellCm;
									int64 Cx = FMath::FloorToInt64(RelStart.X);
									int64 Cy = FMath::FloorToInt64(RelStart.Y);
									int64 Cz = FMath::FloorToInt64(RelStart.Z);
									const int64 StepX = (RayDir.X > 1.0e-12) ? 1 : ((RayDir.X < -1.0e-12) ? -1 : 0);
									const int64 StepY = (RayDir.Y > 1.0e-12) ? 1 : ((RayDir.Y < -1.0e-12) ? -1 : 0);
									const int64 StepZ = (RayDir.Z > 1.0e-12) ? 1 : ((RayDir.Z < -1.0e-12) ? -1 : 0);
									const double TDeltaX = (StepX != 0) ? (GridCellCm / FMath::Abs(RayDir.X)) : DBL_MAX;
									const double TDeltaY = (StepY != 0) ? (GridCellCm / FMath::Abs(RayDir.Y)) : DBL_MAX;
									const double TDeltaZ = (StepZ != 0) ? (GridCellCm / FMath::Abs(RayDir.Z)) : DBL_MAX;
									double TMaxX = (StepX > 0) ? (ClipT0 + (static_cast<double>(Cx + 1) - RelStart.X) * TDeltaX)
										: ((StepX < 0) ? (ClipT0 + (RelStart.X - static_cast<double>(Cx)) * TDeltaX) : DBL_MAX);
									double TMaxY = (StepY > 0) ? (ClipT0 + (static_cast<double>(Cy + 1) - RelStart.Y) * TDeltaY)
										: ((StepY < 0) ? (ClipT0 + (RelStart.Y - static_cast<double>(Cy)) * TDeltaY) : DBL_MAX);
									double TMaxZ = (StepZ > 0) ? (ClipT0 + (static_cast<double>(Cz + 1) - RelStart.Z) * TDeltaZ)
										: ((StepZ < 0) ? (ClipT0 + (RelStart.Z - static_cast<double>(Cz)) * TDeltaZ) : DBL_MAX);
									const double ClippedSpanCells = FMath::Min((ClipT1 - ClipT0) / GridCellCm, 2500.0);
									const int32 MaxDdaSteps = FMath::Clamp(FMath::CeilToInt32(ClippedSpanCells) * 3 + 32, 64, 8192);
									double CurT = ClipT0;
									for (int32 Steps = 0; Steps < MaxDdaSteps && CurT <= ClipT1; ++Steps)
									{
										if (const TArray<int32>* Bucket = TriGrid.Find(FInt64Vector(Cx, Cy, Cz)))
										{
											for (int32 TriIdx : *Bucket) CollectTri(TriIdx);
										}
										if (TMaxX <= TMaxY && TMaxX <= TMaxZ) { CurT = TMaxX; TMaxX += TDeltaX; Cx += StepX; }
										else if (TMaxY <= TMaxZ) { CurT = TMaxY; TMaxY += TDeltaY; Cy += StepY; }
										else { CurT = TMaxZ; TMaxZ += TDeltaZ; Cz += StepZ; }
									}
									if (AnchorHits.Num() > 1)
									{
										AnchorHits.Sort([](const FAnchorRayHit& A, const FAnchorRayHit& B) { return A.T < B.T; });
									}
									int32 Walls = 0;
									bool bInSolid = false;
									bool bSawAnyTransition = false;
									int32 Idx = 0;
									while (Idx < AnchorHits.Num())
									{
										const double ClusterStartT = AnchorHits[Idx].T;
										bool bClusterEnter = false;
										bool bClusterExit = false;
										double MostNegDotN = 0.0;
										FVector BestEnterNormal = FVector::ZeroVector;
										while (Idx < AnchorHits.Num() && (AnchorHits[Idx].T - ClusterStartT) <= 1.0e-4)
										{
											if (AnchorHits[Idx].DotN < -1.0e-4)
											{
												bClusterEnter = true;
												if (AnchorHits[Idx].DotN < MostNegDotN)
												{
													MostNegDotN = AnchorHits[Idx].DotN;
													BestEnterNormal = AnchorHits[Idx].Normal;
												}
											}
											else if (AnchorHits[Idx].DotN > 1.0e-4)
											{
												bClusterExit = true;
											}
											++Idx;
										}
										if (bClusterEnter && bClusterExit)
										{
											continue; // zero-thickness convex silhouette edge graze
										}
										if (bClusterExit)
										{
											if (!bSawAnyTransition)
											{
												bOutStartedInSolid = true;
												return 0;
											}
											bInSolid = false;
											bSawAnyTransition = true;
										}
										else if (bClusterEnter)
										{
											if (!bInSolid)
											{
												if (Walls == 0)
												{
													if (OutFirstEnterT) *OutFirstEnterT = ClusterStartT;
													if (OutFirstEnterNormal) *OutFirstEnterNormal = BestEnterNormal;
												}
												++Walls;
												bInSolid = true;
											}
											bSawAnyTransition = true;
										}
									}
									return Walls;
								};

								// Single-pass cavity verification + visor/cheek-guard-filtered 16-azimuth horizontal slice measurement.
								// Rejects downward-sloping visor undersides (shallow normal while surrounding dome walls are steep)
								// and grazing forward cheek-guard hits (horizontally grazing normal beyond median cavity radius) so
								// open-face visors and cheek guards cannot inflate CavityAnchor or CavitySlices into the face opening.
								auto VerifyAndMeasureCavitySlice = [&](
									const FVector& Candidate,
									FCavitySliceProfile* OutSlice = nullptr,
									double* OutMedianR = nullptr,
									double* OutMinR = nullptr,
									double* OutFilteredT16 = nullptr) -> bool
								{
									if (OutFilteredT16)
									{
										for (int32 d = 0; d < 16; ++d) OutFilteredT16[d] = 0.0;
									}
									if (!IsFiniteHelmetVec(Candidate) || !HelmetBox.IsInsideOrOn(Candidate))
									{
										return false;
									}
									bool bUpInSolid = false;
									const int32 UpWalls = CountAnchorRayWalls(Candidate, HelmetUpAxis, bUpInSolid);
									if (bUpInSolid || UpWalls < 1)
									{
										return false;
									}

									double RawT[16] = {};
									FVector RawNormal[16];
									bool bRawHit[16] = {};
									double DotDown[16] = {};
									int32 HorizTripleWallRays = 0;
									TArray<double> DotDowns;
									DotDowns.Reserve(16);
									for (int32 d = 0; d < 16; ++d)
									{
										bool bHInSolid = false;
										double FirstT = 0.0;
										FVector FirstN = FVector::ZeroVector;
										const int32 HWalls = CountAnchorRayWalls(Candidate, AnchorHorizDirs[d], bHInSolid, &FirstT, &FirstN);
										if (bHInSolid)
										{
											return false; // inside solid helmet thickness
										}
										if (HWalls >= 3)
										{
											++HorizTripleWallRays;
											if (HorizTripleWallRays >= 3)
											{
												// Reject exterior 360-deg drooping brim annulus (crown subtends ~70-120 deg = 3-6 rays
												// crossing near crown + far crown + far brim), while tolerating 1-2 rays hitting isolated
												// hollow side accessories (ear cups, horns) or grazing vertical inner liner ribs.
												return false;
											}
										}
										if (HWalls >= 1 && FirstT > 1.0e-4)
										{
											bRawHit[d] = true;
											RawT[d] = FirstT;
											RawNormal[d] = FirstN;
											DotDown[d] = FVector::DotProduct(FirstN, -HelmetUpAxis);
											DotDowns.Add(DotDown[d]);
										}
									}
									if (DotDowns.Num() < 9)
									{
										return false;
									}

									DotDowns.Sort();
									// Reject exterior annulus under a wide 200-360 deg drooping visor/brim: even a single ray
									// crossing the outer crown + far brim (HorizTripleWallRays >= 1) while the majority of rays
									// hit a shallow downward-facing brim underside (median DotDown > 0.75) proves Candidate is
									// outside the crown at 100% of yaws.
									if (HorizTripleWallRays >= 1 && DotDowns[DotDowns.Num() / 2] > 0.75)
									{
										return false;
									}
									// Unified, 100% shift-invariant visor/bill/brim filter: require at least one contiguous arc
									// of 3 adjacent steep wall rays (45 deg sector, all DotDown < 0.50) before stripping shallow
									// overhangs. Isolated vertical inner liner ribs, 4 meridian fins, or a 2-ray mohawk crest slot
									// never form 3 contiguous steep rays, so upper dome roofs (z > 0.55*R) remain untouched, while
									// open-face helmets (8-13 adjacent steep rays) and exterior points under 210-deg visors (3+
									// adjacent outer-crown rays) cleanly strip flat, shallow, 45-deg, and curved baseball-cap bills.
									bool bHasContiguousSteepWall = false;
									double ContiguousSteepRefDot = 1.0;
									for (int32 d = 0; d < 16; ++d)
									{
										const int32 Dm = (d + 15) & 15;
										const int32 Dp = (d + 1) & 15;
										if (bRawHit[Dm] && bRawHit[d] && bRawHit[Dp])
										{
											const double LocalMaxDot = FMath::Max3(DotDown[Dm], DotDown[d], DotDown[Dp]);
											if (LocalMaxDot < 0.50)
											{
												bHasContiguousSteepWall = true;
												ContiguousSteepRefDot = FMath::Min(ContiguousSteepRefDot, LocalMaxDot);
											}
										}
									}
									if (bHasContiguousSteepWall)
									{
										const double OverhangDotThreshold = FMath::Min(0.75, FMath::Max(0.55, ContiguousSteepRefDot + 0.25));
										for (int32 d = 0; d < 16; ++d)
										{
											if (bRawHit[d] && DotDown[d] > OverhangDotThreshold)
											{
												bRawHit[d] = false;
											}
										}
									}

									bool bPreCheekHit[16] = {};
									TArray<double> SteepRadii;
									SteepRadii.Reserve(16);
									for (int32 d = 0; d < 16; ++d)
									{
										bPreCheekHit[d] = bRawHit[d];
										if (bRawHit[d])
										{
											SteepRadii.Add(RawT[d]);
										}
									}
									if (SteepRadii.Num() < 9)
									{
										return false;
									}
									SteepRadii.Sort();
									const double MedianSteepR = SteepRadii[SteepRadii.Num() / 2];

									TArray<double> HitRadii;
									HitRadii.Reserve(16);
									for (int32 d = 0; d < 16; ++d)
									{
										if (!bRawHit[d]) continue;
										// Rays within +-2 azimuth bins (+-45 deg) of an open-face cutout can hit parallel (0-deg)
										// or inward-tapered (15-20 deg) forward cheek guards at any mesh yaw (HorizDot up to -0.806),
										// whereas centered oval heads stay <= -0.866 wherever RawT > 1.15 * MedianSteepR; solid
										// back/side sectors far from any cutout keep -0.55 so boxy 45-deg rear corners (-0.707) pass.
										const bool bNearOpenCutout =
											!bPreCheekHit[(d + 14) & 15] || !bPreCheekHit[(d + 15) & 15] ||
											!bPreCheekHit[(d + 1) & 15] || !bPreCheekHit[(d + 2) & 15];
										const double CheekHorizDotThreshold = bNearOpenCutout ? -0.82 : -0.55;
										const FVector HorizN = RawNormal[d] - HelmetUpAxis * FVector::DotProduct(RawNormal[d], HelmetUpAxis);
										const double HorizNLen = HorizN.Size();
										const double HorizDot = (HorizNLen > 1.0e-4)
											? (FVector::DotProduct(HorizN, AnchorHorizDirs[d]) / HorizNLen)
											: -1.0;
										if (HorizDot > CheekHorizDotThreshold && RawT[d] > MedianSteepR * 1.15)
										{
											// Reject horizontally grazing forward cheek-guard walls extending beyond the cavity radius.
											bRawHit[d] = false;
											continue;
										}
										HitRadii.Add(RawT[d]);
										if (OutFilteredT16)
										{
											OutFilteredT16[d] = RawT[d];
										}
									}
									if (HitRadii.Num() < 9)
									{
										return false; // < 202.5 deg verified steep inner-wall wrap
									}

									HitRadii.Sort();
									const double MedianR = HitRadii[HitRadii.Num() / 2];
									const double UpperR = HitRadii[(HitRadii.Num() * 2) / 3];
									if (OutMedianR) *OutMedianR = MedianR;
									if (OutMinR) *OutMinR = HitRadii[0];
									if (OutSlice)
									{
										for (int32 d = 0; d < 16; ++d)
										{
											if (bRawHit[d])
											{
												OutSlice->DirRadius[d] = RawT[d];
											}
											else
											{
												const double OppR = bRawHit[(d + 8) & 15] ? RawT[(d + 8) & 15] : 0.0;
												// Upper-tertile cap avoids pinching oval human heads (7.5x11.5 cm) while blocking rear lobster tails.
												OutSlice->DirRadius[d] = (OppR > 0.0) ? FMath::Min(OppR, UpperR * 1.40) : (UpperR * 1.25);
											}
										}
									}
									return true;
								};

								FVector CrownRootSum = FVector::ZeroVector;
								int32 CrownRootCount = 0;
								FVector BoxRootSum = FVector::ZeroVector;
								int32 BoxRootCount = 0;
								TArray<int32> InBoxRootPtIndices;
								for (const TPair<int32, int32>& Range : StrandRanges)
								{
									if (Range.Key >= Range.Value) continue;
									const FVector& RootPt = GroomData.WorldPoints[Range.Key];
									if (!IsFiniteHelmetVec(RootPt) || !HelmetBox.IsInsideOrOn(RootPt)) continue;
									BoxRootSum += RootPt;
									++BoxRootCount;
									InBoxRootPtIndices.Add(Range.Key);
									if (FVector::DotProduct(RootPt, HelmetUpAxis) >= CrownMinUp)
									{
										CrownRootSum += RootPt;
										++CrownRootCount;
									}
								}

								if (CrownRootCount > 0)
								{
									const FVector Cand = CrownRootSum / static_cast<double>(CrownRootCount);
									if (VerifyAndMeasureCavitySlice(Cand))
									{
										CavityAnchor = Cand;
										bHasCavityAnchor = true;
									}
								}
								if (!bHasCavityAnchor && BoxRootCount > 0)
								{
									const FVector Cand = BoxRootSum / static_cast<double>(BoxRootCount);
									if (VerifyAndMeasureCavitySlice(Cand))
									{
										CavityAnchor = Cand;
										bHasCavityAnchor = true;
									}
								}
								if (!bHasCavityAnchor && InBoxRootPtIndices.Num() > 0)
								{
									FVector VerifiedRootSum = FVector::ZeroVector;
									TArray<FVector> VerifiedRoots;
									VerifiedRoots.Reserve(64);
									const int32 RootStep = FMath::Max(1, InBoxRootPtIndices.Num() / 64);
									for (int32 r = 0; r < InBoxRootPtIndices.Num(); r += RootStep)
									{
										const FVector& RootPt = GroomData.WorldPoints[InBoxRootPtIndices[r]];
										if (VerifyAndMeasureCavitySlice(RootPt))
										{
											VerifiedRootSum += RootPt;
											VerifiedRoots.Add(RootPt);
										}
									}
									if (VerifiedRoots.Num() > 0)
									{
										const FVector Cand = VerifiedRootSum / static_cast<double>(VerifiedRoots.Num());
										if (VerifyAndMeasureCavitySlice(Cand))
										{
											CavityAnchor = Cand;
											bHasCavityAnchor = true;
										}
										else
										{
											// Retain the already-verified root closest to the mean instead of discarding verified roots.
											double BestRootD2 = DBL_MAX;
											for (const FVector& VR : VerifiedRoots)
											{
												const double D2 = FVector::DistSquared(VR, Cand);
												if (D2 < BestRootD2)
												{
													BestRootD2 = D2;
													CavityAnchor = VR;
												}
											}
											bHasCavityAnchor = true;
										}
									}
								}
								if (!bHasCavityAnchor && VerifyAndMeasureCavitySlice(HelmetCenter))
								{
									CavityAnchor = HelmetCenter;
									bHasCavityAnchor = true;
								}
								if (bHasCavityAnchor)
								{
									// 1. Re-center CavityAnchor horizontally onto the true cavity axis via conditioned 2x2
									//    chord-midpoint least-squares over visor/cheek-guard-filtered opposed wall pairs
									//    (Vieta's identity: 0.5*(T[d] - T[d+8]) = Dot(TrueCenter - Anchor, Dir[d])).
									//    When CavityAnchor sits in an open-face / cheek-guard zone (< 14 filtered hits or
									//    LambdaMin < 0.75), probe upward along +HelmetUpAxis to find the lowest full-wrap
									//    360-deg upper dome ring above the brow (avoiding narrow hollow crests) and run up to
									//    2 Vieta steps so front-back + left-right centering converges cleanly even on oval heads!
									auto ComputeVietaShiftAt = [&](
										const FVector& ProbeOrigin,
										double& OutShiftR,
										double& OutShiftF,
										double& OutLambdaMin,
										double& OutMaxOpposedDiam,
										int32& OutFilteredHits,
										double& OutMedianR) -> bool
									{
										OutShiftR = 0.0;
										OutShiftF = 0.0;
										OutLambdaMin = 0.0;
										OutMaxOpposedDiam = 0.0;
										OutFilteredHits = 0;
										OutMedianR = 0.0;
										double PairT[16] = {};
										if (!VerifyAndMeasureCavitySlice(ProbeOrigin, nullptr, &OutMedianR, nullptr, PairT))
										{
											return false;
										}
										for (int32 d = 0; d < 16; ++d)
										{
											if (PairT[d] > 1.0e-4) ++OutFilteredHits;
										}
										double A00 = 0.0, A01 = 0.0, A11 = 0.0, B0 = 0.0, B1 = 0.0;
										int32 OpposedPairCount = 0;
										for (int32 d = 0; d < 8; ++d)
										{
											if (PairT[d] > 1.0e-4 && PairT[d + 8] > 1.0e-4)
											{
												const double Ang = (2.0 * UE_DOUBLE_PI * static_cast<double>(d)) / 16.0;
												const double C = FMath::Cos(Ang);
												const double S = FMath::Sin(Ang);
												const double M = 0.5 * (PairT[d] - PairT[d + 8]);
												A00 += C * C;
												A01 += C * S;
												A11 += S * S;
												B0 += C * M;
												B1 += S * M;
												OutMaxOpposedDiam = FMath::Max(OutMaxOpposedDiam, PairT[d] + PairT[d + 8]);
												++OpposedPairCount;
											}
										}
										if (OpposedPairCount == 0)
										{
											return false;
										}
										const double Trace = A00 + A11;
										const double Diff = A00 - A11;
										const double Disc = FMath::Sqrt(FMath::Max(0.0, Diff * Diff + 4.0 * A01 * A01));
										const double LambdaMax = 0.5 * (Trace + Disc);
										OutLambdaMin = 0.5 * (Trace - Disc);
										const double Det = A00 * A11 - A01 * A01;
										if (OutLambdaMin >= 0.75 && Det > 1.0e-4)
										{
											OutShiftR = (A11 * B0 - A01 * B1) / Det;
											OutShiftF = (-A01 * B0 + A00 * B1) / Det;
										}
										else if (LambdaMax > 1.0e-4)
										{
											const double EvRawR = (A00 >= A11) ? (LambdaMax - A11) : A01;
											const double EvRawF = (A00 >= A11) ? A01 : (LambdaMax - A00);
											const double EvLen = FMath::Sqrt(EvRawR * EvRawR + EvRawF * EvRawF);
											if (EvLen > 1.0e-9)
											{
												const double EvR = EvRawR / EvLen;
												const double EvF = EvRawF / EvLen;
												const double Proj = (EvR * B0 + EvF * B1) / LambdaMax;
												OutShiftR = EvR * Proj;
												OutShiftF = EvF * Proj;
											}
										}
										return true;
									};

									double BaseShiftR = 0.0, BaseShiftF = 0.0, BaseLambdaMin = 0.0, BaseMaxDiam = 0.0, BaseMedR = 0.0;
									int32 BaseHits = 0;
									const bool bBaseVietaOk = ComputeVietaShiftAt(
										CavityAnchor, BaseShiftR, BaseShiftF, BaseLambdaMin, BaseMaxDiam, BaseHits, BaseMedR);

									double VietaUpOffset = 0.0;
									bool bFoundUpperFullWrap = false;
									if (!bBaseVietaOk || BaseHits < 16 || BaseLambdaMin < 0.75)
									{
										double InitUpHitT = 0.0;
										bool bInitUpInSolid = false;
										const int32 InitUpWalls = CountAnchorRayWalls(CavityAnchor, HelmetUpAxis, bInitUpInSolid, &InitUpHitT);
										if (!bInitUpInSolid && InitUpWalls >= 1 && InitUpHitT > 0.5)
										{
											// Bound upward crown probe span by 2x cavity radius so tall hollow crests/spires
											// (30+ cm) never stretch the probe step over the closed 360-deg upper dome!
											const double MaxDomeProbeSpan = FMath::Min(InitUpHitT * 0.85, FMath::Max(BaseMedR * 2.0, 12.0));
											static constexpr double CrownProbeFracs[6] = { 0.12, 0.24, 0.38, 0.52, 0.68, 0.84 };
											int32 BestUpperHits = BaseHits;
											for (double Frac : CrownProbeFracs)
											{
												const double CandOffset = MaxDomeProbeSpan * Frac;
												double SR = 0.0, SF = 0.0, LMin = 0.0, MDiam = 0.0, CMedR = 0.0;
												int32 CHits = 0;
												if (ComputeVietaShiftAt(
														CavityAnchor + HelmetUpAxis * CandOffset, SR, SF, LMin, MDiam, CHits, CMedR) &&
													LMin >= 0.75 &&
													(BaseMedR <= 1.0e-3 || CMedR >= 0.35 * BaseMedR))
												{
													if (CHits == 16)
													{
														VietaUpOffset = CandOffset;
														bFoundUpperFullWrap = true;
														break; // Lowest full 360-deg closed skull dome ring above any cutout/cheek-guard
													}
													if (CHits >= 14 && CHits > BestUpperHits)
													{
														BestUpperHits = CHits;
														VietaUpOffset = CandOffset;
														bFoundUpperFullWrap = true;
													}
												}
											}
										}
									}

									for (int32 VietaIter = 0; VietaIter < 2; ++VietaIter)
									{
										double ShiftR = 0.0, ShiftF = 0.0, MaxOpposedDiam = 0.0;
										bool bGotShift = false;
										if (VietaIter == 0 && !bFoundUpperFullWrap)
										{
											bGotShift = bBaseVietaOk;
											ShiftR = BaseShiftR;
											ShiftF = BaseShiftF;
											MaxOpposedDiam = BaseMaxDiam;
										}
										else
										{
											double UnusedLambdaMin = 0.0, UnusedProbeMedR = 0.0;
											int32 UnusedFilteredHits = 0;
											bGotShift = ComputeVietaShiftAt(
												CavityAnchor + HelmetUpAxis * VietaUpOffset,
												ShiftR, ShiftF, UnusedLambdaMin, MaxOpposedDiam, UnusedFilteredHits, UnusedProbeMedR);
										}
										if (!bGotShift)
										{
											break;
										}
										const double ShiftLen = FMath::Sqrt(ShiftR * ShiftR + ShiftF * ShiftF);
										const double MaxShift = (MaxOpposedDiam > 1.0e-4) ? (0.5 * MaxOpposedDiam) : (0.5 * HelmetMaxRad);
										if (ShiftLen <= 1.0e-2 || ShiftLen > MaxShift)
										{
											break;
										}
										const FVector Recentered = CavityAnchor + HelmetRightAxis * ShiftR + HelmetFwdAxis * ShiftF;
										if (VerifyAndMeasureCavitySlice(Recentered))
										{
											CavityAnchor = Recentered;
										}
										else if (bFoundUpperFullWrap && VerifyAndMeasureCavitySlice(Recentered + HelmetUpAxis * VietaUpOffset))
										{
											CavityAnchor = Recentered + HelmetUpAxis * VietaUpOffset;
											VietaUpOffset = 0.0;
											bFoundUpperFullWrap = false;
										}
										else
										{
											break;
										}
									}

									// 2. Measure the 3D inner-cavity horizontal envelope across up to 10 cosine-clustered
									//    verified height slices (dense near the curving dome ceiling where dR/dz is steep),
									//    stopping and bisecting cleanly if a narrow hollow crest/plume channel constricts
									//    abruptly above the true head dome.
									const double AnchorUpCoord = FVector::DotProduct(CavityAnchor, HelmetUpAxis);
									double AnchorUpHitT = 0.0;
									bool bAnchorUpInSolid = false;
									const int32 AnchorUpWalls = CountAnchorRayWalls(CavityAnchor, HelmetUpAxis, bAnchorUpInSolid, &AnchorUpHitT);
									const double RawCeilingUpCoord = (!bAnchorUpInSolid && AnchorUpWalls >= 1 && AnchorUpHitT > 0.2)
										? (AnchorUpCoord + FMath::Max(AnchorUpHitT - 0.35, 0.75 * AnchorUpHitT))
										: AnchorUpCoord;
									const double MinSliceUp = FMath::Min(CrownMinUp + 0.05, AnchorUpCoord);

									// Pre-scan tall cavities (> 1.1x cavity radius above anchor) in radius-scaled steps so a
									// 30+ cm hollow crest/spire cannot stretch MaxSliceUp and starve the mid-dome of slices.
									// Compare against PeakMedR (never relative-step LastGoodMedR alone, which can drift into a
									// 1.5-2.5 cm spire once a step lands on the tapering upper dome shoulder!).
									double CeilingUpCoord = RawCeilingUpCoord;
									double AnchorMedR = 0.0;
									if (VerifyAndMeasureCavitySlice(CavityAnchor, nullptr, &AnchorMedR, nullptr) &&
										AnchorMedR > 1.0e-3 &&
										(RawCeilingUpCoord - AnchorUpCoord) > FMath::Max(AnchorMedR * 1.1, 6.0))
									{
										const double StepUp = FMath::Max(AnchorMedR * 0.35, 2.0);
										double LastGoodUp = AnchorUpCoord;
										double PeakMedR = AnchorMedR;
										for (int32 StepIdx = 1; StepIdx <= 12; ++StepIdx)
										{
											const double ProbeUp = FMath::Min(AnchorUpCoord + StepUp * static_cast<double>(StepIdx), RawCeilingUpCoord);
											double PMedR = 0.0;
											double PMinR = 0.0;
											const FVector ProbeOrigin = CavityAnchor + HelmetUpAxis * (ProbeUp - AnchorUpCoord);
											const bool bProbeOk = VerifyAndMeasureCavitySlice(ProbeOrigin, nullptr, &PMedR, &PMinR);
											if (!bProbeOk || PMedR < 0.35 * PeakMedR || PMinR < 0.25 * PeakMedR)
											{
												double LoUp = LastGoodUp;
												double HiUp = ProbeUp;
												for (int32 Bisect = 0; Bisect < 3; ++Bisect)
												{
													if (HiUp - LoUp <= 0.1) break;
													const double MidUp = 0.5 * (LoUp + HiUp);
													double MMedR = 0.0;
													double MMinR = 0.0;
													const FVector MidOrigin = CavityAnchor + HelmetUpAxis * (MidUp - AnchorUpCoord);
													if (VerifyAndMeasureCavitySlice(MidOrigin, nullptr, &MMedR, &MMinR) &&
														!(MMedR < 0.35 * PeakMedR || MMinR < 0.25 * PeakMedR))
													{
														LoUp = MidUp;
													}
													else
													{
														HiUp = MidUp;
													}
												}
												CeilingUpCoord = LoUp;
												break;
											}
											LastGoodUp = ProbeUp;
											PeakMedR = FMath::Max(PeakMedR, PMedR);
											if (ProbeUp >= RawCeilingUpCoord - 1.0e-3)
											{
												break;
											}
										}
									}
									const double MaxSliceUp = FMath::Max(CeilingUpCoord, AnchorUpCoord);

									constexpr int32 NumEnvelopeSlices = 10;
									CavitySlices.Reserve(NumEnvelopeSlices + 3);
									auto TrySampleSlice = [&](double TargetUp, FCavitySliceProfile& OutSlice, double& OutMedR, double& OutMinR) -> bool
									{
										const FVector SliceOrigin = CavityAnchor + HelmetUpAxis * (TargetUp - AnchorUpCoord);
										if (!VerifyAndMeasureCavitySlice(SliceOrigin, &OutSlice, &OutMedR, &OutMinR))
										{
											return false;
										}
										OutSlice.UpCoord = TargetUp;
										return true;
									};

									double PrevSliceUp = -DBL_MAX;
									double PrevMedianR = 0.0;
									double LastTriedUp = -DBL_MAX;
									for (int32 s = 0; s < NumEnvelopeSlices; ++s)
									{
										const double Alpha = (NumEnvelopeSlices > 1)
											? FMath::Sin((0.5 * UE_DOUBLE_PI * static_cast<double>(s)) / static_cast<double>(NumEnvelopeSlices - 1))
											: 0.0;
										const double TargetUp = FMath::Lerp(MinSliceUp, MaxSliceUp, Alpha);
										if (FMath::Abs(TargetUp - LastTriedUp) <= 1.0e-3)
										{
											continue;
										}
										LastTriedUp = TargetUp;
										FCavitySliceProfile CandSlice;
										double CandMedR = 0.0;
										double CandMinR = 0.0;
										if (!TrySampleSlice(TargetUp, CandSlice, CandMedR, CandMinR))
										{
											continue;
										}
										if (CavitySlices.Num() > 0 && PrevMedianR > 1.0e-3 &&
											(CandMedR < 0.35 * PrevMedianR || CandMinR < 0.25 * PrevMedianR))
										{
											double LoUp = PrevSliceUp;
											double HiUp = TargetUp;
											double RefMedR = PrevMedianR;
											for (int32 Bisect = 0; Bisect < 2; ++Bisect)
											{
												if (HiUp - LoUp <= 0.1) break;
												const double MidUp = 0.5 * (LoUp + HiUp);
												FCavitySliceProfile MidSlice;
												double MidMedR = 0.0;
												double MidMinR = 0.0;
												if (TrySampleSlice(MidUp, MidSlice, MidMedR, MidMinR) &&
													!(MidMedR < 0.35 * RefMedR || MidMinR < 0.25 * RefMedR))
												{
													CavitySlices.Add(MidSlice);
													LoUp = MidUp;
													RefMedR = MidMedR;
												}
												else
												{
													HiUp = MidUp;
												}
											}
											break;
										}
										CavitySlices.Add(CandSlice);
										PrevSliceUp = TargetUp;
										PrevMedianR = CandMedR;
									}
									if (CavitySlices.Num() == 0)
									{
										FCavitySliceProfile AnchorSlice;
										double FallbackMedR = 0.0;
										double FallbackMinR = 0.0;
										if (TrySampleSlice(AnchorUpCoord, AnchorSlice, FallbackMedR, FallbackMinR))
										{
											CavitySlices.Add(AnchorSlice);
										}
									}
									CavitySlices.Sort([](const FCavitySliceProfile& A, const FCavitySliceProfile& B) { return A.UpCoord < B.UpCoord; });
									// Bridge narrow inward horizontal liner ribs along each azimuth (reading from an immutable
									// snapshot so adjacent updates never cascade) using R^2 interpolation matching spherical domes.
									const TArray<FCavitySliceProfile> OrigSlices = CavitySlices;
									for (int32 s = 1; s + 1 < OrigSlices.Num(); ++s)
									{
										const double Span = OrigSlices[s + 1].UpCoord - OrigSlices[s - 1].UpCoord;
										if (Span <= 1.0e-6) continue;
										const double W = FMath::Clamp((OrigSlices[s].UpCoord - OrigSlices[s - 1].UpCoord) / Span, 0.0, 1.0);
										for (int32 d = 0; d < 16; ++d)
										{
											const double R0 = OrigSlices[s - 1].DirRadius[d];
											const double R1 = OrigSlices[s + 1].DirRadius[d];
											const double Bridged = FMath::Sqrt(FMath::Max(0.0, FMath::Lerp(R0 * R0, R1 * R1, W)));
											CavitySlices[s].DirRadius[d] = FMath::Max(OrigSlices[s].DirRadius[d], Bridged);
										}
									}
								}
							}

							for (int32 sIdx = 0; sIdx < StrandRanges.Num(); sIdx += StrandStride)
							{
								const int32 RangeStart = StrandRanges[sIdx].Key;
								const int32 RangeEnd = StrandRanges[sIdx].Value;
								for (int32 i = RangeStart; i < RangeEnd; ++i)
								{
								const FVector& SP = GroomData.WorldPoints[i];
								if (!IsFiniteHelmetVec(SP)) continue;
								const double PtUp = FVector::DotProduct(SP, HelmetUpAxis);
								if (PtUp < CrownMinUp || FVector::Distance(SP, HelmetCenter) > HelmetMaxRad * 1.45) continue;

								++CurrentStamp;
								if (CurrentStamp == 0u)
								{
									if (TriVisitStamp.Num() > 0)
									{
										FMemory::Memzero(TriVisitStamp.GetData(), static_cast<SIZE_T>(TriVisitStamp.Num()) * sizeof(uint32));
									}
									CurrentStamp = 1u;
								}

								const int64 BaseCx = FMath::FloorToInt64((SP.X - HelmetCenter.X) / GridCellCm);
								const int64 BaseCy = FMath::FloorToInt64((SP.Y - HelmetCenter.Y) / GridCellCm);
								const int64 BaseCz = FMath::FloorToInt64((SP.Z - HelmetCenter.Z) / GridCellCm);

								double BestD2 = DBL_MAX;
								int32 BestTriIdx = INDEX_NONE;
								FVector BestClosest = FVector::ZeroVector;

								auto TestTri = [&](int32 InTriIdx)
								{
									if (TriVisitStamp[InTriIdx] == CurrentStamp) return;
									TriVisitStamp[InTriIdx] = CurrentStamp;
									const FHelmetTri& Tri = HelmetTris[InTriIdx];
									const FVector Closest = FMath::ClosestPointOnTriangleToPoint(SP, Tri.P0, Tri.P1, Tri.P2);
									const double D2 = FVector::DistSquared(SP, Closest);
									if (D2 < BestD2)
									{
										BestD2 = D2;
										BestTriIdx = InTriIdx;
										BestClosest = Closest;
									}
								};

								for (int64 dz = -1; dz <= 1; ++dz)
								{
									for (int64 dy = -1; dy <= 1; ++dy)
									{
										for (int64 dx = -1; dx <= 1; ++dx)
										{
											if (const TArray<int32>* Bucket = TriGrid.Find(FInt64Vector(BaseCx + dx, BaseCy + dy, BaseCz + dz)))
											{
												for (int32 TriIdx : *Bucket)
												{
													TestTri(TriIdx);
												}
											}
										}
									}
								}
								for (int32 TriIdx : OversizedTris)
								{
									TestTri(TriIdx);
								}

								if (BestTriIdx != INDEX_NONE && BestD2 <= MaxQueryDistSq)
								{
									const FHelmetTri& BestTri = HelmetTris[BestTriIdx];
									constexpr float RimTolSq = 0.05f * 0.05f; // 0.5 mm tolerance for open boundary/rim edges
									bool bOnOpenBoundary = false;
									if ((BestTri.BoundaryEdgeMask & 1u) != 0 && FMath::PointDistToSegmentSquared(BestClosest, BestTri.P0, BestTri.P1) <= RimTolSq) bOnOpenBoundary = true;
									else if ((BestTri.BoundaryEdgeMask & 2u) != 0 && FMath::PointDistToSegmentSquared(BestClosest, BestTri.P1, BestTri.P2) <= RimTolSq) bOnOpenBoundary = true;
									else if ((BestTri.BoundaryEdgeMask & 4u) != 0 && FMath::PointDistToSegmentSquared(BestClosest, BestTri.P2, BestTri.P0) <= RimTolSq) bOnOpenBoundary = true;
									else if ((BestTri.BoundaryVertMask & 1u) != 0 && FVector::DistSquared(BestClosest, BestTri.P0) <= static_cast<double>(RimTolSq)) bOnOpenBoundary = true;
									else if ((BestTri.BoundaryVertMask & 2u) != 0 && FVector::DistSquared(BestClosest, BestTri.P1) <= static_cast<double>(RimTolSq)) bOnOpenBoundary = true;
									else if ((BestTri.BoundaryVertMask & 4u) != 0 && FVector::DistSquared(BestClosest, BestTri.P2) <= static_cast<double>(RimTolSq)) bOnOpenBoundary = true;

									if (!bOnOpenBoundary)
									{
										// Closed/double-walled helmets already have reliable UE outward normals from
										// ExtractActualWorldGeometryForPrimitive; only flip open single-walled shells
										// whose global winding consensus faces inward!
										const FVector OutN = bFlipOpenShellGlobally ? -BestTri.FaceNormal : BestTri.FaceNormal;
										const double SignedOutCm = FVector::DotProduct(SP - BestClosest, OutN);
										if (SignedOutCm > 0.05)
										{
											// On closed/thickened double-walled helmets, a hair point is genuinely contained
											// inside the head cavity iff:
											//  1) BestTri's normal does not point strongly away from CavityAnchor (rejects outer
											//     shell walls beside openings while preserving inner walls, rim caps, and flares),
											//  2) SP lies inside the helmet's measured 3D per-azimuth inner-cavity envelope
											//     CavitySlices (immediately rejects exterior hair in front of or beside an open-face
											//     cutout under flat, sloped, or curved brows/visors or between forward cheek guards
											//     before any LOS/dogleg path runs, while keeping forehead bangs, FAST ear sideburns,
											//     sloped rims, eye-slits, oval heads, and hollow crests intact),
											//  3) +HelmetUpAxis hits an entering overhead helmet surface (SP is in cavity air), AND
											//  4) SP reaches CavityAnchor unobstructed (or via a 2-hop inward horizontal dogleg
											//     clearing inward-protruding inner liner ribs).
											bool bContainedInInnerCavity = false;
											if (!bIsOpenSingleWalledHelmet && bHasCavityAnchor)
											{
												// Horizontal-only outward-normal check: rejects outer cheek/temple walls and flared
												// outer skirts beside openings, while allowing predominantly downward-facing
												// normal-extruded (Solidify/Shell) brow, FAST ear, and upper eye-slit rim caps up to
												// ~48 deg latitude plus horizontal inner liner ribs above or below CavityAnchor.
												const FVector RawSurfToAnchor = CavityAnchor - BestClosest;
												const FVector HorizSurfToAnchor = RawSurfToAnchor - HelmetUpAxis * FVector::DotProduct(RawSurfToAnchor, HelmetUpAxis);
												const double SurfHorizDist = HorizSurfToAnchor.Size();
												const double HorizNormalDot = (SurfHorizDist > 1.0e-2)
													? FVector::DotProduct(OutN, HorizSurfToAnchor / SurfHorizDist)
													: 1.0;
												const double OutNormalDotDown = FVector::DotProduct(OutN, -HelmetUpAxis);
												const bool bNormalNotFacingAway = (SurfHorizDist <= 1.0e-2) ||
													(HorizNormalDot >= -0.35) ||
													(OutNormalDotDown > 0.65 && HorizNormalDot >= -0.75);

												const FVector ToAnchor = CavityAnchor - SP;
												const FVector RelFromAnchor = -ToAnchor;
												const FVector RelHoriz = RelFromAnchor - HelmetUpAxis * FVector::DotProduct(RelFromAnchor, HelmetUpAxis);
												const double HorizDist = RelHoriz.Size();

												bool bInsideCavityEnvelope = true;
												if (CavitySlices.Num() > 0 && HorizDist > 1.0e-2)
												{
													const double LocalR = FVector::DotProduct(RelHoriz, HelmetRightAxis);
													const double LocalF = FVector::DotProduct(RelHoriz, HelmetFwdAxis);
													double Azim = FMath::Atan2(LocalF, LocalR);
													if (Azim < 0.0) Azim += 2.0 * UE_DOUBLE_PI;
													const double AzimBinF = Azim * (16.0 / (2.0 * UE_DOUBLE_PI));
													const int32 Bin0 = static_cast<int32>(FMath::FloorToDouble(AzimBinF)) & 15;
													const int32 Bin1 = (Bin0 + 1) & 15;
													const double BinAlpha = AzimBinF - FMath::FloorToDouble(AzimBinF);

													auto EvalSliceRadius = [&](const FCavitySliceProfile& Slice) -> double
													{
														return FMath::Lerp(Slice.DirRadius[Bin0], Slice.DirRadius[Bin1], BinAlpha);
													};

													double AllowedR = 0.0;
													if (PtUp <= CavitySlices[0].UpCoord)
													{
														AllowedR = EvalSliceRadius(CavitySlices[0]);
													}
													else if (PtUp >= CavitySlices.Last().UpCoord)
													{
														AllowedR = EvalSliceRadius(CavitySlices.Last());
													}
													else
													{
														int32 UpperIdx = 1;
														while (UpperIdx < CavitySlices.Num() - 1 && CavitySlices[UpperIdx].UpCoord < PtUp)
														{
															++UpperIdx;
														}
														const FCavitySliceProfile& S0 = CavitySlices[UpperIdx - 1];
														const FCavitySliceProfile& S1 = CavitySlices[UpperIdx];
														const double Span = S1.UpCoord - S0.UpCoord;
														const double TUp = (Span > 1.0e-6) ? FMath::Clamp((PtUp - S0.UpCoord) / Span, 0.0, 1.0) : 0.0;
														const double R0 = EvalSliceRadius(S0);
														const double R1 = EvalSliceRadius(S1);
														AllowedR = FMath::Sqrt(FMath::Max(0.0, FMath::Lerp(R0 * R0, R1 * R1, TUp)));
													}
													double EnvelopeScale = 1.04;
													if (PtUp < CavitySlices[0].UpCoord &&
														FVector::DotProduct(OutN, (-RelHoriz) / HorizDist) > 0.5)
													{
														// Flared lower rear occiput / neck-skirt inner walls face steeply radially inward;
														// exterior visor undersides fail this radial-inward check and keep the tight 1.04 bound.
														EnvelopeScale = 1.15;
													}
													bInsideCavityEnvelope = (HorizDist <= AllowedR * EnvelopeScale + 0.15);
												}

												double UpDot = 0.0;
												if (bNormalNotFacingAway && bInsideCavityEnvelope &&
													RayCastHelmet(SP, HelmetUpAxis, 1.0e-4, CavityMaxRayDist, /*bAnyHit=*/false, &UpDot) && UpDot < -1.0e-4)
												{
													auto IsClearSegment = [&](const FVector& A, const FVector& B, double StartMinT) -> bool
													{
														const FVector Delta = B - A;
														const double Dist = Delta.Size();
														if (Dist <= 1.0e-3)
														{
															return true;
														}
														return !RayCastHelmet(A, Delta / Dist, StartMinT, Dist - 1.0e-4, /*bAnyHit=*/true, nullptr);
													};

													if (IsClearSegment(SP, CavityAnchor, 1.0e-4))
													{
														bContainedInInnerCavity = true;
													}
													else if (HorizDist > 1.0e-2)
													{
														// 2-hop horizontal-inward dogleg clears interior horizontal/vertical liner ribs
														// while exterior points under projecting brows were already rejected by CavitySlices!
														const double StepIn = FMath::Min(2.5, 0.5 * HorizDist);
														const FVector HorizDir = (-RelHoriz) / HorizDist;
														const FVector MidPt = SP + HorizDir * StepIn;
														if (StepIn > 2.0e-4 &&
															!RayCastHelmet(SP, HorizDir, 1.0e-4, StepIn + 1.0e-4, /*bAnyHit=*/true, nullptr) &&
															IsClearSegment(MidPt, CavityAnchor, 0.0))
														{
															bContainedInInnerCavity = true;
														}
													}
												}
											}
											if (!bContainedInInnerCavity)
											{
												++Report.HeadgearExteriorPokeThroughPointCount;
												Report.MaxHeadgearPokeThroughMm = FMath::Max(Report.MaxHeadgearPokeThroughMm, static_cast<float>(SignedOutCm * 10.0));
												AddDefectMarkerCapped(SP, 0u);
											}
										}
									}
								}
								}
							}

							// 2c. Secondary headgear chinstraps/buckles/webbing obstacle interpenetration check.
							if (SecondaryStrapTris.Num() > 0)
							{
								FBox StrapBox(ForceInit);
								for (const FHelmetTri& ST : SecondaryStrapTris)
								{
									StrapBox += ST.P0;
									StrapBox += ST.P1;
									StrapBox += ST.P2;
								}
								if (StrapBox.IsValid)
								{
									const FBox StrapQueryBox = StrapBox.ExpandBy(0.35);
									constexpr double StrapCellCm = 2.5;
									const FVector StrapOrigin = StrapBox.GetCenter();
									TMap<FInt64Vector, TArray<int32>> StrapGrid;
									for (int32 sti = 0; sti < SecondaryStrapTris.Num(); ++sti)
									{
										const FHelmetTri& ST = SecondaryStrapTris[sti];
										const FVector SMin = ST.P0.ComponentMin(ST.P1).ComponentMin(ST.P2);
										const FVector SMax = ST.P0.ComponentMax(ST.P1).ComponentMax(ST.P2);
										const int64 MinX = FMath::FloorToInt64((SMin.X - StrapOrigin.X) / StrapCellCm);
										const int64 MaxX = FMath::FloorToInt64((SMax.X - StrapOrigin.X) / StrapCellCm);
										const int64 MinY = FMath::FloorToInt64((SMin.Y - StrapOrigin.Y) / StrapCellCm);
										const int64 MaxY = FMath::FloorToInt64((SMax.Y - StrapOrigin.Y) / StrapCellCm);
										const int64 MinZ = FMath::FloorToInt64((SMin.Z - StrapOrigin.Z) / StrapCellCm);
										const int64 MaxZ = FMath::FloorToInt64((SMax.Z - StrapOrigin.Z) / StrapCellCm);
										if ((MaxX - MinX + 1) * (MaxY - MinY + 1) * (MaxZ - MinZ + 1) <= 128)
										{
											for (int64 cz = MinZ; cz <= MaxZ; ++cz)
												for (int64 cy = MinY; cy <= MaxY; ++cy)
													for (int64 cx = MinX; cx <= MaxX; ++cx)
														StrapGrid.FindOrAdd(FInt64Vector(cx, cy, cz)).Add(sti);
										}
									}

									for (int32 sIdx = 0; sIdx < StrandRanges.Num(); sIdx += StrandStride)
									{
										const int32 RS = StrandRanges[sIdx].Key;
										const int32 RE = StrandRanges[sIdx].Value;
										for (int32 i = RS + 1; i < RE; ++i)
										{
											const FVector& A = GroomData.WorldPoints[i - 1];
											const FVector& B = GroomData.WorldPoints[i];
											if (!IsFiniteHelmetVec(A) || !IsFiniteHelmetVec(B)) continue;
											const FBox SegBox(A.ComponentMin(B), A.ComponentMax(B));
											if (!StrapQueryBox.Intersect(SegBox)) continue;
											const FVector Mid = 0.5 * (A + B);
											const FInt64Vector Key(
												FMath::FloorToInt64((Mid.X - StrapOrigin.X) / StrapCellCm),
												FMath::FloorToInt64((Mid.Y - StrapOrigin.Y) / StrapCellCm),
												FMath::FloorToInt64((Mid.Z - StrapOrigin.Z) / StrapCellCm));
											bool bHitStrap = false;
											FVector HitPt = Mid;
											for (int64 dz = -1; dz <= 1 && !bHitStrap; ++dz)
											{
												for (int64 dy = -1; dy <= 1 && !bHitStrap; ++dy)
												{
													for (int64 dx = -1; dx <= 1 && !bHitStrap; ++dx)
													{
														if (const TArray<int32>* Bucket = StrapGrid.Find(Key + FInt64Vector(dx, dy, dz)))
														{
															for (int32 sti : *Bucket)
															{
																const FHelmetTri& ST = SecondaryStrapTris[sti];
																FVector OutHit, OutNorm;
																if (FMath::SegmentTriangleIntersection(A, B, ST.P0, ST.P1, ST.P2, OutHit, OutNorm))
																{
																	bHitStrap = true;
																	HitPt = OutHit;
																	break;
																}
															}
														}
													}
												}
											}
											if (bHitStrap)
											{
												++Report.HeadgearStrapPenetratingPointCount;
												AddDefectMarkerCapped(HitPt, 1u);
											}
										}
									}
									if (Report.HeadgearStrapPenetratingPointCount > 0)
									{
										Report.FailureCodes.AddUnique(TEXT("GROOM_HEADGEAR_STRAP_INTERPENETRATION"));
									}
								}
							}

							// 2d. Helmet-rim sharp shelf kink (> 78 deg localized bend exceeding 2.4x strand's median curvature + 25 deg).
							for (int32 sIdx = 0; sIdx < StrandRanges.Num(); sIdx += StrandStride)
							{
								const int32 RS = StrandRanges[sIdx].Key;
								const int32 RE = StrandRanges[sIdx].Value;
								if (RE - RS < 4) continue;
								TArray<float, TInlineAllocator<32>> StrandBendsDeg;
								TArray<int32, TInlineAllocator<32>> StrandBendVertIdx;
								for (int32 i = RS + 1; i + 1 < RE; ++i)
								{
									const FVector& PPrev = GroomData.WorldPoints[i - 1];
									const FVector& PCur = GroomData.WorldPoints[i];
									const FVector& PNext = GroomData.WorldPoints[i + 1];
									if (!IsFiniteHelmetVec(PPrev) || !IsFiniteHelmetVec(PCur) || !IsFiniteHelmetVec(PNext)) continue;
									const FVector D0 = PCur - PPrev;
									const FVector D1 = PNext - PCur;
									const double L0 = D0.Size();
									const double L1 = D1.Size();
									if (L0 < 0.15 || L1 < 0.15) continue;
									const double CosA = FMath::Clamp(FVector::DotProduct(D0 / L0, D1 / L1), -1.0, 1.0);
									StrandBendsDeg.Add(static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(CosA))));
									StrandBendVertIdx.Add(i);
								}
								if (StrandBendsDeg.Num() < 2) continue;
								TArray<float, TInlineAllocator<32>> SortedBends = StrandBendsDeg;
								SortedBends.Sort();
								const float BaselineP25Bend = SortedBends[SortedBends.Num() / 4];
								for (int32 bi = 0; bi < StrandBendsDeg.Num(); ++bi)
								{
									const float Bend = StrandBendsDeg[bi];
									if (Bend > 78.0f && Bend > (2.4f * BaselineP25Bend + 25.0f))
									{
										const FVector& KinkPt = GroomData.WorldPoints[StrandBendVertIdx[bi]];
										const double KinkUp = FVector::DotProduct(KinkPt, HelmetUpAxis);
										if (FMath::Abs(KinkUp - HelmetMinUp) <= 2.8 && FVector::Distance(KinkPt, HelmetCenter) <= HelmetMaxRad * 1.25)
										{
											++Report.RimShelfKinkStrandCount;
											AddDefectMarkerCapped(KinkPt, 2u);
											break;
										}
									}
								}
							}
							if (Report.RimShelfKinkStrandCount >= 3)
							{
								Report.FailureCodes.AddUnique(TEXT("GROOM_RIM_SHELF_KINK"));
							}

							// 2e. Headgear-to-Head seating audit (eye-line occlusion, misscaled/floating hover, bare cranium/ear clip)
							// & Cards-LOD headgear poke desync.
							if (HeadGeom && HeadGeom->WorldPositions.Num() >= 8 && PrimaryHeadParent)
							{
								FBox HeadBox(ForceInit);
								double HeadMinUp = DBL_MAX, HeadMaxUp = -DBL_MAX;
								double HeadMinRight = DBL_MAX, HeadMaxRight = -DBL_MAX;
								for (int32 hv = 0; hv < HeadGeom->WorldPositions.Num(); ++hv)
								{
									if (HeadGeom->ValidSectionVertexMask.IsValidIndex(hv) && !HeadGeom->ValidSectionVertexMask[hv]) continue;
									const FVector& HP = HeadGeom->WorldPositions[hv];
									if (!IsFiniteHelmetVec(HP) || FVector::Distance(HP, HelmetCenter) > HelmetMaxRad * 2.5) continue;
									HeadBox += HP;
									const double U = FVector::DotProduct(HP, HelmetUpAxis);
									const double R = FVector::DotProduct(HP - HelmetCenter, HelmetRightAxis);
									HeadMinUp = FMath::Min(HeadMinUp, U);
									HeadMaxUp = FMath::Max(HeadMaxUp, U);
									HeadMinRight = FMath::Min(HeadMinRight, R);
									HeadMaxRight = FMath::Max(HeadMaxRight, R);
								}
								if (HeadBox.IsValid && HeadMaxUp > HeadMinUp + 5.0)
								{
									const double HeadSpanRight = FMath::Max(HeadMaxRight - HeadMinRight, 8.0);
									double HelmMinRight = DBL_MAX, HelmMaxRight = -DBL_MAX;
									for (const FHelmetTri& HT : HelmetTris)
									{
										HelmMinRight = FMath::Min(HelmMinRight, FVector::DotProduct(HT.P0 - HelmetCenter, HelmetRightAxis));
										HelmMaxRight = FMath::Max(HelmMaxRight, FVector::DotProduct(HT.P0 - HelmetCenter, HelmetRightAxis));
									}
									const double HelmSpanRight = FMath::Max(HelmMaxRight - HelmMinRight, 1.0);
									if (HelmetMinUp > HeadMaxUp + 0.5 ||
										(HelmetMaxUp - HeadMaxUp) > 12.0 ||
										HelmSpanRight < HeadSpanRight * 0.72 ||
										HelmSpanRight > HeadSpanRight * 2.25)
									{
										Report.FailureCodes.AddUnique(TEXT("HEADGEAR_FLOATING_OR_MISSCALED"));
									}

									FHumanoidSkeletonLandmarks HeadLM;
									ResolveHumanoidSkeletonLandmarks(PrimaryHeadParent, HeadLM, /*bAllowRefPoseFallback=*/true);
									if (HeadLM.bHasEyes)
									{
										FVector FwdDir = (0.5 * (HeadLM.EyeLLoc + HeadLM.EyeRLoc) - HeadBox.GetCenter());
										FwdDir -= HelmetUpAxis * FVector::DotProduct(FwdDir, HelmetUpAxis);
										if (FwdDir.Normalize())
										{
											const bool bLeftBlocked = RayCastHelmet(HeadLM.EyeLLoc, FwdDir, 0.2, HelmetMaxRad * 1.5, /*bAnyHit=*/true, nullptr);
											const bool bRightBlocked = RayCastHelmet(HeadLM.EyeRLoc, FwdDir, 0.2, HelmetMaxRad * 1.5, /*bAnyHit=*/true, nullptr);
											if (bLeftBlocked && bRightBlocked)
											{
												Report.FailureCodes.AddUnique(TEXT("HEADGEAR_OCCLUDES_EYES"));
											}
										}
									}

									// Check bare cranium/ear vertices poking outside the closed upper helmet dome.
									int32 BareHeadClipVerts = 0;
									const double CraniumClipMinUp = HelmetMinUp + (HelmetMaxUp - HelmetMinUp) * 0.30;
									for (int32 hv = 0; hv < HeadGeom->WorldPositions.Num(); hv += FMath::Max(1, HeadGeom->WorldPositions.Num() / 2048))
									{
										if (HeadGeom->ValidSectionVertexMask.IsValidIndex(hv) && !HeadGeom->ValidSectionVertexMask[hv]) continue;
										const FVector& HP = HeadGeom->WorldPositions[hv];
										if (!IsFiniteHelmetVec(HP)) continue;
										if (FVector::DotProduct(HP, HelmetUpAxis) < CraniumClipMinUp) continue;
										const int64 Cx = FMath::FloorToInt64((HP.X - HelmetCenter.X) / GridCellCm);
										const int64 Cy = FMath::FloorToInt64((HP.Y - HelmetCenter.Y) / GridCellCm);
										const int64 Cz = FMath::FloorToInt64((HP.Z - HelmetCenter.Z) / GridCellCm);
										double BestHD2 = DBL_MAX;
										int32 BestHT = INDEX_NONE;
										FVector BestHCP = FVector::ZeroVector;
										for (int64 dz = -1; dz <= 1; ++dz)
											for (int64 dy = -1; dy <= 1; ++dy)
												for (int64 dx = -1; dx <= 1; ++dx)
													if (const TArray<int32>* B = TriGrid.Find(FInt64Vector(Cx + dx, Cy + dy, Cz + dz)))
														for (int32 ti : *B)
														{
															const FVector CP = FMath::ClosestPointOnTriangleToPoint(HP, HelmetTris[ti].P0, HelmetTris[ti].P1, HelmetTris[ti].P2);
															const double D2 = FVector::DistSquared(HP, CP);
															if (D2 < BestHD2) { BestHD2 = D2; BestHT = ti; BestHCP = CP; }
														}
										if (BestHT != INDEX_NONE && BestHD2 <= 9.0 && HelmetTris[BestHT].BoundaryEdgeMask == 0u)
										{
											const FVector OutN = bFlipOpenShellGlobally ? -HelmetTris[BestHT].FaceNormal : HelmetTris[BestHT].FaceNormal;
											if (FVector::DotProduct(HP - BestHCP, OutN) > 0.25 &&
												FVector::DotProduct(OutN, (HP - HelmetCenter).GetSafeNormal()) > 0.35)
											{
												++BareHeadClipVerts;
											}
										}
									}
									if (BareHeadClipVerts >= 6)
									{
										Report.FailureCodes.AddUnique(TEXT("HEADGEAR_CRANIUM_OR_EAR_CLIP"));
									}
								}
							}

							// 2f. Cards-LOD mesh headgear exterior poke desync.
							if (LiveGroomAsset)
							{
								const TArray<FHairGroupsLOD>& LodGroups = LiveGroomAsset->GetHairGroupsLOD();
								const TArray<FHairGroupsCardsSourceDescription>& CardsDescs = LiveGroomAsset->GetHairGroupsCards();
								const bool bApplyHeadDeltaToCards = bHasPosedHeadDelta &&
									(GroomComponent->GetAttachParent() == PrimaryHeadParent) &&
									GroomComponent->GetAttachSocketName().IsNone();
								const FTransform GroomXf = bApplyHeadDeltaToCards
									? (GroomComponent->GetComponentTransform() * PosedHeadDeltaWorld)
									: GroomComponent->GetComponentTransform();
								for (const FHairGroupsCardsSourceDescription& CD : CardsDescs)
								{
									if (CD.LODIndex < 0 || !LodGroups.IsValidIndex(CD.GroupIndex) ||
										!LodGroups[CD.GroupIndex].LODs.IsValidIndex(CD.LODIndex))
									{
										continue;
									}
									const FHairLODSettings& CardLod = LodGroups[CD.GroupIndex].LODs[CD.LODIndex];
									if (!CardLod.bVisible || CardLod.GeometryType != EGroomGeometryType::Cards) continue;
									UStaticMesh* CardMesh = CD.GetMesh();
									const FStaticMeshRenderData* CardRD = CardMesh ? CardMesh->GetRenderData() : nullptr;
									if (!CardRD || CardRD->LODResources.IsEmpty()) continue;
									const FPositionVertexBuffer& CardPVB = CardRD->LODResources[0].VertexBuffers.PositionVertexBuffer;
									const bool bCardCpuOk = !FPlatformProperties::RequiresCookedData() || IsRunningCommandlet() || CardPVB.GetAllowCPUAccess();
									if (!bCardCpuOk || CardPVB.GetNumVertices() == 0 || CardPVB.GetVertexData() == nullptr) continue;
									const uint32 CardStep = FMath::Max<uint32>(1u, CardPVB.GetNumVertices() / 2048u);
									for (uint32 cv = 0; cv < CardPVB.GetNumVertices(); cv += CardStep)
									{
										const FVector CardW = GroomXf.TransformPosition(FVector(CardPVB.VertexPosition(cv)));
										if (!IsFiniteHelmetVec(CardW) || FVector::DotProduct(CardW, HelmetUpAxis) < CrownMinUp) continue;
										const int64 Cx = FMath::FloorToInt64((CardW.X - HelmetCenter.X) / GridCellCm);
										const int64 Cy = FMath::FloorToInt64((CardW.Y - HelmetCenter.Y) / GridCellCm);
										const int64 Cz = FMath::FloorToInt64((CardW.Z - HelmetCenter.Z) / GridCellCm);
										double BestCD2 = DBL_MAX;
										int32 BestCT = INDEX_NONE;
										FVector BestCCP = FVector::ZeroVector;
										for (int64 dz = -1; dz <= 1; ++dz)
											for (int64 dy = -1; dy <= 1; ++dy)
												for (int64 dx = -1; dx <= 1; ++dx)
													if (const TArray<int32>* B = TriGrid.Find(FInt64Vector(Cx + dx, Cy + dy, Cz + dz)))
														for (int32 ti : *B)
														{
															const FVector CP = FMath::ClosestPointOnTriangleToPoint(CardW, HelmetTris[ti].P0, HelmetTris[ti].P1, HelmetTris[ti].P2);
															const double D2 = FVector::DistSquared(CardW, CP);
															if (D2 < BestCD2) { BestCD2 = D2; BestCT = ti; BestCCP = CP; }
														}
										if (BestCT != INDEX_NONE && BestCD2 <= 9.0 && HelmetTris[BestCT].BoundaryEdgeMask == 0u)
										{
											const FVector OutN = bFlipOpenShellGlobally ? -HelmetTris[BestCT].FaceNormal : HelmetTris[BestCT].FaceNormal;
											if (FVector::DotProduct(CardW - BestCCP, OutN) > 0.15 &&
												FVector::DotProduct(OutN, (CardW - HelmetCenter).GetSafeNormal()) > 0.35)
											{
												++Report.CardLodHeadgearPokeVertexCount;
											}
										}
									}
								}
								if (Report.CardLodHeadgearPokeVertexCount > 0)
								{
									Report.FailureCodes.AddUnique(TEXT("GROOM_HEADGEAR_CARD_LOD_POKE_DESYNC"));
								}
							}
							if (WorldBounds.IsValid)
							{
								// Consistent crown clearance along headgear local HelmetUpAxis (immune to posed-vs-T-pose world height offsets)
								double LiveMaxUp = -DBL_MAX;
								for (const FVector& Pt : GroomData.WorldPoints)
								{
									if (IsFiniteHelmetVec(Pt)) LiveMaxUp = FMath::Max(LiveMaxUp, FVector::DotProduct(Pt, HelmetUpAxis));
								}
								if (LiveMaxUp > -DBL_MAX * 0.5 && HelmetMaxUp > -DBL_MAX * 0.5)
								{
									Report.HairCrownCompressionMm = static_cast<float>(FMath::Max(0.0, (HelmetMaxUp - LiveMaxUp) * 10.0));
								}
							}
						}
					}
				}

				if (!Report.bHairMaterialValid)
				{
					Report.FailureCodes.AddUnique(TEXT("WORLD_GRID_FALLBACK_MATERIAL"));
				}
				if (Report.ExplodedStrandSegmentCount > 0)
				{
					Report.FailureCodes.AddUnique(TEXT("GROOM_EXPLODED_STRANDS"));
				}
				if (Report.HeadgearExteriorPokeThroughPointCount > 0)
				{
					Report.FailureCodes.AddUnique(TEXT("GROOM_HEADGEAR_POKE_THROUGH"));
				}
				Report.bPassed = (Report.TotalGpuControlPointCount > 0 || Report.DifferentialHairPixelCount > 0) && Report.FailureCodes.IsEmpty();

				// 3. Render 4-angle (Front, Left, Right, Back/Overhead) defect-highlighted Groom diagnostic strip PNG (works in GPU & -NullRHI).
				if (!OptionalDiagnosticStripPngPath.IsEmpty())
				{
					FBox StripBounds = GroomFocusBounds.IsValid ? GroomFocusBounds : WorldBounds;
					if (!StripBounds.IsValid || StripBounds.GetSize().Size() < 1.0)
					{
						StripBounds = FBox(GroomComponent->GetComponentLocation() - FVector(25.0), GroomComponent->GetComponentLocation() + FVector(25.0));
					}
					if (OptionalHeadgearComponent && OptionalHeadgearComponent->Bounds.GetBox().IsValid)
					{
						const FBox HB = OptionalHeadgearComponent->Bounds.GetBox();
						if (FVector::Distance(HB.GetCenter(), StripBounds.GetCenter()) < 80.0) StripBounds += HB;
					}

					const FVector FocusC = StripBounds.GetCenter();
					const float SpanS = FMath::Max(static_cast<float>(StripBounds.GetSize().GetMax()), 22.0f);
					const float PanelFov = (ActiveCamFov > 5.0f) ? ActiveCamFov : 32.0f;
					const float PanelDist = (ActiveCamDist > 5.0f && GroomFocusBounds.IsValid)
						? ActiveCamDist
						: ((SpanS * 0.72f) / FMath::Max(FMath::Tan(FMath::DegreesToRadians(PanelFov * 0.5f)), 0.1f));

					FIntrinsicCharacterFrame StripFrame;
					bool bHasStripFrame = false;
					if (PrimaryHeadParent)
					{
						StripFrame = DeriveIntrinsicCharacterFrame(PrimaryHeadParent, /*bAllowRefPoseFallback=*/true);
						bHasStripFrame = true;
					}
					else if (GroomComponent->GetOwner())
					{
						StripFrame = DeriveActorLookdevFrame(GroomComponent->GetOwner());
						bHasStripFrame = true;
					}
					FVector UpAxis = (bHasStripFrame && !StripFrame.UpAxis.IsNearlyZero()) ? StripFrame.UpAxis : HeadUpAxis;
					FVector FwdAxis = (bHasStripFrame && !StripFrame.FwdAxis.IsNearlyZero())
						? StripFrame.FwdAxis
						: GroomComponent->GetComponentTransform().TransformVector(FVector::RightVector);
					FwdAxis -= UpAxis * FVector::DotProduct(FwdAxis, UpAxis);
					if (!FwdAxis.Normalize()) FwdAxis = FVector(0.42, 0.91, 0.0).GetSafeNormal();
					const FVector RightAxis = FVector::CrossProduct(UpAxis, FwdAxis).GetSafeNormal();

					const FVector ViewDirs[4] = {
						(FwdAxis + UpAxis * 0.12).GetSafeNormal(),
						(-RightAxis + UpAxis * 0.10).GetSafeNormal(),
						(RightAxis + UpAxis * 0.10).GetSafeNormal(),
						(-FwdAxis * 0.72 + UpAxis * 0.69).GetSafeNormal()
					};
					const TCHAR* ViewTitles[4] = {
						TEXT("1: FRONT"),
						TEXT("2: LEFT"),
						TEXT("3: RIGHT"),
						TEXT("4: BACK / OVERHEAD")
					};

					TArray<UPrimitiveComponent*> StripShowComps = ShowComps;
					if (PrimaryHeadParent && IsValid(PrimaryHeadParent))
					{
						StripShowComps.AddUnique(PrimaryHeadParent);
					}

					const int32 HeaderH = 26;
					const int32 FooterH = 28;
					const int32 CanvasW = SafeRes * 4;
					const int32 CanvasH = SafeRes + HeaderH + FooterH;
					TArray<FColor> Canvas;
					Canvas.Init(FColor(14, 16, 22, 255), CanvasW * CanvasH);

					TArray<const FActualGpuMeshReadbackData*> SwMeshes;
					TArray<const FActualGpuMeshReadbackData*> PureTranslucentStripGeoms;
					TArray<const FActualGpuMeshReadbackData*> MixedTranslucentStripGeoms;
					if (HeadGeom)
					{
						SwMeshes.Add(HeadGeom);
						if (PrimaryHeadParent && IsComponentPurelyTranslucentMaterial(PrimaryHeadParent) && HeadGeom->Indices.Num() >= 3)
						{
							PureTranslucentStripGeoms.Add(HeadGeom);
						}
					}
					if (OptionalHeadgearComponent)
					{
						if (const FActualGpuMeshReadbackData* HG = Session.GetOrReadGeometry(OptionalHeadgearComponent))
						{
							SwMeshes.Add(HG);
							if (DoesComponentUseAnyTranslucentMaterial(OptionalHeadgearComponent) && HG->Indices.Num() >= 3)
							{
								(IsComponentPurelyTranslucentMaterial(OptionalHeadgearComponent) ? PureTranslucentStripGeoms : MixedTranslucentStripGeoms).Add(HG);
							}
						}
					}

					for (int32 pv = 0; pv < 4; ++pv)
					{
						const FVector VCamLoc = FocusC + ViewDirs[pv] * PanelDist;
						const FRotator VCamRot = FRotationMatrix::MakeFromXZ((FocusC - VCamLoc).GetSafeNormal(), UpAxis).Rotator();
						const FRotationMatrix VBasis(VCamRot);
						const FVector CamF = VBasis.GetScaledAxis(EAxis::X);
						const FVector CamR = VBasis.GetScaledAxis(EAxis::Y);
						const FVector CamU = VBasis.GetScaledAxis(EAxis::Z);
						const double TanHalf = FMath::Tan(FMath::DegreesToRadians(PanelFov * 0.5));

						FAovFrame PanelAov;
						const bool bHwPanel = Session.HasHardwareRhi() && !bZeroRbfRdgCrashHazard &&
							Session.CaptureAovFrame(StripShowComps, VCamLoc, VCamRot, /*bOrtho=*/false, PanelFov, /*bBase=*/false, /*bHdr=*/true, PanelAov, /*bEnableHair=*/true) &&
							PanelAov.HdrColorPixels.Num() == SafeRes * SafeRes;

						if (bHwPanel)
						{
							if (PureTranslucentStripGeoms.Num() > 0)
							{
								MergeSoftwareTranslucentIntoAovFrame(PanelAov, PureTranslucentStripGeoms, VCamLoc, VCamRot, /*bOrthographic=*/false, PanelFov, SafeRes, PanelDist * 3.0f, /*bPreserveExistingHdr=*/true, nullptr, 0.0f);
							}
							if (MixedTranslucentStripGeoms.Num() > 0)
							{
								MergeSoftwareTranslucentIntoAovFrame(PanelAov, MixedTranslucentStripGeoms, VCamLoc, VCamRot, /*bOrthographic=*/false, PanelFov, SafeRes, PanelDist * 3.0f, /*bPreserveExistingHdr=*/true, nullptr, 0.25f);
							}
						}
						else if (!bHwPanel && SwMeshes.Num() > 0)
						{
							FCaptureSession::SoftwareRasterizeAovFrame(SwMeshes, VCamLoc, VCamRot, /*bOrtho=*/false, PanelFov, SafeRes, PanelAov);
						}

						const int32 PanelX0 = pv * SafeRes;
						const bool bHasNormalAndDepth =
							(PanelAov.NormalPixels.Num() == SafeRes * SafeRes) &&
							(PanelAov.DepthPixels.Num() == SafeRes * SafeRes);
						for (int32 py = 0; py < SafeRes; ++py)
						{
							for (int32 px = 0; px < SafeRes; ++px)
							{
								const int32 SrcIdx = py * SafeRes + px;
								FColor Pix(20, 23, 30, 255);
								const bool bHasFgDepth = bHasNormalAndDepth &&
									FMath::IsFinite(PanelAov.DepthPixels[SrcIdx].R) &&
									PanelAov.DepthPixels[SrcIdx].R > 0.5f &&
									PanelAov.DepthPixels[SrcIdx].R < PanelDist * 3.0f;
								if (bHwPanel)
								{
									const FLinearColor& HdrP = PanelAov.HdrColorPixels[SrcIdx];
									const bool bHasHdrEnergy = (HdrP.R + HdrP.G + HdrP.B) > 1.0e-4f;
									if (bHasFgDepth || bHasHdrEnergy)
									{
										Pix = TonemapAcesToSrgb(HdrP);
										if (bHasFgDepth)
										{
											const FLinearColor& NP = PanelAov.NormalPixels[SrcIdx];
											const FColor Clay = ShadeClayNormal(FVector(NP.R, NP.G, NP.B).GetSafeNormal(), CamF, CamR, CamU);
											Pix.R = FMath::Max<uint8>(Pix.R, static_cast<uint8>((static_cast<int32>(Clay.R) * 42) / 100));
											Pix.G = FMath::Max<uint8>(Pix.G, static_cast<uint8>((static_cast<int32>(Clay.G) * 42) / 100));
											Pix.B = FMath::Max<uint8>(Pix.B, static_cast<uint8>((static_cast<int32>(Clay.B) * 42) / 100));
										}
									}
								}
								else if (bHasFgDepth)
								{
									const FLinearColor& NP = PanelAov.NormalPixels[SrcIdx];
									Pix = ShadeClayNormal(FVector(NP.R, NP.G, NP.B).GetSafeNormal(), CamF, CamR, CamU);
								}
								Canvas[(HeaderH + py) * CanvasW + (PanelX0 + px)] = Pix;
							}
						}

						auto ProjectPerspective = [&](const FVector& WP, int32& OutX, int32& OutY, double& OutDepth) -> bool
						{
							const FVector Rel = WP - VCamLoc;
							OutDepth = FVector::DotProduct(Rel, CamF);
							if (OutDepth <= 1.0) return false;
							const double InvDen = 1.0 / (OutDepth * FMath::Max(TanHalf, 1.0e-4));
							const double UNdc = FVector::DotProduct(Rel, CamR) * InvDen;
							const double VNdc = FVector::DotProduct(Rel, CamU) * InvDen;
							if (FMath::Abs(UNdc) > 1.05 || FMath::Abs(VNdc) > 1.05) return false;
							OutX = FMath::RoundToInt32((UNdc * 0.5 + 0.5) * static_cast<double>(SafeRes - 1));
							OutY = FMath::RoundToInt32((0.5 - VNdc * 0.5) * static_cast<double>(SafeRes - 1));
							return OutX >= 0 && OutX < SafeRes && OutY >= 0 && OutY < SafeRes;
						};

						// On software / -NullRHI panels, draw hair strands directly over clay head/helmet so strands are visible!
						if (!bHwPanel)
						{
							const int32 DrawStride = FMath::Max(1, AllStrandRanges.Num() / 768);
							for (int32 s = 0; s < AllStrandRanges.Num(); s += DrawStride)
							{
								const int32 RS = AllStrandRanges[s].Key;
								const int32 RE = AllStrandRanges[s].Value;
								for (int32 p = RS + 1; p < RE; ++p)
								{
									int32 X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
									double D0 = 0.0, D1 = 0.0;
									if (ProjectPerspective(GroomData.WorldPoints[p - 1], X0, Y0, D0) &&
										ProjectPerspective(GroomData.WorldPoints[p], X1, Y1, D1))
									{
										const int32 MidIdx = FMath::Clamp((Y0 + Y1) / 2, 0, SafeRes - 1) * SafeRes + FMath::Clamp((X0 + X1) / 2, 0, SafeRes - 1);
										const double GpuD = (PanelAov.DepthPixels.IsValidIndex(MidIdx)) ? PanelAov.DepthPixels[MidIdx].R : 1.0e8;
										if (0.5 * (D0 + D1) <= GpuD + 0.35)
										{
											DrawLineSegment(Canvas, CanvasW, CanvasH, PanelX0 + X0, HeaderH + Y0, PanelX0 + X1, HeaderH + Y1, FColor(205, 165, 115, 255), 1);
										}
									}
								}
							}
						}

						// Overlay color-coded 3D defect markers visible on this camera hemisphere (Red=DomePoke, Orange=Strap, Yellow=Kink, Magenta=Skull).
						for (const FGroomDefectMarker& M : DefectMarkers)
						{
							int32 MX = 0, MY = 0;
							double MD = 0.0;
							if (!ProjectPerspective(M.WorldPos, MX, MY, MD)) continue;
							const int32 PIdx = MY * SafeRes + MX;
							const double SceneD = (PanelAov.DepthPixels.Num() == SafeRes * SafeRes) ? PanelAov.DepthPixels[PIdx].R : 1.0e8;
							if (FMath::IsFinite(SceneD) && SceneD > 0.5 && MD > SceneD + 3.0) continue; // Occluded on far side of head
							FColor MarkerCol(255, 55, 55, 255);
							if (M.Kind == 1u) MarkerCol = FColor(255, 165, 30, 255);
							else if (M.Kind == 2u) MarkerCol = FColor(255, 235, 60, 255);
							else if (M.Kind == 3u) MarkerCol = FColor(235, 70, 255, 255);
							for (int32 dy = -2; dy <= 2; ++dy)
							{
								for (int32 dx = -2; dx <= 2; ++dx)
								{
									const int32 px = MX + dx;
									const int32 py = MY + dy;
									if (px >= 0 && px < SafeRes && py >= 0 && py < SafeRes)
									{
										Canvas[(HeaderH + py) * CanvasW + (PanelX0 + px)] = MarkerCol;
									}
								}
							}
						}

						DrawRectOutline(Canvas, CanvasW, CanvasH, PanelX0, HeaderH, PanelX0 + SafeRes - 1, HeaderH + SafeRes - 1, FColor(48, 54, 68, 255), 1);
						DrawBitmapText(Canvas, CanvasW, CanvasH, ViewTitles[pv], PanelX0 + 8, 7, FColor(230, 236, 245, 255), 2);
					}

					const FString ShortName = GroomComponent->GetName().Left(24);
					const FString Footer = FString::Printf(
						TEXT("%s %s | PTS=%d DIFF=%d WIDE=%d | DOME=%d(%.1fMM) STRAP=%d KINK=%d SKULL=%d(%.1fMM)"),
						Report.bPassed ? TEXT("[PASS]") : TEXT("[FAIL]"),
						*ShortName,
						Report.TotalGpuControlPointCount,
						Report.DifferentialHairPixelCount,
						Report.WideShotHairPixelCount,
						Report.HeadgearExteriorPokeThroughPointCount,
						Report.MaxHeadgearPokeThroughMm,
						Report.HeadgearStrapPenetratingPointCount,
						Report.RimShelfKinkStrandCount,
						Report.InteriorSkullPenetratingPointCount,
						Report.MaxInteriorSkullPenetrationMm);
					const int32 FooterScale = (Footer.Len() * 12 + 16 <= CanvasW) ? 2 : 1;
					const int32 FooterY = HeaderH + SafeRes + ((FooterScale == 2) ? 7 : 10);
					DrawBitmapText(Canvas, CanvasW, CanvasH, Footer, 8, FooterY,
						!Report.bPassed ? FColor(255, 115, 115, 255) : FColor(150, 235, 170, 255),
						FooterScale);

					if (SaveColorBufferToPng(OptionalDiagnosticStripPngPath, CanvasW, CanvasH, Canvas))
					{
						Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
					}
				}
				for (int32 mi = 0; mi < DefectMarkers.Num() && Report.TopOffenders.Num() < 64; ++mi)
				{
					const FGroomDefectMarker& M = DefectMarkers[mi];
					FOpticsVertexOffender Off;
					Off.LocationCm = M.WorldPos;
					if (M.Kind == 0u)
					{
						Off.IssueType = TEXT("GROOM_HEADGEAR_POKE_THROUGH");
						Off.RegionName = TEXT("HeadgearDome");
						Off.SeverityMm = Report.MaxHeadgearPokeThroughMm;
					}
					else if (M.Kind == 1u)
					{
						Off.IssueType = TEXT("GROOM_HEADGEAR_STRAP_PENETRATION");
						Off.RegionName = TEXT("HeadgearStrap");
						Off.SeverityMm = FMath::Max(Report.MaxHeadgearPokeThroughMm, 2.0f);
					}
					else if (M.Kind == 2u)
					{
						Off.IssueType = TEXT("GROOM_RIM_SHELF_KINK");
						Off.RegionName = TEXT("HeadgearRim");
						Off.SeverityMm = static_cast<float>(Report.RimShelfKinkStrandCount);
					}
					else
					{
						Off.IssueType = TEXT("GROOM_INTERIOR_SKULL_PENETRATION");
						Off.RegionName = TEXT("SkullInterior");
						Off.SeverityMm = Report.MaxInteriorSkullPenetrationMm;
					}
					Off.Detail = FString::Printf(TEXT("Groom defect marker (%s) at (%.1f, %.1f, %.1f) cm."), *Off.IssueType, M.WorldPos.X, M.WorldPos.Y, M.WorldPos.Z);
					Report.TopOffenders.Add(MoveTemp(Off));
				}
			}
			else
			{
				if (!Report.bHairMaterialValid)
				{
					Report.FailureCodes.AddUnique(TEXT("WORLD_GRID_FALLBACK_MATERIAL"));
				}
				if (Report.ExplodedStrandSegmentCount > 0)
				{
					Report.FailureCodes.AddUnique(TEXT("GROOM_EXPLODED_STRANDS"));
				}
				if (Report.HeadgearExteriorPokeThroughPointCount > 0)
				{
					Report.FailureCodes.AddUnique(TEXT("GROOM_HEADGEAR_POKE_THROUGH"));
				}
				Report.bPassed = (Report.TotalGpuControlPointCount > 0 || Report.DifferentialHairPixelCount > 0) && Report.FailureCodes.IsEmpty();

				if (!OptionalDiagnosticStripPngPath.IsEmpty() && WithHairAov.Width > 0)
				{
					const FString Footer = FString::Printf(
						TEXT("GROOM: %s | PTS=%d VRAM=%s EXPLODED=%d HELMET_POKE=%d (%.1fMM) DIFFPX=%d"),
						*GroomComponent->GetName(),
						Report.TotalGpuControlPointCount,
						Report.bReadActualGpuStrandVram ? TEXT("YES") : TEXT("CPU"),
						Report.ExplodedStrandSegmentCount,
						Report.HeadgearExteriorPokeThroughPointCount,
						Report.MaxHeadgearPokeThroughMm,
						Report.DifferentialHairPixelCount);

					if (ComposeDiagnosticStripPng(
						OptionalDiagnosticStripPngPath,
						WithHairAov,
						nullptr,
						nullptr,
						nullptr,
						nullptr,
						nullptr,
						!Report.bHairMaterialValid,
						Footer))
					{
						Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
					}
				}
			}

			if (Report.ExplodedStrandSegmentCount > 0)
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("GROOM_EXPLODED_STRANDS");
				Off.RegionName = TEXT("Strands");
				Off.LocationCm = Report.GpuStrandsWorldBounds.IsValid ? Report.GpuStrandsWorldBounds.GetCenter() : GroomComponent->GetComponentLocation();
				Off.SeverityMm = Report.MaxStrandStepLengthCm * 10.0f;
				Off.Detail = FString::Printf(TEXT("%d exploded strand segments (max step %.2f cm)."), Report.ExplodedStrandSegmentCount, Report.MaxStrandStepLengthCm);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			if (Report.DetachedScalpRootCount > 0)
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("GROOM_SCALP_ROOT_DETACHMENT");
				Off.RegionName = TEXT("ScalpRoots");
				Off.LocationCm = Report.GpuStrandsWorldBounds.IsValid ? Report.GpuStrandsWorldBounds.GetCenter() : GroomComponent->GetComponentLocation();
				Off.SeverityMm = Report.MaxScalpRootDistanceMm;
				Off.Detail = FString::Printf(TEXT("%d detached scalp roots (max %.2f mm)."), Report.DetachedScalpRootCount, Report.MaxScalpRootDistanceMm);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			if (Report.CrossMeshBindingRefPoseOffsetMm > 15.0f)
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("GROOM_CROSS_MESH_BINDING_REFPOSE_OFFSET");
				Off.RegionName = TEXT("Binding");
				Off.LocationCm = GroomComponent->GetComponentLocation();
				Off.SeverityMm = Report.CrossMeshBindingRefPoseOffsetMm;
				Off.Detail = FString::Printf(TEXT("Source-to-target RefPose head offset=%.1f mm."), Report.CrossMeshBindingRefPoseOffsetMm);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			if (Report.FailureCodes.Contains(TEXT("GROOM_HAIR_SPECULAR_BLOWOUT")))
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("GROOM_HAIR_SPECULAR_BLOWOUT");
				Off.RegionName = TEXT("HairShading");
				Off.LocationCm = Report.GpuStrandsWorldBounds.IsValid ? Report.GpuStrandsWorldBounds.GetCenter() : GroomComponent->GetComponentLocation();
				Off.SeverityMm = Report.BlownSpecularHairPixelFraction * 100.0f;
				Off.SecondaryMetricMm = Report.PeakHairLinearLuminance;
				Off.Detail = FString::Printf(TEXT("%.1f%% of hair pixels clipped white (PeakLinearLuma=%.2f)."), Report.BlownSpecularHairPixelFraction * 100.0f, Report.PeakHairLinearLuminance);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
			{
				const FString PrimaryCode = (Report.FailureCodes.Num() > 0) ? Report.FailureCodes[0] : TEXT("NONE");
				const FOpticsJsonMetric Metrics[] = {
					FOpticsJsonMetric::Str(TEXT("componentName"), GroomComponent->GetName()),
					FOpticsJsonMetric::Bool(TEXT("readActualGpuStrandVram"), Report.bReadActualGpuStrandVram),
					FOpticsJsonMetric::Number(TEXT("evaluatedGroupCount"), Report.EvaluatedGroupCount),
					FOpticsJsonMetric::Number(TEXT("totalControlPoints"), Report.TotalGpuControlPointCount),
					FOpticsJsonMetric::Number(TEXT("maxStrandStepLengthCm"), Report.MaxStrandStepLengthCm),
					FOpticsJsonMetric::Number(TEXT("explodedStrandSegments"), Report.ExplodedStrandSegmentCount),
					FOpticsJsonMetric::Number(TEXT("differentialHairPixels"), Report.DifferentialHairPixelCount),
					FOpticsJsonMetric::Number(TEXT("blownSpecularHairPixelFraction"), Report.BlownSpecularHairPixelFraction),
					FOpticsJsonMetric::Number(TEXT("peakHairLinearLuminance"), Report.PeakHairLinearLuminance),
					FOpticsJsonMetric::Number(TEXT("headgearPokePoints"), Report.HeadgearExteriorPokeThroughPointCount),
					FOpticsJsonMetric::Number(TEXT("maxHeadgearPokeMm"), Report.MaxHeadgearPokeThroughMm),
					FOpticsJsonMetric::Number(TEXT("interiorSkullPenetratingPoints"), Report.InteriorSkullPenetratingPointCount),
					FOpticsJsonMetric::Number(TEXT("maxInteriorSkullPenetrationMm"), Report.MaxInteriorSkullPenetrationMm),
					FOpticsJsonMetric::Number(TEXT("detachedScalpRootCount"), Report.DetachedScalpRootCount),
					FOpticsJsonMetric::Number(TEXT("crossMeshBindingRefPoseOffsetMm"), Report.CrossMeshBindingRefPoseOffsetMm),
					FOpticsJsonMetric::Bool(TEXT("hairMaterialValid"), Report.bHairMaterialValid)
				};
				Report.SummaryJson = BuildOpticsSummaryJson(
					TEXT("InspectGroomDataOptics"),
					Report.bPassed,
					PrimaryCode,
					Report.FailureCodes,
					Metrics,
					Report.TopOffenders,
					16);
			}

			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — Groom] %s (%s) | Groups=%d Pts=%d VRAM=%s MatValid=%s | MaxStep=%.2fcm Exploded=%d | DiffHairPx=%d WidePx=%d SpecBlow=%.1f%%(PkLuma=%.1f) | HelmetPoke=%d (%.2fmm) StrapPoke=%d Kink=%d SkullClip=%d (%.2fmm) SrcOff=%.1fmm%s"),
				*GroomComponent->GetName(),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				Report.EvaluatedGroupCount,
				Report.TotalGpuControlPointCount,
				Report.bReadActualGpuStrandVram ? TEXT("YES") : TEXT("CPU"),
				Report.bHairMaterialValid ? TEXT("YES") : TEXT("NO"),
				Report.MaxStrandStepLengthCm,
				Report.ExplodedStrandSegmentCount,
				Report.DifferentialHairPixelCount,
				Report.WideShotHairPixelCount,
				Report.BlownSpecularHairPixelFraction * 100.0f,
				Report.PeakHairLinearLuminance,
				Report.HeadgearExteriorPokeThroughPointCount,
				Report.MaxHeadgearPokeThroughMm,
				Report.HeadgearStrapPenetratingPointCount,
				Report.RimShelfKinkStrandCount,
				Report.InteriorSkullPenetratingPointCount,
				Report.MaxInteriorSkullPenetrationMm,
				Report.CrossMeshBindingRefPoseOffsetMm,
				Report.FailureCodes.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" | Failures=[%s]"), *FString::Join(Report.FailureCodes, TEXT(", "))));

			return Report;
		}

		inline bool DoesGroomMaterialSlotRequireHairStrandsUsageImpl(UPrimitiveComponent* InComp, int32 MaterialSlotIndex)
		{
			const UGroomComponent* GroomComp = Cast<UGroomComponent>(InComp);
			if (!GroomComp || MaterialSlotIndex < 0)
			{
				return false;
			}
			const UGroomAsset* GroomAsset = GroomComp->GroomAsset.Get();
			if (!GroomAsset)
			{
				if (const FObjectPropertyBase* PendingProp = CastField<FObjectPropertyBase>(UGroomComponent::StaticClass()->FindPropertyByName(TEXT("GroomAssetBeingLoaded"))))
				{
					GroomAsset = Cast<UGroomAsset>(PendingProp->GetObjectPropertyValue_InContainer(GroomComp));
				}
			}
			if (!GroomAsset)
			{
				return false;
			}
			// Inspect HairGroupsRendering + HairGroupsLOD directly to match UE 5.9 FHairStrandsSceneProxy
			// GetMaterialIndexWithFallback (INDEX_NONE -> 0, GroomComponent.cpp:427, 567) while avoiding both:
			// (1) OOB crash inside UGroomComponent::GetMaterialGeometryType when HairGroupsPlatformData is unbuilt,
			// (2) false-positive Strands requirements on Cards/Meshes-only groups where HairGroupsRendering[g]
			//     leaves MaterialSlotName at default NAME_None (GroomAssetRendering.cpp:29-34).
			// Note: A mixed Strands+Cards group whose HairGroupsRendering[g].MaterialSlotName is unbound (NAME_None)
			// STILL renders its Strands LODs using slot 0 at runtime, so Cards bindings on slot 0 must NOT mask it.
			const TArray<FHairGroupsRendering>& RenderingGroups = GroomAsset->GetHairGroupsRendering();
			const TArray<FHairGroupsLOD>& LodGroups = GroomAsset->GetHairGroupsLOD();
			auto GroupCanRenderStrands = [&LodGroups](int32 GroupIdx) -> bool
			{
				if (!LodGroups.IsValidIndex(GroupIdx) || LodGroups[GroupIdx].LODs.IsEmpty())
				{
					return true;
				}
				for (const FHairLODSettings& Lod : LodGroups[GroupIdx].LODs)
				{
					if (Lod.bVisible && Lod.GeometryType == EGroomGeometryType::Strands)
					{
						return true;
					}
				}
				return false;
			};

			for (int32 GroupIdx = 0; GroupIdx < RenderingGroups.Num(); ++GroupIdx)
			{
				if (!GroupCanRenderStrands(GroupIdx))
				{
					continue;
				}
				const int32 RawIdx = GroomAsset->GetMaterialIndex(RenderingGroups[GroupIdx].MaterialSlotName);
				const int32 EffectiveIdx = (RawIdx != INDEX_NONE) ? RawIdx : 0;
				if (EffectiveIdx == MaterialSlotIndex)
				{
					return true;
				}
			}
			return false;
		}

		inline bool InspectGroomAssetImpl(
			UObject* TargetAsset,
			int32& OutStrandCount,
			int32& OutVertexCount,
			TArray<FName>& OutMaterialSlotNames,
			TArray<FString>& OutFallbackMaterialSlotNames)
		{
			OutStrandCount = 0;
			OutVertexCount = 0;
			OutMaterialSlotNames.Reset();
			OutFallbackMaterialSlotNames.Reset();
			UGroomAsset* Groom = Cast<UGroomAsset>(TargetAsset);
			if (!Groom) return false;

#if WITH_EDITORONLY_DATA
			if (Groom->CanRebuildFromDescription())
			{
				const FHairDescription& Desc = Groom->GetHairDescription();
				OutStrandCount = Desc.GetNumStrands();
				OutVertexCount = Desc.GetNumVertices();
			}
#endif
			if (OutStrandCount == 0 && OutVertexCount == 0)
			{
				for (const FHairGroupInfoWithVisibility& Info : Groom->GetHairGroupsInfo())
				{
					OutStrandCount += Info.NumCurves;
					OutVertexCount += Info.NumCurveVertices;
				}
			}
			OutMaterialSlotNames = Groom->GetMaterialSlotNames();

			const UMaterial* DefaultSurf = UMaterial::GetDefaultMaterial(MD_Surface);
			for (int32 m = 0; m < Groom->GetHairGroupsMaterials().Num(); ++m)
			{
				const FHairGroupsMaterial& GM = Groom->GetHairGroupsMaterials()[m];
				const UMaterial* Base = GM.Material ? GM.Material->GetMaterial() : nullptr;
				const bool bIsFallback = (!Base || Base == DefaultSurf ||
					Base->GetName().Contains(TEXT("WorldGridMaterial")) ||
					Base->GetName().Equals(TEXT("DefaultMaterial"), ESearchCase::IgnoreCase));
				if (bIsFallback)
				{
					OutFallbackMaterialSlotNames.Add(GM.SlotName.ToString());
				}
			}
			return true;
		}

		inline bool CanMutateGroomAssetInMemory(const UObject* Asset)
		{
			if (!Asset) return false;
			const UPackage* Pkg = Asset->GetOutermost();
			if (!Pkg) return false;
			if (Pkg == GetTransientPackage()) return true;
			const FString PkgName = Pkg->GetName();
			return PkgName.StartsWith(TEXT("/Game/")) || PkgName.StartsWith(TEXT("/Temp/"));
		}

		inline bool CanSaveGroomAssetToDisk(const UObject* Asset)
		{
			if (!Asset || !Asset->IsAsset()) return false;
			const UPackage* Pkg = Asset->GetOutermost();
			if (!Pkg || Pkg == GetTransientPackage() || Asset->GetOuter() != Pkg || Pkg->ContainsMap()) return false;
			return Pkg->GetName().StartsWith(TEXT("/Game/"));
		}

		inline bool SaveGroomAssetPackage(UObject* Asset)
		{
#if WITH_EDITOR
			if (!CanSaveGroomAssetToDisk(Asset)) return false;
			UPackage* Pkg = Asset->GetOutermost();
			FString PackageFilename;
			if (!FPackageName::TryConvertLongPackageNameToFilename(Pkg->GetName(), PackageFilename, FPackageName::GetAssetPackageExtension()))
			{
				return false;
			}
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			return UPackage::SavePackage(Pkg, Asset, *PackageFilename, SaveArgs);
#else
			(void)Asset;
			return false;
#endif
		}

		/** Exact 3x3 symmetric Jacobi eigensolver returning peak-to-peak geometric thickness (cm) along the minor principal axis. */
		inline float ComputeRbfSmallestPrincipalExtentCm(const TArray<FVector>& Points)
		{
			TArray<FVector> Valid;
			Valid.Reserve(Points.Num());
			FVector Mean = FVector::ZeroVector;
			for (const FVector& P : Points)
			{
				if (!P.ContainsNaN() && FMath::IsFinite(P.X) && FMath::IsFinite(P.Y) && FMath::IsFinite(P.Z))
				{
					Valid.Add(P);
					Mean += P;
				}
			}
			// Fewer than 4 points are always coplanar (0 thickness).
			if (Valid.Num() < 4)
			{
				return 0.0f;
			}

			const double InvN = 1.0 / static_cast<double>(Valid.Num());
			Mean *= InvN;

			double A[3][3] = { {0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}, {0.0, 0.0, 0.0} };
			for (const FVector& P : Valid)
			{
				const double Dx = P.X - Mean.X;
				const double Dy = P.Y - Mean.Y;
				const double Dz = P.Z - Mean.Z;
				A[0][0] += Dx * Dx; A[0][1] += Dx * Dy; A[0][2] += Dx * Dz;
				A[1][1] += Dy * Dy; A[1][2] += Dy * Dz;
				A[2][2] += Dz * Dz;
			}
			A[0][0] *= InvN; A[0][1] *= InvN; A[0][2] *= InvN;
			A[1][0] = A[0][1]; A[1][1] *= InvN; A[1][2] *= InvN;
			A[2][0] = A[0][2]; A[2][1] = A[1][2]; A[2][2] *= InvN;

			double V[3][3] = { {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0} };
			for (int32 Iter = 0; Iter < 32; ++Iter)
			{
				int32 p = 0, q = 1;
				double MaxOff = FMath::Abs(A[0][1]);
				if (FMath::Abs(A[0][2]) > MaxOff) { p = 0; q = 2; MaxOff = FMath::Abs(A[0][2]); }
				if (FMath::Abs(A[1][2]) > MaxOff) { p = 1; q = 2; MaxOff = FMath::Abs(A[1][2]); }
				if (MaxOff < 1.0e-12)
				{
					break;
				}

				const double App = A[p][p];
				const double Aqq = A[q][q];
				const double Apq = A[p][q];
				const double Tau = (Aqq - App) / (2.0 * Apq);
				const double T = (Tau >= 0.0 ? 1.0 : -1.0) / (FMath::Abs(Tau) + FMath::Sqrt(1.0 + Tau * Tau));
				const double C = 1.0 / FMath::Sqrt(1.0 + T * T);
				const double S = T * C;

				A[p][p] = App - T * Apq;
				A[q][q] = Aqq + T * Apq;
				A[p][q] = 0.0;
				A[q][p] = 0.0;

				const int32 r = 3 - p - q;
				const double Apr = A[p][r];
				const double Aqr = A[q][r];
				A[p][r] = C * Apr - S * Aqr;
				A[r][p] = A[p][r];
				A[q][r] = S * Apr + C * Aqr;
				A[r][q] = A[q][r];

				for (int32 i = 0; i < 3; ++i)
				{
					const double Vip = V[i][p];
					const double Viq = V[i][q];
					V[i][p] = C * Vip - S * Viq;
					V[i][q] = S * Vip + C * Viq;
				}
			}

			int32 MinCol = 0;
			if (A[1][1] < A[MinCol][MinCol]) MinCol = 1;
			if (A[2][2] < A[MinCol][MinCol]) MinCol = 2;

			const FVector MinorAxis = FVector(V[0][MinCol], V[1][MinCol], V[2][MinCol]).GetSafeNormal();
			if (MinorAxis.IsNearlyZero())
			{
				return 0.0f;
			}

			double MinProj = DBL_MAX;
			double MaxProj = -DBL_MAX;
			for (const FVector& P : Valid)
			{
				const double Proj = FVector::DotProduct(P - Mean, MinorAxis);
				MinProj = FMath::Min(MinProj, Proj);
				MaxProj = FMath::Max(MaxProj, Proj);
			}
			const double ThicknessCm = FMath::Max(0.0, MaxProj - MinProj);
			return FMath::IsFinite(ThicknessCm) ? static_cast<float>(ThicknessCm) : 0.0f;
		}

		inline FString GroomGuideTypeToString(EGroomGuideType GuideType)
		{
			switch (GuideType)
			{
			case EGroomGuideType::Imported:  return TEXT("Imported");
			case EGroomGuideType::Generated: return TEXT("Generated");
			case EGroomGuideType::Rigged:    return TEXT("Rigged");
			default:                         return TEXT("Unknown");
			}
		}

		inline UGroomAsset* ResolveGroomAssetFromComponent(UGroomComponent* GroomComp)
		{
			if (!GroomComp) return nullptr;
			if (UGroomAsset* Asset = GroomComp->GroomAsset.Get())
			{
				return Asset;
			}
			if (const FObjectPropertyBase* PendingProp = CastField<FObjectPropertyBase>(UGroomComponent::StaticClass()->FindPropertyByName(TEXT("GroomAssetBeingLoaded"))))
			{
				return Cast<UGroomAsset>(PendingProp->GetObjectPropertyValue_InContainer(GroomComp));
			}
			return nullptr;
		}

		inline UGroomBindingAsset* ResolveGroomBindingAssetFromComponent(UGroomComponent* GroomComp)
		{
			if (!GroomComp) return nullptr;
			if (UGroomBindingAsset* Binding = GroomComp->BindingAsset.Get())
			{
				return Binding;
			}
			if (const FObjectPropertyBase* PendingProp = CastField<FObjectPropertyBase>(UGroomComponent::StaticClass()->FindPropertyByName(TEXT("BindingAssetBeingLoaded"))))
			{
				return Cast<UGroomBindingAsset>(PendingProp->GetObjectPropertyValue_InContainer(GroomComp));
			}
			return nullptr;
		}

		inline void WaitForPendingGroomCompilation(UGroomComponent* GroomComp, UGroomAsset*& InOutGroomAsset, UGroomBindingAsset*& InOutBindingAsset)
		{
			TArray<UObject*> PendingAssets;
			if (InOutGroomAsset && (!InOutGroomAsset->IsValid() || (GroomComp && GroomComp->GroomAsset.Get() == nullptr)))
			{
				PendingAssets.Add(InOutGroomAsset);
			}
			if (InOutBindingAsset &&
				(InOutBindingAsset->IsCompiling() ||
				 InOutBindingAsset->HasAnyDependenciesCompiling() ||
				 !InOutBindingAsset->IsValid() ||
				 (GroomComp && GroomComp->BindingAsset.Get() == nullptr)))
			{
				PendingAssets.Add(InOutBindingAsset);
			}
			if (PendingAssets.Num() > 0)
			{
				FAssetCompilingManager::Get().FinishCompilationForObjects(PendingAssets);
				if (UGroomAsset* RefreshedGroom = ResolveGroomAssetFromComponent(GroomComp))
				{
					InOutGroomAsset = RefreshedGroom;
				}
				if (UGroomBindingAsset* RefreshedBinding = ResolveGroomBindingAssetFromComponent(GroomComp))
				{
					InOutBindingAsset = RefreshedBinding;
				}
			}
		}

		inline FGroomBindingAuditReport AuditGroomCardBindingAndRbfHealthImpl(
			UPrimitiveComponent* InGroomComp,
			float MinRequiredRbfSamples,
			float MinRbfNonCoplanarThicknessCm,
			const FString& OptionalDiagnosticStripPngPath,
			int32 Resolution)
		{
			FGroomBindingAuditReport Report;
			Report.bUsedHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());

			UGroomComponent* GroomComp = Cast<UGroomComponent>(InGroomComp);
			UGroomAsset* GroomAsset = ResolveGroomAssetFromComponent(GroomComp);
			if (!IsValid(GroomComp) || !IsValid(GroomAsset))
			{
				Report.bPassed = false;
				Report.FailureCodes.AddUnique(TEXT("GROOM_BINDING_INVALID_COMPONENT"));
				Report.SummaryLog = InGroomComp
					? FString::Printf(TEXT("[AgentDataOptics — GroomBinding] FAIL: %s is not a valid UGroomComponent with a GroomAsset."), *InGroomComp->GetName())
					: TEXT("[AgentDataOptics — GroomBinding] FAIL: GroomComponent is null.");
				return Report;
			}

			// Pass 1 (read-only usage flags) BEFORE WaitForPendingGroomCompilation() -> FinishCacheDerivedDatas()
			// can synchronously call RecreateRenderState_Concurrent() -> CreateSceneProxy() -> SetMaterialUsage()!
			bool bPrePrepareFallback = CheckComponentHasFallbackOrInvalidMaterial(GroomComp, /*bVerifyRuntimeShaderMap=*/false);

			UGroomBindingAsset* BindingAsset = ResolveGroomBindingAssetFromComponent(GroomComp);
			FGCObjectScopeGuard GroomGuard(GroomComp);
			FGCObjectScopeGuard AssetGuard(GroomAsset);
			FGCObjectScopeGuard BindingGuard(BindingAsset);
			WaitForPendingGroomCompilation(GroomComp, GroomAsset, BindingAsset);
			if (!IsValid(GroomComp) || !IsValid(GroomAsset))
			{
				Report.bPassed = false;
				Report.FailureCodes.AddUnique(TEXT("GROOM_BINDING_INVALID_COMPONENT"));
				Report.SummaryLog = TEXT("[AgentDataOptics — GroomBinding] FAIL: GroomComponent or GroomAsset became invalid during compilation.");
				return Report;
			}
			Report.GroomName = GroomAsset->GetName();
			Report.BindingName = BindingAsset ? BindingAsset->GetName() : TEXT("None");

			const int32 NumGroups = FMath::Max3(
				GroomAsset->GetNumHairGroups(),
				GroomAsset->GetHairGroupsInterpolation().Num(),
				GroomAsset->GetHairGroupsLOD().Num());
			Report.GroupCount = NumGroups;

			const TArray<FHairGroupsInterpolation>& InterpGroups = GroomAsset->GetHairGroupsInterpolation();
			const TArray<FHairGroupsLOD>& LodGroups = GroomAsset->GetHairGroupsLOD();
			const TArray<FHairGroupPlatformData>& PlatGroups = GroomAsset->GetHairGroupsPlatformData();
			const TArray<FHairGroupInfoWithVisibility>& InfoGroups = GroomAsset->GetHairGroupsInfo();
			const bool bAssetGlobalInterp = GroomAsset->GetEnableGlobalInterpolation();

			const bool bHasDesc = GroomAsset->CanRebuildFromDescription();
			const FHairDescriptionGroups* DescGroupsPtr = nullptr;
#if WITH_EDITORONLY_DATA
			if (bHasDesc)
			{
				DescGroupsPtr = &GroomAsset->GetHairDescriptionGroups();
			}
#endif

			const int32 MinSamplesReq = FMath::Max(1, FMath::CeilToInt(MinRequiredRbfSamples));
			const float SafeMinThicknessCm = FMath::Max(0.0f, MinRbfNonCoplanarThicknessCm);

			Report.Groups.Reserve(NumGroups);
			// Flush rendering commands once before any GameThread FBulkData::LockReadOnly() so we never race
			// RenderThread GroomResources.cpp::InternalAllocate Lock(LOCK_READ_ONLY) -> check(IsUnlocked()) crash.
			FlushRenderingCommands();

			TArray<int32> ZeroRbfCrashGroups;
			const bool bZeroRbfRdgCrashHazard = HasZeroRbfGlobalInterpolationRdgCrashHazard(GroomComp, &ZeroRbfCrashGroups);

			for (int32 g = 0; g < NumGroups; ++g)
			{
				FGroomGroupBindingHealth H;
				H.GroupIndex = g;

				const EGroomGuideType GuideType = InterpGroups.IsValidIndex(g)
					? InterpGroups[g].InterpolationSettings.GuideType
					: EGroomGuideType::Generated;
				H.GuideTypeName = GroomGuideTypeToString(GuideType);
				H.CurveDecimation = InterpGroups.IsValidIndex(g) ? InterpGroups[g].DecimationSettings.CurveDecimation : 1.0f;
				H.VertexDecimation = InterpGroups.IsValidIndex(g) ? InterpGroups[g].DecimationSettings.VertexDecimation : 1.0f;

				int32 ImportedGuideCount = 0;
				if (DescGroupsPtr && DescGroupsPtr->HairGroups.IsValidIndex(g))
				{
					H.SourceStrandCurveCount = static_cast<int32>(DescGroupsPtr->HairGroups[g].Strands.GetNumCurves());
					ImportedGuideCount = static_cast<int32>(DescGroupsPtr->HairGroups[g].Guides.GetNumCurves());
				}
				else if (PlatGroups.IsValidIndex(g))
				{
					H.SourceStrandCurveCount = static_cast<int32>(FMath::Max(
						PlatGroups[g].Strands.BulkData.GetNumSourceCurves(),
						PlatGroups[g].Strands.BulkData.GetNumCurves()));
				}
				else if (InfoGroups.IsValidIndex(g))
				{
					H.SourceStrandCurveCount = InfoGroups[g].NumCurves;
				}

				if (PlatGroups.IsValidIndex(g) && PlatGroups[g].Guides.BulkData.GetNumCurves() > 0)
				{
					H.SimGuideCurveCount = static_cast<int32>(PlatGroups[g].Guides.BulkData.GetNumCurves());
					H.SimGuideVertexCount = static_cast<int32>(PlatGroups[g].Guides.BulkData.GetNumPoints());
				}
				else if (InfoGroups.IsValidIndex(g))
				{
					H.SimGuideCurveCount = InfoGroups[g].NumGuides;
					H.SimGuideVertexCount = InfoGroups[g].NumGuideVertices;
				}
				if (H.SimGuideCurveCount == 0 && BindingAsset && BindingAsset->GetGroupInfos().IsValidIndex(g))
				{
					H.SimGuideCurveCount = BindingAsset->GetGroupInfos()[g].SimRootCount;
				}

				bool bVisibleCardsOrMeshesUsesGlobalOrSim = false;
				if (LodGroups.IsValidIndex(g) && LodGroups[g].LODs.Num() > 0)
				{
					for (int32 LodIdx = 0; LodIdx < LodGroups[g].LODs.Num(); ++LodIdx)
					{
						const FHairLODSettings& LodSet = LodGroups[g].LODs[LodIdx];
						if (!LodSet.bVisible)
						{
							continue;
						}
						const bool bIsCards = (LodSet.GeometryType == EGroomGeometryType::Cards);
						const bool bIsCardsOrMeshes = bIsCards || (LodSet.GeometryType == EGroomGeometryType::Meshes);
						if (bIsCards)
						{
							H.bHasVisibleCardsLod = true;
						}

						const bool bLodGlobalInterp = GroomAsset->IsGlobalInterpolationEnable(g, LodIdx);
						const bool bCanQuerySim = (GroomAsset->GetHairGroupsPhysics().Num() == GroomAsset->GetHairGroupsLOD().Num());
						const bool bLodSim = (bCanQuerySim && GroomAsset->IsSimulationEnable(g, LodIdx)) || (LodSet.Simulation == EGroomOverrideType::Enable);
						if (bLodGlobalInterp)
						{
							H.bGlobalInterpolationEnabled = true;
						}
						if (bIsCardsOrMeshes && (bLodGlobalInterp || bLodSim))
						{
							bVisibleCardsOrMeshesUsesGlobalOrSim = true;
						}
					}
				}
				else
				{
					H.bGlobalInterpolationEnabled = bAssetGlobalInterp;
					if (PlatGroups.IsValidIndex(g) && PlatGroups[g].Cards.HasValidData())
					{
						H.bHasVisibleCardsLod = true;
						bVisibleCardsOrMeshesUsesGlobalOrSim = bAssetGlobalInterp;
					}
				}

				// Inspect UGroomBindingAsset SimRootBulkDatas RBF sample counts and 3D non-coplanar thickness
				if (BindingAsset && BindingAsset->GetHairGroupsPlatformData().IsValidIndex(g))
				{
					const UGroomBindingAsset::FHairGroupPlatformData& BindGroup = BindingAsset->GetHairGroupsPlatformData()[g];
					const int32 MinBuiltMeshLod = FMath::Max(0, BindingAsset->GetTargetMeshUsedMinLOD());
					bool bFoundAnySimRootLod = false;
					int32 MinSamples = INT32_MAX;
					float MinThicknessCm = FLT_MAX;
					bool bMeasuredAnyThickness = false;

					for (const FHairStrandsRootBulkData& SimRoot : BindGroup.SimRootBulkDatas)
					{
						// Skip unbuilt LOD slots below TargetMeshUsedMinLOD (UE 5.9 GroomBindingBuilder.cpp:2542-2566
						// stamps OutLOD.LODIndex = LODIndex++ >= 0 with RootCount=0, SampleCount=0 on skipped LODs).
						if ((SimRoot.Header.LODIndex < 0 || SimRoot.Header.LODIndex < MinBuiltMeshLod) &&
							SimRoot.Header.RootCount == 0 && SimRoot.Header.SampleCount == 0)
						{
							continue;
						}
						bFoundAnySimRootLod = true;
						const int32 SampleCount = static_cast<int32>(SimRoot.Header.SampleCount);
						MinSamples = FMath::Min(MinSamples, SampleCount);

						if (SampleCount < 4)
						{
							MinThicknessCm = 0.0f;
							bMeasuredAnyThickness = true;
						}
						else if (SimRoot.Data.RestSamplePositionsBuffer.GetBulkDataSize() > 0 &&
							!SimRoot.Data.RestSamplePositionsBuffer.Data.IsLocked() &&
							(SimRoot.Data.RestSamplePositionsBuffer.IsBulkDataLoaded() || SimRoot.Data.RestSamplePositionsBuffer.Data.CanLoadFromDisk()))
						{
							const int64 ByteSize = SimRoot.Data.RestSamplePositionsBuffer.GetBulkDataSize();
							const int32 AvailableCount = static_cast<int32>(ByteSize / static_cast<int64>(sizeof(FVector4f)));
							const int32 ReadCount = FMath::Min(SampleCount, AvailableCount);
							if (ReadCount >= 4)
							{
								const FVector4f* RawPts = static_cast<const FVector4f*>(SimRoot.Data.RestSamplePositionsBuffer.Data.LockReadOnly());
								TArray<FVector> Pts;
								Pts.Reserve(ReadCount);
								if (RawPts)
								{
									for (int32 s = 0; s < ReadCount; ++s)
									{
										Pts.Add(FVector(RawPts[s].X, RawPts[s].Y, RawPts[s].Z));
									}
								}
								SimRoot.Data.RestSamplePositionsBuffer.Data.Unlock();
								if (Pts.Num() >= 4)
								{
									const float LodThickness = ComputeRbfSmallestPrincipalExtentCm(Pts);
									MinThicknessCm = FMath::Min(MinThicknessCm, LodThickness);
									bMeasuredAnyThickness = true;
								}
							}
						}
					}

					if (bFoundAnySimRootLod)
					{
						H.MinRbfSampleCount = (MinSamples == INT32_MAX) ? 0 : MinSamples;
						H.MinRbfThicknessCm = bMeasuredAnyThickness ? MinThicknessCm : 0.0f;
					}
					else
					{
						H.MinRbfSampleCount = 0;
						H.MinRbfThicknessCm = 0.0f;
					}
				}

				// Inspect Card Guides -> Sim Guides interpolation bottleneck
				bool bFoundActiveBottleneckLod = false;
				if (PlatGroups.IsValidIndex(g))
				{
					struct FPackedCurveInterp
					{
						uint32 CurveIndex : 24;
						uint32 CurveWeight : 8;
						uint32 PointIndex;
					};
					static_assert(sizeof(FPackedCurveInterp) == 8, "Unexpected FHairInterpolationCurve packed size");

					int32 WorstCardGuides = 0;
					int32 WorstDistinctSimCurves = 0;

					const TArray<FHairGroupPlatformData::FCards::FLOD>& CardLods = PlatGroups[g].Cards.LODs;
					for (int32 CardLodIdx = 0; CardLodIdx < CardLods.Num(); ++CardLodIdx)
					{
						const FHairGroupPlatformData::FCards::FLOD& CardLod = CardLods[CardLodIdx];
						const int32 LodCardGuides = static_cast<int32>(CardLod.GuideBulkData.GetNumCurves());
						if (LodCardGuides <= 0)
						{
							continue;
						}

						int32 DistinctCount = 0;
						const FHairStrandsInterpolationBulkData& InterpBulk = CardLod.GuideInterpolationBulkData;
						const uint32 InterpCurves = InterpBulk.Header.CurveCount;
						const uint32 Stride = InterpBulk.Header.Strides.CurveInterpolationStride;
						const bool bSingleGuide = (InterpBulk.Header.Flags & FHairStrandsInterpolationBulkData::DataFlags_HasSingleGuideData) != 0;
						const uint32 KCount = bSingleGuide ? 1u : 2u;

						if (!InterpBulk.Data.CurveInterpolation.Data.IsLocked() &&
							(InterpBulk.Data.CurveInterpolation.IsBulkDataLoaded() || InterpBulk.Data.CurveInterpolation.Data.CanLoadFromDisk()) &&
							InterpCurves > 0 &&
							Stride >= sizeof(FPackedCurveInterp) * KCount &&
							InterpBulk.Data.CurveInterpolation.GetBulkDataSize() >= static_cast<int64>(InterpCurves) * static_cast<int64>(Stride))
						{
							const uint8* RawBytes = static_cast<const uint8*>(InterpBulk.Data.CurveInterpolation.Data.LockReadOnly());
							TSet<uint32> DistinctSimCurves;
							if (RawBytes)
							{
								for (uint32 c = 0; c < InterpCurves; ++c)
								{
									const FPackedCurveInterp* Entry = reinterpret_cast<const FPackedCurveInterp*>(RawBytes + static_cast<size_t>(c) * static_cast<size_t>(Stride));
									for (uint32 k = 0; k < KCount; ++k)
									{
										if (k == 0 || Entry[k].CurveWeight > 0)
										{
											DistinctSimCurves.Add(Entry[k].CurveIndex);
										}
									}
								}
							}
							InterpBulk.Data.CurveInterpolation.Data.Unlock();
							DistinctCount = DistinctSimCurves.Num();
						}
						else if (H.SimGuideCurveCount > 0)
						{
							DistinctCount = FMath::Min(LodCardGuides, H.SimGuideCurveCount);
						}

						const bool bHasLodEntry = (LodGroups.IsValidIndex(g) && LodGroups[g].LODs.IsValidIndex(CardLodIdx));
						const bool bCanQuerySim = (GroomAsset->GetHairGroupsPhysics().Num() == GroomAsset->GetHairGroupsLOD().Num());
						const bool bCardLodUsesGlobalOrSim = bHasLodEntry
							? (LodGroups[g].LODs[CardLodIdx].bVisible &&
							   (LodGroups[g].LODs[CardLodIdx].GeometryType == EGroomGeometryType::Cards ||
							    LodGroups[g].LODs[CardLodIdx].GeometryType == EGroomGeometryType::Meshes) &&
							   (GroomAsset->IsGlobalInterpolationEnable(g, CardLodIdx) ||
							    (bCanQuerySim && GroomAsset->IsSimulationEnable(g, CardLodIdx)) ||
							    LodGroups[g].LODs[CardLodIdx].Simulation == EGroomOverrideType::Enable))
							: bVisibleCardsOrMeshesUsesGlobalOrSim;

						const bool bThisBottleneck = bCardLodUsesGlobalOrSim && (LodCardGuides >= 16 && DistinctCount == 1);
						if (bThisBottleneck && (!bFoundActiveBottleneckLod || LodCardGuides > WorstCardGuides))
						{
							bFoundActiveBottleneckLod = true;
							WorstCardGuides = LodCardGuides;
							WorstDistinctSimCurves = DistinctCount;
						}
						else if (!bFoundActiveBottleneckLod && LodCardGuides > WorstCardGuides)
						{
							WorstCardGuides = LodCardGuides;
							WorstDistinctSimCurves = DistinctCount;
						}
					}

					H.CardGuideCount = WorstCardGuides;
					H.DistinctCardSimCurveCount = WorstDistinctSimCurves;
				}

				// Evaluate failure flags for this group
				// UE 5.9 GroomBuilder falls back to generated guides whenever GuideType==Imported has 0 imported guides,
				// AND decimates imported guides down to RiggedGuideNumCurves whenever GuideType==Rigged (GroomBuilder.cpp:2592).
				const bool bUsesGeneratedOrRigged =
					(GuideType == EGroomGuideType::Generated) ||
					(DescGroupsPtr != nullptr && GuideType == EGroomGuideType::Imported && ImportedGuideCount == 0) ||
					(GuideType == EGroomGuideType::Rigged);

				const bool bGuidesActuallyCollapsed =
					(H.SimGuideCurveCount < 4) ||
					(H.SimGuideCurveCount < MinSamplesReq && H.CurveDecimation <= 0.01f);

				H.bCollapsedByDecimation =
					bUsesGeneratedOrRigged &&
					bGuidesActuallyCollapsed &&
					bVisibleCardsOrMeshesUsesGlobalOrSim;

				H.bDegenerateRbf =
					H.bGlobalInterpolationEnabled &&
					(BindingAsset != nullptr) &&
					(H.MinRbfSampleCount < MinSamplesReq || H.MinRbfThicknessCm < SafeMinThicknessCm);

				H.bSingleGuideBottleneck =
					bFoundActiveBottleneckLod &&
					bVisibleCardsOrMeshesUsesGlobalOrSim &&
					(H.CardGuideCount >= 16) &&
					(H.DistinctCardSimCurveCount == 1);

				if (bZeroRbfRdgCrashHazard && ZeroRbfCrashGroups.Contains(g))
				{
					H.bGlobalInterpolationEnabled = true;
					H.bDegenerateRbf = true;
					Report.FailureCodes.AddUnique(TEXT("GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD"));
				}
				if (H.bCollapsedByDecimation)
				{
					Report.FailureCodes.AddUnique(TEXT("GROOM_GENERATED_GUIDES_COLLAPSED_BY_DECIMATION"));
				}
				if (H.bDegenerateRbf)
				{
					Report.FailureCodes.AddUnique(TEXT("GROOM_RBF_INSUFFICIENT_OR_COPLANAR_SAMPLES"));
				}
				if (H.bSingleGuideBottleneck)
				{
					Report.FailureCodes.AddUnique(TEXT("GROOM_CARDS_SINGLE_GUIDE_BOTTLENECK"));
				}
				if (H.bCollapsedByDecimation || H.bDegenerateRbf || H.bSingleGuideBottleneck)
				{
					++Report.AffectedGroupCount;
				}

				Report.Groups.Add(MoveTemp(H));
			}

			Report.bPassed = Report.FailureCodes.IsEmpty();

			// Optional visual diagnostic strip when hardware RHI is active (skip HairStrands RDG capture when bZeroRbfRdgCrashHazard is active to prevent RenderGraphValidation.cpp:519 crash!)
			if (!OptionalDiagnosticStripPngPath.IsEmpty() && Report.bUsedHardwareRhi && !bZeroRbfRdgCrashHazard && IsValid(GroomComp) && GroomComp->GetWorld())
			{
				const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
				FCaptureSession Session(GroomComp->GetWorld(), SafeRes);
				if (Session.HasHardwareRhi())
				{
					TWeakObjectPtr<UGroomComponent> WeakGroom(GroomComp);
					TArray<USkinnedMeshComponent*> BoundParentSkinnedComps;
					ResolveBoundParentSkinnedComponents(GroomComp, BoundParentSkinnedComps);
					TArray<TWeakObjectPtr<USkinnedMeshComponent>> WeakBoundParents;
					WeakBoundParents.Reserve(BoundParentSkinnedComps.Num());
					for (USkinnedMeshComponent* ParentSkinned : BoundParentSkinnedComps)
					{
						WeakBoundParents.Add(ParentSkinned);
					}

					TArray<UPrimitiveComponent*> ShowComps;
					TArray<UPrimitiveComponent*> PrepComps;
					auto RebuildStripComps = [&]()
					{
						ShowComps.Reset();
						PrepComps.Reset();
						if (UGroomComponent* LiveGroom = WeakGroom.Get(); IsValid(LiveGroom))
						{
							ShowComps.Add(LiveGroom);
							PrepComps.Add(LiveGroom);
						}
						for (const TWeakObjectPtr<USkinnedMeshComponent>& WeakParent : WeakBoundParents)
						{
							if (USkinnedMeshComponent* LiveParent = WeakParent.Get(); IsValid(LiveParent))
							{
								PrepComps.AddUnique(LiveParent);
							}
						}
					};
					RebuildStripComps();

					bPrePrepareFallback = bPrePrepareFallback || CheckComponentHasFallbackOrInvalidMaterial(GroomComp, /*bVerifyRuntimeShaderMap=*/false);
					FAssetCompilingManager::Get().FinishAllCompilation();
					if (IsValid(GroomComp))
					{
						RebuildStripComps();
						bPrePrepareFallback = bPrePrepareFallback || CheckComponentHasFallbackOrInvalidMaterial(GroomComp, /*bVerifyRuntimeShaderMap=*/false);
						Session.PrepareFrameForComponents(PrepComps);
					}
					if (IsValid(GroomComp))
					{
						RebuildStripComps();
						// Populate bound parent FGPUSkinCache BEFORE rendering bound groom so strands don't evaluate to NaN!
						for (const TWeakObjectPtr<USkinnedMeshComponent>& WeakParent : WeakBoundParents)
						{
							if (USkinnedMeshComponent* LiveParent = WeakParent.Get(); IsValid(LiveParent))
							{
								Session.GetOrReadGeometry(LiveParent);
							}
						}
					}
					if (IsValid(GroomComp))
					{
						RebuildStripComps();
						FBox Bounds = GroomComp->Bounds.GetBox();
						if (!Bounds.IsValid || Bounds.GetSize().Size() < 1.0)
						{
							Bounds = FBox(GroomComp->GetComponentLocation() - FVector(25.0), GroomComp->GetComponentLocation() + FVector(25.0));
						}
						const FVector Center = Bounds.GetCenter();
						const float Span = FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 22.0f);
						const float FovDeg = 32.0f;
						const float Dist = (Span * 0.68f) / FMath::Max(FMath::Tan(FMath::DegreesToRadians(FovDeg * 0.5f)), 0.1f);
						const FVector CamLoc = Center + FVector(Dist * 0.45, Dist * 0.92, Span * 0.12);
						const FRotator CamRot = (Center - CamLoc).Rotation();
						TArray<bool> GroupGuidesReadyBeforeWarmup;
						CollectReadyGroomGuideGroups(GroomComp, GroupGuidesReadyBeforeWarmup);
						Session.WarmupVirtualTextures(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, 2, /*bEnableHairStrands=*/true);
						FlushAndPrimeGroomNiagaraSimulation(GroomComp, GroupGuidesReadyBeforeWarmup);
						FAovFrame Frame;
						if (IsValid(GroomComp) && Session.CaptureAovFrame(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/true, /*bHdr=*/true, Frame, /*bEnableHair=*/true) && Frame.Width > 0)
						{
							const bool bHasFallbackMat = bPrePrepareFallback || CheckComponentHasFallbackOrInvalidMaterial(GroomComp, /*bVerifyRuntimeShaderMap=*/true);
							const FString Footer = FString::Printf(
								TEXT("GROOM BINDING: %s (%s) | GROUPS=%d AFFECTED=%d | %s"),
								*Report.GroomName,
								Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
								Report.GroupCount,
								Report.AffectedGroupCount,
								*FString::Join(Report.FailureCodes, TEXT(", ")));
							if (ComposeDiagnosticStripPng(OptionalDiagnosticStripPngPath, Frame, nullptr, nullptr, nullptr, nullptr, nullptr, bHasFallbackMat, Footer))
							{
								Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
							}
						}
					}
				}
			}

			int32 SummaryMinGuides = INT32_MAX;
			int32 SummaryMinRbf = INT32_MAX;
			float SummaryMinThick = FLT_MAX;
			for (const FGroomGroupBindingHealth& H : Report.Groups)
			{
				SummaryMinGuides = FMath::Min(SummaryMinGuides, H.SimGuideCurveCount);
				SummaryMinRbf = FMath::Min(SummaryMinRbf, H.MinRbfSampleCount);
				SummaryMinThick = FMath::Min(SummaryMinThick, H.MinRbfThicknessCm);
			}
			if (Report.Groups.IsEmpty())
			{
				SummaryMinGuides = 0;
				SummaryMinRbf = 0;
				SummaryMinThick = 0.0f;
			}

			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — GroomBinding] %s (Binding=%s, %s) | Groups=%d Affected=%d | MinSimGuides=%d MinRbfSamples=%d MinRbfThick=%.2fcm | Failures=[%s]"),
				*Report.GroomName,
				*Report.BindingName,
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				Report.GroupCount,
				Report.AffectedGroupCount,
				SummaryMinGuides,
				SummaryMinRbf,
				SummaryMinThick,
				*FString::Join(Report.FailureCodes, TEXT(", ")));

			return Report;
		}

		inline FGroomBindingAutoFixReport AutoFixMetaHumanMediumGroomCardBindingImpl(
			UPrimitiveComponent* InGroomComp,
			bool bRestoreDecimationOnGeneratedGuideGroups,
			bool bDisableGlobalInterpFallbackIfNoHairDesc,
			bool bRebuildBindingSynchronously,
			bool bSaveModifiedAssets)
		{
			FGroomBindingAutoFixReport Report;
			UGroomComponent* GroomComp = Cast<UGroomComponent>(InGroomComp);
			UGroomAsset* GroomAsset = ResolveGroomAssetFromComponent(GroomComp);
			if (!GroomComp || !GroomAsset)
			{
				Report.bSuccess = false;
				Report.SummaryLog = TEXT("[AgentDataOptics — GroomBindingFix] FAIL: GroomComponent or GroomAsset is null.");
				return Report;
			}

			UGroomBindingAsset* BindingAsset = ResolveGroomBindingAssetFromComponent(GroomComp);
			FGCObjectScopeGuard GroomGuard(GroomComp);
			FGCObjectScopeGuard AssetGuard(GroomAsset);
			FGCObjectScopeGuard BindingGuard(BindingAsset);
			WaitForPendingGroomCompilation(GroomComp, GroomAsset, BindingAsset);
			const FGroomBindingAuditReport BeforeAudit = AuditGroomCardBindingAndRbfHealthImpl(GroomComp, 4.0f, 0.5f, TEXT(""), 128);

			auto ExtractMinStats = [](const FGroomBindingAuditReport& Audit, int32& OutMinGuides, int32& OutMinRbf)
			{
				if (Audit.Groups.IsEmpty())
				{
					OutMinGuides = 0;
					OutMinRbf = 0;
					return;
				}
				OutMinGuides = INT32_MAX;
				OutMinRbf = INT32_MAX;
				for (const FGroomGroupBindingHealth& G : Audit.Groups)
				{
					OutMinGuides = FMath::Min(OutMinGuides, G.SimGuideCurveCount);
					OutMinRbf = FMath::Min(OutMinRbf, G.MinRbfSampleCount);
				}
			};
			ExtractMinStats(BeforeAudit, Report.BeforeMinSimGuides, Report.BeforeMinRbfSamples);

			if (BeforeAudit.bPassed)
			{
				Report.bSuccess = true;
				Report.AfterMinSimGuides = Report.BeforeMinSimGuides;
				Report.AfterMinRbfSamples = Report.BeforeMinRbfSamples;
				Report.SummaryLog = FString::Printf(
					TEXT("[AgentDataOptics — GroomBindingFix] NO_OP: %s already passes Card Binding & RBF health audit."),
					*GroomAsset->GetName());
				return Report;
			}

			if (!CanMutateGroomAssetInMemory(GroomAsset))
			{
				Report.bSuccess = false;
				Report.AfterMinSimGuides = Report.BeforeMinSimGuides;
				Report.AfterMinRbfSamples = Report.BeforeMinRbfSamples;
				Report.SummaryLog = FString::Printf(
					TEXT("[AgentDataOptics — GroomBindingFix] REFUSED: Refusing to mutate non-/Game/, non-/Temp/ GroomAsset '%s' (%s)."),
					*GroomAsset->GetName(),
					GroomAsset->GetOutermost() ? *GroomAsset->GetOutermost()->GetName() : TEXT("null"));
				return Report;
			}

			bool bModifiedGroom = false;
			bool bModifiedRiggedGuides = false;
			bool bDeferredRiggedMeshRebuild = false;
			TSet<int32> FixedGroupIndices;
			const bool bCanRebuildDesc = GroomAsset->CanRebuildFromDescription();

			bool bBeforeHadDegenerateRbfWithValidGuides = false;
			for (const FGroomGroupBindingHealth& H : BeforeAudit.Groups)
			{
				if (H.bDegenerateRbf && H.SimGuideCurveCount >= 4)
				{
					bBeforeHadDegenerateRbfWithValidGuides = true;
					break;
				}
			}

			// Path 1: Restore collapsed CurveDecimation / VertexDecimation (and RiggedGuideNumCurves for all Rigged groups)
			// when source HairDescription is available
			if (bCanRebuildDesc && bRestoreDecimationOnGeneratedGuideGroups)
			{
				const FHairDescriptionGroups* FixDescGroupsPtr = nullptr;
#if WITH_EDITORONLY_DATA
				FixDescGroupsPtr = &GroomAsset->GetHairDescriptionGroups();
#endif
				TArray<FHairGroupsInterpolation>& InterpGroups = GroomAsset->GetHairGroupsInterpolation();
				for (const FGroomGroupBindingHealth& H : BeforeAudit.Groups)
				{
					if (!H.bCollapsedByDecimation && !H.bDegenerateRbf && !H.bSingleGuideBottleneck)
					{
						continue;
					}
					if (!InterpGroups.IsValidIndex(H.GroupIndex))
					{
						continue;
					}
					FHairGroupsInterpolation& GI = InterpGroups[H.GroupIndex];
					const int32 ImportedGuideCount = (FixDescGroupsPtr && FixDescGroupsPtr->HairGroups.IsValidIndex(H.GroupIndex))
						? static_cast<int32>(FixDescGroupsPtr->HairGroups[H.GroupIndex].Guides.GetNumCurves())
						: 0;
					const bool bIsRigged = (GI.InterpolationSettings.GuideType == EGroomGuideType::Rigged);
					const bool bGeneratedGuideFallback =
						(GI.InterpolationSettings.GuideType == EGroomGuideType::Generated) ||
						(FixDescGroupsPtr != nullptr && GI.InterpolationSettings.GuideType == EGroomGuideType::Imported && ImportedGuideCount == 0);
					const bool bEligible =
						bGeneratedGuideFallback ||
						bIsRigged ||
						(H.SimGuideCurveCount < 4);

					const int32 MinDesiredGuides = FMath::Min(FMath::Max(H.SourceStrandCurveCount, 1), 16);
					const float CurDensity = FMath::Max(GI.InterpolationSettings.HairToGuideDensity, 0.0f);
					const float RiggedEffectiveGuides = (ImportedGuideCount == 0 && H.SourceStrandCurveCount > 0)
						? FMath::Min(static_cast<float>(H.SourceStrandCurveCount) * GI.DecimationSettings.CurveDecimation, static_cast<float>(GI.InterpolationSettings.RiggedGuideNumCurves))
						: static_cast<float>(GI.InterpolationSettings.RiggedGuideNumCurves);
					const float EstimatedGuides = bIsRigged
						? RiggedEffectiveGuides
						: static_cast<float>(H.SourceStrandCurveCount) * GI.DecimationSettings.CurveDecimation * CurDensity;
					const bool bRiggedZeroImportedDecimationCollapse =
						bIsRigged && ImportedGuideCount == 0 && H.SourceStrandCurveCount >= 4 &&
						(H.SimGuideCurveCount < 4 || EstimatedGuides < static_cast<float>(MinDesiredGuides)) &&
						GI.DecimationSettings.CurveDecimation < 1.0f;
					const bool bNeedsDecimationOrDensityRestore =
						(GI.DecimationSettings.CurveDecimation < 0.05f) ||
						bRiggedZeroImportedDecimationCollapse ||
						(!bIsRigged && H.SourceStrandCurveCount >= 4 && (H.SimGuideCurveCount < 4 || EstimatedGuides < static_cast<float>(MinDesiredGuides)) &&
							(GI.DecimationSettings.CurveDecimation < 1.0f || CurDensity < 1.0f));
					const bool bNeedsRiggedGuideRestore = (bIsRigged && GI.InterpolationSettings.RiggedGuideNumCurves < 4);
					if (bEligible && (bNeedsDecimationOrDensityRestore || bNeedsRiggedGuideRestore))
					{
						if (!bModifiedGroom)
						{
							GroomAsset->Modify();
						}
						if (bNeedsDecimationOrDensityRestore)
						{
							const float Density = bIsRigged
								? 1.0f
								: FMath::Max(GI.InterpolationSettings.HairToGuideDensity, 0.01f);
							const float TargetGuides = FMath::Min(150.0f, static_cast<float>(FMath::Max(H.SourceStrandCurveCount, MinDesiredGuides)));
							const float TargetDecimation = FMath::Clamp(
								TargetGuides / FMath::Max(1.0f, static_cast<float>(H.SourceStrandCurveCount) * Density),
								0.25f,
								1.0f);
							GI.DecimationSettings.CurveDecimation = FMath::Max(GI.DecimationSettings.CurveDecimation, FMath::Max(0.25f, TargetDecimation));
							GI.DecimationSettings.VertexDecimation = 1.0f;
							if (bIsRigged && ImportedGuideCount == 0)
							{
								bModifiedRiggedGuides = true;
							}
							if (!bIsRigged && H.SourceStrandCurveCount >= 4)
							{
								const float PostRenCurves = static_cast<float>(H.SourceStrandCurveCount) * GI.DecimationSettings.CurveDecimation;
								if (PostRenCurves * GI.InterpolationSettings.HairToGuideDensity < static_cast<float>(MinDesiredGuides))
								{
									const float MinDensityNeeded = FMath::Clamp(
										static_cast<float>(MinDesiredGuides) / FMath::Max(1.0f, PostRenCurves),
										0.01f,
										1.0f);
									GI.InterpolationSettings.HairToGuideDensity = FMath::Max(GI.InterpolationSettings.HairToGuideDensity, MinDensityNeeded);
								}
							}
						}
						if (bNeedsRiggedGuideRestore)
						{
							GI.InterpolationSettings.RiggedGuideNumCurves = FMath::Clamp(
								FMath::Max(16, H.SourceStrandCurveCount),
								4,
								100);
							bModifiedRiggedGuides = true;
						}
						FixedGroupIndices.Add(H.GroupIndex);
						bModifiedGroom = true;
					}
				}

				if (bModifiedGroom)
				{
#if WITH_EDITORONLY_DATA
					// UE 5.9 GroomAsset.cpp:3224-3295: HasChanged_Cards() only compares HairGroupsCards vs CachedHairGroupsCards,
					// so restoring HairGroupsInterpolation alone skips BuildHairGroup_Cards() and leaves Cards.LODs[i].InterpolationBulkData
					// stale on all-Card-LOD MetaHuman Medium grooms! Release resources and clear Cards.LODs ONLY for fixed groups
					// whose valid Card LODs all have a matching Desc->ImportedMesh != nullptr so CacheDerivedDatas() rebuilds them cleanly.
					{
						FGroomComponentRecreateRenderStateContext RecreateCardsContext(GroomAsset);
						GroomAsset->ReleaseResource();
						FlushRenderingCommands();

						TArray<FHairGroupPlatformData>& PlatformData = GroomAsset->GetHairGroupsPlatformData();
						const TArray<FHairGroupsCardsSourceDescription>& CardDescs = GroomAsset->GetHairGroupsCards();
						for (int32 GroupIdx : FixedGroupIndices)
						{
							if (!PlatformData.IsValidIndex(GroupIdx)) continue;
							TArray<FHairGroupPlatformData::FCards::FLOD>& CardLods = PlatformData[GroupIdx].Cards.LODs;
							bool bHasAnyValidCardLod = false;
							bool bAllValidHaveImportedMesh = true;
							for (int32 LodIt = 0; LodIt < CardLods.Num(); ++LodIt)
							{
								if (!CardLods[LodIt].HasValidData()) continue;
								bHasAnyValidCardLod = true;
								bool bMatchedImportedMesh = false;
								for (const FHairGroupsCardsSourceDescription& Desc : CardDescs)
								{
									if (Desc.GroupIndex == GroupIdx && Desc.LODIndex == LodIt && Desc.ImportedMesh != nullptr)
									{
										bMatchedImportedMesh = true;
										break;
									}
								}
								if (!bMatchedImportedMesh)
								{
									bAllValidHaveImportedMesh = false;
									break;
								}
							}
							if (bHasAnyValidCardLod && bAllValidHaveImportedMesh)
							{
								CardLods.Empty();
							}
						}
						GroomAsset->CacheDerivedDatas();
					}
#endif
					// FGroomDeformerBuilder::CreateSkeletalMesh unconditionally invokes HairStrandsEditor AssetHelper
					// (null-pointer crash if HairStrandsEditor is unloaded) AND saves 3 .uasset packages to disk, so only
					// invoke it for persisted /Game/ rigged grooms when bSaveModifiedAssets == true and HairStrandsEditor is loaded.
					if (bModifiedRiggedGuides)
					{
#if WITH_EDITOR
						if (bSaveModifiedAssets &&
							CanSaveGroomAssetToDisk(GroomAsset) &&
							FModuleManager::Get().IsModuleLoaded(TEXT("HairStrandsEditor")) &&
							GroomAsset->GetRiggedSkeletalMesh() != nullptr)
						{
							if (USkeletalMesh* NewRiggedMesh = FGroomDeformerBuilder::CreateSkeletalMesh(GroomAsset))
							{
								GroomAsset->SetRiggedSkeletalMesh(NewRiggedMesh);
							}
						}
						else
#endif
						{
							bDeferredRiggedMeshRebuild = true;
						}
					}
					GroomAsset->UpdateHairGroupsInfo();
#if WITH_EDITOR
					GroomAsset->UpdateCachedSettings();
#endif
					GroomAsset->MarkPackageDirty();
				}
			}

			// Rebuild UGroomBindingAsset synchronously after Path 1 when HairDescription is present (bCanRebuildDesc)
			// BEFORE checking whether Path 2 fallback is needed (so valid Path 1 guide repairs keep RBF active, while
			// unrepairable coplanar imported guides or disabled Path 1 cleanly fall through to Path 2!).
			BindingAsset = ResolveGroomBindingAssetFromComponent(GroomComp);
			bool bBindingRebuildFailed = false;
			if (bCanRebuildDesc &&
				bRebuildBindingSynchronously && (bModifiedGroom || bBeforeHadDegenerateRbfWithValidGuides) &&
				BindingAsset && CanMutateGroomAssetInMemory(BindingAsset))
			{
				if (BindingAsset->GetGroom() == GroomAsset && BindingAsset->HasValidTarget())
				{
					BindingAsset->Modify();
					BindingAsset->Build();
					FAssetCompilingManager::Get().FinishCompilationForObjects({ BindingAsset });
					if (BindingAsset->IsValid())
					{
						BindingAsset->MarkPackageDirty();
						Report.bRebuiltBinding = true;
					}
					else
					{
						bBindingRebuildFailed = true;
					}
				}
			}

			// Check if Path 1 + Binding rebuild already resolved all defects (avoids redundant Path 2 or double audit).
			// When Path 1 modified GroomAsset (or guides were already valid with a stale binding) and
			// bRebuildBindingSynchronously == false, the binding asset is intentionally stale until the caller rebuilds
			// it — skip MidAudit and Path 2 so we do not destructively disable GlobalInterpolation on valid guides!
			FGroomBindingAuditReport MidAudit;
			bool bHasMidAudit = false;
			const bool bDeferredBindingRebuildAfterPath1 =
				(bCanRebuildDesc && (bModifiedGroom || bBeforeHadDegenerateRbfWithValidGuides) && !bRebuildBindingSynchronously);
			bool bNeedPath2Fallback = !bCanRebuildDesc;
			if (bCanRebuildDesc && bDisableGlobalInterpFallbackIfNoHairDesc && !bDeferredBindingRebuildAfterPath1)
			{
				MidAudit = AuditGroomCardBindingAndRbfHealthImpl(GroomComp, 4.0f, 0.5f, TEXT(""), 128);
				bHasMidAudit = true;
				bNeedPath2Fallback = !MidAudit.bPassed;
			}

			// Path 2: Fallback when HairDescription was stripped (cooked/imported-cards-only) OR when Path 1 + Binding
			// rebuild could not repair a degenerate RBF / bottleneck group (e.g., coplanar imported guides or caller
			// disabled decimation restore): disable GlobalInterpolation in-place without calling UpdateResource()!
			if (bNeedPath2Fallback && bDisableGlobalInterpFallbackIfNoHairDesc)
			{
				const FGroomBindingAuditReport& Path2SourceAudit = bHasMidAudit ? MidAudit : BeforeAudit;
				bool bPath2Modified = false;
				TArray<FHairGroupsLOD>& LodGroups = GroomAsset->GetHairGroupsLOD();
				for (const FGroomGroupBindingHealth& H : Path2SourceAudit.Groups)
				{
					if (!H.bCollapsedByDecimation && !H.bDegenerateRbf && !H.bSingleGuideBottleneck)
					{
						continue;
					}
					bool bPatchedGroup = false;
					const bool bGroupZeroRbfHazard = (H.MinRbfSampleCount <= 0) || (BindingAsset != nullptr && BindingAsset->GetNumInterpolationPoints() <= 0);
					const bool bHasLods = LodGroups.IsValidIndex(H.GroupIndex) && LodGroups[H.GroupIndex].LODs.Num() > 0;
					if (bHasLods)
					{
						TArray<FHairLODSettings>& GroupLods = LodGroups[H.GroupIndex].LODs;
						for (int32 LodIdx = 0; LodIdx < GroupLods.Num(); ++LodIdx)
						{
							FHairLODSettings& LodSet = GroupLods[LodIdx];
							// Do NOT skip !LodSet.bVisible when bDegenerateRbf / bGroupZeroRbfHazard is true —
							// UE 5.9 GroomComponent.cpp:3036 registers LODGlobalInterpolations across ALL LODs (even hidden ones),
							// crashing D3D12 RDG (RenderGraphValidation.cpp:519) if any hidden LOD leaves GlobalInterpolation enabled!
							if (!LodSet.bVisible && !H.bDegenerateRbf && !bGroupZeroRbfHazard) continue;
							const bool bIsCardsOrMeshes =
								(LodSet.GeometryType == EGroomGeometryType::Cards || LodSet.GeometryType == EGroomGeometryType::Meshes);
							const bool bLodUsesGlobalInterp = GroomAsset->IsGlobalInterpolationEnable(H.GroupIndex, LodIdx);
							const bool bShouldDisable =
								((H.bDegenerateRbf || bGroupZeroRbfHazard) && (bLodUsesGlobalInterp || LodSet.GlobalInterpolation != EGroomOverrideType::Disable)) ||
								(bIsCardsOrMeshes && (bLodUsesGlobalInterp || LodSet.GlobalInterpolation != EGroomOverrideType::Disable));
							if (bShouldDisable && LodSet.GlobalInterpolation != EGroomOverrideType::Disable)
							{
								if (!bModifiedGroom)
								{
									GroomAsset->Modify();
								}
								LodSet.GlobalInterpolation = EGroomOverrideType::Disable;
								bPatchedGroup = true;
								bModifiedGroom = true;
								bPath2Modified = true;
							}
						}
						if (bGroupZeroRbfHazard && GroomAsset->GetEnableGlobalInterpolation())
						{
							// Preserve RBF on healthy sibling groups whose LODs rely on GlobalInterpolation == Auto before clearing the asset-level flag!
							TSet<int32> AffectedGroupSet;
							for (const FGroomGroupBindingHealth& OtherH : Path2SourceAudit.Groups)
							{
								if (OtherH.bCollapsedByDecimation || OtherH.bDegenerateRbf || OtherH.bSingleGuideBottleneck)
								{
									AffectedGroupSet.Add(OtherH.GroupIndex);
								}
							}
							bool bCanSafelyClearAssetLevel = true;
							for (int32 OtherG = 0; OtherG < Path2SourceAudit.GroupCount; ++OtherG)
							{
								if (AffectedGroupSet.Contains(OtherG)) continue;
								if (!LodGroups.IsValidIndex(OtherG) || LodGroups[OtherG].LODs.IsEmpty())
								{
									bCanSafelyClearAssetLevel = false;
									break;
								}
							}
							if (bCanSafelyClearAssetLevel)
							{
								if (!bModifiedGroom)
								{
									GroomAsset->Modify();
								}
								for (int32 OtherG = 0; OtherG < LodGroups.Num(); ++OtherG)
								{
									if (AffectedGroupSet.Contains(OtherG)) continue;
									for (FHairLODSettings& SiblingLod : LodGroups[OtherG].LODs)
									{
										if (SiblingLod.GlobalInterpolation == EGroomOverrideType::Auto)
										{
											SiblingLod.GlobalInterpolation = EGroomOverrideType::Enable;
										}
									}
								}
								GroomAsset->SetEnableGlobalInterpolation(false);
								bPatchedGroup = true;
								bModifiedGroom = true;
								bPath2Modified = true;
							}
						}
					}
					else if (GroomAsset->GetEnableGlobalInterpolation())
					{
						if (!bModifiedGroom)
						{
							GroomAsset->Modify();
						}
						GroomAsset->SetEnableGlobalInterpolation(false);
						bPatchedGroup = true;
						bModifiedGroom = true;
						bPath2Modified = true;
					}

					if (bPatchedGroup)
					{
						FixedGroupIndices.Add(H.GroupIndex);
						Report.bDisabledGlobalInterpFallback = true;
					}
				}

				if (bPath2Modified)
				{
					// Safe in-place metadata refresh: never call GroomAsset->UpdateResource() on stripped grooms
					// (crashes on empty CachedHairGroupsLOD and wipes baked Cards.LODs via BuildCardsData()), and
					// never broadcast OnGroomAssetResourcesChanged (which invokes UGroomBindingAsset::InvalidateBinding
					// and wipes bulk data on stripped grooms' bindings). GroomComp->InvalidateAndRecreate() below updates the scene.
					GroomAsset->UpdateHairGroupsInfo();
#if WITH_EDITOR
					GroomAsset->UpdateCachedSettings();
#endif
					GroomAsset->MarkPackageDirty();
					bHasMidAudit = false; // Force fresh post-Path-2 audit below
				}
			}

			Report.FixedGroupCount = FixedGroupIndices.Num();

			// Recreate render state across ALL registered non-template UGroomComponents referencing the modified GroomAsset
			// (or rebuilt BindingAsset), collecting weak pointers BEFORE mutating because InvalidateAndRecreate() allocates
			// UNiagaraComponents / loads UNiagaraSystems (GroomComponent.cpp:1586-1611) and must not run inside TObjectIterator.
			if (bModifiedGroom || Report.bRebuiltBinding)
			{
				TArray<TWeakObjectPtr<UGroomComponent>> ComponentsToRefresh;
				for (TObjectIterator<UGroomComponent> It; It; ++It)
				{
					UGroomComponent* Comp = *It;
					if (!IsValid(Comp) || Comp->IsTemplate() || !Comp->IsRegistered())
					{
						continue;
					}
					const bool bRefsGroom = (Comp->GroomAsset.Get() == GroomAsset);
					const bool bRefsBinding = (Report.bRebuiltBinding && BindingAsset != nullptr && Comp->BindingAsset.Get() == BindingAsset);
					if (bRefsGroom || bRefsBinding)
					{
						ComponentsToRefresh.Add(Comp);
					}
				}
				for (const TWeakObjectPtr<UGroomComponent>& WeakComp : ComponentsToRefresh)
				{
					if (UGroomComponent* Comp = WeakComp.Get(); IsValid(Comp) && Comp->IsRegistered())
					{
#if WITH_EDITOR
						Comp->InvalidateAndRecreate();
#else
						Comp->RecreateRenderState_Concurrent();
#endif
					}
				}
			}

			if (bSaveModifiedAssets)
			{
				bool bAnySaved = false;
				bool bAllSavesOk = true;
				if (bModifiedGroom && CanSaveGroomAssetToDisk(GroomAsset))
				{
					const bool bOk = SaveGroomAssetPackage(GroomAsset);
					bAnySaved = bAnySaved || bOk;
					bAllSavesOk = bAllSavesOk && bOk;
				}
				if (Report.bRebuiltBinding && !bBindingRebuildFailed && BindingAsset && BindingAsset->IsValid() && CanSaveGroomAssetToDisk(BindingAsset))
				{
					const bool bOk = SaveGroomAssetPackage(BindingAsset);
					bAnySaved = bAnySaved || bOk;
					bAllSavesOk = bAllSavesOk && bOk;
				}
				Report.bSavedAssets = bAnySaved && bAllSavesOk;
			}

			const FGroomBindingAuditReport AfterAudit = bHasMidAudit
				? MidAudit
				: AuditGroomCardBindingAndRbfHealthImpl(GroomComp, 4.0f, 0.5f, TEXT(""), 128);
			ExtractMinStats(AfterAudit, Report.AfterMinSimGuides, Report.AfterMinRbfSamples);
			Report.bSuccess = AfterAudit.bPassed && !bBindingRebuildFailed;

			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — GroomBindingFix] %s (%s) | FixedGroups=%d FallbackDisableRbf=%s RebuiltBinding=%s%s Saved=%s | SimGuides: %d->%d | RbfSamples: %d->%d | AfterFailures=[%s]%s"),
				*GroomAsset->GetName(),
				Report.bSuccess ? TEXT("SUCCESS") : TEXT("PARTIAL_OR_FAILED"),
				Report.FixedGroupCount,
				Report.bDisabledGlobalInterpFallback ? TEXT("YES") : TEXT("NO"),
				Report.bRebuiltBinding ? TEXT("YES") : TEXT("NO"),
				bBindingRebuildFailed ? TEXT(" (REBUILD_FAILED_INVALID_BINDING)") : TEXT(""),
				Report.bSavedAssets ? TEXT("YES") : TEXT("NO"),
				Report.BeforeMinSimGuides,
				Report.AfterMinSimGuides,
				Report.BeforeMinRbfSamples,
				Report.AfterMinRbfSamples,
				*FString::Join(AfterAudit.FailureCodes, TEXT(", ")),
				bDeferredRiggedMeshRebuild ? TEXT(" [Note: RiggedSkeletalMesh rebuild deferred; requires persisted /Game/ groom + HairStrandsEditor + bSaveModifiedAssets=true]") : TEXT(""));

			return Report;
		}

		inline void SerializeGroomGravityReportJson(FGroomGravityDrapeReport& Report)
		{
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetBoolField(TEXT("passed"), Report.bPassed);
			Root->SetBoolField(TEXT("used_hardware_rhi"), Report.bUsedHardwareRhi);
			Root->SetBoolField(TEXT("read_actual_gpu_strand_vram"), Report.bReadActualGpuStrandVram);
			Root->SetStringField(TEXT("groom_target"), Report.GroomTargetName);
			Root->SetStringField(TEXT("body_target"), Report.BodyTargetName);
			Root->SetStringField(TEXT("animation_name"), Report.AnimationName);
			Root->SetStringField(TEXT("failure_code"), Report.FailureCode);
			TArray<TSharedPtr<FJsonValue>> JCodes;
			for (const FString& C : Report.FailureCodes) JCodes.Add(MakeShared<FJsonValueString>(C));
			Root->SetArrayField(TEXT("failure_codes"), JCodes);
			Root->SetNumberField(TEXT("evaluated_checkpoint_count"), Report.EvaluatedCheckpointCount);
			Root->SetNumberField(TEXT("audited_strand_count"), Report.AuditedStrandCount);
			Root->SetNumberField(TEXT("mean_free_strand_length_cm"), Report.MeanFreeStrandLengthCm);
			Root->SetNumberField(TEXT("peak_head_pitch_down_deg"), Report.PeakHeadPitchDownDeg);
			Root->SetNumberField(TEXT("peak_gravity_tip_shift_mm"), Report.PeakGravityTipShiftMm);
			Root->SetNumberField(TEXT("peak_gravity_alignment_ratio"), Report.PeakGravityAlignmentRatio);
			Root->SetNumberField(TEXT("peak_dynamic_penetrating_point_count"), Report.PeakDynamicPenetratingPointCount);
			Root->SetNumberField(TEXT("peak_dynamic_penetrating_ratio"), Report.PeakDynamicPenetratingRatio);
			Root->SetNumberField(TEXT("worst_dynamic_penetration_mm"), Report.WorstDynamicPenetrationMm);
			Root->SetNumberField(TEXT("standup_residual_face_delta"), Report.StandUpResidualFaceDelta);
			Root->SetNumberField(TEXT("peak_exploded_strand_segment_count"), Report.PeakExplodedStrandSegmentCount);
			Root->SetNumberField(TEXT("max_scalp_root_detachment_mm"), Report.MaxScalpRootDetachmentMm);
			TArray<TSharedPtr<FJsonValue>> OffArr;
			for (const FOpticsVertexOffender& Off : Report.TopOffenders)
			{
				TSharedRef<FJsonObject> JO = MakeShared<FJsonObject>();
				JO->SetNumberField(TEXT("vertex_index"), Off.VertexIndex);
				JO->SetNumberField(TEXT("frame_index"), Off.FrameIndex);
				JO->SetStringField(TEXT("issue_type"), Off.IssueType);
				JO->SetStringField(TEXT("region"), Off.RegionName);
				JO->SetNumberField(TEXT("severity_mm"), Off.SeverityMm);
				JO->SetNumberField(TEXT("x_cm"), Off.LocationCm.X);
				JO->SetNumberField(TEXT("y_cm"), Off.LocationCm.Y);
				JO->SetNumberField(TEXT("z_cm"), Off.LocationCm.Z);
				JO->SetStringField(TEXT("detail"), Off.Detail);
				OffArr.Add(MakeShared<FJsonValueObject>(JO));
			}
			Root->SetArrayField(TEXT("top_offenders"), OffArr);
			Root->SetStringField(TEXT("diagnostic_strip_png_path"), Report.DiagnosticStripPngPath);
			Report.SummaryJson.Reset();
			TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Report.SummaryJson);
			FJsonSerializer::Serialize(Root, Writer);
		}

		// Explicitly steps UGroomComponent's Niagara HairStrands GPU physics one substep (zero Niagara link dependency).
		// UE 5.9 UGroomComponent::TickComponent does NOT advance Niagara GPU compute ticks, and SceneCapture2D skips
		// GPU particle ticks — calling AdvanceSimulation(1, Dt) + FNiagaraGpuComputeDispatch::Tick(World, 0.0f) ensures
		// simulated strands actually respond to gravity and animated head/body colliders during offline/headless audits!
		inline void StepGroomNiagaraSimulationOneSubstep(UGroomComponent* GroomComp, float Dt)
		{
			if (!IsValid(GroomComp) || !GroomComp->IsRegistered() || IsRunningCommandlet()) return;
			const bool bHasHardwareRhi = !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender();
			if (!bHasHardwareRhi) return;
			UWorld* World = GroomComp->GetWorld();
			if (!IsValid(World)) return;

			const FArrayProperty* NiagaraArrProp = CastField<FArrayProperty>(
				UGroomComponent::StaticClass()->FindPropertyByName(TEXT("NiagaraComponents")));
			const FObjectPropertyBase* ElemObjProp = NiagaraArrProp ? CastField<FObjectPropertyBase>(NiagaraArrProp->Inner) : nullptr;
			if (!NiagaraArrProp || !ElemObjProp) return;

			struct FAdvanceSimParams
			{
				int32 TickCount;
				float TickDeltaSeconds;
			};

			TWeakObjectPtr<UGroomComponent> WeakGroom(GroomComp);
			TWeakObjectPtr<UWorld> WeakW(World);
			FScriptArrayHelper ArrHelper(NiagaraArrProp, NiagaraArrProp->ContainerPtrToValuePtr<void>(GroomComp));
			struct FActiveSimGroup
			{
				int32 GroupIndex = INDEX_NONE;
				TWeakObjectPtr<UPrimitiveComponent> Comp;
			};
			TArray<FActiveSimGroup> ActiveNiagaraComps;
			for (int32 i = 0; i < ArrHelper.Num(); ++i)
			{
				UPrimitiveComponent* NC = Cast<UPrimitiveComponent>(ElemObjProp->GetObjectPropertyValue(ArrHelper.GetRawPtr(i)));
				if (IsValid(NC) && NC->IsRegistered() && NC->IsActive() && NC->GetWorld() == World)
				{
					ActiveNiagaraComps.Add({ i, NC });
				}
			}
			if (ActiveNiagaraComps.IsEmpty()) return;

			// Refresh bound Guides.DeformedRootResource triangles & RBF sample weights via non-SceneCapture primary pass
			// BEFORE stepping Niagara HairStrands DI so skull roots track the live animated head pose cleanly!
			DispatchPrimaryGuideInterpolationForBoundGroom(GroomComp);
			if (!WeakGroom.IsValid()) return;

			FScopedIntCVarOverrides ScopedFlush(/*bInFlushBeforeAndAfter=*/false);
			ScopedFlush.OverrideInt(TEXT("fx.Niagara.Batcher.TickFlush.Mode"), 1);
			ScopedFlush.OverrideInt(TEXT("fx.Niagara.Batcher.TickFlush.MaxQueuedFrames"), 1);

			TArray<int32> SteppedGroupIndices;
			const float SafeDt = FMath::Clamp(Dt, 1.0f / 240.0f, 1.0f / 20.0f);
			for (const FActiveSimGroup& Entry : ActiveNiagaraComps)
			{
				if (UPrimitiveComponent* NC = Entry.Comp.Get(); IsValid(NC) && NC->IsRegistered())
				{
					if (UFunction* AdvFn = NC->FindFunction(TEXT("AdvanceSimulation")))
					{
						if (AdvFn->ParmsSize == sizeof(FAdvanceSimParams) && AdvFn->GetReturnProperty() == nullptr)
						{
							FAdvanceSimParams Params{ 1, SafeDt };
							NC->ProcessEvent(AdvFn, &Params);
							if (UPrimitiveComponent* NC2 = Entry.Comp.Get(); IsValid(NC2))
							{
								NC2->MarkRenderDynamicDataDirty();
							}
							SteppedGroupIndices.AddUnique(Entry.GroupIndex);
						}
					}
				}
			}
			if (!SteppedGroupIndices.IsEmpty())
			{
				if (UWorld* LiveW = WeakW.Get(); IsValid(LiveW))
				{
					LiveW->SendAllEndOfFrameUpdates();
					if (LiveW->FXSystem != nullptr)
					{
						static const FName NiagaraBatcherName(TEXT("FNiagaraGpuComputeDispatch"));
						if (FFXSystemInterface* NiagaraBatcher = LiveW->FXSystem->GetInterface(NiagaraBatcherName))
						{
							NiagaraBatcher->Tick(LiveW, 0.0f);
						}
					}
				}
				FlushRenderingCommands();
				// Mirror Current -> Previous after every Niagara substep so multi-pass SceneCapture AOVs never swap
				// onto stale t=0 Previous guide buffers (matching FlushAndPrimeGroomNiagaraSimulation)!
				if (UGroomComponent* LiveGroom = WeakGroom.Get(); IsValid(LiveGroom))
				{
					MirrorGroomGuideCurrentToPrevious(LiveGroom, SteppedGroupIndices);
				}
			}
		}

		inline FGroomGravityDrapeReport AuditGroomGravityDrapeOpticsImpl(
			UPrimitiveComponent* InGroomComp,
			UPrimitiveComponent* BodyOrHeadMeshComponent,
			UAnimSequenceBase* OptionalAnimationAsset,
			const FGroomGravityDrapeConfig& Config)
		{
			FGroomGravityDrapeReport Report;
			auto FailWith = [&](const TCHAR* Code, const FString& Msg) -> FGroomGravityDrapeReport
			{
				Report.bPassed = false;
				Report.FailureCode = Code;
				Report.FailureCodes.AddUnique(Code);
				Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — GroomGravity] FAIL (%s): %s"), Code, *Msg);
				SerializeGroomGravityReportJson(Report);
				return Report;
			};

			UGroomComponent* GroomComp = Cast<UGroomComponent>(InGroomComp);
			if (!IsValid(GroomComp) || GroomComp->IsTemplate() || !GroomComp->IsRegistered() || !GroomComp->GroomAsset)
			{
				return FailWith(TEXT("GROOM_INVALID_COMPONENT"), TEXT("GroomComponent must be a live registered UGroomComponent with a valid GroomAsset."));
			}
			USkinnedMeshComponent* BodySkinned = Cast<USkinnedMeshComponent>(BodyOrHeadMeshComponent);
			USkeletalMeshComponent* BodySkel = Cast<USkeletalMeshComponent>(BodyOrHeadMeshComponent);
			if (!BodySkel && BodySkinned && BodySkinned->LeaderPoseComponent.IsValid())
			{
				BodySkel = Cast<USkeletalMeshComponent>(BodySkinned->LeaderPoseComponent.Get());
			}
			if (!IsValid(BodySkinned) || BodySkinned->IsTemplate() || !BodySkinned->IsRegistered())
			{
				return FailWith(TEXT("GROOM_GRAVITY_INVALID_INPUT"), TEXT("BodyOrHeadMeshComponent must be a live registered USkinnedMeshComponent."));
			}
			if (OptionalAnimationAsset == nullptr && !Config.bAllowStaticLivePose && Config.MinHeadPitchForGravityCheckDeg > 0.0f)
			{
				return FailWith(TEXT("GROOM_GRAVITY_NO_HEAD_PITCH"), TEXT("OptionalAnimationAsset is null (e.g. unresolved asset path) and bAllowStaticLivePose is false; provide a bowing/all-fours UAnimSequenceBase or set bAllowStaticLivePose=true."));
			}
			if (OptionalAnimationAsset != nullptr &&
				(!IsValid(OptionalAnimationAsset) || OptionalAnimationAsset->IsA<UAnimMontage>() ||
				 OptionalAnimationAsset->IsValidAdditive() || OptionalAnimationAsset->GetPlayLength() <= 0.01f))
			{
				return FailWith(TEXT("GROOM_GRAVITY_INVALID_INPUT"), TEXT("OptionalAnimationAsset must be a valid non-additive UAnimSequenceBase with PlayLength > 0.01s."));
			}
			UWorld* LiveWorld = GroomComp->GetWorld() ? GroomComp->GetWorld() : BodySkinned->GetWorld();
			if (!IsValid(LiveWorld))
			{
				return FailWith(TEXT("GROOM_GRAVITY_INVALID_INPUT"), TEXT("Components are not registered in a valid UWorld."));
			}

			Report.GroomTargetName = GroomComp->GetName();
			Report.BodyTargetName = BodySkinned->GetName();
			Report.AnimationName = OptionalAnimationAsset ? OptionalAnimationAsset->GetName() : TEXT("LivePose");

			// Resolve Head/Face skeletal component and companion body/face mesh for collision checks
			USkinnedMeshComponent* CompanionFace = FindCompanionFaceSkinnedComponent(BodySkinned);
			USkinnedMeshComponent* HeadOwnerSkinned = IsValid(CompanionFace) ? CompanionFace : BodySkinned;
			int32 HeadBoneIdx = INDEX_NONE;
			if (IsValid(HeadOwnerSkinned) && HeadOwnerSkinned->GetSkinnedAsset())
			{
				const FReferenceSkeleton& HRef = HeadOwnerSkinned->GetSkinnedAsset()->GetRefSkeleton();
				const TCHAR* HeadNames[] = { TEXT("head"), TEXT("Head"), TEXT("mixamorig:Head"), TEXT("neck_02"), TEXT("neck_01") };
				for (const TCHAR* HN : HeadNames)
				{
					HeadBoneIdx = HRef.FindBoneIndex(FName(HN));
					if (HeadBoneIdx != INDEX_NONE) break;
				}
			}

			const bool bHasAnim = (OptionalAnimationAsset != nullptr && IsValid(BodySkel));
			TArray<USkeletalMeshComponent*> IntermediateComps;
			USkeletalMeshComponent* AnimDriver = bHasAnim
				? ResolveExternalAnimationDriverComponent(BodySkel, Config.OptionalAnimationDriverComponent, &IntermediateComps)
				: BodySkel;
			const bool bHasExternalDriver = (bHasAnim && IsValid(AnimDriver) && AnimDriver != BodySkel);

			struct FAnimSnap
			{
				EAnimationMode::Type Mode = EAnimationMode::AnimationBlueprint;
				FSingleAnimationPlayData Data;
				bool bHadSNI = false;
				TWeakObjectPtr<UAnimationAsset> Asset;
				float Time = 0.0f;
				float Rate = 1.0f;
				bool bPlay = false;
				bool bLoop = false;
			};
			auto SaveSnap = [](USkeletalMeshComponent* C) -> FAnimSnap
			{
				FAnimSnap S;
				if (!IsValid(C)) return S;
				S.Mode = C->GetAnimationMode();
				S.Data = C->AnimationData;
				if (UAnimSingleNodeInstance* SNI = (S.Mode == EAnimationMode::AnimationSingleNode) ? C->GetSingleNodeInstance() : nullptr)
				{
					S.bHadSNI = true;
					S.Asset = SNI->GetCurrentAsset();
					S.Time = SNI->GetCurrentTime();
					S.bPlay = SNI->IsPlaying();
					S.bLoop = SNI->IsLooping();
					S.Rate = SNI->GetPlayRate();
				}
				return S;
			};
			const FAnimSnap PrevDriverSnap = bHasAnim ? SaveSnap(AnimDriver) : FAnimSnap();

			FSkeletalAuditGuardOptions GuardOpts;
			GuardOpts.bEnableEditorAnimation = true;
			GuardOpts.bForceEnableAnimation = bHasAnim;
			FScopedSkeletalAuditGuard DriverGuard;
			if (bHasExternalDriver) DriverGuard.Attach(AnimDriver, GuardOpts);
			TArray<TWeakObjectPtr<USkeletalMeshComponent>> WeakInterms;
			TArray<FScopedSkeletalAuditGuard> IntermGuards;
			for (USkeletalMeshComponent* IC : IntermediateComps)
			{
				if (IsValid(IC) && IC != AnimDriver && IC != BodySkel)
				{
					WeakInterms.Add(IC);
					IntermGuards.Emplace(IC, GuardOpts);
				}
			}
			FScopedSkeletalAuditGuard BodyGuard;
			if (IsValid(BodySkel)) BodyGuard.Attach(BodySkel, GuardOpts);

			// Guard & tick a separate CopyPoseFromMesh CompanionFace (standard split MetaHuman Face_AnimBP)
			// when Body was passed as BodyOrHeadMeshComponent so Face + attached Hair actually pitch with Body!
			USkeletalMeshComponent* CompanionFaceSkel = Cast<USkeletalMeshComponent>(CompanionFace);
			const bool bTickSeparateCompanionFace = (bHasAnim && IsValid(CompanionFaceSkel) &&
				CompanionFaceSkel != BodySkel && CompanionFaceSkel != AnimDriver &&
				!IntermediateComps.Contains(CompanionFaceSkel) &&
				!CompanionFaceSkel->LeaderPoseComponent.IsValid());
			FScopedSkeletalAuditGuard CompanionFaceGuard;
			if (bTickSeparateCompanionFace) CompanionFaceGuard.Attach(CompanionFaceSkel, GuardOpts);

			// Lock UE 5.9 Hair Continuous AutoLOD across checkpoints (GroomManager.cpp:2659,2767) so camera distance
			// changes during bowing/standing never drop active curve count and break baseline strand index pairing!
			const int32 PrevGroomForcedLod = GroomComp->GetForcedLOD();
			FScopedIntCVarOverrides ScopedHairAutoLod(/*bInFlushBeforeAndAfter=*/false);
			ScopedHairAutoLod.OverrideFloatIfNotEqual(TEXT("r.HairStrands.AutoLOD.Bias"), 1.0f);
			GroomComp->SetForcedLOD(0);

			TWeakObjectPtr<UGroomComponent> WeakGroom(GroomComp);
			TWeakObjectPtr<USkeletalMeshComponent> WeakDriver(AnimDriver);
			TWeakObjectPtr<USkeletalMeshComponent> WeakBodySkel(BodySkel);
			TWeakObjectPtr<USkinnedMeshComponent> WeakBodySkinned(BodySkinned);
			TWeakObjectPtr<USkinnedMeshComponent> WeakFace(CompanionFace);
			TWeakObjectPtr<USkeletalMeshComponent> WeakFaceSkel(CompanionFaceSkel);
			TWeakObjectPtr<UWorld> WeakWorld(LiveWorld);

			ON_SCOPE_EXIT
			{
				if (UGroomComponent* GCLod = WeakGroom.Get(); IsValid(GCLod))
				{
					GCLod->SetForcedLOD(PrevGroomForcedLod);
					// UE 5.9 GroomComponent.cpp:1903-1909 returns early without enqueuing FHairComponentSendLODIndex
					// when CurrLODIndex < 0, leaving render-thread Instance->Debug.LODForcedIndex stuck at 0 until
					// the next TickComponent(). Push the unforced LOD index & selection type directly to RT without
					// invoking TickComponent() (which would mutate bInitSimulation/PrevBoneMatrix/Niagara state!).
					if (PrevGroomForcedLod < 0 && !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender())
					{
						TArray<TRefCountPtr<FHairGroupInstance>> LocalInstances;
						const uint32 NumGroups = GCLod->GetGroupCount();
						LocalInstances.Reserve(NumGroups);
						for (uint32 g = 0; g < NumGroups; ++g)
						{
							if (FHairGroupInstance* Inst = GCLod->GetGroupInstance(static_cast<int32>(g)))
							{
								LocalInstances.Add(Inst);
							}
						}
						if (!LocalInstances.IsEmpty())
						{
							bool bNeedSim = false;
							if (UGroomAsset* GA = GCLod->GroomAsset.Get())
							{
								const int32 AssetGroupCount = GA->GetHairGroupsPlatformData().Num();
								const uint32 AssetLodCount = static_cast<uint32>(GA->GetLODCount());
								for (int32 gi = 0; gi < AssetGroupCount && !bNeedSim; ++gi)
								{
									for (uint32 li = 0; li < AssetLodCount; ++li)
									{
										if (GCLod->IsSimulationEnable(gi, static_cast<int32>(li)))
										{
											bNeedSim = true;
											break;
										}
									}
								}
							}
							const EHairLODSelectionType LocalSelType = bNeedSim ? EHairLODSelectionType::Predicted : EHairLODSelectionType::Immediate;
							ENQUEUE_RENDER_COMMAND(ADODataOpticsRestoreGroomUnforcedLod)(
								[Instances = MoveTemp(LocalInstances), LocalSelType](FRHICommandListImmediate& RHICmdList)
								{
									for (const TRefCountPtr<FHairGroupInstance>& Instance : Instances)
									{
										if (Instance.IsValid())
										{
											Instance->Debug.LODForcedIndex = -1.0f;
											Instance->Debug.LODSelectionTypeForDebug = LocalSelType;
										}
									}
								});
							FlushRenderingCommands();
						}
					}
				}
				if (Config.bRestoreStateOnExit && bHasAnim)
				{
					if (USkeletalMeshComponent* D = WeakDriver.Get(); IsValid(D))
					{
						if (PrevDriverSnap.Mode == EAnimationMode::AnimationSingleNode)
						{
							D->SetAnimationMode(EAnimationMode::AnimationSingleNode);
							D->AnimationData = PrevDriverSnap.Data;
							D->SetAnimation(PrevDriverSnap.bHadSNI ? PrevDriverSnap.Asset.Get() : PrevDriverSnap.Data.AnimToPlay.Get());
							D->SetPlayRate(PrevDriverSnap.Rate);
							D->SetPosition(PrevDriverSnap.Time, false);
							if (PrevDriverSnap.bPlay) D->Play(PrevDriverSnap.bLoop);
							else D->Stop();
						}
						else
						{
							D->AnimationData = PrevDriverSnap.Data;
							D->SetAnimationMode(PrevDriverSnap.Mode);
						}
						D->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* D2 = WeakDriver.Get(); IsValid(D2))
						{
							D2->RefreshBoneTransforms(nullptr);
							FinalizeBoneTransformsAndRefreshFollowers(D2, true);
						}
					}
					for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakInterms)
					{
						if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
						{
							IC->TickAnimation(0.0f, false);
							if (USkeletalMeshComponent* IC2 = WeakIC.Get(); IsValid(IC2))
							{
								IC2->RefreshBoneTransforms(nullptr);
								FinalizeBoneTransformsAndRefreshFollowers(IC2, true);
							}
						}
					}
					if (bHasExternalDriver)
					{
						if (USkeletalMeshComponent* B = WeakBodySkel.Get(); IsValid(B))
						{
							B->TickAnimation(0.0f, false);
							if (USkeletalMeshComponent* B2 = WeakBodySkel.Get(); IsValid(B2))
							{
								B2->RefreshBoneTransforms(nullptr);
								FinalizeBoneTransformsAndRefreshFollowers(B2, true);
							}
						}
					}
					if (bTickSeparateCompanionFace)
					{
						if (USkeletalMeshComponent* F = WeakFaceSkel.Get(); IsValid(F))
						{
							F->TickAnimation(0.0f, false);
							if (USkeletalMeshComponent* F2 = WeakFaceSkel.Get(); IsValid(F2))
							{
								F2->RefreshBoneTransforms(nullptr);
								FinalizeBoneTransformsAndRefreshFollowers(F2, true);
							}
						}
					}
					// Reset & re-prime Groom Niagara simulation and any dressed cloth onto the restored upright pose!
					if (UGroomComponent* GC = WeakGroom.Get(); IsValid(GC) && GC->IsRegistered())
					{
						GC->UpdateComponentToWorld();
						GC->ResetSimulation();
						FlushAndPrimeGroomNiagaraSimulation(GC, {});
					}
					if (USkeletalMeshComponent* BCloth = WeakBodySkel.Get(); IsValid(BCloth))
					{
						ResetActorClothSimulationsAfterPoseRestore(BCloth->GetOwner(), BCloth);
					}
				}
				if (UWorld* W = WeakWorld.Get(); IsValid(W)) W->SendAllEndOfFrameUpdates();
			};

			if (bHasAnim && IsValid(AnimDriver))
			{
				AnimDriver->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				if (AnimDriver->GetSingleNodeInstance() == nullptr) AnimDriver->InitAnim(true);
				AnimDriver->SetAnimation(OptionalAnimationAsset);
				AnimDriver->Stop();
			}

			const bool bHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());
			const bool bZeroRbfCrashHazard = HasZeroRbfGlobalInterpolationRdgCrashHazard(GroomComp, nullptr);
			const float ClipLen = bHasAnim ? FMath::Max(OptionalAnimationAsset->GetPlayLength(), 0.05f) : 0.25f;
			const float SafeRateScale = bHasAnim ? GetSafeAnimRateScale(OptionalAnimationAsset) : 1.0f;
			const float SafeHz = FMath::Clamp(Config.SubstepHz, 20.0f, 120.0f);
			const int32 NumCheckpoints = bHasAnim ? FMath::Clamp(Config.CheckpointCount, 4, 24) : 2;
			FCaptureSession Session(LiveWorld, 128, /*bInEnableHardwareRhi=*/(bHardwareRhi && !bZeroRbfCrashHazard));

			const FBox BaselineGroomBox = GroomComp->Bounds.GetBox().IsValid
				? GroomComp->Bounds.GetBox()
				: FBox(GroomComp->GetComponentLocation() - FVector(25.0), GroomComp->GetComponentLocation() + FVector(25.0));
			const double FixedCaptureDist = FMath::Max(BaselineGroomBox.GetSize().GetMax() * 2.2, 65.0);

			if (bHardwareRhi && !bZeroRbfCrashHazard)
			{
				TArray<bool> ReadyGroups;
				CollectReadyGroomGuideGroups(GroomComp, ReadyGroups);
				TArray<UPrimitiveComponent*> WarmupComps;
				WarmupComps.Add(GroomComp);
				if (IsValid(BodySkinned)) WarmupComps.AddUnique(BodySkinned);
				if (IsValid(CompanionFace)) WarmupComps.AddUnique(CompanionFace);
				const FBox WarmBox = GroomComp->Bounds.GetBox().IsValid ? GroomComp->Bounds.GetBox() : FBox(GroomComp->GetComponentLocation() - FVector(25.0), GroomComp->GetComponentLocation() + FVector(25.0));
				const FVector WarmC = WarmBox.GetCenter();
				const FVector WarmCam = WarmC + FVector(0.0, 90.0, 10.0);
				Session.WarmupVirtualTextures(WarmupComps, WarmCam, (WarmC - WarmCam).Rotation(), false, 38.0f, 1, /*bEnableHairStrands=*/true);
				FlushAndPrimeGroomNiagaraSimulation(GroomComp, ReadyGroups);
				if (!WeakGroom.IsValid() || !WeakBodySkinned.IsValid())
				{
					return FailWith(TEXT("GROOM_INVALID_COMPONENT"), TEXT("Groom or Body became invalid during GPU simulation warmup."));
				}
			}

			auto StepPoseAndGroom = [&](float AnimT, float Dt)
			{
				if (bHasAnim)
				{
					if (bHasExternalDriver)
					{
						if (USkeletalMeshComponent* D = WeakDriver.Get(); IsValid(D) && D->IsRegistered())
						{
							D->SetPosition(AnimT, false);
							D->TickAnimation(Dt, false);
							if (!WeakDriver.IsValid()) return;
							D->RefreshBoneTransforms(nullptr);
							if (!WeakDriver.IsValid()) return;
							FinalizeBoneTransformsAndRefreshFollowers(D, false);
						}
						for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakInterms)
						{
							if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC) && IC->IsRegistered())
							{
								IC->TickAnimation(Dt, false);
								if (!WeakIC.IsValid()) return;
								IC->RefreshBoneTransforms(nullptr);
								if (!WeakIC.IsValid()) return;
								FinalizeBoneTransformsAndRefreshFollowers(IC, false);
							}
						}
					}
					if (USkeletalMeshComponent* B = WeakBodySkel.Get(); IsValid(B) && B->IsRegistered())
					{
						if (!bHasExternalDriver) B->SetPosition(AnimT, false);
						B->TickAnimation(Dt, false);
						if (!WeakBodySkel.IsValid()) return;
						B->RefreshBoneTransforms(nullptr);
						if (!WeakBodySkel.IsValid()) return;
						FinalizeBoneTransformsAndRefreshFollowers(B, true);
						TickActorNonSkeletalHelperComponents(B->GetOwner(), Dt);
					}
					if (bTickSeparateCompanionFace)
					{
						if (USkeletalMeshComponent* F = WeakFaceSkel.Get(); IsValid(F) && F->IsRegistered())
						{
							// Pass 0.0f so CopyPoseFromMesh copies Body's live bones without double-advancing facial curves!
							F->TickAnimation(0.0f, false);
							if (!WeakFaceSkel.IsValid()) return;
							F->RefreshBoneTransforms(nullptr);
							if (!WeakFaceSkel.IsValid()) return;
							FinalizeBoneTransformsAndRefreshFollowers(F, true);
						}
					}
				}
				if (UGroomComponent* GC = WeakGroom.Get(); IsValid(GC) && GC->IsRegistered())
				{
					GC->UpdateComponentToWorld();
					static_cast<UActorComponent*>(GC)->TickComponent(Dt, LEVELTICK_All, &GC->PrimaryComponentTick);
					if (UGroomComponent* GC2 = WeakGroom.Get(); IsValid(GC2) && GC2->IsRegistered() && !bZeroRbfCrashHazard)
					{
						StepGroomNiagaraSimulationOneSubstep(GC2, Dt);
					}
				}
				if (UWorld* W = WeakWorld.Get(); IsValid(W))
				{
					++GFrameCounter;
					if (W->Scene) W->Scene->IncrementFrameNumber();
					W->SendAllEndOfFrameUpdates();
				}
			};

			TArray<FGroomGravityCheckpointInput> Checkpoints;
			Checkpoints.Reserve(NumCheckpoints);
			TArray<FOpticsVertexOffender> AllOffenders;
			TMap<int32, FVector> BaselineHeadLocalTips;
			TMap<int32, FVector> BaselineHeadLocalRoots;
			int32 BaselineStrandCount = 0;
			double SumFreeStrandLenCm = 0.0;
			int32 FreeStrandLenSamples = 0;
			int32 AuditedStrands = 0;
			bool bReadAnyDeformedGpu = false;
			FVector BaselineHeadUpLocal = FVector::UpVector;
			FVector BaselineHeadFwdLocal = FVector::RightVector;
			FVector PlotSideFwdAxis = FVector::RightVector;
			TArray<FVector> SnapStrands[3];
			TArray<FVector> SnapHeadPts[3];
			float BestPitchSnap = -1.0f;

			for (int32 cp = 0; cp < NumCheckpoints; ++cp)
			{
				const float TargetT = (NumCheckpoints > 1)
					? (static_cast<float>(cp) / static_cast<float>(NumCheckpoints - 1)) * ClipLen
					: 0.0f;
				if (cp > 0)
				{
					const float PrevT = (static_cast<float>(cp - 1) / static_cast<float>(NumCheckpoints - 1)) * ClipLen;
					const float WallDelta = (TargetT - PrevT) / SafeRateScale;
					const int32 Steps = FMath::Clamp(FMath::CeilToInt(FMath::Min(WallDelta * SafeHz, 24000.0f)), 1, 24000);
					const float Dt = WallDelta / static_cast<float>(Steps);
					for (int32 s = 1; s <= Steps; ++s)
					{
						StepPoseAndGroom(FMath::Lerp(PrevT, TargetT, static_cast<float>(s) / static_cast<float>(Steps)), Dt);
					}
				}
				else
				{
					// Settle upright Niagara hair under world gravity BEFORE recording cp=0 baseline tips so Frame-0
					// rest-pose gravity drop does not falsely inflate GravityTipShiftMm before head bowing begins!
					const float WarmSec = bHasAnim ? FMath::Clamp(Config.UprightSettleWarmupSec, 0.0f, 2.0f) : 0.0f;
					const int32 WarmSteps = FMath::Max(1, FMath::RoundToInt32(WarmSec * SafeHz));
					for (int32 ws = 0; ws < WarmSteps; ++ws)
					{
						StepPoseAndGroom(0.0f, 1.0f / SafeHz);
					}
				}

				if (!WeakGroom.IsValid() || !WeakBodySkinned.IsValid()) break;

				bool bRenderedGpuHair = false;
				if (bHardwareRhi && !bZeroRbfCrashHazard)
				{
					TArray<UPrimitiveComponent*> ShowComps;
					ShowComps.Add(WeakGroom.Get());
					ShowComps.AddUnique(WeakBodySkinned.Get());
					if (WeakFace.IsValid()) ShowComps.AddUnique(WeakFace.Get());
					FBox CurBox = WeakGroom->Bounds.GetBox();
					if (!CurBox.IsValid || CurBox.GetSize().Size() < 1.0)
					{
						CurBox = FBox(WeakGroom->GetComponentLocation() - FVector(25.0), WeakGroom->GetComponentLocation() + FVector(25.0));
					}
					const FVector Ctr = CurBox.GetCenter();
					const FVector CamLoc = Ctr + FVector(FixedCaptureDist * 0.45, FixedCaptureDist * 0.85, 10.0);
					FAovFrame DummyAov;
					bRenderedGpuHair = Session.CaptureAovFrame(ShowComps, CamLoc, (Ctr - CamLoc).Rotation(), false, 38.0f, false, true, DummyAov, /*bEnableHair=*/true);
					if (!WeakGroom.IsValid() || !WeakBodySkinned.IsValid()) break;
				}

				// Capture current GPU/CPU strand geometry
				FActualGpuGroomReadbackData GroomData;
				TArray<float> PointGroupLengthScales;
				bool bDeformed = false;
				if (!ReadActualGpuGroomStrandsInternal(WeakGroom.Get(), GroomData, &bDeformed, &PointGroupLengthScales, /*bJustRenderedViaSceneCapture=*/bRenderedGpuHair) ||
					GroomData.WorldPoints.Num() < 2)
				{
					continue;
				}
				if (bDeformed) bReadAnyDeformedGpu = true;

				// Read live Head transform & face/body geometry for penetration checks
				FTransform HeadXf = WeakGroom->GetComponentTransform();
				USkinnedMeshComponent* CurHeadOwner = WeakFace.IsValid() ? WeakFace.Get() : WeakBodySkinned.Get();
				if (HeadBoneIdx != INDEX_NONE && IsValid(CurHeadOwner))
				{
					TryGetValidBoneWorldTransform(CurHeadOwner, HeadBoneIdx, HeadXf, true);
				}
				const FIntrinsicCharacterFrame CurFrame = DeriveIntrinsicCharacterFrame(WeakBodySkinned.Get(), true);
				if (cp == 0)
				{
					PlotSideFwdAxis = CurFrame.FwdAxis.GetSafeNormal();
					if (PlotSideFwdAxis.IsNearlyZero()) PlotSideFwdAxis = FVector::RightVector;
					BaselineHeadUpLocal = HeadXf.InverseTransformVectorNoScale(FVector::UpVector).GetSafeNormal();
					BaselineHeadFwdLocal = HeadXf.InverseTransformVectorNoScale(CurFrame.FwdAxis).GetSafeNormal();
					if (BaselineHeadUpLocal.IsNearlyZero()) BaselineHeadUpLocal = FVector::UpVector;
					if (BaselineHeadFwdLocal.IsNearlyZero()) BaselineHeadFwdLocal = FVector::RightVector;
				}
				const FVector CurHeadUpW = HeadXf.TransformVectorNoScale(BaselineHeadUpLocal).GetSafeNormal();
				const FVector CurHeadFwdW = HeadXf.TransformVectorNoScale(BaselineHeadFwdLocal).GetSafeNormal();
				const float PitchDownDeg = static_cast<float>(FMath::RadiansToDegrees(
					FMath::Acos(FMath::Clamp(FVector::DotProduct(CurHeadUpW, FVector::UpVector), -1.0, 1.0))));

				// Partition strand ranges via PointTypes (1 = Root, 2 = End)
				TArray<TPair<int32, int32>> StrandRanges;
				int32 CurStart = 0;
				for (int32 i = 0; i < GroomData.WorldPoints.Num(); ++i)
				{
					const uint8 PT = GroomData.PointTypes.IsValidIndex(i) ? GroomData.PointTypes[i] : 0u;
					if (PT == 1u && i > CurStart)
					{
						StrandRanges.Emplace(CurStart, i);
						CurStart = i;
					}
					else if (PT == 2u)
					{
						StrandRanges.Emplace(CurStart, i + 1);
						CurStart = i + 1;
					}
				}
				if (CurStart < GroomData.WorldPoints.Num()) StrandRanges.Emplace(CurStart, GroomData.WorldPoints.Num());
				if (StrandRanges.Num() == 0) continue;
				if (cp == 0) BaselineStrandCount = StrandRanges.Num();

				const int32 StrandStep = FMath::Max(1, StrandRanges.Num() / 512);
				FGroomGravityCheckpointInput CIn;
				CIn.TimeSec = TargetT;
				CIn.HeadPitchDownDeg = PitchDownDeg;

				// Extract real head/face + upper-body (+ external body driver when caller passed Face!)
				// surface triangles & normal-gated point cloud for true 1D signed-winding skull/face/shoulder penetration!
				FActualGpuMeshReadbackData HeadGeo, BodyGeo, DriverGeo;
				ExtractActualWorldGeometryForPrimitive(CurHeadOwner, HeadGeo);
				const bool bHasSeparateBody = (WeakBodySkinned.IsValid() && WeakBodySkinned.Get() != CurHeadOwner);
				if (bHasSeparateBody)
				{
					ExtractActualWorldGeometryForPrimitive(WeakBodySkinned.Get(), BodyGeo);
				}
				const bool bHasSeparateDriverBody = (bHasExternalDriver && WeakDriver.IsValid() &&
					WeakDriver.Get() != CurHeadOwner && WeakDriver.Get() != WeakBodySkinned.Get());
				if (bHasSeparateDriverBody)
				{
					ExtractActualWorldGeometryForPrimitive(WeakDriver.Get(), DriverGeo);
				}

				FVector HeadCenterW = HeadXf.GetLocation();
				double HeadEstRadCm = 9.0;
				if (HeadGeo.WorldPositions.Num() >= 16)
				{
					FBox HB(ForceInit);
					for (int32 vi = 0; vi < HeadGeo.WorldPositions.Num(); vi += FMath::Max(1, HeadGeo.WorldPositions.Num() / 512))
					{
						const FVector& HP = HeadGeo.WorldPositions[vi];
						if (FMath::IsFinite(HP.X) && FMath::IsFinite(HP.Y) && FMath::IsFinite(HP.Z) &&
							FVector::DistSquared(HP, HeadXf.GetLocation()) <= 24.0 * 24.0)
						{
							HB += HP;
						}
					}
					if (HB.IsValid)
					{
						HeadCenterW = HB.GetCenter();
						HeadEstRadCm = FMath::Clamp(HB.GetExtent().GetMin() * 0.82, 5.5, 11.5);
					}
				}

				struct FCollisionSurfTri { FVector P0, P1, P2, OutN; };
				TArray<FCollisionSurfTri> SurfTris;
				TMap<FIntVector, TArray<int32, TInlineAllocator<8>>> SurfTriGrid;
				TArray<FVector> CloudPts, CloudNorms;
				constexpr double SurfCellCm = 3.5;
				const double MaxCollisionDistSq = 48.0 * 48.0; // covers full head, face, neck, and upper shoulders/chest
				auto AccumSurfaceMesh = [&](const FActualGpuMeshReadbackData& MeshData, const UPrimitiveComponent* SourceComp, bool bIsFaceOrHead)
				{
					TBitArray<> ExcludedHiddenMask;
					const bool bHasExcludedHidden = MeshData.bVerticesInRenderOrder && IsValid(SourceComp) &&
						BuildExcludedHiddenMaterialVertexMask(SourceComp, MeshData.ActiveLOD, ExcludedHiddenMask, bIsFaceOrHead) &&
						(ExcludedHiddenMask.Num() == MeshData.WorldPositions.Num());
					if (!bHasExcludedHidden) ExcludedHiddenMask.Empty();
					for (int32 vi = 0; vi < MeshData.WorldPositions.Num(); ++vi)
					{
						if (MeshData.ValidSectionVertexMask.IsValidIndex(vi) && !MeshData.ValidSectionVertexMask[vi]) continue;
						if (bHasExcludedHidden && ExcludedHiddenMask.IsValidIndex(vi) && ExcludedHiddenMask[vi]) continue;
						const FVector& P = MeshData.WorldPositions[vi];
						if (!FMath::IsFinite(P.X) || !FMath::IsFinite(P.Y) || !FMath::IsFinite(P.Z)) continue;
						if (FVector::DistSquared(P, HeadCenterW) > MaxCollisionDistSq) continue;
						const FVector N = (MeshData.WorldNormals.IsValidIndex(vi) && !MeshData.WorldNormals[vi].IsNearlyZero())
							? MeshData.WorldNormals[vi].GetSafeNormal()
							: (P - HeadCenterW).GetSafeNormal();
						CloudPts.Add(P);
						CloudNorms.Add(N);
					}
					for (int32 t = 0; t + 2 < MeshData.Indices.Num(); t += 3)
					{
						const int32 I0 = static_cast<int32>(MeshData.Indices[t]);
						const int32 I1 = static_cast<int32>(MeshData.Indices[t + 1]);
						const int32 I2 = static_cast<int32>(MeshData.Indices[t + 2]);
						if (!MeshData.WorldPositions.IsValidIndex(I0) || !MeshData.WorldPositions.IsValidIndex(I1) || !MeshData.WorldPositions.IsValidIndex(I2)) continue;
						if (MeshData.ValidSectionVertexMask.IsValidIndex(I0) && !MeshData.ValidSectionVertexMask[I0]) continue;
						if (MeshData.ValidSectionVertexMask.IsValidIndex(I1) && !MeshData.ValidSectionVertexMask[I1]) continue;
						if (MeshData.ValidSectionVertexMask.IsValidIndex(I2) && !MeshData.ValidSectionVertexMask[I2]) continue;
						if (bHasExcludedHidden &&
							((ExcludedHiddenMask.IsValidIndex(I0) && ExcludedHiddenMask[I0]) ||
							 (ExcludedHiddenMask.IsValidIndex(I1) && ExcludedHiddenMask[I1]) ||
							 (ExcludedHiddenMask.IsValidIndex(I2) && ExcludedHiddenMask[I2])))
						{
							continue;
						}
						const FVector& P0 = MeshData.WorldPositions[I0];
						const FVector& P1 = MeshData.WorldPositions[I1];
						const FVector& P2 = MeshData.WorldPositions[I2];
						if (!FMath::IsFinite(P0.X) || !FMath::IsFinite(P1.X) || !FMath::IsFinite(P2.X)) continue;
						const FVector Cent = (P0 + P1 + P2) / 3.0;
						if (FVector::DistSquared(Cent, HeadCenterW) > MaxCollisionDistSq) continue;
						FVector FN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
						if (FN.IsNearlyZero()) continue;
						if (MeshData.WorldNormals.IsValidIndex(I0) && MeshData.WorldNormals.IsValidIndex(I1) && MeshData.WorldNormals.IsValidIndex(I2))
						{
							const FVector AvgN = (MeshData.WorldNormals[I0] + MeshData.WorldNormals[I1] + MeshData.WorldNormals[I2]).GetSafeNormal();
							if (!AvgN.IsNearlyZero() && FVector::DotProduct(FN, AvgN) < 0.0) FN = -FN;
						}
						const int32 TIdx = SurfTris.Add({ P0, P1, P2, FN });
						const FBox TB = (FBox(ForceInit) + P0 + P1 + P2).ExpandBy(0.2);
						const FVector RMin = TB.Min - HeadCenterW;
						const FVector RMax = TB.Max - HeadCenterW;
						const FIntVector CMin(FMath::FloorToInt(RMin.X / SurfCellCm), FMath::FloorToInt(RMin.Y / SurfCellCm), FMath::FloorToInt(RMin.Z / SurfCellCm));
						const FIntVector CMax(FMath::FloorToInt(RMax.X / SurfCellCm), FMath::FloorToInt(RMax.Y / SurfCellCm), FMath::FloorToInt(RMax.Z / SurfCellCm));
						if ((CMax.X - CMin.X) > 20 || (CMax.Y - CMin.Y) > 20 || (CMax.Z - CMin.Z) > 20) continue;
						for (int32 cz = CMin.Z; cz <= CMax.Z; ++cz)
							for (int32 cy = CMin.Y; cy <= CMax.Y; ++cy)
								for (int32 cx = CMin.X; cx <= CMax.X; ++cx)
									SurfTriGrid.FindOrAdd(FIntVector(cx, cy, cz)).Add(TIdx);
					}
				};
				AccumSurfaceMesh(HeadGeo, CurHeadOwner, /*bIsFaceOrHead=*/true);
				if (bHasSeparateBody) AccumSurfaceMesh(BodyGeo, WeakBodySkinned.Get(), /*bIsFaceOrHead=*/false);
				if (bHasSeparateDriverBody) AccumSurfaceMesh(DriverGeo, WeakDriver.Get(), /*bIsFaceOrHead=*/false);

				FNormalGatedPointCloud SurfCloud;
				const bool bHasRealSurfaceMesh = (CloudPts.Num() >= 16 && SurfTris.Num() >= 8);
				if (bHasRealSurfaceMesh)
				{
					SurfCloud.Build(CloudPts, CloudNorms, 2.5);
				}

				auto IsFiniteVec = [](const FVector& V) -> bool
				{
					return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z);
				};
				// UE 5.9 HairStrandsInterpolation.usf:586, 809 intentionally writes (+Inf, +Inf, +Inf) for vertices
				// trimmed by that group's HairLengthScale < 1.0 (never confuse trimmed short strands with NaN explosions!).
				auto IsIntentionalLengthTrim = [&PointGroupLengthScales, &GroomData](int32 Idx, const FVector& P) -> bool
				{
					if (P.ContainsNaN() || !GroomData.PointUCoords.IsValidIndex(Idx)) return false;
					const float GroupLenScale = PointGroupLengthScales.IsValidIndex(Idx) ? PointGroupLengthScales[Idx] : 1.0f;
					if (GroupLenScale >= 1.0f) return false;
					const bool bAllPosInf =
						(std::isinf(P.X) && P.X > 0.0) &&
						(std::isinf(P.Y) && P.Y > 0.0) &&
						(std::isinf(P.Z) && P.Z > 0.0);
					if (!bAllPosInf) return false;
					const float U = static_cast<float>(GroomData.PointUCoords[Idx]) / 255.0f;
					return (U >= GroupLenScale - (1.0f / 255.0f));
				};

				double SumTipShiftMm = 0.0;
				int32 TipShiftCnt = 0;
				int32 GravAlignedTips = 0;
				int32 AnteriorFaceStrands = 0;
				int32 SampledStrands = 0;
				int32 NonFiniteStrands = 0;
				TArray<int32> RayCandTris;
				TSet<int32> SeenRayTris;
				const bool bStrandCountMatchesBaseline = (StrandRanges.Num() == BaselineStrandCount);

				for (int32 sr = 0; sr < StrandRanges.Num(); sr += StrandStep)
				{
					const int32 S0 = StrandRanges[sr].Key;
					const int32 S1 = StrandRanges[sr].Value;
					if (S1 - S0 < 2) continue;

					const FVector& RootW = GroomData.WorldPoints[S0];
					if (!IsFiniteVec(RootW))
					{
						++NonFiniteStrands;
						++CIn.ExplodedStrandSegmentCount;
						continue;
					}

					// Handle HairLengthScale < 1.0 trimmed (+Inf) tips by locating the last finite vertex on the strand!
					// If NO finite segment exists (e.g. NaN explosion from unpopulated DeformedRootResource), count as
					// non-finite/exploded UNLESS every non-finite tail point is an intentional HairLengthScale < 1.0 trim.
					int32 TipIdx = S1 - 1;
					bool bAnyUnexplainedNonFiniteTail = false;
					while (TipIdx > S0 && !IsFiniteVec(GroomData.WorldPoints[TipIdx]))
					{
						if (!IsIntentionalLengthTrim(TipIdx, GroomData.WorldPoints[TipIdx]))
						{
							bAnyUnexplainedNonFiniteTail = true;
						}
						--TipIdx;
					}
					if (TipIdx <= S0)
					{
						if (bAnyUnexplainedNonFiniteTail)
						{
							++NonFiniteStrands;
							++CIn.ExplodedStrandSegmentCount;
						}
						continue;
					}
					if (bAnyUnexplainedNonFiniteTail)
					{
						++CIn.ExplodedStrandSegmentCount;
					}
					const FVector& TipW = GroomData.WorldPoints[TipIdx];
					++SampledStrands;

					double StrandLenCm = 0.0;
					for (int32 p = S0; p < TipIdx; ++p)
					{
						const FVector& PA = GroomData.WorldPoints[p];
						const FVector& PB = GroomData.WorldPoints[p + 1];
						if (!IsFiniteVec(PA) || !IsFiniteVec(PB))
						{
							++CIn.ExplodedStrandSegmentCount;
							continue;
						}
						const double SegCm = FVector::Distance(PA, PB);
						StrandLenCm += SegCm;
						if (SegCm > 12.0) ++CIn.ExplodedStrandSegmentCount;
					}
					if (cp == 0)
					{
						SumFreeStrandLenCm += StrandLenCm;
						++FreeStrandLenSamples;
					}

					const FVector RootLocal = HeadXf.InverseTransformPositionNoScale(RootW);
					const FVector TipLocal = HeadXf.InverseTransformPositionNoScale(TipW);
					if (cp == 0)
					{
						BaselineHeadLocalRoots.Add(sr, RootLocal);
						BaselineHeadLocalTips.Add(sr, TipLocal);
					}
					else
					{
						const FVector* BaseRoot = bStrandCountMatchesBaseline ? BaselineHeadLocalRoots.Find(sr) : nullptr;
						const FVector* BaseTip = bStrandCountMatchesBaseline ? BaselineHeadLocalTips.Find(sr) : nullptr;
						// Fallback when Hair Continuous LOD still changed active strand count despite AutoLOD lock:
						// match by nearest baseline head-local root position (within 1.5 cm) instead of silently zeroing GravityTipShiftMm!
						if ((!BaseRoot || !BaseTip) && BaselineHeadLocalRoots.Num() > 0)
						{
							int32 BestBaseKey = INDEX_NONE;
							double BestRootDistSq = 1.5 * 1.5;
							for (const TPair<int32, FVector>& Pair : BaselineHeadLocalRoots)
							{
								const double D2 = FVector::DistSquared(RootLocal, Pair.Value);
								if (D2 < BestRootDistSq)
								{
									BestRootDistSq = D2;
									BestBaseKey = Pair.Key;
								}
							}
							if (BestBaseKey != INDEX_NONE)
							{
								BaseRoot = BaselineHeadLocalRoots.Find(BestBaseKey);
								BaseTip = BaselineHeadLocalTips.Find(BestBaseKey);
							}
						}
						if (BaseRoot)
						{
							const double RootDriftMm = FVector::Distance(RootLocal, *BaseRoot) * 10.0;
							CIn.MaxScalpRootDetachmentMm = FMath::Max(CIn.MaxScalpRootDetachmentMm, static_cast<float>(RootDriftMm));
						}
						if (BaseTip)
						{
							const FVector TipDeltaW = HeadXf.TransformVectorNoScale(TipLocal - *BaseTip);
							const double DownShiftMm = FMath::Max(0.0, -TipDeltaW.Z * 10.0);
							SumTipShiftMm += DownShiftMm;
							++TipShiftCnt;
						}
					}

					const FVector RootToTipDir = (TipW - RootW).GetSafeNormal();
					if (!RootToTipDir.IsNearlyZero() && FVector::DotProduct(RootToTipDir, -FVector::UpVector) >= 0.573) // <= 55 deg from -Z
					{
						++GravAlignedTips;
					}

					// Check if tip hangs across the anterior face mask zone (in front of head center & below eye/brow)
					const FVector TipRelH = TipW - HeadCenterW;
					if (FVector::DotProduct(TipRelH, CurHeadFwdW) > HeadEstRadCm * 0.55 &&
						FMath::Abs(FVector::DotProduct(TipRelH, CurHeadUpW)) <= HeadEstRadCm * 1.15)
					{
						++AnteriorFaceStrands;
					}

					// Real surface-normal + 1D signed-winding interior penetration audit on non-root finite strand vertices!
					for (int32 p = S0 + 1; p <= TipIdx; ++p)
					{
						const FVector& PW = GroomData.WorldPoints[p];
						if (!IsFiniteVec(PW)) continue;
						++CIn.TotalAuditedPointCount;

						if (bHasRealSurfaceMesh)
						{
							if (FVector::DistSquared(PW, HeadCenterW) > MaxCollisionDistSq) continue;
							double NearDistCm = 0.0;
							const int32 NearIdx = SurfCloud.QueryNearestIndex(PW, NearDistCm, 3, nullptr, ENearestNormalPolicy::ClosestEuclidean);
							if (NearIdx == INDEX_NONE || NearDistCm > 7.5) continue;
							const FVector& SurfP = SurfCloud.Points[NearIdx];
							const FVector& SurfN = SurfCloud.Normals[NearIdx];
							const double SignedDepthCm = FVector::DotProduct(PW - SurfP, SurfN);
							if (SignedDepthCm < -0.20) // > 2.0 mm behind nearest head/face/body skin surface
							{
								// Confirm genuine interior penetration via 1D signed solid-winding ray along SurfN
								RayCandTris.Reset();
								SeenRayTris.Reset();
								for (int32 step = 0; step <= 6; ++step)
								{
									const FVector SRel = (PW + SurfN * (static_cast<double>(step) * 3.0)) - HeadCenterW;
									const FIntVector C(FMath::FloorToInt(SRel.X / SurfCellCm), FMath::FloorToInt(SRel.Y / SurfCellCm), FMath::FloorToInt(SRel.Z / SurfCellCm));
									for (int32 dz = -1; dz <= 1; ++dz)
										for (int32 dy = -1; dy <= 1; ++dy)
											for (int32 dx = -1; dx <= 1; ++dx)
												if (const auto* Bucket = SurfTriGrid.Find(C + FIntVector(dx, dy, dz)))
													for (int32 TI : *Bucket)
													{
														bool bAlready = false;
														SeenRayTris.Add(TI, &bAlready);
														if (!bAlready) RayCandTris.Add(TI);
													}
								}
								if (RayCandTris.Num() > 0 && ConfirmInteriorPointBySignedRayWinding(
									PW, SurfN, 22.0, RayCandTris,
									[&](int32 TI, FVector& O0, FVector& O1, FVector& O2, FVector& ON) -> bool
									{
										O0 = SurfTris[TI].P0; O1 = SurfTris[TI].P1; O2 = SurfTris[TI].P2; ON = SurfTris[TI].OutN;
										return true;
									}))
								{
									++CIn.DynamicPenetratingPointCount;
									const float PenMm = static_cast<float>(-SignedDepthCm * 10.0);
									CIn.WorstPenetrationMm = FMath::Max(CIn.WorstPenetrationMm, PenMm);
									FOpticsVertexOffender Off;
									Off.VertexIndex = p;
									Off.FrameIndex = cp;
									Off.IssueType = TEXT("GROOM_DYNAMIC_PENETRATION");
									Off.RegionName = TEXT("HeadOrUpperBody");
									Off.LocationCm = PW;
									Off.SeverityMm = PenMm;
									Off.SecondaryMetricMm = -PenMm;
									Off.Detail = FString::Printf(TEXT("cp=%d(t=%.2fs) strand=%d pt=%d Pen=%.1fmm World=(%.1f,%.1f,%.1f)"),
										cp, TargetT, sr, p, PenMm, PW.X, PW.Y, PW.Z);
									if (AllOffenders.Num() < 8)
									{
										AllOffenders.Add(MoveTemp(Off));
									}
									else
									{
										int32 MinIdx = 0;
										for (int32 oi = 1; oi < AllOffenders.Num(); ++oi)
										{
											if (AllOffenders[oi].SeverityMm < AllOffenders[MinIdx].SeverityMm) MinIdx = oi;
										}
										if (Off.SeverityMm > AllOffenders[MinIdx].SeverityMm)
										{
											AllOffenders[MinIdx] = MoveTemp(Off);
										}
									}
								}
							}
						}
					}
				}

				AuditedStrands = FMath::Max(AuditedStrands, SampledStrands);
				CIn.ValidSampledStrandCount = SampledStrands;
				CIn.NonFiniteStrandCount = NonFiniteStrands;
				if (TipShiftCnt > 0) CIn.GravityTipShiftMm = static_cast<float>(SumTipShiftMm / static_cast<double>(TipShiftCnt));
				if (SampledStrands > 0)
				{
					CIn.GravityAlignmentRatio = static_cast<float>(GravAlignedTips) / static_cast<float>(SampledStrands);
					CIn.AnteriorFaceStrandFraction = static_cast<float>(AnteriorFaceStrands) / static_cast<float>(SampledStrands);
				}

				if (cp == 0) { SnapStrands[0] = GroomData.WorldPoints; SnapHeadPts[0] = HeadGeo.WorldPositions; }
				if (PitchDownDeg > BestPitchSnap) { BestPitchSnap = PitchDownDeg; SnapStrands[1] = GroomData.WorldPoints; SnapHeadPts[1] = HeadGeo.WorldPositions; }
				if (cp == NumCheckpoints - 1) { SnapStrands[2] = GroomData.WorldPoints; SnapHeadPts[2] = HeadGeo.WorldPositions; }

				Checkpoints.Add(CIn);
			}

			const float MeanLenCm = (FreeStrandLenSamples > 0) ? static_cast<float>(SumFreeStrandLenCm / static_cast<double>(FreeStrandLenSamples)) : 0.0f;
			FGroomGravityDrapeReport FinalRep = EvaluateGroomGravityDrapeFromCheckpoints(Checkpoints, MeanLenCm, Config);
			FinalRep.bUsedHardwareRhi = bHardwareRhi;
			FinalRep.bReadActualGpuStrandVram = bReadAnyDeformedGpu;
			FinalRep.GroomTargetName = Report.GroomTargetName;
			FinalRep.BodyTargetName = Report.BodyTargetName;
			FinalRep.AnimationName = Report.AnimationName;
			FinalRep.AuditedStrandCount = AuditedStrands;
			AllOffenders.Sort([](const FOpticsVertexOffender& A, const FOpticsVertexOffender& B) { return A.SeverityMm > B.SeverityMm; });
			if (AllOffenders.Num() > 8) AllOffenders.SetNum(8);
			FinalRep.TopOffenders = MoveTemp(AllOffenders);

			if (!Config.OptionalDiagnosticStripPngPath.IsEmpty() && SnapStrands[0].Num() > 0)
			{
				const int32 Res = FMath::Clamp(Config.StripResolution, 192, 512);
				const int32 HeaderH = 28, FooterH = 40;
				const int32 W = Res * 4, H = HeaderH + Res + FooterH;
				TArray<FColor> Canvas;
				Canvas.Init(FColor(16, 19, 25, 255), W * H);
				for (int32 y = 0; y < HeaderH; ++y)
					for (int32 x = 0; x < W; ++x)
						Canvas[y * W + x] = FColor(26, 30, 38, 255);

				auto PlotHairPanel = [&](int32 PIdx, const TArray<FVector>& HeadPts, const TArray<FVector>& Strands)
				{
					const int32 X0 = PIdx * Res;
					FBox B(ForceInit);
					for (int32 i = 0; i < Strands.Num(); i += FMath::Max(1, Strands.Num() / 2048))
						if (FMath::IsFinite(Strands[i].X) && FMath::IsFinite(Strands[i].Y) && FMath::IsFinite(Strands[i].Z)) B += Strands[i];
					if (!B.IsValid) return;
					const FVector Ctr = B.GetCenter();
					const double HalfS = FMath::Max(B.GetExtent().GetMax() * 1.25, 18.0);
					const double PxPerCm = static_cast<double>(Res - 20) / (2.0 * HalfS);
					const int32 CX = X0 + Res / 2, CY = HeaderH + Res / 2;
					for (int32 i = 0; i < HeadPts.Num(); i += FMath::Max(1, HeadPts.Num() / 3000))
					{
						if (!FMath::IsFinite(HeadPts[i].X) || FVector::DistSquared(HeadPts[i], Ctr) > HalfS * HalfS * 2.5) continue;
						const FVector Rel = HeadPts[i] - Ctr;
						const int32 PX = FMath::Clamp(CX + FMath::RoundToInt(FVector::DotProduct(Rel, PlotSideFwdAxis) * PxPerCm), X0 + 2, X0 + Res - 3);
						const int32 PY = FMath::Clamp(CY - FMath::RoundToInt(Rel.Z * PxPerCm), HeaderH + 2, HeaderH + Res - 3);
						Canvas[PY * W + PX] = FColor(195, 160, 138, 255);
					}
					for (int32 i = 0; i < Strands.Num(); i += FMath::Max(1, Strands.Num() / 6000))
					{
						if (!FMath::IsFinite(Strands[i].X) || !FMath::IsFinite(Strands[i].Y) || !FMath::IsFinite(Strands[i].Z)) continue;
						const FVector Rel = Strands[i] - Ctr;
						const int32 PX = FMath::Clamp(CX + FMath::RoundToInt(FVector::DotProduct(Rel, PlotSideFwdAxis) * PxPerCm), X0 + 2, X0 + Res - 3);
						const int32 PY = FMath::Clamp(CY - FMath::RoundToInt(Rel.Z * PxPerCm), HeaderH + 2, HeaderH + Res - 3);
						Canvas[PY * W + PX] = FColor(110, 215, 255, 255);
					}
				};
				PlotHairPanel(0, SnapHeadPts[0], SnapStrands[0]);
				PlotHairPanel(1, SnapHeadPts[1], SnapStrands[1]);
				PlotHairPanel(2, SnapHeadPts[2], SnapStrands[2]);

				// Panel 4: Head pitch & gravity tip shift graph
				const int32 GX0 = Res * 3 + 16, GX1 = Res * 4 - 14;
				const int32 GY0 = HeaderH + 20, GY1 = HeaderH + Res - 20;
				DrawRectOutline(Canvas, W, H, GX0, GY0, GX1, GY1, FColor(56, 64, 78, 255), 1);
				if (Checkpoints.Num() >= 2)
				{
					const float TipPlotMaxMm = FMath::Max(40.0f, FinalRep.PeakGravityTipShiftMm * 1.15f);
					for (int32 i = 0; i + 1 < Checkpoints.Num(); ++i)
					{
						const int32 PX0 = GX0 + FMath::RoundToInt((static_cast<float>(i) / (Checkpoints.Num() - 1)) * (GX1 - GX0));
						const int32 PX1 = GX0 + FMath::RoundToInt((static_cast<float>(i + 1) / (Checkpoints.Num() - 1)) * (GX1 - GX0));
						const int32 YP0 = GY1 - FMath::RoundToInt(FMath::Clamp(Checkpoints[i].HeadPitchDownDeg / 100.0f, 0.0f, 1.0f) * (GY1 - GY0));
						const int32 YP1 = GY1 - FMath::RoundToInt(FMath::Clamp(Checkpoints[i + 1].HeadPitchDownDeg / 100.0f, 0.0f, 1.0f) * (GY1 - GY0));
						DrawLineSegment(Canvas, W, H, PX0, YP0, PX1, YP1, FColor(255, 215, 75, 255), 2);
						const int32 YS0 = GY1 - FMath::RoundToInt(FMath::Clamp(Checkpoints[i].GravityTipShiftMm / TipPlotMaxMm, 0.0f, 1.0f) * (GY1 - GY0));
						const int32 YS1 = GY1 - FMath::RoundToInt(FMath::Clamp(Checkpoints[i + 1].GravityTipShiftMm / TipPlotMaxMm, 0.0f, 1.0f) * (GY1 - GY0));
						DrawLineSegment(Canvas, W, H, PX0, YS0, PX1, YS1, FColor(88, 215, 255, 255), 2);
					}
				}
				for (int32 p = 0; p < 4; ++p)
					DrawRectOutline(Canvas, W, H, p * Res, HeaderH, (p + 1) * Res - 1, HeaderH + Res - 1, FColor(58, 66, 82, 255), 1);
				DrawBitmapText(Canvas, W, H, TEXT("1: UPRIGHT HAIR"), 8, 8, FColor(240, 244, 250, 255), 1);
				DrawBitmapText(Canvas, W, H, TEXT("2: PEAK BOW / ALL4S"), Res + 8, 8, FColor(240, 244, 250, 255), 1);
				DrawBitmapText(Canvas, W, H, TEXT("3: STANDUP RECOVERY"), Res * 2 + 8, 8, FColor(255, 215, 120, 255), 1);
				DrawBitmapText(Canvas, W, H, TEXT("4: PITCH VS TIP SHIFT"), Res * 3 + 8, 8, FColor(120, 235, 255, 255), 1);
				const FString Footer = FString::Printf(
					TEXT("GROOM GRAVITY %s (%s) | LEN=%.1fCM PITCH=%.0fDEG TIPSHIFT=%.1fMM ALIGN=%.0f%% PEN=%d(%.1fMM) FACE_DELTA=%.2f"),
					FinalRep.bPassed ? TEXT("PASS") : TEXT("FAIL"),
					*FinalRep.FailureCode,
					FinalRep.MeanFreeStrandLengthCm,
					FinalRep.PeakHeadPitchDownDeg,
					FinalRep.PeakGravityTipShiftMm,
					FinalRep.PeakGravityAlignmentRatio * 100.0f,
					FinalRep.PeakDynamicPenetratingPointCount,
					FinalRep.WorstDynamicPenetrationMm,
					FinalRep.StandUpResidualFaceDelta);
				DrawBitmapText(Canvas, W, H, Footer, 10, HeaderH + Res + 12,
					FinalRep.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255), 1);
				const FString FullPath = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
				IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPath), true);
				if (SaveColorBufferToPng(FullPath, W, H, Canvas))
				{
					FinalRep.DiagnosticStripPngPath = FullPath;
				}
			}

			FinalRep.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — GroomGravity] %s (%s) Groom=%s Body=%s Anim=%s Checkpoints=%d Strands=%d Len=%.1fcm RHI=%s GpuVram=%d | PeakPitch=%.1fdeg TipShift=%.1fmm Align=%.0f%% | DynPen=%d(%.2f%%,%.1fmm) | StandUpFaceDelta=%.2f | Exploded=%d RootDrift=%.1fmm"),
				FinalRep.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*FinalRep.FailureCode,
				*FinalRep.GroomTargetName,
				*FinalRep.BodyTargetName,
				*FinalRep.AnimationName,
				FinalRep.EvaluatedCheckpointCount,
				FinalRep.AuditedStrandCount,
				FinalRep.MeanFreeStrandLengthCm,
				FinalRep.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
				FinalRep.bReadActualGpuStrandVram ? 1 : 0,
				FinalRep.PeakHeadPitchDownDeg,
				FinalRep.PeakGravityTipShiftMm,
				FinalRep.PeakGravityAlignmentRatio * 100.0f,
				FinalRep.PeakDynamicPenetratingPointCount,
				FinalRep.PeakDynamicPenetratingRatio * 100.0f,
				FinalRep.WorstDynamicPenetrationMm,
				FinalRep.StandUpResidualFaceDelta,
				FinalRep.PeakExplodedStrandSegmentCount,
				FinalRep.MaxScalpRootDetachmentMm);
			SerializeGroomGravityReportJson(FinalRep);
			return FinalRep;
		}
	}
}

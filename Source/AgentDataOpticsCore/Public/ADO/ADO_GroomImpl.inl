// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Shared HairStrands Groom GPU VRAM readback & differential hair visibility implementation.
// Compiled either inline in ADO_Groom.cpp (when ADO_WITH_GROOM=1, e.g., vendored builds)
// or inside the optional LoadingPhase=None AgentDataOpticsGroom adapter module.

#pragma once

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_Types.h"

#include "AssetCompilingManager.h"
#include "Components/PrimitiveComponent.h"
#include "GroomAsset.h"
#include "GroomBindingAsset.h"
#include "GroomBindingBuilder.h"
#include "GroomComponent.h"
#include "GroomInstance.h"
#include "GroomResources.h"
#include "HairAttributes.h"
#include "HairDescription.h"
#include "HairStrandsDatas.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "RHIGPUReadback.h"
#include "RenderingThread.h"
#include "UObject/GCObjectScopeGuard.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace GroomImpl
	{
		inline bool ReadActualGpuGroomStrandsInternal(
			UPrimitiveComponent* InComp,
			FActualGpuGroomReadbackData& OutData,
			bool* OutReadFromDeformedVram = nullptr)
		{
			OutData = FActualGpuGroomReadbackData();
			if (OutReadFromDeformedVram) *OutReadFromDeformedVram = false;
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
					bool bFromDeformedVram = false;
				};

				// Synchronize with render thread before inspecting RT-owned FHairStrandsDeformedResource buffers
				FlushRenderingCommands();

				TArray<FGroomGroupReadbackReq> Reqs;
				for (uint32 g = 0; g < NumGroups; ++g)
				{
					const FHairGroupInstance* Inst = GroomComp->GetGroupInstance(static_cast<int32>(g));
					if (!Inst || !Inst->Strands.IsValid() || !Inst->Strands.RestResource) continue;
					const uint32 PtCount = Inst->Strands.RestResource->GetPointCount();
					if (PtCount == 0) continue;

					FGroomGroupReadbackReq Req;
					Req.GroupIndex = static_cast<int32>(g);
					Req.PointCount = PtCount;
					Req.LocalToWorld = GroomComp->GetComponentTransform();

					if (Inst->Strands.DeformedResource)
					{
						const FRDGExternalBuffer& DefBuf = Inst->Strands.DeformedResource->GetBuffer(FHairStrandsDeformedResource::EFrameType::Current);
						if (DefBuf.Buffer.IsValid() && DefBuf.Buffer->GetRHI() != nullptr)
						{
							Req.PosRhiBuffer = DefBuf.Buffer->GetRHI();
							Req.PosBufferBytes = FMath::Min<uint32>(Req.PosRhiBuffer->GetSize(), PtCount * static_cast<uint32>(sizeof(FPackedHairVertex)));
							Req.FallbackOffset = Inst->Strands.DeformedResource->GetPositionOffset(FHairStrandsDeformedResource::EFrameType::Current);
							Req.bFromDeformedVram = true;
							if (Inst->BindingType == EHairBindingType::Skinning)
							{
								// SkinningCurrentLocalToWorld is always maintained from the bound mesh (including valid Identity at world origin!)
								Req.LocalToWorld = Inst->GetCurrentLocalToWorld();
							}
							const FRDGExternalBuffer& OffBuf = Inst->Strands.DeformedResource->GetPositionOffsetBuffer(FHairStrandsDeformedResource::EFrameType::Current);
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
							Req.PosBufferBytes = FMath::Min<uint32>(Req.PosRhiBuffer->GetSize(), PtCount * static_cast<uint32>(sizeof(FPackedHairVertex)));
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
								RHICmdList.Transition(ToCopy);
								for (auto& Pair : Readbacks)
								{
									const uint32 Bytes = ReadbackSizes.FindRef(Pair.Key);
									if (Pair.Key && Pair.Value.IsValid() && Bytes > 0)
									{
										Pair.Value->EnqueueCopy(RHICmdList, Pair.Key, Bytes);
									}
								}
								RHICmdList.Transition(Restore);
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

						for (int32 i = 0; i < UnpackCount; ++i)
						{
							const FPackedHairVertex& V = Verts[i];
							const FVector LocalPos(
								static_cast<double>(static_cast<float>(V.X)) + OffsetVec.X,
								static_cast<double>(static_cast<float>(V.Y)) + OffsetVec.Y,
								static_cast<double>(static_cast<float>(V.Z)) + OffsetVec.Z);
							OutData.WorldPoints.Add(Req.LocalToWorld.TransformPosition(LocalPos));
							OutData.PointTypes.Add(V.Type);
							OutData.PointUCoords.Add(V.UCoord);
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

		inline FGroomValidationReport InspectGroomDataOpticsImpl(
			UPrimitiveComponent* InGroomComp,
			UPrimitiveComponent* OptionalHeadgearComponent,
			int32 Resolution,
			const FString& OptionalDiagnosticStripPngPath)
		{
			FGroomValidationReport Report;
			UGroomComponent* GroomComponent = Cast<UGroomComponent>(InGroomComp);
			if (!GroomComponent)
			{
				Report.SummaryLog = InGroomComp
					? FString::Printf(TEXT("[AgentDataOptics — Groom] Failed: %s is not a UGroomComponent."), *InGroomComp->GetName())
					: TEXT("[AgentDataOptics — Groom] Failed: GroomComponent is null.");
				return Report;
			}

			FGCObjectScopeGuard GroomGuard(GroomComponent);
			const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
			Report.bHairMaterialValid = !CheckComponentHasFallbackOrInvalidMaterial(GroomComponent);

			FCaptureSession Session(GroomComponent->GetWorld(), SafeRes);
			FAovFrame WithHairAov, WithoutHairAov;

			TArray<UPrimitiveComponent*> ShowComps;
			ShowComps.Add(GroomComponent);
			if (OptionalHeadgearComponent) ShowComps.Add(OptionalHeadgearComponent);

			if (Session.HasHardwareRhi())
			{
				FAssetCompilingManager::Get().FinishAllCompilation();
				GroomComponent->UpdateBounds();
				Session.PrepareFrameForComponents(ShowComps);
			}

			FActualGpuGroomReadbackData GroomData;
			bool bReadFromDeformedVram = false;
			const bool bReadGroomInitial = ReadActualGpuGroomStrandsInternal(GroomComponent, GroomData, &bReadFromDeformedVram);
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

			if (Session.HasHardwareRhi())
			{
				FBox Bounds = StrandBounds.IsValid ? StrandBounds : GroomComponent->Bounds.GetBox();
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
				const FVector Center = Bounds.GetCenter();
				const float Span = FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 22.0f);
				const float FovDeg = 32.0f;
				const float Dist = (Span * 0.68f) / FMath::Max(FMath::Tan(FMath::DegreesToRadians(FovDeg * 0.5f)), 0.1f);
				const FVector CamLoc = Center + FVector(Dist * 0.45, Dist * 0.92, Span * 0.12);
				const FRotator CamRot = (Center - CamLoc).Rotation();

				Session.WarmupVirtualTextures(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, 2);

				const bool bGotWithHair = Session.CaptureAovFrame(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/true, /*bHdr=*/true, WithHairAov, /*bEnableHair=*/true);

				// Always re-read GPU strand VRAM after HairStrands render so live DeformedResource
				// (skinning / simulation / RBF deformation) supersedes any pre-render static RestResource read.
				{
					FActualGpuGroomReadbackData PostRenderData;
					bool bPostFromDeformedVram = false;
					if (ReadActualGpuGroomStrandsInternal(GroomComponent, PostRenderData, &bPostFromDeformedVram) &&
						PostRenderData.WorldPoints.Num() > 0 &&
						(bPostFromDeformedVram || !bReadFromDeformedVram))
					{
						GroomData = MoveTemp(PostRenderData);
						bReadFromDeformedVram = bPostFromDeformedVram;
					}
				}

				const bool bGotNoHair = Session.CaptureAovFrame(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/false, /*bHdr=*/true, WithoutHairAov, /*bEnableHair=*/false);
				const int32 ExpectedTotalPx = SafeRes * SafeRes;
				if (bGotWithHair && bGotNoHair &&
					WithHairAov.HdrColorPixels.Num() == ExpectedTotalPx &&
					WithoutHairAov.HdrColorPixels.Num() == ExpectedTotalPx &&
					WithHairAov.DepthPixels.Num() == ExpectedTotalPx &&
					WithoutHairAov.DepthPixels.Num() == ExpectedTotalPx)
				{
					Report.bReadDifferentialHairPass = true;
					const float MaxHairFgDepth = Dist * 3.0f;
					for (int32 i = 0; i < ExpectedTotalPx; ++i)
					{
						const FLinearColor& A = WithHairAov.HdrColorPixels[i];
						const FLinearColor& B = WithoutHairAov.HdrColorPixels[i];
						const float ColorDiff = FMath::Abs(A.R - B.R) + FMath::Abs(A.G - B.G) + FMath::Abs(A.B - B.B);
						const float DA = WithHairAov.DepthPixels[i].R;
						const float DB = WithoutHairAov.DepthPixels[i].R;
						const float DepthDiff = FMath::Abs(DA - DB);
						const bool bHairHitOverEmptyBg =
							(FMath::IsFinite(DA) && DA > 0.5f && DA < MaxHairFgDepth) &&
							(!FMath::IsFinite(DB) || DB >= MaxHairFgDepth);
						if (ColorDiff > 0.015f || bHairHitOverEmptyBg || (FMath::IsFinite(DepthDiff) && DepthDiff > 0.05f && DepthDiff < 500.0f))
						{
							++Report.DifferentialHairPixelCount;
						}
					}
				}
			}

			if (GroomData.WorldPoints.Num() > 0)
			{
				Report.bReadActualGpuStrandVram = GroomData.bReadFromGpuVram;
				Report.EvaluatedGroupCount = GroomData.GroupCount;
				Report.TotalGpuControlPointCount = GroomData.WorldPoints.Num();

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
						++Report.ExplodedStrandSegmentCount;
						continue;
					}
					const bool bIsCurveStart = (i == 0) || (GroomData.PointTypes[i] == 1u) || (GroomData.PointUCoords[i] < GroomData.PointUCoords[i - 1]);
					if (!bIsCurveStart)
					{
						const FVector& PrevPt = GroomData.WorldPoints[i - 1];
						const bool bPrevFinite = !PrevPt.ContainsNaN() && FMath::IsFinite(PrevPt.X) && FMath::IsFinite(PrevPt.Y) && FMath::IsFinite(PrevPt.Z);
						if (!bPrevFinite)
						{
							++Report.ExplodedStrandSegmentCount;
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

				if (OptionalHeadgearComponent)
				{
					if (const FActualGpuMeshReadbackData* HelmetGeom = Session.GetOrReadGeometry(OptionalHeadgearComponent))
					{
						auto IsFiniteHelmetVec = [](const FVector& V) -> bool
						{
							return !V.ContainsNaN() && FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z);
						};

						FBox HelmetBox(ForceInit);
						for (int32 hv = 0; hv < HelmetGeom->WorldPositions.Num(); ++hv)
						{
							if (!HelmetGeom->ValidSectionVertexMask.IsValidIndex(hv) || HelmetGeom->ValidSectionVertexMask[hv])
							{
								const FVector& HP = HelmetGeom->WorldPositions[hv];
								if (IsFiniteHelmetVec(HP))
								{
									HelmetBox += HP;
								}
							}
						}
						if (HelmetBox.IsValid)
						{
							const FVector HelmetCenter = HelmetBox.GetCenter();
							const double HelmetMaxRad = HelmetBox.GetExtent().Size();
							const double CrownMinZ = HelmetBox.Min.Z + HelmetBox.GetSize().Z * 0.25;

							// Weld finite helmet vertices (0.5 mm tolerance) so UV seams aren't mistaken for open rim edges
							constexpr double WeldGridCm = 0.05;
							TArray<int32> VertToWeldId;
							VertToWeldId.Init(INDEX_NONE, HelmetGeom->WorldPositions.Num());
							TMap<FInt64Vector, int32> WeldKeyToId;
							WeldKeyToId.Reserve(HelmetGeom->WorldPositions.Num());
							int32 NextWeldId = 0;
							for (int32 hv = 0; hv < HelmetGeom->WorldPositions.Num(); ++hv)
							{
								if (HelmetGeom->ValidSectionVertexMask.IsValidIndex(hv) && !HelmetGeom->ValidSectionVertexMask[hv]) continue;
								const FVector& HP = HelmetGeom->WorldPositions[hv];
								if (!IsFiniteHelmetVec(HP)) continue;
								const FInt64Vector WKey(
									FMath::FloorToInt64((HP.X - HelmetCenter.X) / WeldGridCm),
									FMath::FloorToInt64((HP.Y - HelmetCenter.Y) / WeldGridCm),
									FMath::FloorToInt64((HP.Z - HelmetCenter.Z) / WeldGridCm));
								if (const int32* Existing = WeldKeyToId.Find(WKey))
								{
									VertToWeldId[hv] = *Existing;
								}
								else
								{
									WeldKeyToId.Add(WKey, NextWeldId);
									VertToWeldId[hv] = NextWeldId++;
								}
							}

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

							TArray<uint32> TriVisitStamp;
							TriVisitStamp.Init(0u, HelmetTris.Num());
							uint32 CurrentStamp = 0u;

							constexpr int32 MaxStrandSamplesForHelmetQuery = 32768;
							const int32 TotalStrandPts = GroomData.WorldPoints.Num();
							const int32 SampleStride = FMath::Max(1, (TotalStrandPts + MaxStrandSamplesForHelmetQuery - 1) / MaxStrandSamplesForHelmetQuery);

							for (int32 i = 0; i < TotalStrandPts; i += SampleStride)
							{
								const FVector& SP = GroomData.WorldPoints[i];
								if (!IsFiniteHelmetVec(SP)) continue;
								if (SP.Z < CrownMinZ || FVector::Distance(SP, HelmetCenter) > HelmetMaxRad * 1.45) continue;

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
										FVector OutN = BestTri.FaceNormal;
										if (FVector::DotProduct(OutN, BestClosest - HelmetCenter) < 0.0) OutN = -OutN;
										const double SignedOutCm = FVector::DotProduct(SP - BestClosest, OutN);
										if (SignedOutCm > 0.05)
										{
											++Report.HeadgearExteriorPokeThroughPointCount;
											Report.MaxHeadgearPokeThroughMm = FMath::Max(Report.MaxHeadgearPokeThroughMm, static_cast<float>(SignedOutCm * 10.0));
										}
									}
								}
							}
							if (WorldBounds.IsValid)
							{
								Report.HairCrownCompressionMm = static_cast<float>(FMath::Max(0.0, (HelmetBox.Max.Z - WorldBounds.Max.Z) * 10.0));
							}
						}
					}
				}
			}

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

			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — Groom] %s | Groups=%d Pts=%d VRAM=%s MatValid=%s | MaxStep=%.2fcm Exploded=%d | DiffHairPx=%d | HelmetPoke=%d (%.2fmm)"),
				*GroomComponent->GetName(),
				Report.EvaluatedGroupCount,
				Report.TotalGpuControlPointCount,
				Report.bReadActualGpuStrandVram ? TEXT("YES") : TEXT("CPU"),
				Report.bHairMaterialValid ? TEXT("YES") : TEXT("NO"),
				Report.MaxStrandStepLengthCm,
				Report.ExplodedStrandSegmentCount,
				Report.DifferentialHairPixelCount,
				Report.HeadgearExteriorPokeThroughPointCount,
				Report.MaxHeadgearPokeThroughMm);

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
				return false;
			}
			// Inspect HairGroupsRendering / Cards / Meshes slot bindings directly to avoid both:
			// (1) OOB crash inside UGroomComponent::GetMaterialGeometryType when HairGroupsPlatformData is unbuilt, and
			// (2) false-positive Strands fallback when Cards LODs are stripped or r.HairStrands.Cards is off.
			for (const FHairGroupsRendering& Ren : GroomAsset->GetHairGroupsRendering())
			{
				if (!Ren.MaterialSlotName.IsNone() && GroomAsset->GetMaterialIndex(Ren.MaterialSlotName) == MaterialSlotIndex)
				{
					return true;
				}
			}
			for (const FHairGroupsCardsSourceDescription& Card : GroomAsset->GetHairGroupsCards())
			{
				if (!Card.MaterialSlotName.IsNone() && GroomAsset->GetMaterialIndex(Card.MaterialSlotName) == MaterialSlotIndex)
				{
					return false;
				}
			}
			for (const FHairGroupsMeshesSourceDescription& MeshDesc : GroomAsset->GetHairGroupsMeshes())
			{
				if (!MeshDesc.MaterialSlotName.IsNone() && GroomAsset->GetMaterialIndex(MeshDesc.MaterialSlotName) == MaterialSlotIndex)
				{
					return false;
				}
			}
			if (GroomAsset->GetHairGroupsPlatformData().Num() >= GroomAsset->GetHairGroupsRendering().Num())
			{
				return GroomComp->GetMaterialGeometryType(MaterialSlotIndex) == EHairGeometryType::Strands;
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
			if (!Asset) return false;
			const UPackage* Pkg = Asset->GetOutermost();
			if (!Pkg || Pkg == GetTransientPackage()) return false;
			return Pkg->GetName().StartsWith(TEXT("/Game/"));
		}

		inline bool SaveGroomAssetPackage(UObject* Asset)
		{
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
			if (InOutBindingAsset && (InOutBindingAsset->IsCompiling() || (GroomComp && GroomComp->BindingAsset.Get() == nullptr)))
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
			if (!GroomComp || !GroomAsset)
			{
				Report.bPassed = false;
				Report.FailureCodes.AddUnique(TEXT("GROOM_BINDING_INVALID_COMPONENT"));
				Report.SummaryLog = InGroomComp
					? FString::Printf(TEXT("[AgentDataOptics — GroomBinding] FAIL: %s is not a valid UGroomComponent with a GroomAsset."), *InGroomComp->GetName())
					: TEXT("[AgentDataOptics — GroomBinding] FAIL: GroomComponent is null.");
				return Report;
			}

			UGroomBindingAsset* BindingAsset = ResolveGroomBindingAssetFromComponent(GroomComp);
			FGCObjectScopeGuard GroomGuard(GroomComp);
			FGCObjectScopeGuard AssetGuard(GroomAsset);
			FGCObjectScopeGuard BindingGuard(BindingAsset);
			WaitForPendingGroomCompilation(GroomComp, GroomAsset, BindingAsset);
			Report.GroomName = GroomAsset->GetName();
			Report.BindingName = BindingAsset ? BindingAsset->GetName() : TEXT("None");

			const int32 NumGroups = GroomAsset->GetNumHairGroups();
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
						const bool bLodSim = GroomAsset->IsSimulationEnable(g, LodIdx) || (LodSet.Simulation == EGroomOverrideType::Enable);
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
					bool bFoundAnySimRootLod = false;
					int32 MinSamples = INT32_MAX;
					float MinThicknessCm = FLT_MAX;
					bool bMeasuredAnyThickness = false;

					for (const FHairStrandsRootBulkData& SimRoot : BindGroup.SimRootBulkDatas)
					{
						// Skip unbuilt LOD slots below TargetMeshMinLOD
						if (SimRoot.Header.LODIndex < 0 && SimRoot.Header.RootCount == 0 && SimRoot.Header.SampleCount == 0)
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
						else if (SimRoot.Data.RestSamplePositionsBuffer.IsBulkDataLoaded())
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
								const float LodThickness = ComputeRbfSmallestPrincipalExtentCm(Pts);
								MinThicknessCm = FMath::Min(MinThicknessCm, LodThickness);
								bMeasuredAnyThickness = true;
							}
						}
					}

					if (bFoundAnySimRootLod)
					{
						H.MinRbfSampleCount = (MinSamples == INT32_MAX) ? 0 : MinSamples;
						H.MinRbfThicknessCm = bMeasuredAnyThickness
							? MinThicknessCm
							: (H.MinRbfSampleCount >= 4 ? 999.0f : 0.0f);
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

						if (InterpBulk.Data.CurveInterpolation.IsBulkDataLoaded() &&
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
						const bool bCardLodUsesGlobalOrSim = bHasLodEntry
							? (LodGroups[g].LODs[CardLodIdx].bVisible &&
							   (LodGroups[g].LODs[CardLodIdx].GeometryType == EGroomGeometryType::Cards ||
							    LodGroups[g].LODs[CardLodIdx].GeometryType == EGroomGeometryType::Meshes) &&
							   (GroomAsset->IsGlobalInterpolationEnable(g, CardLodIdx) ||
							    GroomAsset->IsSimulationEnable(g, CardLodIdx) ||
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
				// UE 5.9 GroomBuilder falls back to generated guides whenever GuideType==Imported has 0 imported guides.
				const bool bUsesGeneratedOrUnimportedRigged =
					(GuideType == EGroomGuideType::Generated) ||
					(DescGroupsPtr != nullptr && GuideType == EGroomGuideType::Imported && ImportedGuideCount == 0) ||
					(GuideType == EGroomGuideType::Rigged && ImportedGuideCount == 0);

				const bool bGuidesActuallyCollapsed =
					(H.SimGuideCurveCount < 4) ||
					(H.SimGuideCurveCount < MinSamplesReq && H.CurveDecimation <= 0.01f);

				H.bCollapsedByDecimation =
					bUsesGeneratedOrUnimportedRigged &&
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

			// Optional visual diagnostic strip when hardware RHI is active
			if (!OptionalDiagnosticStripPngPath.IsEmpty() && Report.bUsedHardwareRhi && GroomComp->GetWorld())
			{
				const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
				FCaptureSession Session(GroomComp->GetWorld(), SafeRes);
				if (Session.HasHardwareRhi())
				{
					TArray<UPrimitiveComponent*> ShowComps;
					ShowComps.Add(GroomComp);
					Session.PrepareFrameForComponents(ShowComps);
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
					FAovFrame Frame;
					if (Session.CaptureAovFrame(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/true, /*bHdr=*/true, Frame, /*bEnableHair=*/true) && Frame.Width > 0)
					{
						const FString Footer = FString::Printf(
							TEXT("GROOM BINDING: %s (%s) | GROUPS=%d AFFECTED=%d | %s"),
							*Report.GroomName,
							Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
							Report.GroupCount,
							Report.AffectedGroupCount,
							*FString::Join(Report.FailureCodes, TEXT(", ")));
						if (ComposeDiagnosticStripPng(OptionalDiagnosticStripPngPath, Frame, nullptr, nullptr, nullptr, nullptr, nullptr, !Report.bPassed, Footer))
						{
							Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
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

			// Path 1: Restore collapsed CurveDecimation / VertexDecimation (and RiggedGuideNumCurves for unimported Rigged groups)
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
					const bool bUnimportedRigged =
						(GI.InterpolationSettings.GuideType == EGroomGuideType::Rigged && ImportedGuideCount == 0);
					const bool bGeneratedGuideFallback =
						(GI.InterpolationSettings.GuideType == EGroomGuideType::Generated) ||
						(FixDescGroupsPtr != nullptr && GI.InterpolationSettings.GuideType == EGroomGuideType::Imported && ImportedGuideCount == 0);
					const bool bEligible =
						bGeneratedGuideFallback ||
						bUnimportedRigged ||
						(H.SimGuideCurveCount < 4);

					const int32 MinDesiredGuides = FMath::Min(FMath::Max(H.SourceStrandCurveCount, 1), 16);
					const float CurDensity = FMath::Max(GI.InterpolationSettings.HairToGuideDensity, 0.0f);
					const float EstimatedGuides = bUnimportedRigged
						? static_cast<float>(GI.InterpolationSettings.RiggedGuideNumCurves)
						: static_cast<float>(H.SourceStrandCurveCount) * GI.DecimationSettings.CurveDecimation * CurDensity;
					const bool bNeedsDecimationOrDensityRestore =
						(GI.DecimationSettings.CurveDecimation < 0.05f) ||
						(!bUnimportedRigged && H.SourceStrandCurveCount >= 4 && (H.SimGuideCurveCount < 4 || EstimatedGuides < static_cast<float>(MinDesiredGuides)) &&
							(GI.DecimationSettings.CurveDecimation < 1.0f || CurDensity < 1.0f));
					const bool bNeedsRiggedGuideRestore = (bUnimportedRigged && GI.InterpolationSettings.RiggedGuideNumCurves < 4);
					if (bEligible && (bNeedsDecimationOrDensityRestore || bNeedsRiggedGuideRestore))
					{
						if (!bModifiedGroom)
						{
							GroomAsset->Modify();
						}
						if (bNeedsDecimationOrDensityRestore)
						{
							const float Density = bUnimportedRigged
								? 1.0f
								: FMath::Max(GI.InterpolationSettings.HairToGuideDensity, 0.01f);
							const float TargetGuides = FMath::Min(150.0f, static_cast<float>(FMath::Max(H.SourceStrandCurveCount, MinDesiredGuides)));
							const float TargetDecimation = FMath::Clamp(
								TargetGuides / FMath::Max(1.0f, static_cast<float>(H.SourceStrandCurveCount) * Density),
								0.25f,
								1.0f);
							GI.DecimationSettings.CurveDecimation = FMath::Max(GI.DecimationSettings.CurveDecimation, FMath::Max(0.25f, TargetDecimation));
							GI.DecimationSettings.VertexDecimation = 1.0f;
							if (!bUnimportedRigged && H.SourceStrandCurveCount >= 4)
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
						}
						++Report.FixedGroupCount;
						bModifiedGroom = true;
					}
				}

				if (bModifiedGroom)
				{
#if WITH_EDITORONLY_DATA
					GroomAsset->CacheDerivedDatas();
#endif
					GroomAsset->UpdateHairGroupsInfo();
					GroomAsset->MarkPackageDirty();
				}
			}

			// Path 2: Fallback when HairDescription was stripped (cooked/imported-cards-only):
			// disable GlobalInterpolation on all visible LODs using it when RBF is degenerate
			// (or asset-wide if LODs is empty), and on visible Card/Mesh LODs for bottleneck/collapse.
			if (!bCanRebuildDesc && bDisableGlobalInterpFallbackIfNoHairDesc)
			{
				TArray<FHairGroupsLOD>& LodGroups = GroomAsset->GetHairGroupsLOD();
				for (const FGroomGroupBindingHealth& H : BeforeAudit.Groups)
				{
					if (!H.bCollapsedByDecimation && !H.bDegenerateRbf && !H.bSingleGuideBottleneck)
					{
						continue;
					}
					bool bPatchedGroup = false;
					const bool bHasLods = LodGroups.IsValidIndex(H.GroupIndex) && LodGroups[H.GroupIndex].LODs.Num() > 0;
					if (bHasLods)
					{
						TArray<FHairLODSettings>& GroupLods = LodGroups[H.GroupIndex].LODs;
						for (int32 LodIdx = 0; LodIdx < GroupLods.Num(); ++LodIdx)
						{
							FHairLODSettings& LodSet = GroupLods[LodIdx];
							if (!LodSet.bVisible) continue;
							const bool bIsCardsOrMeshes =
								(LodSet.GeometryType == EGroomGeometryType::Cards || LodSet.GeometryType == EGroomGeometryType::Meshes);
							const bool bLodUsesGlobalInterp = GroomAsset->IsGlobalInterpolationEnable(H.GroupIndex, LodIdx);
							const bool bShouldDisable =
								(H.bDegenerateRbf && bLodUsesGlobalInterp) ||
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
					}

					if (bPatchedGroup)
					{
						++Report.FixedGroupCount;
						Report.bDisabledGlobalInterpFallback = true;
					}
				}

				if (bModifiedGroom)
				{
#if WITH_EDITOR
					// Do NOT call UpdateCachedSettings() before UpdateResource(): UpdateResource() diffs
					// CachedHairGroupsLOD against GetHairGroupsLOD() to broadcast OnGroomAssetResourcesChanged
					// and refreshes cached settings itself at the end.
					GroomAsset->UpdateResource();
#endif
					GroomAsset->MarkPackageDirty();
				}
			}

			// Rebuild UGroomBindingAsset synchronously ONLY when HairDescription is present (bCanRebuildDesc)
			// and Path 2 stripped-groom fallback did not run; calling BindingAsset->Build() on a stripped groom
			// calls Reset() and wipes all binding bulk data because GetHairStrandsDatas() returns false!
			BindingAsset = ResolveGroomBindingAssetFromComponent(GroomComp);
			bool bBindingRebuildFailed = false;
			if (bCanRebuildDesc && !Report.bDisabledGlobalInterpFallback &&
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

			// Recreate component render state
			if (bModifiedGroom || Report.bRebuiltBinding)
			{
				if (GroomComp->IsRegistered())
				{
#if WITH_EDITOR
					GroomComp->InvalidateAndRecreate();
#else
					GroomComp->RecreateRenderState_Concurrent();
#endif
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

			const FGroomBindingAuditReport AfterAudit = AuditGroomCardBindingAndRbfHealthImpl(GroomComp, 4.0f, 0.5f, TEXT(""), 128);
			ExtractMinStats(AfterAudit, Report.AfterMinSimGuides, Report.AfterMinRbfSamples);
			Report.bSuccess = AfterAudit.bPassed && !bBindingRebuildFailed;

			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — GroomBindingFix] %s (%s) | FixedGroups=%d FallbackDisableRbf=%s RebuiltBinding=%s%s Saved=%s | SimGuides: %d->%d | RbfSamples: %d->%d | AfterFailures=[%s]"),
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
				*FString::Join(AfterAudit.FailureCodes, TEXT(", ")));

			return Report;
		}
	}
}

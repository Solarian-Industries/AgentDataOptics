// Copyright Solarian Industries LLC. MIT License.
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
#include "GroomComponent.h"
#include "GroomInstance.h"
#include "GroomResources.h"
#include "HairAttributes.h"
#include "HairDescription.h"
#include "HairStrandsDatas.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "RHIGPUReadback.h"
#include "RenderingThread.h"
#include "UObject/GCObjectScopeGuard.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace GroomImpl
	{
		inline bool ReadActualGpuGroomStrandsImpl(
			UPrimitiveComponent* InComp,
			FActualGpuGroomReadbackData& OutData)
		{
			OutData = FActualGpuGroomReadbackData();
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
						++OutData.GroupCount;
					}
					if (OutData.WorldPoints.Num() > 0)
					{
						OutData.bReadFromGpuVram = true;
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
				return OutData.WorldPoints.Num() > 0;
			}
			return false;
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
			const bool bReadGroomInitial = ReadActualGpuGroomStrandsImpl(GroomComponent, GroomData);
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

				if (!GroomData.bReadFromGpuVram)
				{
					FActualGpuGroomReadbackData WarmedData;
					if (ReadActualGpuGroomStrandsImpl(GroomComponent, WarmedData) && WarmedData.bReadFromGpuVram)
					{
						GroomData = MoveTemp(WarmedData);
					}
				}

				const bool bGotWithHair = Session.CaptureAovFrame(ShowComps, CamLoc, CamRot, /*bOrtho=*/false, FovDeg, /*bBase=*/true, /*bHdr=*/true, WithHairAov, /*bEnableHair=*/true);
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
						FBox HelmetBox(ForceInit);
						for (int32 hv = 0; hv < HelmetGeom->WorldPositions.Num(); ++hv)
						{
							if (!HelmetGeom->ValidSectionVertexMask.IsValidIndex(hv) || HelmetGeom->ValidSectionVertexMask[hv])
							{
								HelmetBox += HelmetGeom->WorldPositions[hv];
							}
						}
						if (HelmetBox.IsValid)
						{
							const FVector HelmetCenter = HelmetBox.GetCenter();
							const double HelmetMaxRad = HelmetBox.GetExtent().Size();
							const double CrownMinZ = HelmetBox.Min.Z + HelmetBox.GetSize().Z * 0.25;

							for (int32 i = 0; i < GroomData.WorldPoints.Num(); ++i)
							{
								const FVector& SP = GroomData.WorldPoints[i];
								if (SP.ContainsNaN() || !FMath::IsFinite(SP.X) || !FMath::IsFinite(SP.Y) || !FMath::IsFinite(SP.Z)) continue;
								if (SP.Z < CrownMinZ || FVector::Distance(SP, HelmetCenter) > HelmetMaxRad * 1.45) continue;

								double BestD2 = 1.0e18;
								double SignedOutCm = -999.0;
								for (int32 t = 0; t + 2 < HelmetGeom->Indices.Num(); t += 3)
								{
									const int32 I0 = static_cast<int32>(HelmetGeom->Indices[t]);
									const int32 I1 = static_cast<int32>(HelmetGeom->Indices[t + 1]);
									const int32 I2 = static_cast<int32>(HelmetGeom->Indices[t + 2]);
									if (!HelmetGeom->WorldPositions.IsValidIndex(I0) || !HelmetGeom->WorldPositions.IsValidIndex(I1) || !HelmetGeom->WorldPositions.IsValidIndex(I2)) continue;
									if ((HelmetGeom->ValidSectionVertexMask.IsValidIndex(I0) && !HelmetGeom->ValidSectionVertexMask[I0]) ||
										(HelmetGeom->ValidSectionVertexMask.IsValidIndex(I1) && !HelmetGeom->ValidSectionVertexMask[I1]) ||
										(HelmetGeom->ValidSectionVertexMask.IsValidIndex(I2) && !HelmetGeom->ValidSectionVertexMask[I2]))
									{
										continue;
									}
									const FVector& P0 = HelmetGeom->WorldPositions[I0];
									const FVector& P1 = HelmetGeom->WorldPositions[I1];
									const FVector& P2 = HelmetGeom->WorldPositions[I2];
									if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
									const FVector Closest = FMath::ClosestPointOnTriangleToPoint(SP, P0, P1, P2);
									const double D2 = FVector::DistSquared(SP, Closest);
									if (D2 < BestD2)
									{
										BestD2 = D2;
										FVector OutN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
										if (FVector::DotProduct(OutN, Closest - HelmetCenter) < 0.0) OutN = -OutN;
										SignedOutCm = FVector::DotProduct(SP - Closest, OutN);
									}
								}
								if (BestD2 <= FMath::Square(6.0) && SignedOutCm > 0.05)
								{
									++Report.HeadgearExteriorPokeThroughPointCount;
									Report.MaxHeadgearPokeThroughMm = FMath::Max(Report.MaxHeadgearPokeThroughMm, static_cast<float>(SignedOutCm * 10.0));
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

		inline bool InspectGroomAssetImpl(
			UObject* TargetAsset,
			int32& OutStrandCount,
			int32& OutVertexCount,
			TArray<FName>& OutMaterialSlotNames,
			TArray<FString>& OutFallbackMaterialSlotNames)
		{
			UGroomAsset* Groom = Cast<UGroomAsset>(TargetAsset);
			if (!Groom) return false;

			const FHairDescription& Desc = Groom->GetHairDescription();
			OutStrandCount = Desc.GetNumStrands();
			OutVertexCount = Desc.GetNumVertices();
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
	}
}

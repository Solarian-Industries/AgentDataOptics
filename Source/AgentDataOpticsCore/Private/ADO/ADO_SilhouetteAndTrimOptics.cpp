// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Vertical Silhouette Continuity & Garment Trim / Hem / Fold-Rim Fidelity Optics Lens
// (ZERO UHT macros, vendor-safe via ADO_NS / ADO_API).

#include "ADO/ADO_SilhouetteAndTrimOptics.h"

#if ADO_WITH_SILHOUETTE_TRIM_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "HAL/FileManager.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RHI.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "StaticMeshResources.h"

#if WITH_EDITOR
	#include "MeshDescription.h"
	#include "StaticMeshAttributes.h"
#endif

namespace ADO_NS
{
	namespace SilhouetteTrimInternal
	{
		struct FExtractedGarmentSurface
		{
			bool bValid = false;
			bool bUsedHardwareRhi = false;
			int32 ActiveLOD = 0;
			bool bMirroredTransform = false;
			TArray<FVector3f> Positions;
			TArray<FVector3f> VertexNormals;
			TArray<uint32> Indices;
			TArray<bool> ValidVertexMask;
			FVector CharUp = FVector::ZAxisVector;
			FVector CharLeft = FVector::XAxisVector;
			FVector CharFwd = FVector::YAxisVector;
			bool bHasSkeletonLandmarks = false;
			double NeckHeightZ = 0.0;
			double PelvisHeightZ = 0.0;
			double KneeHeightZ = 0.0;
		};

		static FIntVector QuantizeCell(const FVector3f& P, float CellSize)
		{
			const float Inv = 1.0f / FMath::Max(CellSize, 1.0e-3f);
			return FIntVector(
				FMath::FloorToInt32(P.X * Inv),
				FMath::FloorToInt32(P.Y * Inv),
				FMath::FloorToInt32(P.Z * Inv));
		}

		static uint64 MakeEdgeKey(int32 A, int32 B)
		{
			const uint32 Lo = static_cast<uint32>(FMath::Min(A, B));
			const uint32 Hi = static_cast<uint32>(FMath::Max(A, B));
			return (static_cast<uint64>(Hi) << 32) | static_cast<uint64>(Lo);
		}

		static TArray<FString> TokenizeBoneName(const FName Name)
		{
			const FString Raw = Name.ToString();
			TArray<FString> Tokens;
			FString Cur;
			for (int32 i = 0; i < Raw.Len(); ++i)
			{
				const TCHAR Ch = Raw[i];
				if (!FChar::IsAlnum(Ch))
				{
					if (!Cur.IsEmpty()) { Tokens.Add(Cur.ToLower()); Cur.Reset(); }
					continue;
				}
				if (!Cur.IsEmpty() &&
					((FChar::IsUpper(Ch) && FChar::IsLower(Raw[i - 1])) ||
					 (FChar::IsDigit(Ch) != FChar::IsDigit(Raw[i - 1]))))
				{
					Tokens.Add(Cur.ToLower());
					Cur.Reset();
				}
				Cur.AppendChar(Ch);
			}
			if (!Cur.IsEmpty()) Tokens.Add(Cur.ToLower());
			return Tokens;
		}

		static bool HasAnyToken(const TArray<FString>& Toks, std::initializer_list<const TCHAR*> Targets)
		{
			for (const FString& T : Toks)
			{
				for (const TCHAR* Target : Targets)
				{
					if (T == Target) return true;
				}
			}
			return false;
		}

		static bool IsHelperBone(const FName Name)
		{
			const TArray<FString> Toks = TokenizeBoneName(Name);
			return HasAnyToken(Toks, { TEXT("twist"), TEXT("corrective"), TEXT("ik"), TEXT("vb"), TEXT("helper"), TEXT("bicep"), TEXT("deltoid"), TEXT("latissimus"), TEXT("fwd"), TEXT("bwd"), TEXT("in"), TEXT("out") });
		}

		static void DeriveAxesFromRefSkeleton(
			const FReferenceSkeleton& RefSkel,
			FVector& OutUp,
			FVector& OutLeft,
			FVector& OutFwd,
			bool& OutHasLandmarks,
			double& OutNeckZ,
			double& OutPelvisZ,
			double& OutKneeZ)
		{
			OutUp = FVector::ZAxisVector;
			OutLeft = FVector::XAxisVector;
			OutFwd = FVector::YAxisVector;
			OutHasLandmarks = false;

			const int32 RawNum = RefSkel.GetRawBoneNum();
			const TArray<FTransform>& LocalPose = RefSkel.GetRefBonePose();
			if (RawNum <= 0 || LocalPose.Num() < RawNum) return;

			TArray<FTransform> CS;
			CS.SetNum(RawNum);
			for (int32 b = 0; b < RawNum; ++b)
			{
				const int32 P = RefSkel.GetRawParentIndex(b);
				CS[b] = (P != INDEX_NONE && P < b) ? (LocalPose[b] * CS[P]) : LocalPose[b];
				CS[b].NormalizeRotation();
			}

			int32 PelvisIdx = INDEX_NONE, HeadOrNeckIdx = INDEX_NONE;
			int32 ThighL = INDEX_NONE, ThighR = INDEX_NONE;
			int32 CalfL = INDEX_NONE, CalfR = INDEX_NONE;
			int32 ArmL = INDEX_NONE, ArmR = INDEX_NONE;
			int32 FootL = INDEX_NONE, BallL = INDEX_NONE;

			for (int32 b = 0; b < RawNum; ++b)
			{
				const FName BName = RefSkel.GetBoneName(b);
				if (IsHelperBone(BName)) continue;
				const TArray<FString> Toks = TokenizeBoneName(BName);
				const bool bIsLeft = HasAnyToken(Toks, { TEXT("l"), TEXT("left") });
				const bool bIsRight = HasAnyToken(Toks, { TEXT("r"), TEXT("right") });

				if (PelvisIdx == INDEX_NONE && HasAnyToken(Toks, { TEXT("pelvis"), TEXT("hips"), TEXT("hip") }))
				{
					PelvisIdx = b;
				}
				if (HasAnyToken(Toks, { TEXT("neck"), TEXT("head") }))
				{
					if (HeadOrNeckIdx == INDEX_NONE || HasAnyToken(Toks, { TEXT("neck") }))
					{
						HeadOrNeckIdx = b;
					}
				}
				if (HasAnyToken(Toks, { TEXT("thigh"), TEXT("upperleg") }))
				{
					if (bIsLeft && ThighL == INDEX_NONE) ThighL = b;
					else if (bIsRight && ThighR == INDEX_NONE) ThighR = b;
				}
				if (HasAnyToken(Toks, { TEXT("calf"), TEXT("shin"), TEXT("lowerleg") }))
				{
					if (bIsLeft && CalfL == INDEX_NONE) CalfL = b;
					else if (bIsRight && CalfR == INDEX_NONE) CalfR = b;
				}
				if (HasAnyToken(Toks, { TEXT("upperarm"), TEXT("shoulder"), TEXT("clavicle") }))
				{
					if (bIsLeft && ArmL == INDEX_NONE) ArmL = b;
					else if (bIsRight && ArmR == INDEX_NONE) ArmR = b;
				}
				if (bIsLeft && FootL == INDEX_NONE && HasAnyToken(Toks, { TEXT("foot"), TEXT("ankle") })) FootL = b;
				if (bIsLeft && BallL == INDEX_NONE && HasAnyToken(Toks, { TEXT("ball"), TEXT("toe") })) BallL = b;
			}

			if (PelvisIdx != INDEX_NONE && HeadOrNeckIdx != INDEX_NONE)
			{
				const FVector UpDir = CS[HeadOrNeckIdx].GetLocation() - CS[PelvisIdx].GetLocation();
				if (UpDir.SizeSquared() > 25.0)
				{
					OutUp = UpDir.GetSafeNormal();
				}
			}

			FVector LeftVec = FVector::ZeroVector;
			if (ThighL != INDEX_NONE && ThighR != INDEX_NONE)
			{
				LeftVec = CS[ThighL].GetLocation() - CS[ThighR].GetLocation();
			}
			else if (ArmL != INDEX_NONE && ArmR != INDEX_NONE)
			{
				LeftVec = CS[ArmL].GetLocation() - CS[ArmR].GetLocation();
			}
			if (!LeftVec.IsNearlyZero())
			{
				LeftVec = LeftVec - OutUp * FVector::DotProduct(LeftVec, OutUp);
				if (LeftVec.Normalize())
				{
					OutLeft = LeftVec;
				}
			}
			if (FMath::Abs(FVector::DotProduct(OutLeft, OutUp)) > 0.9)
			{
				OutLeft = FVector::CrossProduct(OutUp, FVector::YAxisVector).GetSafeNormal();
				if (OutLeft.IsNearlyZero()) OutLeft = FVector::XAxisVector;
			}

			OutFwd = FVector::CrossProduct(OutUp, OutLeft).GetSafeNormal();
			if (FootL != INDEX_NONE && BallL != INDEX_NONE)
			{
				const FVector FootFwd = CS[BallL].GetLocation() - CS[FootL].GetLocation();
				if (FVector::DotProduct(FootFwd, OutFwd) < 0.0)
				{
					OutFwd = -OutFwd;
				}
			}
			else if (OutUp.Z > 0.7 && OutLeft.X > 0.7 && OutFwd.Y < 0.0)
			{
				OutFwd = -OutFwd; // Standard UE +X Left, +Y Front, +Z Up
			}

			if (PelvisIdx != INDEX_NONE && HeadOrNeckIdx != INDEX_NONE)
			{
				OutHasLandmarks = true;
				OutPelvisZ = FVector::DotProduct(CS[PelvisIdx].GetLocation(), OutUp);
				OutNeckZ = FVector::DotProduct(CS[HeadOrNeckIdx].GetLocation(), OutUp);
				if (CalfL != INDEX_NONE && CalfR != INDEX_NONE)
				{
					OutKneeZ = 0.5 * (FVector::DotProduct(CS[CalfL].GetLocation(), OutUp) + FVector::DotProduct(CS[CalfR].GetLocation(), OutUp));
				}
				else
				{
					OutKneeZ = OutPelvisZ - 0.85 * FMath::Abs(OutNeckZ - OutPelvisZ);
				}
			}
		}

		// Reads raw USkinnedMeshComponent::ForcedLodModel bypassing r.ForceLOD CVar (matching ADO_SkinWeightOptics / ADO_SeamDiff).
		static int32 GetRawForcedLodModel(const USkinnedMeshComponent* Comp)
		{
			if (!Comp) return 0;
			PRAGMA_DISABLE_DEPRECATION_WARNINGS
			return Comp->ForcedLodModel;
			PRAGMA_ENABLE_DEPRECATION_WARNINGS
		}

		static FExtractedGarmentSurface ExtractGarmentSurface(UObject* Target, int32 RequestedLod)
		{
			FExtractedGarmentSurface Out;
			if (!IsValid(Target) || Target->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
			{
				return Out;
			}

			// 1. Live UPrimitiveComponent path (USkeletalMeshComponent / USkinnedMeshComponent / UStaticMeshComponent)
			if (UPrimitiveComponent* PrimComp = Cast<UPrimitiveComponent>(Target))
			{
				const FTransform CompToWorld = PrimComp->GetComponentTransform();
				const FMatrix InitCompMat = CompToWorld.ToMatrixWithScale();
				const double InitDet = InitCompMat.Determinant();
				if (!FMath::IsFinite(InitDet) || FMath::Abs(InitDet) <= 1.0e-12)
				{
					return Out;
				}

				// 1a. UStaticMeshComponent / UInstancedStaticMeshComponent: honor RequestedLod directly in Component Space
				if (UStaticMeshComponent* SMComp = Cast<UStaticMeshComponent>(PrimComp))
				{
					UStaticMesh* SM = SMComp->GetStaticMesh();
					if (!SM) return Out;
					if (UInstancedStaticMeshComponent* ISMComp = Cast<UInstancedStaticMeshComponent>(SMComp))
					{
						const int32 NumInst = ISMComp->GetInstanceCount();
						if (NumInst <= 0) return Out;
						FExtractedGarmentSurface BaseSurf = ExtractGarmentSurface(SM, RequestedLod);
						if (!BaseSurf.bValid || BaseSurf.Positions.Num() < 3 || BaseSurf.Indices.Num() < 3) return Out;

						const FMatrix WorldToComp = InitCompMat.Inverse();
						const uint64 NumBaseV = static_cast<uint64>(BaseSurf.Positions.Num());
						const uint64 NumBaseI = static_cast<uint64>(BaseSurf.Indices.Num());
						constexpr uint64 MaxRepVerts = 4000000ull;
						constexpr uint64 MaxRepIdx = 12000000ull;
						const int32 MaxByV = static_cast<int32>(FMath::Min<uint64>(MaxRepVerts / FMath::Max<uint64>(NumBaseV, 1ull), 4096ull));
						const int32 MaxByI = static_cast<int32>(FMath::Min<uint64>(MaxRepIdx / FMath::Max<uint64>(NumBaseI, 1ull), 4096ull));
						const int32 EmitInst = FMath::Clamp(FMath::Min(NumInst, FMath::Min(MaxByV, MaxByI)), 0, 4096);
						if (EmitInst <= 0) return Out;

						Out.ActiveLOD = BaseSurf.ActiveLOD;
						Out.bMirroredTransform = false;
						Out.Positions.Reserve(EmitInst * BaseSurf.Positions.Num());
						Out.VertexNormals.Reserve(EmitInst * BaseSurf.Positions.Num());
						Out.ValidVertexMask.Reserve(EmitInst * BaseSurf.Positions.Num());
						Out.Indices.Reserve(EmitInst * BaseSurf.Indices.Num());
						for (int32 InstIdx = 0; InstIdx < EmitInst; ++InstIdx)
						{
							FTransform InstWorld = FTransform::Identity;
							if (!ISMComp->GetInstanceTransform(InstIdx, InstWorld, /*bWorldSpace=*/true) || InstWorld.ContainsNaN()) continue;
							const FMatrix InstToComp = InstWorld.ToMatrixWithScale() * WorldToComp;
							const double InstDet = InstToComp.Determinant();
							if (!FMath::IsFinite(InstDet) || FMath::Abs(InstDet) <= 1.0e-12) continue;
							const FMatrix InstNormMat = InstToComp.Inverse().GetTransposed();
							const bool bFlipWinding = (InstDet < 0.0);
							const uint32 BaseVOff = static_cast<uint32>(Out.Positions.Num());
							for (int32 v = 0; v < BaseSurf.Positions.Num(); ++v)
							{
								const FVector InstP = InstToComp.TransformPosition(FVector(BaseSurf.Positions[v]));
								Out.Positions.Add(FVector3f(InstP));
								FVector N = InstNormMat.TransformVector(FVector(BaseSurf.VertexNormals[v]));
								Out.VertexNormals.Add(N.Normalize() ? FVector3f(N) : FVector3f::ZeroVector);
								Out.ValidVertexMask.Add(BaseSurf.ValidVertexMask.IsValidIndex(v) ? BaseSurf.ValidVertexMask[v] : true);
							}
							for (int32 t = 0; t + 2 < BaseSurf.Indices.Num(); t += 3)
							{
								const uint32 i0 = BaseVOff + BaseSurf.Indices[t];
								const uint32 i1 = BaseVOff + BaseSurf.Indices[t + (bFlipWinding ? 2 : 1)];
								const uint32 i2 = BaseVOff + BaseSurf.Indices[t + (bFlipWinding ? 1 : 2)];
								Out.Indices.Add(i0); Out.Indices.Add(i1); Out.Indices.Add(i2);
							}
						}
						Out.bValid = (Out.Positions.Num() >= 3 && Out.Indices.Num() >= 3);
						return Out;
					}
					// Honor USplineMeshComponent spline deformation at RequestedLod (matching UE 5.9 SplineMeshComponent.cpp:852-875)
					if (const USplineMeshComponent* SplineComp = Cast<USplineMeshComponent>(SMComp))
					{
						FExtractedGarmentSurface SplineSurf = ExtractGarmentSurface(SM, RequestedLod);
						if (!SplineSurf.bValid || SplineSurf.Positions.Num() < 3 || SplineSurf.Indices.Num() < 3)
						{
							return Out;
						}
						const ESplineMeshAxis::Type FwdAxis = SplineComp->GetForwardAxis();
						FVector3f AxisMask(1.0f, 1.0f, 1.0f);
						USplineMeshComponent::GetAxisValueRef(AxisMask, FwdAxis) = 0.0f;
						for (int32 v = 0; v < SplineSurf.Positions.Num(); ++v)
						{
							if (SplineSurf.Positions[v].ContainsNaN()) continue;
							const float AxisVal = USplineMeshComponent::GetAxisValueRef(SplineSurf.Positions[v], FwdAxis);
							const FTransform SliceXf = SplineComp->CalcSliceTransform(AxisVal);
							const FVector DeformedP = SliceXf.TransformPosition(FVector(SplineSurf.Positions[v] * AxisMask));
							if (!DeformedP.ContainsNaN())
							{
								SplineSurf.Positions[v] = FVector3f(DeformedP);
							}
							// Recompute exact smooth normals from spline-deformed triangles in EnsureVertexNormals()
							if (SplineSurf.VertexNormals.IsValidIndex(v))
							{
								SplineSurf.VertexNormals[v] = FVector3f::ZeroVector;
							}
						}
						return SplineSurf;
					}
					return ExtractGarmentSurface(SM, RequestedLod);
				}

				// 1b. USkinnedMeshComponent: temporarily force RequestedLod (clamped) with ON_SCOPE_EXIT restore
				USkinnedMeshComponent* SkinnedComp = Cast<USkinnedMeshComponent>(PrimComp);
				TWeakObjectPtr<USkinnedMeshComponent> WeakSkinned(SkinnedComp);
				int32 SafeRequestedSkinnedLod = FMath::Max(0, RequestedLod);
				int32 OrigRawForcedLod = 0;
				int32 OrigPredictedLod = 0;
				bool bOrigOverrideMinLod = false;
				int32 OrigMinLodModel = 0;
				bool bTemporarilyForcedLod = false;
				FScopedIntCVarOverrides ScopedSkelForceLod(false);
				if (SkinnedComp)
				{
					if (const USkinnedAsset* Asset = SkinnedComp->GetSkinnedAsset())
					{
						DeriveAxesFromRefSkeleton(
							Asset->GetRefSkeleton(),
							Out.CharUp, Out.CharLeft, Out.CharFwd,
							Out.bHasSkeletonLandmarks, Out.NeckHeightZ, Out.PelvisHeightZ, Out.KneeHeightZ);
					}
					const FSkeletalMeshRenderData* SkelRD = SkinnedComp->GetSkeletalMeshRenderData();
					const int32 NumRenderLods = SkelRD ? SkelRD->LODRenderData.Num() : 0;
					const USkeletalMesh* SkelAsset = Cast<USkeletalMesh>(SkinnedComp->GetSkinnedAsset());
					const int32 NumAssetLods = SkelAsset ? SkelAsset->GetLODNum() : NumRenderLods;
					const int32 MaxSkinnedLod = FMath::Max(FMath::Max(NumRenderLods, NumAssetLods) - 1, 0);
					SafeRequestedSkinnedLod = FMath::Clamp(RequestedLod, 0, MaxSkinnedLod);
					OrigRawForcedLod = GetRawForcedLodModel(SkinnedComp);
					OrigPredictedLod = SkinnedComp->GetPredictedLODLevel();
					bOrigOverrideMinLod = SkinnedComp->bOverrideMinLod;
					OrigMinLodModel = SkinnedComp->MinLodModel;
					const int32 DesiredForcedLod = SafeRequestedSkinnedLod + 1;
					// Clear any global r.SkeletalMeshForceLOD override (UE 5.9 SkinnedMeshComponent.cpp:110,4672: default -1)
					// so SkinnedComp->GetForcedLOD() genuinely honors ForcedLodModel == DesiredForcedLod!
					ScopedSkelForceLod.OverrideIntIfNotEqual(TEXT("r.SkeletalMeshForceLOD"), -1);
					bTemporarilyForcedLod = (OrigRawForcedLod != DesiredForcedLod) || (OrigPredictedLod != SafeRequestedSkinnedLod);
					if (bTemporarilyForcedLod)
					{
						SkinnedComp->bOverrideMinLod = true;
						SkinnedComp->MinLodModel = 0;
						SkinnedComp->SetForcedLOD(DesiredForcedLod);
						SkinnedComp->SetPredictedLODLevel(SafeRequestedSkinnedLod);
						SkinnedComp->UpdateLODStatus();
						if (SkinnedComp->IsRegistered())
						{
							SkinnedComp->RecreateRenderState_Concurrent();
						}
					}
				}
				ON_SCOPE_EXIT
				{
					if (bTemporarilyForcedLod && WeakSkinned.IsValid())
					{
						WeakSkinned->SetForcedLOD(OrigRawForcedLod);
						WeakSkinned->bOverrideMinLod = bOrigOverrideMinLod;
						WeakSkinned->MinLodModel = OrigMinLodModel;
						WeakSkinned->SetPredictedLODLevel(OrigPredictedLod);
						WeakSkinned->UpdateLODStatus();
						if (WeakSkinned->IsRegistered())
						{
							WeakSkinned->RecreateRenderState_Concurrent();
						}
					}
				};

				Out.bMirroredTransform = (InitDet < 0.0);

				FActualGpuMeshReadbackData Readback;
				bool bGotReadback = false;
				TWeakObjectPtr<UPrimitiveComponent> WeakPrim(PrimComp);
				const bool bHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());
				if (bHardwareRhi &&
					SkinnedComp != nullptr &&
					PrimComp->GetWorld() != nullptr &&
					PrimComp->IsRegistered())
				{
					// FCaptureSession::PrepareFrameForComponents + GetOrReadGeometry dispatches FGPUSkinCache
					// before VRAM readback (matching ADO_SkinCache & ADO_SkinWeightOptics).
					// Auto-discover companion Body/Face on the same actor and dispatch them strictly BEFORE
					// WeakPrim so any FSceneViewExtension GPU deformer (e.g., cloth skin-contact) reads fresh Body VRAM!
					USkinnedMeshComponent* CompanionBody = FindCompanionBodySkinnedComponent(PrimComp);
					USkinnedMeshComponent* CompanionFace = IsValid(CompanionBody) ? FindCompanionFaceSkinnedComponent(CompanionBody) : nullptr;
					TWeakObjectPtr<USkinnedMeshComponent> WeakCompBody(CompanionBody);
					TWeakObjectPtr<USkinnedMeshComponent> WeakCompFace(CompanionFace);
					FCaptureSession Session(PrimComp->GetWorld(), 256, /*bInEnableHardwareRhi=*/true);
					TArray<UPrimitiveComponent*> Comps;
					if (IsValid(CompanionBody) && CompanionBody != PrimComp) Comps.Add(CompanionBody);
					if (IsValid(CompanionFace) && CompanionFace != PrimComp && CompanionFace != CompanionBody) Comps.Add(CompanionFace);
					Comps.Add(PrimComp);
					Session.PrepareFrameForComponents(Comps);
					if (WeakCompBody.IsValid() && WeakCompBody.Get() != WeakPrim.Get())
					{
						(void)Session.GetOrReadGeometry(WeakCompBody.Get());
					}
					if (WeakCompFace.IsValid() && WeakCompFace.Get() != WeakPrim.Get() && WeakCompFace.Get() != WeakCompBody.Get())
					{
						(void)Session.GetOrReadGeometry(WeakCompFace.Get());
					}
					if (WeakPrim.IsValid())
					{
						if (const FActualGpuMeshReadbackData* GpuPtr = Session.GetOrReadGeometry(WeakPrim.Get()))
						{
							if (GpuPtr->ActiveLOD == SafeRequestedSkinnedLod &&
								GpuPtr->WorldPositions.Num() >= 3 &&
								GpuPtr->Indices.Num() >= 3)
							{
								Readback = *GpuPtr;
								bGotReadback = true;
							}
						}
					}
				}
				if (!bGotReadback && WeakPrim.IsValid())
				{
					FActualGpuMeshReadbackData CpuReadback;
					if (ExtractActualWorldGeometryForPrimitive(WeakPrim.Get(), CpuReadback) &&
						CpuReadback.WorldPositions.Num() >= 3 &&
						CpuReadback.Indices.Num() >= 3 &&
						(SkinnedComp == nullptr || CpuReadback.ActiveLOD == SafeRequestedSkinnedLod))
					{
						Readback = MoveTemp(CpuReadback);
						bGotReadback = true;
					}
				}
				if (bGotReadback && WeakPrim.IsValid())
				{
					const FTransform LiveCompToWorld = WeakPrim->GetComponentTransform();
					const FMatrix CompToWorldMat = LiveCompToWorld.ToMatrixWithScale();
					const double Det = CompToWorldMat.Determinant();
					if (!FMath::IsFinite(Det) || FMath::Abs(Det) <= 1.0e-12)
					{
						return Out;
					}
					Out.bMirroredTransform = (Det < 0.0);
					const FMatrix WorldToCompMat = CompToWorldMat.Inverse();
					const FMatrix NormalToCompMat = CompToWorldMat.GetTransposed();
					const int32 NumV = Readback.WorldPositions.Num();
					Out.Positions.SetNumUninitialized(NumV);
					Out.VertexNormals.Init(FVector3f::ZeroVector, NumV);
					Out.ValidVertexMask.Init(false, NumV);
					for (int32 v = 0; v < NumV; ++v)
					{
						const FVector LocP = WorldToCompMat.TransformPosition(Readback.WorldPositions[v]);
						Out.Positions[v] = FVector3f(LocP);
						if (Readback.WorldNormals.IsValidIndex(v) && !Readback.WorldNormals[v].ContainsNaN())
						{
							FVector LocN = NormalToCompMat.TransformVector(Readback.WorldNormals[v]);
							if (LocN.Normalize())
							{
								Out.VertexNormals[v] = FVector3f(LocN);
							}
						}
						if (Readback.ValidSectionVertexMask.IsValidIndex(v))
						{
							Out.ValidVertexMask[v] = Readback.ValidSectionVertexMask[v];
						}
					}
					Out.Indices = MoveTemp(Readback.Indices);
					if (Readback.ValidSectionVertexMask.Num() != NumV)
					{
						for (const uint32 Idx : Out.Indices)
						{
							if (Idx < static_cast<uint32>(NumV)) Out.ValidVertexMask[Idx] = true;
						}
					}
					Out.ActiveLOD = Readback.ActiveLOD;
					Out.bUsedHardwareRhi = Readback.bReadFromGpuVram;
					// Upgrade component-space character frame & anatomical landmark heights to live animated pose
					// via DeriveIntrinsicCharacterFrame (handles bowed/leaning animations, Mixamo -Y, and mirrored rigs).
					if (const USkinnedMeshComponent* LiveSk = WeakSkinned.Get(); IsValid(LiveSk))
					{
						const FIntrinsicCharacterFrame LiveFrame = DeriveIntrinsicCharacterFrame(LiveSk, /*bAllowRefPoseFallback=*/true);
						if (LiveFrame.bDerivedFromSkeleton)
						{
							FVector LiveUpCS = WorldToCompMat.TransformVector(LiveFrame.UpAxis).GetSafeNormal();
							FVector LiveLeftCS = WorldToCompMat.TransformVector(LiveFrame.LeftAxis);
							FVector LiveFwdCS = WorldToCompMat.TransformVector(LiveFrame.FwdAxis);
							if (!LiveUpCS.IsNearlyZero())
							{
								LiveLeftCS -= LiveUpCS * FVector::DotProduct(LiveLeftCS, LiveUpCS);
								if (LiveLeftCS.Normalize())
								{
									LiveFwdCS -= LiveUpCS * FVector::DotProduct(LiveFwdCS, LiveUpCS);
									LiveFwdCS -= LiveLeftCS * FVector::DotProduct(LiveFwdCS, LiveLeftCS);
									if (LiveFwdCS.Normalize())
									{
										Out.CharUp = LiveUpCS;
										Out.CharLeft = LiveLeftCS;
										Out.CharFwd = LiveFwdCS;
									}
								}
							}
						}
						FHumanoidSkeletonLandmarks LiveLM;
						ResolveHumanoidSkeletonLandmarks(LiveSk, LiveLM, /*bAllowRefPoseFallback=*/true);
						if (LiveLM.bHasPelvis && (LiveLM.bHasNeck || LiveLM.bHasSpineTop))
						{
							const FVector PelvCS = WorldToCompMat.TransformPosition(LiveLM.PelvisLoc);
							const FVector NeckCS = WorldToCompMat.TransformPosition(LiveLM.bHasNeck ? LiveLM.NeckLoc : LiveLM.SpineTopLoc);
							const double LivePelvZ = FVector::DotProduct(PelvCS, Out.CharUp);
							const double LiveNeckZ = FVector::DotProduct(NeckCS, Out.CharUp);
							if (LiveNeckZ > LivePelvZ + 10.0)
							{
								Out.bHasSkeletonLandmarks = true;
								Out.PelvisHeightZ = LivePelvZ;
								Out.NeckHeightZ = LiveNeckZ;
								FVector CalfLW = FVector::ZeroVector, CalfRW = FVector::ZeroVector;
								const bool bGotCalfL = TryGetValidBoneWorldLocation(LiveSk, TEXT("calf_l"), CalfLW, true) ||
									TryGetValidBoneWorldLocation(LiveSk, TEXT("LeftLeg"), CalfLW, true);
								const bool bGotCalfR = TryGetValidBoneWorldLocation(LiveSk, TEXT("calf_r"), CalfRW, true) ||
									TryGetValidBoneWorldLocation(LiveSk, TEXT("RightLeg"), CalfRW, true);
								if (bGotCalfL && bGotCalfR)
								{
									const double CLZ = FVector::DotProduct(WorldToCompMat.TransformPosition(CalfLW), Out.CharUp);
									const double CRZ = FVector::DotProduct(WorldToCompMat.TransformPosition(CalfRW), Out.CharUp);
									Out.KneeHeightZ = 0.5 * (CLZ + CRZ);
								}
								else
								{
									Out.KneeHeightZ = LivePelvZ - 0.85 * (LiveNeckZ - LivePelvZ);
								}
							}
						}
					}
					Out.bValid = true;
					return Out;
				}
			}

			// 2. Raw USkinnedAsset / USkeletalMesh path
			if (USkinnedAsset* SkinnedAsset = Cast<USkinnedAsset>(Target))
			{
				DeriveAxesFromRefSkeleton(
					SkinnedAsset->GetRefSkeleton(),
					Out.CharUp, Out.CharLeft, Out.CharFwd,
					Out.bHasSkeletonLandmarks, Out.NeckHeightZ, Out.PelvisHeightZ, Out.KneeHeightZ);

				if (const FSkeletalMeshRenderData* RD = SkinnedAsset->GetResourceForRendering(); RD && RD->LODRenderData.Num() > 0)
				{
					const int32 SafeLod = FMath::Clamp(RequestedLod, 0, RD->LODRenderData.Num() - 1);
					const FSkeletalMeshLODRenderData& LodRD = RD->LODRenderData[SafeLod];
					const FPositionVertexBuffer& PosVB = LodRD.StaticVertexBuffers.PositionVertexBuffer;
					const FStaticMeshVertexBuffer& SMVB = LodRD.StaticVertexBuffers.StaticMeshVertexBuffer;
					const uint32 NumVerts = PosVB.GetNumVertices();
					const bool bCanReadPos = (NumVerts >= 3) && (PosVB.GetVertexData() != nullptr) && (!FPlatformProperties::RequiresCookedData() || PosVB.GetAllowCPUAccess());
					const FRawStaticIndexBuffer16or32Interface* IB = IsMultiSizeIndexContainerCPUAccessible(LodRD.MultiSizeIndexContainer)
						? LodRD.MultiSizeIndexContainer.GetIndexBuffer()
						: nullptr;
					if (bCanReadPos && IB && IB->Num() >= 3)
					{
						Out.Positions.SetNumUninitialized(NumVerts);
						Out.VertexNormals.Init(FVector3f::ZeroVector, NumVerts);
						Out.ValidVertexMask.Init(false, NumVerts);
						const bool bCanReadSMVB = IsStaticMeshTangentsCPUAccessible(SMVB, NumVerts);
						for (uint32 v = 0; v < NumVerts; ++v)
						{
							Out.Positions[v] = PosVB.VertexPosition(v);
							if (bCanReadSMVB)
							{
								const FVector4f TZ = SMVB.VertexTangentZ(v);
								const FVector3f N(TZ.X, TZ.Y, TZ.Z);
								if (!N.ContainsNaN() && N.SizeSquared() > 1.0e-6f) Out.VertexNormals[v] = N.GetSafeNormal();
							}
						}
						const uint32 NumIdx = static_cast<uint32>(IB->Num());
						Out.Indices.Reserve(NumIdx);
						for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
						{
							if (Sec.bDisabled || Sec.NumTriangles == 0) continue;
							const uint32 BaseI = Sec.BaseIndex;
							const uint32 CountI = Sec.NumTriangles * 3u;
							if (BaseI + CountI > NumIdx) continue;
							for (uint32 k = 0; k < CountI; k += 3u)
							{
								const uint32 i0 = IB->Get(BaseI + k), i1 = IB->Get(BaseI + k + 1u), i2 = IB->Get(BaseI + k + 2u);
								if (i0 < NumVerts && i1 < NumVerts && i2 < NumVerts)
								{
									Out.Indices.Add(i0); Out.Indices.Add(i1); Out.Indices.Add(i2);
									Out.ValidVertexMask[i0] = true; Out.ValidVertexMask[i1] = true; Out.ValidVertexMask[i2] = true;
								}
							}
						}
						if (Out.Indices.Num() >= 3)
						{
							Out.ActiveLOD = SafeLod;
							Out.bValid = true;
							return Out;
						}
					}
				}
#if WITH_EDITOR
				if (const USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(SkinnedAsset))
				{
					const int32 SafeLod = FMath::Clamp(RequestedLod, 0, FMath::Max(0, SkelMesh->GetLODNum() - 1));
					if (SkelMesh->IsValidLODIndex(SafeLod) && SkelMesh->HasMeshDescription(SafeLod))
					{
						if (const FMeshDescription* MD = SkelMesh->GetMeshDescription(SafeLod); MD && !MD->IsEmpty())
						{
							const int32 MaxVID = MD->Vertices().GetArraySize();
							if (MaxVID >= 3)
							{
								const TVertexAttributesConstRef<FVector3f> VPos = MD->GetVertexPositions();
								const TVertexInstanceAttributesConstRef<FVector3f> INorm = MD->VertexInstanceAttributes().GetAttributesRef<FVector3f>(MeshAttribute::VertexInstance::Normal);
								Out.Positions.Init(FVector3f::ZeroVector, MaxVID);
								Out.VertexNormals.Init(FVector3f::ZeroVector, MaxVID);
								Out.ValidVertexMask.Init(false, MaxVID);
								for (const FVertexID VID : MD->Vertices().GetElementIDs())
								{
									const int32 VIdx = VID.GetValue();
									Out.Positions[VIdx] = VPos[VID];
									if (INorm.IsValid())
									{
										FVector3f NSum = FVector3f::ZeroVector;
										for (const FVertexInstanceID VIID : MD->GetVertexVertexInstanceIDs(VID))
										{
											if (!INorm[VIID].ContainsNaN()) NSum += INorm[VIID];
										}
										if (NSum.Normalize()) Out.VertexNormals[VIdx] = NSum;
									}
								}
								Out.Indices.Reserve(MD->Triangles().Num() * 3);
								for (const FTriangleID TID : MD->Triangles().GetElementIDs())
								{
									const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
									if (TI.Num() < 3) continue;
									const uint32 v0 = static_cast<uint32>(MD->GetVertexInstanceVertex(TI[0]).GetValue());
									const uint32 v1 = static_cast<uint32>(MD->GetVertexInstanceVertex(TI[1]).GetValue());
									const uint32 v2 = static_cast<uint32>(MD->GetVertexInstanceVertex(TI[2]).GetValue());
									if (v0 < static_cast<uint32>(MaxVID) && v1 < static_cast<uint32>(MaxVID) && v2 < static_cast<uint32>(MaxVID))
									{
										Out.Indices.Add(v0); Out.Indices.Add(v1); Out.Indices.Add(v2);
										Out.ValidVertexMask[v0] = true; Out.ValidVertexMask[v1] = true; Out.ValidVertexMask[v2] = true;
									}
								}
								Out.ActiveLOD = SafeLod;
								Out.bValid = (Out.Indices.Num() >= 3);
								return Out;
							}
						}
					}
				}
#endif
			}

			// 3. Raw UStaticMesh path
			if (const UStaticMesh* StaticMesh = Cast<UStaticMesh>(Target))
			{
				if (const FStaticMeshRenderData* RD = StaticMesh->GetRenderData(); RD && RD->LODResources.Num() > 0)
				{
					const int32 SafeLod = FMath::Clamp(RequestedLod, 0, RD->LODResources.Num() - 1);
					const FStaticMeshLODResources& LodRes = RD->LODResources[SafeLod];
					const FPositionVertexBuffer& PosVB = LodRes.VertexBuffers.PositionVertexBuffer;
					const FStaticMeshVertexBuffer& SMVB = LodRes.VertexBuffers.StaticMeshVertexBuffer;
					const uint32 NumVerts = PosVB.GetNumVertices();
					const bool bCanReadPos = (NumVerts >= 3) && (PosVB.GetVertexData() != nullptr) && (!FPlatformProperties::RequiresCookedData() || PosVB.GetAllowCPUAccess());
					const bool bCanReadIdx = (!FPlatformProperties::RequiresCookedData() || LodRes.IndexBuffer.GetAllowCPUAccess());
					const FIndexArrayView IdxView = bCanReadIdx ? LodRes.IndexBuffer.GetArrayView() : FIndexArrayView();
					if (bCanReadPos && bCanReadIdx && IdxView.Num() >= 3)
					{
						Out.Positions.SetNumUninitialized(NumVerts);
						Out.VertexNormals.Init(FVector3f::ZeroVector, NumVerts);
						Out.ValidVertexMask.Init(false, NumVerts);
						const bool bCanReadSMVB = IsStaticMeshTangentsCPUAccessible(SMVB, NumVerts);
						for (uint32 v = 0; v < NumVerts; ++v)
						{
							Out.Positions[v] = PosVB.VertexPosition(v);
							if (bCanReadSMVB)
							{
								const FVector4f TZ = SMVB.VertexTangentZ(v);
								const FVector3f N(TZ.X, TZ.Y, TZ.Z);
								if (!N.ContainsNaN() && N.SizeSquared() > 1.0e-6f) Out.VertexNormals[v] = N.GetSafeNormal();
							}
						}
						Out.Indices.Reserve(IdxView.Num());
						for (int32 i = 0; i + 2 < IdxView.Num(); i += 3)
						{
							const uint32 i0 = IdxView[i], i1 = IdxView[i + 1], i2 = IdxView[i + 2];
							if (i0 < NumVerts && i1 < NumVerts && i2 < NumVerts)
							{
								Out.Indices.Add(i0); Out.Indices.Add(i1); Out.Indices.Add(i2);
								Out.ValidVertexMask[i0] = true; Out.ValidVertexMask[i1] = true; Out.ValidVertexMask[i2] = true;
							}
						}
						Out.ActiveLOD = SafeLod;
						Out.bValid = (Out.Indices.Num() >= 3);
						return Out;
					}
				}
			}

			return Out;
		}

		// Populate geometric vertex normals when authored vertex normals are absent or sparse
		static void EnsureVertexNormals(FExtractedGarmentSurface& Surf)
		{
			const int32 NumV = Surf.Positions.Num();
			int32 Populated = 0;
			for (int32 v = 0; v < NumV; ++v)
			{
				if (Surf.ValidVertexMask[v] && Surf.VertexNormals[v].SizeSquared() > 1.0e-4f) ++Populated;
			}
			if (Populated >= NumV / 4) return;

			TArray<FVector3f> Sums;
			Sums.Init(FVector3f::ZeroVector, NumV);
			for (int32 i = 0; i + 2 < Surf.Indices.Num(); i += 3)
			{
				const uint32 i0 = Surf.Indices[i], i1 = Surf.Indices[i + 1], i2 = Surf.Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumV) || i1 >= static_cast<uint32>(NumV) || i2 >= static_cast<uint32>(NumV)) continue;
				const FVector3f& P0 = Surf.Positions[i0], &P1 = Surf.Positions[i1], &P2 = Surf.Positions[i2];
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
				FVector3f Cross = FVector3f::CrossProduct(P2 - P0, P1 - P0);
				if (Surf.bMirroredTransform) Cross = -Cross;
				if (!Cross.ContainsNaN())
				{
					Sums[i0] += Cross; Sums[i1] += Cross; Sums[i2] += Cross;
				}
			}
			for (int32 v = 0; v < NumV; ++v)
			{
				if (Surf.VertexNormals[v].IsNearlyZero() && Sums[v].Normalize())
				{
					Surf.VertexNormals[v] = Sums[v];
				}
			}
		}

		struct FDoubleWallClassification
		{
			bool bIsDoubleWalled = false;
			TSet<int32> InnerVertSet;
			TArray<int32> WallCanon;
			TMap<int32, FVector3f> CanonPos;
		};

		// Detects double-walled inner lining + builds normal-aware 27-neighbor welded WallCanon
		// (coincident <= 0.05 mm always welds; 0.05..0.45 mm welds only when non-zero normals agree Dot >= 0.80).
		static FDoubleWallClassification ClassifyWallsAndWeld(const FExtractedGarmentSurface& Surf, bool bAllowPartialFacing = true)
		{
			FDoubleWallClassification Res;
			const int32 NumV = Surf.Positions.Num();
			if (NumV < 3) return Res;

			// Compute valid centroid to disambiguate inner vs outer shell when normals are opposite
			FVector3f Centroid = FVector3f::ZeroVector;
			int32 ValidCount = 0;
			for (int32 v = 0; v < NumV; ++v)
			{
				if (!Surf.ValidVertexMask[v]) continue;
				const FVector3f& P = Surf.Positions[v];
				if (P.ContainsNaN() || P.GetAbsMax() >= 1.0e5f) continue;
				Centroid += P;
				++ValidCount;
			}
			if (ValidCount > 0) Centroid /= static_cast<float>(ValidCount);

			// 1. Detect double-wall opposite-normal pairs within 0.12 mm .. 6.0 mm and disambiguate inner vs outer
			//    PER CONNECTED SMOOTH SHELL via Gauss divergence flux (works cleanly on single tubes, double-walled
			//    pants, sleeves, and deep pleats where medial outer walls face back toward the global centerline!).
			constexpr float PairCellCm = 0.65f;
			TMap<FIntVector, TArray<int32>> PairGrid;
			for (int32 v = 0; v < NumV; ++v)
			{
				if (!Surf.ValidVertexMask[v]) continue;
				const FVector3f& P = Surf.Positions[v];
				if (P.ContainsNaN() || P.GetAbsMax() >= 1.0e5f) continue;
				PairGrid.FindOrAdd(QuantizeCell(P, PairCellCm)).Add(v);
			}

			// 1a. Partition smooth connected shells across triangle edges + coincident (<=0.05 mm) same-normal seams
			TArray<int32> ShellParent;
			ShellParent.SetNumUninitialized(NumV);
			for (int32 v = 0; v < NumV; ++v) ShellParent[v] = v;
			auto FindShell = [&](int32 x) -> int32
			{
				while (ShellParent[x] != x)
				{
					ShellParent[x] = ShellParent[ShellParent[x]];
					x = ShellParent[x];
				}
				return x;
			};
			auto UnionShell = [&](int32 a, int32 b)
			{
				const int32 ra = FindShell(a), rb = FindShell(b);
				if (ra != rb) ShellParent[rb] = ra;
			};

			for (int32 i = 0; i + 2 < Surf.Indices.Num(); i += 3)
			{
				const uint32 i0 = Surf.Indices[i], i1 = Surf.Indices[i + 1], i2 = Surf.Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumV) || i1 >= static_cast<uint32>(NumV) || i2 >= static_cast<uint32>(NumV)) continue;
				const int32 Vs[3] = { static_cast<int32>(i0), static_cast<int32>(i1), static_cast<int32>(i2) };
				for (int32 e = 0; e < 3; ++e)
				{
					const int32 va = Vs[e], vb = Vs[(e + 1) % 3];
					const FVector3f& Na = Surf.VertexNormals[va];
					const FVector3f& Nb = Surf.VertexNormals[vb];
					if (!Na.IsNearlyZero() && !Nb.IsNearlyZero() && FVector3f::DotProduct(Na, Nb) > 0.25f)
					{
						UnionShell(va, vb);
					}
				}
			}
			// Merge UV-seam split vertices on the same shell (coincident <= 0.05 mm with agreeing normals)
			constexpr float SeamWeldTolSq = 0.005f * 0.005f;
			for (int32 v = 0; v < NumV; ++v)
			{
				if (!Surf.ValidVertexMask[v]) continue;
				const FVector3f& Pv = Surf.Positions[v];
				const FVector3f& Nv = Surf.VertexNormals[v];
				if (Pv.ContainsNaN() || Nv.IsNearlyZero()) continue;
				const FIntVector C = QuantizeCell(Pv, PairCellCm);
				for (int32 dx = -1; dx <= 1; ++dx)
				{
					for (int32 dy = -1; dy <= 1; ++dy)
					{
						for (int32 dz = -1; dz <= 1; ++dz)
						{
							if (const TArray<int32>* Bucket = PairGrid.Find(C + FIntVector(dx, dy, dz)))
							{
								for (const int32 u : *Bucket)
								{
									if (u <= v) continue;
									if (FVector3f::DistSquared(Pv, Surf.Positions[u]) <= SeamWeldTolSq &&
										!Surf.VertexNormals[u].IsNearlyZero() &&
										FVector3f::DotProduct(Nv, Surf.VertexNormals[u]) > 0.25f)
									{
										UnionShell(v, u);
									}
								}
							}
						}
					}
				}
			}

			// Compute per-shell centroid & Gauss divergence flux Sum(Dot(TriCenter - ShellCentroid, TriAreaNormal))
			TMap<int32, FVector> ShellPosSum;
			TMap<int32, int32> ShellVertCount;
			for (int32 v = 0; v < NumV; ++v)
			{
				if (!Surf.ValidVertexMask[v] || Surf.Positions[v].ContainsNaN()) continue;
				const int32 R = FindShell(v);
				ShellPosSum.FindOrAdd(R) += FVector(Surf.Positions[v]);
				++ShellVertCount.FindOrAdd(R);
			}
			TMap<int32, FVector> ShellCentroid;
			for (const auto& KV : ShellPosSum)
			{
				ShellCentroid.Add(KV.Key, KV.Value / static_cast<double>(FMath::Max(ShellVertCount.FindRef(KV.Key), 1)));
			}
			TMap<int32, double> ShellFlux;
			TMap<int32, double> ShellArea;
			for (int32 i = 0; i + 2 < Surf.Indices.Num(); i += 3)
			{
				const uint32 i0 = Surf.Indices[i], i1 = Surf.Indices[i + 1], i2 = Surf.Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumV) || i1 >= static_cast<uint32>(NumV) || i2 >= static_cast<uint32>(NumV)) continue;
				const int32 R0 = FindShell(static_cast<int32>(i0));
				if (R0 != FindShell(static_cast<int32>(i1)) || R0 != FindShell(static_cast<int32>(i2))) continue;
				const FVector P0(Surf.Positions[i0]), P1(Surf.Positions[i1]), P2(Surf.Positions[i2]);
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
				FVector AreaN = FVector::CrossProduct(P2 - P0, P1 - P0);
				if (Surf.bMirroredTransform) AreaN = -AreaN;
				const FVector TriCenter = (P0 + P1 + P2) / 3.0;
				const FVector* Cent = ShellCentroid.Find(R0);
				if (Cent)
				{
					ShellFlux.FindOrAdd(R0) += FVector::DotProduct(TriCenter - *Cent, AreaN);
					ShellArea.FindOrAdd(R0) += AreaN.Size();
				}
			}

			// 1b. Pair opposite-facing vertices and decide Inner vs Outer by shell flux when shells enclose
			//     non-trivial signed volume (falls back to radial OutwardDir for flat panels like capes/aprons/tabards).
			TMap<int32, int32> CandidateInnerToOuter;
			const FVector3f UpF(Surf.CharUp);
			for (int32 v = 0; v < NumV; ++v)
			{
				if (!Surf.ValidVertexMask[v]) continue;
				const FVector3f& Pv = Surf.Positions[v];
				const FVector3f& Nv = Surf.VertexNormals[v];
				if (Pv.ContainsNaN() || Nv.IsNearlyZero()) continue;
				const int32 ShellV = FindShell(v);
				const double FluxV = ShellFlux.FindRef(ShellV);
				const double AreaV = ShellArea.FindRef(ShellV);
				const FIntVector C = QuantizeCell(Pv, PairCellCm);
				int32 BestPartner = INDEX_NONE;
				float BestD2 = 0.60f * 0.60f;
				for (int32 dx = -1; dx <= 1; ++dx)
				{
					for (int32 dy = -1; dy <= 1; ++dy)
					{
						for (int32 dz = -1; dz <= 1; ++dz)
						{
							if (const TArray<int32>* Bucket = PairGrid.Find(C + FIntVector(dx, dy, dz)))
							{
								for (const int32 u : *Bucket)
								{
									if (u == v) continue;
									const FVector3f& Pu = Surf.Positions[u];
									const FVector3f& Nu = Surf.VertexNormals[u];
									if (Pu.ContainsNaN() || Nu.IsNearlyZero()) continue;
									if (FVector3f::DotProduct(Nv, Nu) > -0.60f) continue; // must be opposite-facing
									const FVector3f Diff = Pu - Pv;
									const float D2 = Diff.SizeSquared();
									if (D2 < 0.012f * 0.012f || D2 >= BestD2) continue;
									const float Along = FVector3f::DotProduct(Diff, -Nv);
									if (Along < 0.012f || Along > 0.60f) continue;

									const int32 ShellU = FindShell(u);
									const double FluxU = ShellFlux.FindRef(ShellU);
									const double AreaU = ShellArea.FindRef(ShellU);
									if (ShellV != ShellU && FMath::Abs(FluxU - FluxV) > 0.25 * (AreaU + AreaV))
									{
										if (FluxV >= FluxU) continue; // Inner shell has strictly lower (negative) divergence flux
									}
									else
									{
										const FVector3f MidPt = 0.5f * (Pv + Pu);
										const FVector3f Out3D = MidPt - Centroid;
										const FVector3f OutHoriz = Out3D - UpF * FVector3f::DotProduct(Out3D, UpF);
										const FVector3f OutwardDir = (OutHoriz.SizeSquared() >= 1.0f) ? OutHoriz.GetSafeNormal() : Out3D.GetSafeNormal();
										if (OutwardDir.IsNearlyZero()) continue;
										if (FVector3f::DotProduct(Nv, OutwardDir) >= FVector3f::DotProduct(Nu, OutwardDir)) continue;
									}
									BestD2 = D2;
									BestPartner = u;
								}
							}
						}
					}
				}
				if (BestPartner != INDEX_NONE)
				{
					CandidateInnerToOuter.Add(v, BestPartner);
				}
			}

			int32 CrossShellPairCount = 0;
			for (const auto& KV : CandidateInnerToOuter)
			{
				if (FindShell(KV.Key) != FindShell(KV.Value))
				{
					++CrossShellPairCount;
				}
			}

			// Verify genuine double-wall shell (>= 12% of valid vertices AND >= 16 vertices) OR authored partial Marvelous Designer
			// double-walled collar/cuff/hem trim facings (>= 24 cross-shell paired opposite-facing inner vertices separated by a >75 deg
			// fold rim and confirmed present on rest-pose asset geometry, preventing live single-walled rolled-in hem curls from being stripped!).
			if (ValidCount > 0 &&
				((CandidateInnerToOuter.Num() >= 16 &&
				  static_cast<float>(CandidateInnerToOuter.Num()) / static_cast<float>(ValidCount) >= 0.12f) ||
				 (bAllowPartialFacing && CrossShellPairCount >= 24)))
			{
				Res.bIsDoubleWalled = true;
				for (const auto& KV : CandidateInnerToOuter)
				{
					Res.InnerVertSet.Add(KV.Key);
				}
				// Propagate InnerVertSet to hard-normal split vertices coincident (<= 0.05 mm) with any inner-wall
				// vertex (e.g., bevel/cap vertices sharing the exact inner-rim position with cap-facing normals).
				constexpr float InnerCoincTolSq = 0.005f * 0.005f;
				TArray<int32> CoincidentInnerExtras;
				for (int32 v = 0; v < NumV; ++v)
				{
					if (!Surf.ValidVertexMask[v] || Res.InnerVertSet.Contains(v)) continue;
					const FVector3f& Pv = Surf.Positions[v];
					if (Pv.ContainsNaN()) continue;
					const FIntVector C = QuantizeCell(Pv, PairCellCm);
					bool bMatchesInner = false;
					for (int32 dx = -1; dx <= 1 && !bMatchesInner; ++dx)
					{
						for (int32 dy = -1; dy <= 1 && !bMatchesInner; ++dy)
						{
							for (int32 dz = -1; dz <= 1 && !bMatchesInner; ++dz)
							{
								if (const TArray<int32>* Bucket = PairGrid.Find(C + FIntVector(dx, dy, dz)))
								{
									for (const int32 u : *Bucket)
									{
										if (Res.InnerVertSet.Contains(u) && FVector3f::DistSquared(Pv, Surf.Positions[u]) <= InnerCoincTolSq)
										{
											bMatchesInner = true;
											break;
										}
									}
								}
							}
						}
					}
					if (bMatchesInner) CoincidentInnerExtras.Add(v);
				}
				for (const int32 ExtraV : CoincidentInnerExtras)
				{
					Res.InnerVertSet.Add(ExtraV);
				}
			}

			// 2. Normal-aware 27-neighbor spatial welding
			Res.WallCanon.Init(INDEX_NONE, NumV);
			constexpr float WeldTolCm = 0.045f;
			constexpr float WeldTolSq = WeldTolCm * WeldTolCm;
			constexpr float CoincidentTolSq = 0.005f * 0.005f;
			TMap<FIntVector, TArray<int32>> WeldGrid;
			TArray<FVector3f> CanonP;
			TArray<FVector3f> CanonN;

			for (int32 v = 0; v < NumV; ++v)
			{
				if (!Surf.ValidVertexMask[v]) continue;
				const FVector3f& P = Surf.Positions[v];
				if (P.ContainsNaN() || P.GetAbsMax() >= 1.0e5f) continue;
				const FVector3f& N = Surf.VertexNormals[v];
				const FIntVector C = QuantizeCell(P, WeldTolCm);
				int32 Found = INDEX_NONE;
				for (int32 dx = -1; dx <= 1 && Found == INDEX_NONE; ++dx)
				{
					for (int32 dy = -1; dy <= 1 && Found == INDEX_NONE; ++dy)
					{
						for (int32 dz = -1; dz <= 1 && Found == INDEX_NONE; ++dz)
						{
							if (const TArray<int32>* Bucket = WeldGrid.Find(C + FIntVector(dx, dy, dz)))
							{
								for (const int32 Cand : *Bucket)
								{
									const float D2 = FVector3f::DistSquared(P, CanonP[Cand]);
									if (D2 > WeldTolSq) continue;
									if (D2 <= CoincidentTolSq)
									{
										Found = Cand;
										break;
									}
									if (!Res.bIsDoubleWalled)
									{
										Found = Cand;
										break;
									}
									const FVector3f& CandN = CanonN[Cand];
									if (!N.IsNearlyZero() && !CandN.IsNearlyZero() && FVector3f::DotProduct(N, CandN) >= 0.80f)
									{
										Found = Cand;
										break;
									}
								}
							}
						}
					}
				}
				if (Found == INDEX_NONE)
				{
					Found = CanonP.Add(P);
					CanonN.Add(N);
					WeldGrid.FindOrAdd(C).Add(Found);
					Res.CanonPos.Add(Found, P);
				}
				Res.WallCanon[v] = Found;
			}

			return Res;
		}

		struct FExtractedRimLoopDetail
		{
			FTrimRimLoopSummary Summary;
			TArray<FVector> OrderedPoints;
			FVector Centroid = FVector::ZeroVector;
		};

		static void ExtractAndClassifyRimLoops(
			const FExtractedGarmentSurface& Surf,
			const FDoubleWallClassification& Wall,
			const FVector& MeshCentroid,
			double MinZ,
			double MaxZ,
			TArray<FExtractedRimLoopDetail>& OutLoops)
		{
			OutLoops.Reset();
			const int32 NumV = Surf.Positions.Num();
			TMap<uint64, int32> RawEdgeIncidence;
			TMap<uint64, TArray<FVector3f, TInlineAllocator<2>>> RawEdgeNormals;
			TSet<uint64> RawInnerTouchingEdges;
			TSet<uint64> RawOuterOnlyEdges;

			TMap<uint64, int32> OuterEdgeIncidence;
			TMap<int32, TArray<FVector3f, TInlineAllocator<4>>> OuterCanonTriNormals;

			for (int32 i = 0; i + 2 < Surf.Indices.Num(); i += 3)
			{
				const uint32 i0 = Surf.Indices[i], i1 = Surf.Indices[i + 1], i2 = Surf.Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumV) || i1 >= static_cast<uint32>(NumV) || i2 >= static_cast<uint32>(NumV)) continue;
				const int32 C0 = Wall.WallCanon[i0], C1 = Wall.WallCanon[i1], C2 = Wall.WallCanon[i2];
				if (C0 == INDEX_NONE || C1 == INDEX_NONE || C2 == INDEX_NONE) continue;
				const FVector3f& P0 = Surf.Positions[i0], &P1 = Surf.Positions[i1], &P2 = Surf.Positions[i2];
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;

				FVector3f Cross = FVector3f::CrossProduct(P2 - P0, P1 - P0);
				if (Surf.bMirroredTransform) Cross = -Cross;
				const FVector3f TriN = Cross.GetSafeNormal();
				const bool bTouchesInner = Wall.bIsDoubleWalled && (
					Wall.InnerVertSet.Contains(static_cast<int32>(i0)) ||
					Wall.InnerVertSet.Contains(static_cast<int32>(i1)) ||
					Wall.InnerVertSet.Contains(static_cast<int32>(i2)));

				const int32 Pairs[3][2] = { { C0, C1 }, { C1, C2 }, { C2, C0 } };
				for (int32 p = 0; p < 3; ++p)
				{
					const int32 A = Pairs[p][0], B = Pairs[p][1];
					if (A == B) continue;
					const uint64 EK = MakeEdgeKey(A, B);
					++RawEdgeIncidence.FindOrAdd(EK);
					if (bTouchesInner) RawInnerTouchingEdges.Add(EK);
					else RawOuterOnlyEdges.Add(EK);
					if (!TriN.IsNearlyZero()) RawEdgeNormals.FindOrAdd(EK).Add(TriN);

					if (!bTouchesInner)
					{
						++OuterEdgeIncidence.FindOrAdd(EK);
					}
				}
				if (!bTouchesInner && !TriN.IsNearlyZero())
				{
					OuterCanonTriNormals.FindOrAdd(C0).Add(TriN);
					OuterCanonTriNormals.FindOrAdd(C1).Add(TriN);
					OuterCanonTriNormals.FindOrAdd(C2).Add(TriN);
				}
			}

			// Collect rim edges: both raw open boundaries (single-wall) AND watertight double-wall bevel/knife-edge fold rims
			TMap<uint64, bool> RimEdgeIsFold; // value = true if WatertightFoldRim, false if OpenBoundary
			for (const auto& EKV : OuterEdgeIncidence)
			{
				if (EKV.Value == 1)
				{
					if (Wall.bIsDoubleWalled && RawEdgeIncidence.FindRef(EKV.Key) >= 2 && RawInnerTouchingEdges.Contains(EKV.Key))
					{
						RimEdgeIsFold.Add(EKV.Key, true);
					}
					else if (RawEdgeIncidence.FindRef(EKV.Key) == 1)
					{
						RimEdgeIsFold.Add(EKV.Key, false);
					}
				}
			}
			if (Wall.bIsDoubleWalled)
			{
				for (const auto& RNKV : RawEdgeNormals)
				{
					if (RimEdgeIsFold.Contains(RNKV.Key) ||
						!RawOuterOnlyEdges.Contains(RNKV.Key) ||
						!RawInnerTouchingEdges.Contains(RNKV.Key) ||
						RawEdgeIncidence.FindRef(RNKV.Key) != 2)
					{
						continue;
					}
					const auto& Ns = RNKV.Value;
					if (Ns.Num() < 2) continue;
					const int32 MaxPair = FMath::Min(Ns.Num(), 16);
					for (int32 a = 0; a < MaxPair; ++a)
					{
						for (int32 b = a + 1; b < MaxPair; ++b)
						{
							if (FVector3f::DotProduct(Ns[a], Ns[b]) <= -0.9063f) // >= 155 deg back-fold
							{
								RimEdgeIsFold.Add(RNKV.Key, true);
								a = MaxPair;
								break;
							}
						}
					}
				}
			}

			// Build rim adjacency and trace connected components + ordered vertex chains
			TMap<int32, TArray<int32>> RimAdj;
			for (const auto& RKV : RimEdgeIsFold)
			{
				const int32 A = static_cast<int32>(RKV.Key & 0xFFFFFFFFull);
				const int32 B = static_cast<int32>(RKV.Key >> 32);
				RimAdj.FindOrAdd(A).AddUnique(B);
				RimAdj.FindOrAdd(B).AddUnique(A);
			}

			TSet<int32> Visited;
			const double SpanZ = FMath::Max(MaxZ - MinZ, 1.0);

			// Derive torso mid-band lateral half-width directly from outer surface geometry (zero magic centimeter caps)
			// so sleeveless Armhole_L/R loops distinguish cleanly from distal long-sleeve Cuff_L/R loops.
			double MidTorsoMaxAbsLat = 12.0;
			{
				TArray<double> MidLatSamples;
				for (int32 v = 0; v < Surf.Positions.Num(); ++v)
				{
					if (!Surf.ValidVertexMask[v]) continue;
					if (Wall.bIsDoubleWalled && Wall.InnerVertSet.Contains(v)) continue;
					const FVector P(Surf.Positions[v]);
					if (P.ContainsNaN()) continue;
					const double NZ = (FVector::DotProduct(P, Surf.CharUp) - MinZ) / SpanZ;
					if (NZ >= 0.35 && NZ <= 0.65)
					{
						MidLatSamples.Add(FMath::Abs(FVector::DotProduct(P - MeshCentroid, Surf.CharLeft)));
					}
				}
				if (MidLatSamples.Num() >= 8)
				{
					MidLatSamples.Sort();
					MidTorsoMaxAbsLat = FMath::Max(MidLatSamples[(MidLatSamples.Num() * 85) / 100], 6.0);
				}
			}

			for (const auto& AdjKV : RimAdj)
			{
				if (Visited.Contains(AdjKV.Key)) continue;
				TArray<int32> CompVerts;
				CompVerts.Add(AdjKV.Key);
				Visited.Add(AdjKV.Key);
				int32 EdgeHalfCount = 0;
				int32 FoldEdgeCount = 0;
				for (int32 qi = 0; qi < CompVerts.Num(); ++qi)
				{
					const int32 Cur = CompVerts[qi];
					if (const TArray<int32>* Nbrs = RimAdj.Find(Cur))
					{
						EdgeHalfCount += Nbrs->Num();
						for (const int32 N : *Nbrs)
						{
							if (RimEdgeIsFold.FindRef(MakeEdgeKey(Cur, N))) ++FoldEdgeCount;
							if (!Visited.Contains(N))
							{
								Visited.Add(N);
								CompVerts.Add(N);
							}
						}
					}
				}

				const int32 CompEdges = EdgeHalfCount / 2;
				if (CompEdges < 4) continue;

				// Trace ordered cycle/chain for geometric width, snag arch, and V-neck bowtie crossover detection
				int32 StartNode = CompVerts[0];
				for (const int32 V : CompVerts)
				{
					if (const TArray<int32>* Nbrs = RimAdj.Find(V); Nbrs && Nbrs->Num() == 1)
					{
						StartNode = V;
						break;
					}
				}
				TArray<int32> OrderedNodes;
				OrderedNodes.Reserve(CompVerts.Num());
				TSet<int32> InOrder;
				int32 Cur = StartNode;
				int32 Prev = INDEX_NONE;
				while (Cur != INDEX_NONE && !InOrder.Contains(Cur))
				{
					OrderedNodes.Add(Cur);
					InOrder.Add(Cur);
					int32 Next = INDEX_NONE;
					if (const TArray<int32>* Nbrs = RimAdj.Find(Cur))
					{
						for (const int32 N : *Nbrs)
						{
							if (N != Prev && !InOrder.Contains(N))
							{
								Next = N;
								break;
							}
						}
					}
					Prev = Cur;
					Cur = Next;
				}

				// Verify the traced path actually closes back onto OrderedNodes[0] so branched/T-junction components
				// never synthesize a phantom chord straight across the opening!
				const TArray<int32>* LastNbrs = (OrderedNodes.Num() >= 3) ? RimAdj.Find(OrderedNodes.Last()) : nullptr;
				const bool bIsClosed = (LastNbrs != nullptr) && LastNbrs->Contains(OrderedNodes[0]);

				FExtractedRimLoopDetail Detail;
				Detail.Summary.EdgeCount = CompEdges;
				Detail.Summary.bIsClosedLoop = bIsClosed;
				// FoldEdgeCount increments once per directed half-edge (2 * NumFoldEdges), so >= CompEdges means >= 50% fold edges.
				Detail.Summary.RimKind = (FoldEdgeCount >= CompEdges) ? TEXT("WatertightFoldRim") : TEXT("OpenBoundary");

				TArray<double> ZVals;
				double MinL = DBL_MAX, MaxL = -DBL_MAX;
				double MinF = DBL_MAX, MaxF = -DBL_MAX;
				double LoopMinZ = DBL_MAX, LoopMaxZ = -DBL_MAX;
				FVector SumPos = FVector::ZeroVector;
				Detail.OrderedPoints.Reserve(OrderedNodes.Num());

				for (const int32 CN : OrderedNodes)
				{
					const FVector3f* PPtr = Wall.CanonPos.Find(CN);
					if (!PPtr || PPtr->ContainsNaN()) continue;
					const FVector P(*PPtr);
					Detail.OrderedPoints.Add(P);
					SumPos += P;
					const FVector Rel = P - MeshCentroid;
					const double Z = FVector::DotProduct(P, Surf.CharUp);
					const double L = FVector::DotProduct(Rel, Surf.CharLeft);
					const double F = FVector::DotProduct(Rel, Surf.CharFwd);
					ZVals.Add(Z);
					MinL = FMath::Min(MinL, L); MaxL = FMath::Max(MaxL, L);
					MinF = FMath::Min(MinF, F); MaxF = FMath::Max(MaxF, F);
					LoopMinZ = FMath::Min(LoopMinZ, Z); LoopMaxZ = FMath::Max(LoopMaxZ, Z);
				}
				if (Detail.OrderedPoints.Num() < 4 || ZVals.Num() < 4) continue;

				Detail.Centroid = SumPos / static_cast<double>(Detail.OrderedPoints.Num());
				ZVals.Sort();
				const double MedianZ = ZVals[ZVals.Num() / 2];
				double SumZ = 0.0;
				for (double Z : ZVals) SumZ += Z;
				const double MeanZ = SumZ / static_cast<double>(ZVals.Num());

				Detail.Summary.MeanHeightZCm = static_cast<float>(MeanZ);
				Detail.Summary.OpeningWidthCm = static_cast<float>(MaxL - MinL);
				Detail.Summary.OpeningDepthCm = static_cast<float>(MaxF - MinF);
				Detail.Summary.HeightSpanCm = static_cast<float>(LoopMaxZ - LoopMinZ);
				const double NormZ = (MeanZ - MinZ) / SpanZ;
				const bool bHasAnatSkel = Surf.bHasSkeletonLandmarks && (Surf.NeckHeightZ > Surf.PelvisHeightZ + 12.0);
				const double AnatTorsoSpan = bHasAnatSkel ? (Surf.NeckHeightZ - Surf.PelvisHeightZ) : 0.0;
				const double AnatTorsoFrac = bHasAnatSkel ? ((MeanZ - Surf.PelvisHeightZ) / AnatTorsoSpan) : NormZ;
				// Localized snag arch = peak upward pull above median loop height (mm), detrended by best-fit stride tilt plane
				// ONLY on lower hem candidates (NormZ <= 0.35 and below waist when skeleton landmarks exist) proportional to sagittal stride elongation (OpeningDepth / OpeningWidth > 1.12)
				// so circular standing skirts catch any upward pull at 100% raw height while wide walking strides don't false-fire on global hem swing tilt!
				const double RawSnagArchCm = FMath::Max(LoopMaxZ - MedianZ, 0.0);
				double EffectiveSnagArchCm = RawSnagArchCm;
				const double DepthToWidth = static_cast<double>(Detail.Summary.OpeningDepthCm) / FMath::Max(static_cast<double>(Detail.Summary.OpeningWidthCm), 4.0);
				const bool bStrideTiltEligible = (NormZ <= 0.35) && (!bHasAnatSkel || AnatTorsoFrac <= 0.15);
				const double StrideTiltAlpha = bStrideTiltEligible ? FMath::SmoothStep(1.12, 1.48, DepthToWidth) : 0.0;
				if (StrideTiltAlpha > 1.0e-4 && Detail.OrderedPoints.Num() >= 6)
				{
					// Least-squares 2-variable linear tilt plane Z_hat = MeanZ + bL*(L - MeanL) + bF*(F - MeanF)
					double MeanL = 0.0, MeanF = 0.0;
					const double InvN = 1.0 / static_cast<double>(Detail.OrderedPoints.Num());
					for (const FVector& Pt : Detail.OrderedPoints)
					{
						const FVector RelP = Pt - MeshCentroid;
						MeanL += FVector::DotProduct(RelP, Surf.CharLeft) * InvN;
						MeanF += FVector::DotProduct(RelP, Surf.CharFwd) * InvN;
					}
					double SLL = 0.0, SFF = 0.0, SLF = 0.0, SLZ = 0.0, SFZ = 0.0;
					for (const FVector& Pt : Detail.OrderedPoints)
					{
						const FVector RelP = Pt - MeshCentroid;
						const double dL = FVector::DotProduct(RelP, Surf.CharLeft) - MeanL;
						const double dF = FVector::DotProduct(RelP, Surf.CharFwd) - MeanF;
						const double dZ = FVector::DotProduct(Pt, Surf.CharUp) - MeanZ;
						SLL += dL * dL;
						SFF += dF * dF;
						SLF += dL * dF;
						SLZ += dL * dZ;
						SFZ += dF * dZ;
					}
					const double Det = SLL * SFF - SLF * SLF;
					if (Det > 1.0e-4)
					{
						const double bL = FMath::Clamp((SFF * SLZ - SLF * SFZ) / Det, -0.65, 0.65);
						const double bF = FMath::Clamp((SLL * SFZ - SLF * SLZ) / Det, -0.65, 0.65);
						TArray<double> ResZ;
						ResZ.Reserve(Detail.OrderedPoints.Num());
						double MaxResZ = -DBL_MAX;
						for (const FVector& Pt : Detail.OrderedPoints)
						{
							const FVector RelP = Pt - MeshCentroid;
							const double dL = FVector::DotProduct(RelP, Surf.CharLeft) - MeanL;
							const double dF = FVector::DotProduct(RelP, Surf.CharFwd) - MeanF;
							const double rZ = (FVector::DotProduct(Pt, Surf.CharUp) - MeanZ) - (bL * dL + bF * dF);
							ResZ.Add(rZ);
							MaxResZ = FMath::Max(MaxResZ, rZ);
						}
						ResZ.Sort();
						const double MedResZ = ResZ[ResZ.Num() / 2];
						const double PlaneDetrendedArchCm = FMath::Max(MaxResZ - MedResZ, 0.0);
						EffectiveSnagArchCm = FMath::Lerp(RawSnagArchCm, PlaneDetrendedArchCm, StrideTiltAlpha);
					}
				}
				Detail.Summary.LocalizedSnagArchMm = static_cast<float>(EffectiveSnagArchCm * 10.0);

				// Count midline X=0 bowtie crossovers on ordered loop edges (for a clean closed neckline loop,
				// a normal collar crosses X=0 exactly twice: once in front and once in back! More than 2 anterior/posterior
				// midline crossings — or sharp 2D self-intersections in Front-Up plane — indicates a pinched V-neck bowtie crossover!)
				int32 FrontMidlineCrossings = 0;
				const int32 NOrd = Detail.OrderedPoints.Num();
				const int32 SegCount = bIsClosed ? NOrd : (NOrd - 1);
				for (int32 s = 0; s < SegCount; ++s)
				{
					const FVector& A = Detail.OrderedPoints[s];
					const FVector& B = Detail.OrderedPoints[(s + 1) % NOrd];
					const double FA = FVector::DotProduct(A - Detail.Centroid, Surf.CharFwd);
					const double FB = FVector::DotProduct(B - Detail.Centroid, Surf.CharFwd);
					if (FA <= 0.0 && FB <= 0.0) continue; // only inspect anterior side for V-neck bowtie crossover
					const double LA = FVector::DotProduct(A - MeshCentroid, Surf.CharLeft);
					const double LB = FVector::DotProduct(B - MeshCentroid, Surf.CharLeft);
					if ((LA < -0.15 && LB > 0.15) || (LA > 0.15 && LB < -0.15))
					{
						++FrontMidlineCrossings;
					}
				}
				// Also check explicit 2D segment-segment self-intersections among non-adjacent anterior rim edges in Left-Up plane.
				// Filter to anterior segments FIRST so high-poly (300..1000+ edge) collars never drop the front V-neck!
				struct FAntSeg2D
				{
					int32 OrigSegIdx;
					FVector2D P0;
					FVector2D P1;
				};
				TArray<FAntSeg2D> AntSegs;
				AntSegs.Reserve(FMath::Min(SegCount, 512));
				for (int32 i = 0; i < SegCount; ++i)
				{
					const FVector& A0 = Detail.OrderedPoints[i];
					const FVector& A1 = Detail.OrderedPoints[(i + 1) % NOrd];
					if (FVector::DotProduct(0.5 * (A0 + A1) - Detail.Centroid, Surf.CharFwd) < -1.0) continue;
					AntSegs.Add({
						i,
						FVector2D(FVector::DotProduct(A0 - MeshCentroid, Surf.CharLeft), FVector::DotProduct(A0, Surf.CharUp)),
						FVector2D(FVector::DotProduct(A1 - MeshCentroid, Surf.CharLeft), FVector::DotProduct(A1, Surf.CharUp))
					});
					if (AntSegs.Num() >= 512) break;
				}
				int32 SelfIntersections = 0;
				auto Cross2D = [](const FVector2D& U, const FVector2D& V) -> double { return U.X * V.Y - U.Y * V.X; };
				for (int32 a = 0; a < AntSegs.Num(); ++a)
				{
					const FVector2D R = AntSegs[a].P1 - AntSegs[a].P0;
					for (int32 b = a + 1; b < AntSegs.Num(); ++b)
					{
						const int32 IdxDiff = FMath::Abs(AntSegs[b].OrigSegIdx - AntSegs[a].OrigSegIdx);
						if (IdxDiff <= 1 || (bIsClosed && IdxDiff == SegCount - 1)) continue;
						const FVector2D S = AntSegs[b].P1 - AntSegs[b].P0;
						const double Den = Cross2D(R, S);
						if (FMath::Abs(Den) < 1.0e-6) continue;
						const double T = Cross2D(AntSegs[b].P0 - AntSegs[a].P0, S) / Den;
						const double U = Cross2D(AntSegs[b].P0 - AntSegs[a].P0, R) / Den;
						if (T > 0.02 && T < 0.98 && U > 0.02 && U < 0.98)
						{
							++SelfIntersections;
						}
					}
				}
				Detail.Summary.MidlineCrossoverCount = FMath::Max(SelfIntersections, FMath::Max(0, FrontMidlineCrossings - 1));

				// Measure sustained hem/rim S-fold / back-roll curl (deg) across outer triangles adjacent to rim vertices.
				// Require genuine vertical/S-fold pitch (or high local dihedral fold) rather than horizontal pleat turns,
				// and take the 3rd-worst (or >= 5% sustained) vertex curl so a single stray bevel triangle cannot false-fire!
				TArray<float> PerVertBackRollDeg;
				PerVertBackRollDeg.Reserve(OrderedNodes.Num());
				for (const int32 CN : OrderedNodes)
				{
					const FVector3f* PPtr = Wall.CanonPos.Find(CN);
					const TArray<FVector3f, TInlineAllocator<4>>* TriNs = OuterCanonTriNormals.Find(CN);
					if (!PPtr || !TriNs || TriNs->Num() == 0) continue;
					FVector RadialOut = FVector(*PPtr) - Detail.Centroid;
					RadialOut = RadialOut - Surf.CharUp * FVector::DotProduct(RadialOut, Surf.CharUp);
					if (!RadialOut.Normalize()) continue;
					float LocalMaxDihedralDeg = 0.0f;
					for (int32 ta = 0; ta < TriNs->Num(); ++ta)
					{
						for (int32 tb = ta + 1; tb < TriNs->Num(); ++tb)
						{
							const float D = FMath::Clamp(FVector3f::DotProduct((*TriNs)[ta], (*TriNs)[tb]), -1.0f, 1.0f);
							LocalMaxDihedralDeg = FMath::Max(LocalMaxDihedralDeg, FMath::RadiansToDegrees(FMath::Acos(D)));
						}
					}
					float VertCurlDeg = 0.0f;
					for (const FVector3f& TN : *TriNs)
					{
						const FVector TND(TN);
						const float DotRad = FMath::Clamp(static_cast<float>(FVector::DotProduct(TND, RadialOut)), -1.0f, 1.0f);
						const float Deg = FMath::RadiansToDegrees(FMath::Acos(DotRad));
						const float VertPitch = FMath::Abs(static_cast<float>(FVector::DotProduct(TND, Surf.CharUp)));
						// Exclude pure horizontal pleat undulations (low vertical pitch AND smooth local dihedral)
						if (VertPitch >= 0.25f || LocalMaxDihedralDeg >= 120.0f)
						{
							VertCurlDeg = FMath::Max(VertCurlDeg, Deg);
						}
					}
					PerVertBackRollDeg.Add(VertCurlDeg);
				}
				float SustainedCurlDeg = 0.0f;
				if (PerVertBackRollDeg.Num() > 0)
				{
					PerVertBackRollDeg.Sort([](float A, float B) { return A > B; });
					const int32 MinSustained = FMath::Clamp(FMath::Max(3, PerVertBackRollDeg.Num() / 20), 1, PerVertBackRollDeg.Num());
					SustainedCurlDeg = PerVertBackRollDeg[MinSustained - 1];
				}
				Detail.Summary.MaxBackRollCurlDeg = SustainedCurlDeg;

				// Role classification by skeleton-anchored height (when available), garment-local NormZ, lateral offset, and vertical-vs-horizontal opening orientation
				const double LatOffset = FVector::DotProduct(Detail.Centroid - MeshCentroid, Surf.CharLeft);
				const bool bIsSleevelessArmholeGeometry =
					(NormZ >= 0.50 && NormZ <= 0.92) &&
					(!bHasAnatSkel || AnatTorsoFrac >= 0.38) &&
					(FMath::Abs(LatOffset) >= MidTorsoMaxAbsLat * 0.45 && FMath::Abs(LatOffset) <= MidTorsoMaxAbsLat * 1.38) &&
					(Detail.Summary.HeightSpanCm >= FMath::Max(Detail.Summary.OpeningWidthCm * 0.60f, 4.0f));
				const bool bCentralOpening = FMath::Abs(LatOffset) < FMath::Max(MidTorsoMaxAbsLat * 0.55, static_cast<double>(Detail.Summary.OpeningWidthCm) * 0.45);
				if (NormZ >= 0.70 && bCentralOpening)
				{
					// Standalone skirts/trousers have their top rim at the waist (AnatTorsoFrac < 0.48) — never misclassify a waistband as a Neckline!
					Detail.Summary.LoopRole = (!bHasAnatSkel || AnatTorsoFrac >= 0.48) ? TEXT("Neckline") : TEXT("Waistband");
				}
				else if (NormZ <= 0.30 && FMath::Abs(LatOffset) < FMath::Max(MidTorsoMaxAbsLat * 0.65, static_cast<double>(Detail.Summary.OpeningWidthCm) * 0.40))
				{
					Detail.Summary.LoopRole = TEXT("Hem");
				}
				else if (bIsSleevelessArmholeGeometry && LatOffset > 0.0)
				{
					Detail.Summary.LoopRole = TEXT("Armhole_L");
				}
				else if (bIsSleevelessArmholeGeometry && LatOffset < 0.0)
				{
					Detail.Summary.LoopRole = TEXT("Armhole_R");
				}
				else if (NormZ >= 0.32 && LatOffset > MidTorsoMaxAbsLat * 0.45)
				{
					Detail.Summary.LoopRole = TEXT("Cuff_L");
				}
				else if (NormZ >= 0.32 && LatOffset < -MidTorsoMaxAbsLat * 0.45)
				{
					Detail.Summary.LoopRole = TEXT("Cuff_R");
				}
				else
				{
					Detail.Summary.LoopRole = TEXT("Opening");
				}

				// 1D rim-polyline discrete-Laplacian sawtooth & V-notch jaggedness (smooth circular arcs of any polycount score 0.0 mm!).
				if (NOrd >= 5)
				{
					TArray<FVector> LapVecs;
					LapVecs.Init(FVector::ZeroVector, NOrd);
					double ChordSum = 0.0;
					int32 ChordCnt = 0;
					int32 LowestAntNeckIdx = INDEX_NONE;
					double LowestAntNeckZ = DBL_MAX;
					if (Detail.Summary.LoopRole == TEXT("Neckline"))
					{
						for (int32 k = 0; k < NOrd; ++k)
						{
							const FVector& PK = Detail.OrderedPoints[k];
							if (FVector::DotProduct(PK - Detail.Centroid, Surf.CharFwd) >= 0.0)
							{
								const double ZK = FVector::DotProduct(PK, Surf.CharUp);
								if (ZK < LowestAntNeckZ) { LowestAntNeckZ = ZK; LowestAntNeckIdx = k; }
							}
						}
					}

					for (int32 k = 0; k < NOrd; ++k)
					{
						if (!bIsClosed && (k == 0 || k == NOrd - 1)) continue;
						const int32 PrevK = (k - 1 + NOrd) % NOrd;
						const int32 NextK = (k + 1) % NOrd;
						const FVector& PPrev = Detail.OrderedPoints[PrevK];
						const FVector& PCur = Detail.OrderedPoints[k];
						const FVector& PNext = Detail.OrderedPoints[NextK];
						const double L0 = FVector::Distance(PCur, PPrev);
						const double L1 = FVector::Distance(PNext, PCur);
						if (L0 > 1.0e-4 && L1 > 1.0e-4)
						{
							ChordSum += 0.5 * (L0 + L1);
							++ChordCnt;
							LapVecs[k] = PCur - 0.5 * (PPrev + PNext);
						}
					}
					const double AvgChordCm = (ChordCnt > 0) ? (ChordSum / static_cast<double>(ChordCnt)) : 1.0;

					for (int32 k = 0; k < NOrd; ++k)
					{
						if (!bIsClosed && (k == 0 || k == NOrd - 1)) continue;
						if (LowestAntNeckIdx != INDEX_NONE)
						{
							const int32 DistToVTip = FMath::Min(FMath::Abs(k - LowestAntNeckIdx), NOrd - FMath::Abs(k - LowestAntNeckIdx));
							if (DistToVTip <= 1) continue; // Exempt intentional lowest anterior V-neck tip
						}
						const FVector& LapCur = LapVecs[k];
						const double LapLenCm = LapCur.Size();
						if (LapLenCm <= FMath::Max(AvgChordCm * 0.22, 0.35)) continue;

						const int32 PrevK = (k - 1 + NOrd) % NOrd;
						const int32 NextK = (k + 1) % NOrd;
						const FVector& LapPrev = LapVecs[PrevK];
						const FVector& LapNext = LapVecs[NextK];
						const bool bAlternatesPrev = (!LapPrev.IsNearlyZero() &&
							FVector::DotProduct(LapCur, LapPrev) < -0.22 * LapLenCm * LapPrev.Size());
						const bool bAlternatesNext = (!LapNext.IsNearlyZero() &&
							FVector::DotProduct(LapCur, LapNext) < -0.22 * LapLenCm * LapNext.Size());

						const FVector E0 = (Detail.OrderedPoints[k] - Detail.OrderedPoints[PrevK]).GetSafeNormal();
						const FVector E1 = (Detail.OrderedPoints[NextK] - Detail.OrderedPoints[k]).GetSafeNormal();
						const bool bSharpVNotch = (!E0.IsNearlyZero() && !E1.IsNearlyZero() && FVector::DotProduct(E0, E1) < 0.15);

						if (bAlternatesPrev || bAlternatesNext || bSharpVNotch)
						{
							const float StepMm = static_cast<float>(LapLenCm * 10.0);
							Detail.Summary.MaxRimSawtoothStepMm = FMath::Max(Detail.Summary.MaxRimSawtoothStepMm, StepMm);
							if (StepMm >= 5.0f)
							{
								++Detail.Summary.SawtoothNotchVertexCount;
							}
						}
					}
				}

				OutLoops.Add(MoveTemp(Detail));
			}

			// Ensure at most one primary Neckline (highest central loop) and one primary Hem (lowest widest central loop)
			int32 BestNeckIdx = INDEX_NONE;
			double BestNeckZ = -DBL_MAX;
			int32 BestHemIdx = INDEX_NONE;
			double BestHemScore = -DBL_MAX;
			for (int32 i = 0; i < OutLoops.Num(); ++i)
			{
				if (OutLoops[i].Summary.LoopRole == TEXT("Neckline"))
				{
					if (OutLoops[i].Summary.MeanHeightZCm > BestNeckZ)
					{
						BestNeckZ = OutLoops[i].Summary.MeanHeightZCm;
						BestNeckIdx = i;
					}
				}
				else if (OutLoops[i].Summary.LoopRole == TEXT("Hem"))
				{
					const double Score = static_cast<double>(OutLoops[i].Summary.OpeningWidthCm) - static_cast<double>(OutLoops[i].Summary.MeanHeightZCm) * 0.25;
					if (Score > BestHemScore)
					{
						BestHemScore = Score;
						BestHemIdx = i;
					}
				}
			}
			for (int32 i = 0; i < OutLoops.Num(); ++i)
			{
				if (OutLoops[i].Summary.LoopRole == TEXT("Neckline") && i != BestNeckIdx)
				{
					OutLoops[i].Summary.LoopRole = TEXT("Opening");
				}
				if (OutLoops[i].Summary.LoopRole == TEXT("Hem") && i != BestHemIdx)
				{
					OutLoops[i].Summary.LoopRole = TEXT("Opening");
				}
			}
		}

		struct FLineSegOverlay3D
		{
			FVector A;
			FVector B;
			FColor Color;
		};

		static void DrawLine2D(TArray<FColor>& Img, int32 W, int32 H, int32 x0, int32 y0, int32 x1, int32 y1, FColor Col)
		{
			const int32 dx = FMath::Abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
			const int32 dy = -FMath::Abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
			int32 err = dx + dy;
			for (int32 step = 0; step < 4096; ++step)
			{
				if (x0 >= 0 && x0 < W && y0 >= 0 && y0 < H)
				{
					Img[y0 * W + x0] = Col;
				}
				if (x0 == x1 && y0 == y1) break;
				const int32 e2 = 2 * err;
				if (e2 >= dy) { err += dy; x0 += sx; }
				if (e2 <= dx) { err += dx; y0 += sy; }
			}
		}

		static void RenderOrthoSilhouettePanel(
			const FExtractedGarmentSurface& Surf,
			const TArray<FLineSegOverlay3D>& Overlays,
			const FBox& Bounds,
			const FVector& CamFwd,
			const FVector& CamRight,
			const FVector& CamUp,
			int32 Res,
			const FString& HeaderText,
			const FString& SubText,
			TArray<FColor>& OutPanel)
		{
			OutPanel.Init(FColor(20, 22, 28, 255), Res * Res);
			TArray<float> ZBuf;
			ZBuf.Init(-FLT_MAX, Res * Res);

			const FVector Center = Bounds.IsValid ? Bounds.GetCenter() : FVector::ZeroVector;
			const FVector Ext = Bounds.IsValid ? Bounds.GetExtent() : FVector(50.0);
			const double HalfW = FMath::Max(
				FMath::Abs(CamRight.X) * Ext.X + FMath::Abs(CamRight.Y) * Ext.Y + FMath::Abs(CamRight.Z) * Ext.Z,
				10.0) * 1.18;
			const double HalfH = FMath::Max(
				FMath::Abs(CamUp.X) * Ext.X + FMath::Abs(CamUp.Y) * Ext.Y + FMath::Abs(CamUp.Z) * Ext.Z,
				10.0) * 1.24;
			const double HalfSpan = FMath::Max(HalfW, HalfH);
			const double InvSpan = 1.0 / (2.0 * HalfSpan);
			const int32 PadTop = 30;
			const int32 DrawH = FMath::Max(Res - PadTop - 8, 16);

			auto ProjectPt = [&](const FVector& P, float& OutX, float& OutY, float& OutZ) -> bool
			{
				if (P.ContainsNaN()) return false;
				const FVector Rel = P - Center;
				const double u = FVector::DotProduct(Rel, CamRight) * InvSpan + 0.5;
				const double v = 0.5 - FVector::DotProduct(Rel, CamUp) * InvSpan;
				OutX = static_cast<float>(u * static_cast<double>(Res - 1));
				OutY = static_cast<float>(static_cast<double>(PadTop) + v * static_cast<double>(DrawH - 1));
				OutZ = static_cast<float>(-FVector::DotProduct(Rel, CamFwd));
				return FMath::IsFinite(OutX) && FMath::IsFinite(OutY) && FMath::IsFinite(OutZ);
			};

			const int32 NumV = Surf.Positions.Num();
			for (int32 i = 0; i + 2 < Surf.Indices.Num(); i += 3)
			{
				const uint32 i0 = Surf.Indices[i], i1 = Surf.Indices[i + 1], i2 = Surf.Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumV) || i1 >= static_cast<uint32>(NumV) || i2 >= static_cast<uint32>(NumV)) continue;
				const FVector P0(Surf.Positions[i0]), P1(Surf.Positions[i1]), P2(Surf.Positions[i2]);
				float x0, y0, z0, x1, y1, z1, x2, y2, z2;
				if (!ProjectPt(P0, x0, y0, z0) || !ProjectPt(P1, x1, y1, z1) || !ProjectPt(P2, x2, y2, z2)) continue;
				const float Area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
				if (FMath::Abs(Area) < 1.0e-3f) continue;

				FVector FN = FVector::CrossProduct(P2 - P0, P1 - P0);
				if (Surf.bMirroredTransform) FN = -FN;
				FN.Normalize();
				const float Shade = FMath::Clamp(0.28f + 0.62f * FMath::Abs(static_cast<float>(FVector::DotProduct(FN, -CamFwd))), 0.18f, 0.95f);
				const uint8 C = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Shade * 188.0f), 30, 225));
				const FColor TriCol(C, static_cast<uint8>(FMath::Min(255, C + 6)), static_cast<uint8>(FMath::Min(255, C + 14)), 255);

				const int32 MinX = FMath::Clamp(FMath::FloorToInt(FMath::Min3(x0, x1, x2)), 0, Res - 1);
				const int32 MaxX = FMath::Clamp(FMath::CeilToInt(FMath::Max3(x0, x1, x2)), 0, Res - 1);
				const int32 MinY = FMath::Clamp(FMath::FloorToInt(FMath::Min3(y0, y1, y2)), PadTop, Res - 1);
				const int32 MaxY = FMath::Clamp(FMath::CeilToInt(FMath::Max3(y0, y1, y2)), PadTop, Res - 1);
				const float InvArea = 1.0f / Area;
				for (int32 py = MinY; py <= MaxY; ++py)
				{
					const float fy = static_cast<float>(py) + 0.5f;
					for (int32 px = MinX; px <= MaxX; ++px)
					{
						const float fx = static_cast<float>(px) + 0.5f;
						const float w0 = ((x1 - fx) * (y2 - fy) - (y1 - fy) * (x2 - fx)) * InvArea;
						const float w1 = ((x2 - fx) * (y0 - fy) - (y2 - fy) * (x0 - fx)) * InvArea;
						const float w2 = 1.0f - w0 - w1;
						if (w0 >= -1.0e-4f && w1 >= -1.0e-4f && w2 >= -1.0e-4f)
						{
							const float z = w0 * z0 + w1 * z1 + w2 * z2;
							const int32 pIdx = py * Res + px;
							if (z > ZBuf[pIdx])
							{
								ZBuf[pIdx] = z;
								OutPanel[pIdx] = TriCol;
							}
						}
					}
				}
			}

			for (const FLineSegOverlay3D& Seg : Overlays)
			{
				float x0, y0, z0, x1, y1, z1;
				if (!ProjectPt(Seg.A, x0, y0, z0) || !ProjectPt(Seg.B, x1, y1, z1)) continue;
				const int32 ix0 = FMath::RoundToInt(x0), iy0 = FMath::RoundToInt(y0);
				const int32 ix1 = FMath::RoundToInt(x1), iy1 = FMath::RoundToInt(y1);
				DrawLine2D(OutPanel, Res, Res, ix0, iy0, ix1, iy1, Seg.Color);
				DrawLine2D(OutPanel, Res, Res, ix0 + 1, iy0, ix1 + 1, iy1, Seg.Color);
			}

			for (int32 y = 0; y < PadTop; ++y)
			{
				for (int32 x = 0; x < Res; ++x) OutPanel[y * Res + x] = FColor(14, 16, 22, 255);
			}
			DrawBitmapText(OutPanel, Res, Res, HeaderText, 6, 4, FColor(240, 244, 252, 255), 1);
			if (!SubText.IsEmpty())
			{
				DrawBitmapText(OutPanel, Res, Res, SubText, 6, 16, FColor(175, 195, 220, 255), 1);
			}
		}

		static void RenderProfileCurvesPanel(
			const TArray<FSilhouetteBandSample>& Bands,
			int32 Res,
			const FString& HeaderText,
			const FString& SubText,
			TArray<FColor>& OutPanel)
		{
			OutPanel.Init(FColor(18, 20, 26, 255), Res * Res);
			const int32 PadTop = 32;
			const int32 Pad = 18;
			const int32 PlotW = FMath::Max(Res - 2 * Pad, 32);
			const int32 PlotH = FMath::Max(Res - PadTop - Pad, 32);
			const int32 MidX = Pad + PlotW / 2;

			// Center axis line
			DrawLine2D(OutPanel, Res, Res, MidX, PadTop, MidX, PadTop + PlotH, FColor(55, 62, 76, 255));

			float MaxExt = 15.0f;
			for (const FSilhouetteBandSample& B : Bands)
			{
				MaxExt = FMath::Max(MaxExt, FMath::Max(FMath::Abs(B.LeftExtentCm), FMath::Abs(B.RightExtentCm)));
				MaxExt = FMath::Max(MaxExt, FMath::Max(FMath::Abs(B.FrontExtentCm), FMath::Abs(B.BackExtentCm)));
			}
			const float InvScale = (0.45f * static_cast<float>(PlotW)) / FMath::Max(MaxExt, 1.0f);

			auto PlotCurve = [&](TFunctionRef<float(const FSilhouetteBandSample&)> ValFn, float Sign, FColor Col)
			{
				for (int32 i = 0; i + 1 < Bands.Num(); ++i)
				{
					const int32 x0 = MidX + FMath::RoundToInt(Sign * ValFn(Bands[i]) * InvScale);
					const int32 y0 = PadTop + PlotH - FMath::RoundToInt(Bands[i].NormalizedHeight * static_cast<float>(PlotH));
					const int32 x1 = MidX + FMath::RoundToInt(Sign * ValFn(Bands[i + 1]) * InvScale);
					const int32 y1 = PadTop + PlotH - FMath::RoundToInt(Bands[i + 1].NormalizedHeight * static_cast<float>(PlotH));
					DrawLine2D(OutPanel, Res, Res, x0, y0, x1, y1, Col);
				}
			};

			if (Bands.Num() >= 2)
			{
				PlotCurve([](const FSilhouetteBandSample& B) { return B.LeftExtentCm; }, -1.0f, FColor(70, 220, 140, 255));  // Left (green)
				PlotCurve([](const FSilhouetteBandSample& B) { return B.RightExtentCm; }, 1.0f, FColor(70, 220, 140, 255)); // Right (green)
				PlotCurve([](const FSilhouetteBandSample& B) { return B.FrontExtentCm; }, 1.0f, FColor(70, 185, 255, 255)); // Front (cyan)
				PlotCurve([](const FSilhouetteBandSample& B) { return B.BackExtentCm; }, -1.0f, FColor(255, 165, 65, 255)); // Back (amber)
			}

			for (int32 y = 0; y < PadTop; ++y)
			{
				for (int32 x = 0; x < Res; ++x) OutPanel[y * Res + x] = FColor(14, 16, 22, 255);
			}
			DrawBitmapText(OutPanel, Res, Res, HeaderText, 6, 4, FColor(240, 244, 252, 255), 1);
			if (!SubText.IsEmpty())
			{
				DrawBitmapText(OutPanel, Res, Res, SubText, 6, 16, FColor(175, 195, 220, 255), 1);
			}
		}
	} // namespace SilhouetteTrimInternal

	FSilhouetteAndTrimReport AuditSilhouetteAndTrimFidelity(
		UObject* TargetMeshOrComponent,
		UObject* OptionalReferenceUnalteredMeshOrComponent,
		const FSilhouetteAndTrimConfig& Config)
	{
		using namespace SilhouetteTrimInternal;

		FSilhouetteAndTrimReport Report;
		auto FailClosed = [&Report](const TCHAR* Code, const FString& Msg) -> FSilhouetteAndTrimReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — SilhouetteTrimOptics] FAIL (%s): %s"), Code, *Msg);
			return Report;
		};

		if (!IsValid(TargetMeshOrComponent) ||
			TargetMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
		{
			return FailClosed(TEXT("SILHOUETTE_INVALID_TARGET"), TEXT("TargetMeshOrComponent is null, pending kill, or a CDO/archetype."));
		}
		Report.TargetName = TargetMeshOrComponent->GetName();

		FExtractedGarmentSurface Surf = ExtractGarmentSurface(TargetMeshOrComponent, FMath::Max(0, Config.ActiveLOD));
		if (!Surf.bValid || Surf.Indices.Num() < 3)
		{
			return FailClosed(TEXT("SILHOUETTE_UNREADABLE_MESH"), FString::Printf(TEXT("Could not read valid mesh triangles from %s."), *Report.TargetName));
		}
		EnsureVertexNormals(Surf);
		Report.EvaluatedLod = Surf.ActiveLOD;
		Report.bUsedHardwareRhi = Surf.bUsedHardwareRhi;

		bool bAllowPartialFacingOnTarget = true;
		if (const USkinnedMeshComponent* LiveSkinnedComp = Cast<USkinnedMeshComponent>(TargetMeshOrComponent))
		{
			if (USkinnedAsset* RestAsset = const_cast<USkinnedAsset*>(LiveSkinnedComp->GetSkinnedAsset()); IsValid(RestAsset))
			{
				FExtractedGarmentSurface RestSurf = ExtractGarmentSurface(RestAsset, Surf.ActiveLOD);
				if (RestSurf.bValid && RestSurf.Indices.Num() >= 3)
				{
					EnsureVertexNormals(RestSurf);
					const FDoubleWallClassification RestWall = ClassifyWallsAndWeld(RestSurf, /*bAllowPartialFacing=*/true);
					bAllowPartialFacingOnTarget = RestWall.bIsDoubleWalled && (RestWall.InnerVertSet.Num() >= 16);
				}
			}
		}

		const FDoubleWallClassification Wall = ClassifyWallsAndWeld(Surf, bAllowPartialFacingOnTarget);
		Report.bIsDoubleWalledMesh = Wall.bIsDoubleWalled;

		// 1. Collect outer-shell vertices & establish vertical span + lateral/sagittal center
		TArray<FVector> OuterPts;
		OuterPts.Reserve(Surf.Positions.Num());
		FBox OuterBounds(ForceInit);
		FVector SumOuter = FVector::ZeroVector;
		double MinZ = DBL_MAX, MaxZ = -DBL_MAX;
		for (int32 v = 0; v < Surf.Positions.Num(); ++v)
		{
			if (!Surf.ValidVertexMask[v]) continue;
			if (Wall.bIsDoubleWalled && Wall.InnerVertSet.Contains(v)) continue;
			const FVector3f& Pf = Surf.Positions[v];
			if (Pf.ContainsNaN() || Pf.GetAbsMax() >= 1.0e5f) continue;
			const FVector P(Pf);
			OuterPts.Add(P);
			OuterBounds += P;
			SumOuter += P;
			const double Z = FVector::DotProduct(P, Surf.CharUp);
			MinZ = FMath::Min(MinZ, Z);
			MaxZ = FMath::Max(MaxZ, Z);
		}
		Report.OuterVertexCount = OuterPts.Num();
		if (OuterPts.Num() < 12 || (MaxZ - MinZ) < 2.0)
		{
			return FailClosed(TEXT("SILHOUETTE_UNREADABLE_MESH"), FString::Printf(TEXT("Too few valid outer vertices (%d) or collapsed height span on %s."), OuterPts.Num(), *Report.TargetName));
		}
		const FVector MeshCentroid = SumOuter / static_cast<double>(OuterPts.Num());
		const double SpanZ = MaxZ - MinZ;

		// 1b. Pre-extract opening/trim/hem rim loops so sloped walking hem termination bands are known during profile shelf analysis
		TArray<FExtractedRimLoopDetail> RimDetails;
		ExtractAndClassifyRimLoops(Surf, Wall, MeshCentroid, MinZ, MaxZ, RimDetails);
		Report.DetectedRimLoopCount = RimDetails.Num();

		double DetectedHemBandCeilingZ = -DBL_MAX;
		for (const FExtractedRimLoopDetail& RD : RimDetails)
		{
			if (RD.Summary.LoopRole == TEXT("Hem") && RD.OrderedPoints.Num() >= 4)
			{
				double HMaxZ = -DBL_MAX;
				for (const FVector& HPt : RD.OrderedPoints)
				{
					HMaxZ = FMath::Max(HMaxZ, FVector::DotProduct(HPt, Surf.CharUp));
				}
				if ((HMaxZ - MinZ) <= SpanZ * 0.28)
				{
					DetectedHemBandCeilingZ = HMaxZ;
				}
				break;
			}
		}

		// 2. Build vertical silhouette profile bands via exact triangle-edge vs Z-plane cross-section slicing
		//    (adaptive ~2.5 cm slices, 10..64 bands; isolates central torso/skirt contour from disconnected hanging
		//    sleeve tubes so wrist-cuff termination never false-fires a 200 mm SILHOUETTE_SLOPE_REVERSAL_SHELF!).
		const int32 NumBands = FMath::Clamp(FMath::RoundToInt(SpanZ / 2.5), 10, 64);
		const double BandH = SpanZ / static_cast<double>(NumBands);

		struct FSliceSeg2D
		{
			FVector2D A;
			FVector2D B;
		};
		TArray<TArray<FSliceSeg2D>> BandSegs;
		BandSegs.SetNum(NumBands);

		auto ProjectToBand2D = [&](const FVector& Hit) -> FVector2D
		{
			const FVector Rel = Hit - MeshCentroid;
			return FVector2D(FVector::DotProduct(Rel, Surf.CharLeft), FVector::DotProduct(Rel, Surf.CharFwd));
		};

		const int32 NumVerts = Surf.Positions.Num();
		for (int32 i = 0; i + 2 < Surf.Indices.Num(); i += 3)
		{
			const uint32 i0 = Surf.Indices[i], i1 = Surf.Indices[i + 1], i2 = Surf.Indices[i + 2];
			if (i0 >= static_cast<uint32>(NumVerts) || i1 >= static_cast<uint32>(NumVerts) || i2 >= static_cast<uint32>(NumVerts)) continue;
			if (!Surf.ValidVertexMask[i0] || !Surf.ValidVertexMask[i1] || !Surf.ValidVertexMask[i2]) continue;
			if (Wall.bIsDoubleWalled && (
				Wall.InnerVertSet.Contains(static_cast<int32>(i0)) ||
				Wall.InnerVertSet.Contains(static_cast<int32>(i1)) ||
				Wall.InnerVertSet.Contains(static_cast<int32>(i2))))
			{
				continue;
			}
			const FVector P0(Surf.Positions[i0]), P1(Surf.Positions[i1]), P2(Surf.Positions[i2]);
			if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
			const double Z0 = FVector::DotProduct(P0, Surf.CharUp);
			const double Z1 = FVector::DotProduct(P1, Surf.CharUp);
			const double Z2 = FVector::DotProduct(P2, Surf.CharUp);
			const double TriMinZ = FMath::Min3(Z0, Z1, Z2);
			const double TriMaxZ = FMath::Max3(Z0, Z1, Z2);

			const int32 BLo = FMath::Clamp(FMath::FloorToInt((TriMinZ - MinZ) / BandH - 0.5), 0, NumBands - 1);
			const int32 BHi = FMath::Clamp(FMath::CeilToInt((TriMaxZ - MinZ) / BandH - 0.5), 0, NumBands - 1);

			const FVector Pts[3] = { P0, P1, P2 };
			const double Zs[3] = { Z0, Z1, Z2 };
			for (int32 b = BLo; b <= BHi; ++b)
			{
				const double ZSlice = MinZ + (static_cast<double>(b) + 0.5) * BandH;
				if (ZSlice < TriMinZ - 1.0e-5 || ZSlice > TriMaxZ + 1.0e-5) continue;
				TArray<FVector2D, TInlineAllocator<4>> SliceHits;
				for (int32 e = 0; e < 3; ++e)
				{
					const int32 ne = (e + 1) % 3;
					const double za = Zs[e], zb = Zs[ne];
					if ((za <= ZSlice && zb >= ZSlice) || (zb <= ZSlice && za >= ZSlice))
					{
						const double Den = zb - za;
						if (FMath::Abs(Den) <= 1.0e-6)
						{
							SliceHits.Add(ProjectToBand2D(Pts[e]));
							SliceHits.Add(ProjectToBand2D(Pts[ne]));
						}
						else
						{
							const double T = FMath::Clamp((ZSlice - za) / Den, 0.0, 1.0);
							SliceHits.Add(ProjectToBand2D(FMath::Lerp(Pts[e], Pts[ne], T)));
						}
					}
				}
				if (SliceHits.Num() >= 2)
				{
					for (int32 sh = 0; sh + 1 < SliceHits.Num(); ++sh)
					{
						BandSegs[b].Add({ SliceHits[sh], SliceHits[sh + 1] });
					}
				}
				else if (SliceHits.Num() == 1)
				{
					BandSegs[b].Add({ SliceHits[0], SliceHits[0] });
				}
			}
		}

		TArray<double> MaxLat, MinLat, MaxFwd, MinFwd;
		TArray<bool> bHasBandHit;
		MaxLat.Init(-DBL_MAX, NumBands);
		MinLat.Init(DBL_MAX, NumBands);
		MaxFwd.Init(-DBL_MAX, NumBands);
		MinFwd.Init(DBL_MAX, NumBands);
		bHasBandHit.Init(false, NumBands);

		constexpr double SliceWeldTolCm = 1.60;
		constexpr double SliceWeldTolSq = SliceWeldTolCm * SliceWeldTolCm;
		for (int32 b = 0; b < NumBands; ++b)
		{
			const TArray<FSliceSeg2D>& Segs = BandSegs[b];
			if (Segs.Num() == 0) continue;
			const double NormH = (static_cast<double>(b) + 0.5) / static_cast<double>(NumBands);

			// Group 2D slice segments into connected 2D contours via spatial grid + union-find
			const int32 NumPts = Segs.Num() * 2;
			TArray<FVector2D> Pts2D;
			Pts2D.SetNumUninitialized(NumPts);
			TArray<int32> Parent;
			Parent.SetNumUninitialized(NumPts);
			for (int32 s = 0; s < Segs.Num(); ++s)
			{
				Pts2D[s * 2] = Segs[s].A;
				Pts2D[s * 2 + 1] = Segs[s].B;
				Parent[s * 2] = s * 2;
				Parent[s * 2 + 1] = s * 2; // segment connects A <-> B
			}
			auto FindComp = [&](int32 x) -> int32
			{
				while (Parent[x] != x) { Parent[x] = Parent[Parent[x]]; x = Parent[x]; }
				return x;
			};
			auto UnionComp = [&](int32 a, int32 bIdx)
			{
				const int32 ra = FindComp(a), rb = FindComp(bIdx);
				if (ra != rb) Parent[rb] = ra;
			};

			TMap<FIntPoint, TArray<int32>> Grid2D;
			for (int32 p = 0; p < NumPts; ++p)
			{
				const FVector2D& Pt = Pts2D[p];
				if (!FMath::IsFinite(Pt.X) || !FMath::IsFinite(Pt.Y)) continue;
				const FIntPoint Cell(FMath::FloorToInt(Pt.X / SliceWeldTolCm), FMath::FloorToInt(Pt.Y / SliceWeldTolCm));
				for (int32 dx = -1; dx <= 1; ++dx)
				{
					for (int32 dy = -1; dy <= 1; ++dy)
					{
						if (const TArray<int32>* Bucket = Grid2D.Find(Cell + FIntPoint(dx, dy)))
						{
							for (const int32 Other : *Bucket)
							{
								if (FVector2D::DistSquared(Pt, Pts2D[Other]) <= SliceWeldTolSq)
								{
									UnionComp(p, Other);
								}
							}
						}
					}
				}
				Grid2D.FindOrAdd(Cell).Add(p);
			}

			struct FSliceCompBounds
			{
				double MinL = DBL_MAX, MaxL = -DBL_MAX;
				double MinF = DBL_MAX, MaxF = -DBL_MAX;
				int32 PtCount = 0;
			};
			TMap<int32, FSliceCompBounds> CompMap;
			for (int32 p = 0; p < NumPts; ++p)
			{
				const FVector2D& Pt = Pts2D[p];
				if (!FMath::IsFinite(Pt.X) || !FMath::IsFinite(Pt.Y)) continue;
				FSliceCompBounds& CB = CompMap.FindOrAdd(FindComp(p));
				CB.MinL = FMath::Min(CB.MinL, Pt.X);
				CB.MaxL = FMath::Max(CB.MaxL, Pt.X);
				CB.MinF = FMath::Min(CB.MinF, Pt.Y);
				CB.MaxF = FMath::Max(CB.MaxF, Pt.Y);
				++CB.PtCount;
			}

			// Identify if a midline-straddling central torso/skirt tube exists alongside detached flanking arm/sleeve loops
			int32 CentralRoot = INDEX_NONE;
			double BestCentralSpan = 0.0;
			if (NormH >= 0.22 && CompMap.Num() >= 2)
			{
				for (const auto& CKV : CompMap)
				{
					const FSliceCompBounds& CB = CKV.Value;
					if (CB.PtCount < 6) continue;
					// Must straddle character midline (exclude bifurcated trouser legs where each leg stays on one side of X=0!)
					if (CB.MinL < -2.0 && CB.MaxL > 2.0)
					{
						const double Span = (CB.MaxL - CB.MinL) + (CB.MaxF - CB.MinF);
						if (Span > BestCentralSpan)
						{
							BestCentralSpan = Span;
							CentralRoot = CKV.Key;
						}
					}
				}
			}

			TSet<int32> ExcludedDetachedSleeveRoots;
			if (CentralRoot != INDEX_NONE)
			{
				const FSliceCompBounds& CentB = CompMap.FindChecked(CentralRoot);
				const double CentWidth = CentB.MaxL - CentB.MinL;
				for (const auto& CKV : CompMap)
				{
					if (CKV.Key == CentralRoot) continue;
					const FSliceCompBounds& CB = CKV.Value;
					const double SubWidth = CB.MaxL - CB.MinL;
					// Detached lateral sleeve/cuff loop sitting outside the central torso/skirt column
					if (SubWidth < CentWidth * 0.60 &&
						(CB.MinL >= CentB.MaxL - 2.5 || CB.MaxL <= CentB.MinL + 2.5))
					{
						ExcludedDetachedSleeveRoots.Add(CKV.Key);
					}
				}
				if (ExcludedDetachedSleeveRoots.Num() > 0)
				{
					++Report.DetachedLimbContourExcludedBandCount;
				}
			}

			for (const auto& CKV : CompMap)
			{
				if (ExcludedDetachedSleeveRoots.Contains(CKV.Key)) continue;
				const FSliceCompBounds& CB = CKV.Value;
				if (CB.PtCount == 0) continue;
				MaxLat[b] = FMath::Max(MaxLat[b], CB.MaxL);
				MinLat[b] = FMath::Min(MinLat[b], CB.MinL);
				MaxFwd[b] = FMath::Max(MaxFwd[b], CB.MaxF);
				MinFwd[b] = FMath::Min(MinFwd[b], CB.MinF);
				bHasBandHit[b] = true;
			}
		}

		TArray<FSilhouetteBandSample> Bands;
		Bands.Reserve(NumBands);
		for (int32 b = 0; b < NumBands; ++b)
		{
			if (!bHasBandHit[b]) continue;
			FSilhouetteBandSample S;
			S.HeightZCm = static_cast<float>(MinZ + (static_cast<double>(b) + 0.5) * BandH);
			S.NormalizedHeight = static_cast<float>((static_cast<double>(b) + 0.5) / static_cast<double>(NumBands));
			S.LeftExtentCm = static_cast<float>(MaxLat[b]);
			S.RightExtentCm = static_cast<float>(-MinLat[b]);
			S.FrontExtentCm = static_cast<float>(MaxFwd[b]);
			S.BackExtentCm = static_cast<float>(-MinFwd[b]);
			S.BilateralExtentDiffMm = FMath::Abs(S.LeftExtentCm - S.RightExtentCm) * 10.0f;
			Bands.Add(S);
		}
		Report.EvaluatedBandCount = Bands.Num();
		Report.ProfileBands = Bands;

		// 3. Evaluate slope-reversal shelves & sustained high-frequency vertical ripple oscillations across all 4 profiles
		const float SafeShelfLimitMm = FMath::Max(Config.MaxAllowedShelfStepMm, 2.0f);
		const float SafeRippleAmpMm = FMath::Max(Config.MinRippleAmplitudeMm, 1.5f);
		const int32 SafeMinRippleAlts = FMath::Max(Config.MinRippleAlternations, 2);

		TArray<FLineSegOverlay3D> FrontOverlays;
		TArray<FLineSegOverlay3D> SideOverlays;

		const bool bHasBandSkel = Surf.bHasSkeletonLandmarks && (Surf.NeckHeightZ > Surf.PelvisHeightZ + 12.0);
		const double SkelShoulderCapZ = bHasBandSkel
			? (Surf.PelvisHeightZ + 0.68 * (Surf.NeckHeightZ - Surf.PelvisHeightZ))
			: DBL_MAX;
		auto IsUpperShoulderCapBand = [&](const FSilhouetteBandSample& B, float FallbackNormThreshold = 0.78f) -> bool
		{
			return bHasBandSkel
				? (static_cast<double>(B.HeightZCm) > SkelShoulderCapZ)
				: (B.NormalizedHeight > FallbackNormThreshold);
		};

		auto AnalyzeProfile = [&](
			const TCHAR* ProfileName,
			TFunctionRef<float(const FSilhouetteBandSample&)> GetValCm,
			const FVector& AxisDir,
			TArray<FLineSegOverlay3D>& OverlayOut)
		{
			if (Bands.Num() < 5) return;

			// Overlay profile polyline on Front/Side orthographic panels
			for (int32 i = 0; i + 1 < Bands.Num(); ++i)
			{
				const FVector PA = MeshCentroid + Surf.CharUp * (static_cast<double>(Bands[i].HeightZCm) - FVector::DotProduct(MeshCentroid, Surf.CharUp)) + AxisDir * static_cast<double>(GetValCm(Bands[i]));
				const FVector PB = MeshCentroid + Surf.CharUp * (static_cast<double>(Bands[i + 1].HeightZCm) - FVector::DotProduct(MeshCentroid, Surf.CharUp)) + AxisDir * static_cast<double>(GetValCm(Bands[i + 1]));
				OverlayOut.Add({ PA, PB, FColor(75, 225, 130, 255) });
			}

			// 3a. Abrupt horizontal shelf / slope-reversal ledge check (exclude outermost top/bottom 1 band where collars/hems end,
			//     and ignore upper shoulder cap on Left/Right profiles where arm/sleeve roots naturally jut out!)
			const bool bIsLateralProfile = (FCString::Strcmp(ProfileName, TEXT("Left")) == 0 || FCString::Strcmp(ProfileName, TEXT("Right")) == 0);
			const int32 StartB = 1;
			const int32 EndB = Bands.Num() - 1;
			for (int32 i = StartB; i < EndB; ++i)
			{
				if (bIsLateralProfile && IsUpperShoulderCapBand(Bands[i], 0.78f)) continue;
				// Exclude bands intersecting an angled/sloped bottom hem opening transition (e.g. walking stride hem kick)
				if (DetectedHemBandCeilingZ > -DBL_MAX * 0.5 &&
					static_cast<double>(Bands[i - 1].HeightZCm) <= DetectedHemBandCeilingZ + BandH * 0.75)
				{
					continue;
				}
				const float VPrev = GetValCm(Bands[i - 1]);
				const float VCur = GetValCm(Bands[i]);
				const float VNext = GetValCm(Bands[i + 1]);
				const float dPrev = VCur - VPrev;
				const float dNext = VNext - VCur;

				// Compute continuous 1-band and phase-invariant 2-band excess shelf step (zero threshold cliff!).
				// On a smooth linear taper (dPrev == dNext), both 1-band kink excess and 2-band excess are 0.0 mm.
				const float MaxSingleJumpMm = FMath::Max(FMath::Abs(dPrev), FMath::Abs(dNext)) * 10.0f;
				const float NetSlopeChangeMm = FMath::Abs(dNext - dPrev) * 10.0f;
				float LocalShelfMm = (dPrev * dNext < 0.0f)
					? MaxSingleJumpMm
					: FMath::Min(MaxSingleJumpMm, NetSlopeChangeMm);

				if (i >= 2 && (i + 2) < Bands.Num() && dPrev * dNext > 0.0f)
				{
					const float TwoBandJumpMm = FMath::Abs(VNext - VPrev) * 10.0f;
					const float FlankBefore = VPrev - GetValCm(Bands[i - 2]);
					const float FlankAfter = GetValCm(Bands[i + 2]) - VNext;
					// Sum magnitudes (never FlankBefore + FlankAfter!) so opposite-sign waist/underbust inflections
					// cannot cancel to 0 and false-fire on smooth anatomical curves!
					const float ExpectedSmooth2BandMm = (FMath::Abs(FlankBefore) + FMath::Abs(FlankAfter)) * 10.0f;
					const float ExcessShelfMm = FMath::Max(0.0f, TwoBandJumpMm - ExpectedSmooth2BandMm);
					LocalShelfMm = FMath::Max(LocalShelfMm, ExcessShelfMm);
				}
				if (LocalShelfMm > Report.WorstShelfStepMm)
				{
					Report.WorstShelfStepMm = LocalShelfMm;
					Report.WorstShelfProfileName = ProfileName;
					Report.WorstShelfHeightZCm = Bands[i].HeightZCm;
				}
				if (LocalShelfMm >= SafeShelfLimitMm)
				{
					++Report.ShelfDefectCount;
					const FVector P0 = MeshCentroid + Surf.CharUp * (static_cast<double>(Bands[i].HeightZCm) - FVector::DotProduct(MeshCentroid, Surf.CharUp)) + AxisDir * static_cast<double>(VCur);
					const FVector P1 = MeshCentroid + Surf.CharUp * (static_cast<double>(Bands[i + 1].HeightZCm) - FVector::DotProduct(MeshCentroid, Surf.CharUp)) + AxisDir * static_cast<double>(VNext);
					OverlayOut.Add({ P0, P1, FColor(255, 45, 45, 255) });
				}
			}

			// 3b. High-frequency vertical ripple oscillation check (alternating local peaks & troughs >= SafeRippleAmpMm)
			int32 LastExtDir = 0; // +1 = rising to peak, -1 = falling to trough
			float LastExtVal = GetValCm(Bands[0]);
			float CurRunningExt = LastExtVal;
			int32 ConsecutiveAlts = 0;
			int32 MaxAlts = 0;
			float MaxRippleAmpMm = 0.0f;

			for (int32 i = 1; i < Bands.Num(); ++i)
			{
				if (bIsLateralProfile && IsUpperShoulderCapBand(Bands[i], 0.78f)) break;
				if (DetectedHemBandCeilingZ > -DBL_MAX * 0.5 &&
					static_cast<double>(Bands[i].HeightZCm) <= DetectedHemBandCeilingZ + BandH * 0.75)
				{
					LastExtVal = GetValCm(Bands[i]);
					CurRunningExt = LastExtVal;
					continue;
				}
				const float V = GetValCm(Bands[i]);
				if (LastExtDir == 0)
				{
					if ((V - LastExtVal) * 10.0f >= SafeRippleAmpMm)
					{
						LastExtDir = 1;
						CurRunningExt = V;
					}
					else if ((LastExtVal - V) * 10.0f >= SafeRippleAmpMm)
					{
						LastExtDir = -1;
						CurRunningExt = V;
					}
				}
				else if (LastExtDir == 1)
				{
					if (V >= CurRunningExt)
					{
						CurRunningExt = V;
					}
					else if ((CurRunningExt - V) * 10.0f >= SafeRippleAmpMm)
					{
						const float AmpMm = (CurRunningExt - V) * 10.0f;
						MaxRippleAmpMm = FMath::Max(MaxRippleAmpMm, AmpMm);
						++ConsecutiveAlts;
						MaxAlts = FMath::Max(MaxAlts, ConsecutiveAlts);
						LastExtDir = -1;
						LastExtVal = CurRunningExt;
						CurRunningExt = V;
					}
				}
				else // LastExtDir == -1
				{
					if (V <= CurRunningExt)
					{
						CurRunningExt = V;
					}
					else if ((V - CurRunningExt) * 10.0f >= SafeRippleAmpMm)
					{
						const float AmpMm = (V - CurRunningExt) * 10.0f;
						MaxRippleAmpMm = FMath::Max(MaxRippleAmpMm, AmpMm);
						++ConsecutiveAlts;
						MaxAlts = FMath::Max(MaxAlts, ConsecutiveAlts);
						LastExtDir = 1;
						LastExtVal = CurRunningExt;
						CurRunningExt = V;
					}
				}
			}

			if (MaxAlts > Report.WorstRippleAlternationCount ||
				(MaxAlts == Report.WorstRippleAlternationCount && MaxRippleAmpMm > Report.WorstRippleAmplitudeMm))
			{
				Report.WorstRippleAlternationCount = MaxAlts;
				Report.WorstRippleAmplitudeMm = MaxRippleAmpMm;
				Report.WorstRippleProfileName = ProfileName;
			}
		};

		AnalyzeProfile(TEXT("Left"), [](const FSilhouetteBandSample& B) { return B.LeftExtentCm; }, Surf.CharLeft, FrontOverlays);
		AnalyzeProfile(TEXT("Right"), [](const FSilhouetteBandSample& B) { return B.RightExtentCm; }, -Surf.CharLeft, FrontOverlays);
		AnalyzeProfile(TEXT("Front"), [](const FSilhouetteBandSample& B) { return B.FrontExtentCm; }, Surf.CharFwd, SideOverlays);
		AnalyzeProfile(TEXT("Back"), [](const FSilhouetteBandSample& B) { return B.BackExtentCm; }, -Surf.CharFwd, SideOverlays);

		// 3c. Bilateral Left-vs-Right lateral wing / one-sided spike outlier check (pose-lean invariant via smooth bilateral baseline).
		if (Bands.Num() >= 6)
		{
			TArray<float> TorsoSignedDiffsMm;
			for (int32 i = 1; i + 1 < Bands.Num(); ++i)
			{
				if (IsUpperShoulderCapBand(Bands[i], 0.78f)) continue; // exclude upper shoulder/arm caps
				TorsoSignedDiffsMm.Add((Bands[i].LeftExtentCm - Bands[i].RightExtentCm) * 10.0f);
			}
			float GlobalMedianSignedDiffMm = 0.0f;
			if (TorsoSignedDiffsMm.Num() > 0)
			{
				TArray<float> SortedGlobal = TorsoSignedDiffsMm;
				SortedGlobal.Sort();
				GlobalMedianSignedDiffMm = SortedGlobal[SortedGlobal.Num() / 2];
			}

			for (int32 i = 1; i + 1 < Bands.Num(); ++i)
			{
				if (IsUpperShoulderCapBand(Bands[i], 0.78f)) continue;
				const float SignedCurMm = (Bands[i].LeftExtentCm - Bands[i].RightExtentCm) * 10.0f;
				TArray<float, TInlineAllocator<6>> NbrSignedMm;
				for (int32 d = -3; d <= 3; ++d)
				{
					if (d == 0 || !Bands.IsValidIndex(i + d) || IsUpperShoulderCapBand(Bands[i + d], 0.80f)) continue;
					NbrSignedMm.Add((Bands[i + d].LeftExtentCm - Bands[i + d].RightExtentCm) * 10.0f);
				}
				float LocalTrendMm = GlobalMedianSignedDiffMm;
				if (NbrSignedMm.Num() >= 2)
				{
					NbrSignedMm.Sort();
					LocalTrendMm = NbrSignedMm[NbrSignedMm.Num() / 2];
				}
				// Use the smaller deviation only when the entire torso has a smooth linear lean; if the majority of torso bands
				// are symmetric (|GlobalMedian| < 8 mm) while a 2-3 band hip/underbust wing bulges on one side, catch it!
				const float LocalOutlierMm = FMath::Abs(SignedCurMm - LocalTrendMm);
				const float GlobalOutlierMm = (FMath::Abs(GlobalMedianSignedDiffMm) < 8.0f)
					? FMath::Max(0.0f, FMath::Abs(SignedCurMm - GlobalMedianSignedDiffMm) - 6.0f)
					: LocalOutlierMm;
				const float WingOutlierMm = FMath::Max(LocalOutlierMm, GlobalOutlierMm);
				Report.MaxBilateralWingOutlierMm = FMath::Max(Report.MaxBilateralWingOutlierMm, WingOutlierMm);
				if (WingOutlierMm >= SafeShelfLimitMm)
				{
					++Report.BilateralWingOutlierBandCount;
					const FVector WingAxis = (SignedCurMm >= 0.0f) ? Surf.CharLeft : -Surf.CharLeft;
					const float WingExtCm = (SignedCurMm >= 0.0f) ? Bands[i].LeftExtentCm : Bands[i].RightExtentCm;
					const FVector PW = MeshCentroid + Surf.CharUp * (static_cast<double>(Bands[i].HeightZCm) - FVector::DotProduct(MeshCentroid, Surf.CharUp)) + WingAxis * static_cast<double>(WingExtCm);
					FrontOverlays.Add({ PW - Surf.CharUp * 1.2, PW + Surf.CharUp * 1.2, FColor(255, 55, 220, 255) });
				}
			}
		}

		// 4. Populate rim loop summaries & 3D overlays (already extracted in Step 1b)
		TArray<FLineSegOverlay3D> TrimOverlays;
		int32 TotalSawtoothNotchVerts = 0;
		for (const FExtractedRimLoopDetail& RD : RimDetails)
		{
			Report.RimLoops.Add(RD.Summary);
			Report.MaxRimSawtoothStepMm = FMath::Max(Report.MaxRimSawtoothStepMm, RD.Summary.MaxRimSawtoothStepMm);
			TotalSawtoothNotchVerts += RD.Summary.SawtoothNotchVertexCount;
			FColor LoopCol = FColor(170, 175, 195, 255);
			if (RD.Summary.LoopRole == TEXT("Neckline"))
			{
				Report.bDetectedNecklineLoop = true;
				Report.NecklineOpeningWidthCm = RD.Summary.OpeningWidthCm;
				Report.NecklineCrossoverCount = RD.Summary.MidlineCrossoverCount;
				LoopCol = (RD.Summary.MidlineCrossoverCount > 0) ? FColor(255, 45, 45, 255) : FColor(65, 215, 255, 255);
			}
			else if (RD.Summary.LoopRole == TEXT("Hem"))
			{
				Report.bDetectedHemLoop = true;
				Report.HemLocalizedSnagArchMm = RD.Summary.LocalizedSnagArchMm;
				Report.HemTotalLevelDropMm = RD.Summary.HeightSpanCm * 10.0f;
				Report.HemMaxBackRollCurlDeg = RD.Summary.MaxBackRollCurlDeg;
				LoopCol = (RD.Summary.LocalizedSnagArchMm > Config.MaxAllowedHemSnagArchMm) ? FColor(255, 50, 185, 255) : FColor(250, 195, 65, 255);
			}
			const int32 N = RD.OrderedPoints.Num();
			const int32 Segs = RD.Summary.bIsClosedLoop ? N : (N - 1);
			for (int32 s = 0; s < Segs; ++s)
			{
				TrimOverlays.Add({ RD.OrderedPoints[s], RD.OrderedPoints[(s + 1) % N], LoopCol });
			}
		}

		// 5. Optional stature-normalized comparison against unaltered reference garment mesh
		// Fail closed with SILHOUETTE_UNREADABLE_REFERENCE whenever a reference is explicitly provided
		// but invalid, unreadable, degenerate, or lacks a comparable neckline loop when Target has one.
		if (OptionalReferenceUnalteredMeshOrComponent != nullptr)
		{
			if (!IsValid(OptionalReferenceUnalteredMeshOrComponent) ||
				OptionalReferenceUnalteredMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
			{
				return FailClosed(
					TEXT("SILHOUETTE_UNREADABLE_REFERENCE"),
					TEXT("OptionalReferenceUnalteredMeshOrComponent is invalid, pending kill, or a CDO/archetype."));
			}
			Report.ReferenceName = OptionalReferenceUnalteredMeshOrComponent->GetName();
			FExtractedGarmentSurface RefSurf = ExtractGarmentSurface(OptionalReferenceUnalteredMeshOrComponent, FMath::Max(0, Config.ActiveLOD));
			if (!RefSurf.bValid || RefSurf.Indices.Num() < 3)
			{
				return FailClosed(
					TEXT("SILHOUETTE_UNREADABLE_REFERENCE"),
					FString::Printf(TEXT("Could not read valid mesh triangles from OptionalReferenceUnalteredMeshOrComponent %s."), *Report.ReferenceName));
			}

			// Harmonize axis frame when comparing a rigged skeletal target against an unrigged static reference
			if (Surf.bHasSkeletonLandmarks && !RefSurf.bHasSkeletonLandmarks)
			{
				RefSurf.CharUp = Surf.CharUp;
				RefSurf.CharLeft = Surf.CharLeft;
				RefSurf.CharFwd = Surf.CharFwd;
			}
			EnsureVertexNormals(RefSurf);
			const FDoubleWallClassification RefWall = ClassifyWallsAndWeld(RefSurf);
			FVector RefSum = FVector::ZeroVector;
			int32 RefCount = 0;
			double RefMinZ = DBL_MAX, RefMaxZ = -DBL_MAX;
			for (int32 v = 0; v < RefSurf.Positions.Num(); ++v)
			{
				if (!RefSurf.ValidVertexMask[v]) continue;
				if (RefWall.bIsDoubleWalled && RefWall.InnerVertSet.Contains(v)) continue;
				const FVector3f& Pf = RefSurf.Positions[v];
				if (Pf.ContainsNaN() || Pf.GetAbsMax() >= 1.0e5f) continue;
				const FVector P(Pf);
				RefSum += P;
				++RefCount;
				const double Z = FVector::DotProduct(P, RefSurf.CharUp);
				RefMinZ = FMath::Min(RefMinZ, Z);
				RefMaxZ = FMath::Max(RefMaxZ, Z);
			}
			const double RefSpanZ = RefMaxZ - RefMinZ;
			if (RefCount < 12 || RefSpanZ <= 2.0)
			{
				return FailClosed(
					TEXT("SILHOUETTE_UNREADABLE_REFERENCE"),
					FString::Printf(TEXT("OptionalReferenceUnalteredMeshOrComponent %s has too few valid outer vertices (%d) or height span (%.2f cm)."),
						*Report.ReferenceName, RefCount, RefSpanZ));
			}
			const FVector RefCentroid = RefSum / static_cast<double>(RefCount);
			TArray<FExtractedRimLoopDetail> RefLoops;
			ExtractAndClassifyRimLoops(RefSurf, RefWall, RefCentroid, RefMinZ, RefMaxZ, RefLoops);
			const double StatureScale = FMath::Clamp(SpanZ / RefSpanZ, 0.35, 2.50);
			bool bFoundRefNeckline = false;
			for (const FExtractedRimLoopDetail& RL : RefLoops)
			{
				if (RL.Summary.LoopRole == TEXT("Neckline") && RL.Summary.OpeningWidthCm > 1.0f)
				{
					bFoundRefNeckline = true;
					Report.ReferenceNecklineWidthCm = static_cast<float>(static_cast<double>(RL.Summary.OpeningWidthCm) * StatureScale);
					if (Report.bDetectedNecklineLoop && Report.ReferenceNecklineWidthCm > 1.0f)
					{
						Report.NecklineWidthDriftRatio = FMath::Abs(Report.NecklineOpeningWidthCm - Report.ReferenceNecklineWidthCm) / Report.ReferenceNecklineWidthCm;
					}
					break;
				}
			}
			if (Report.bDetectedNecklineLoop && !bFoundRefNeckline)
			{
				return FailClosed(
					TEXT("SILHOUETTE_UNREADABLE_REFERENCE"),
					FString::Printf(TEXT("OptionalReferenceUnalteredMeshOrComponent %s has no detectable neckline rim loop for drift comparison against %s."),
						*Report.ReferenceName, *Report.TargetName));
			}
		}

		// 6. Assemble FailureCodes
		const float SafeNeckDriftLimit = FMath::Max(Config.MaxAllowedNecklineWidthDriftRatio, 0.05f);
		const float SafeHemSnagLimitMm = FMath::Max(Config.MaxAllowedHemSnagArchMm, 5.0f);

		if (Report.ShelfDefectCount > 0 || Report.WorstShelfStepMm >= SafeShelfLimitMm)
		{
			Report.FailureCodes.AddUnique(TEXT("SILHOUETTE_SLOPE_REVERSAL_SHELF"));
		}
		if (Report.WorstRippleAlternationCount >= SafeMinRippleAlts && Report.WorstRippleAmplitudeMm >= SafeRippleAmpMm)
		{
			Report.FailureCodes.AddUnique(TEXT("SILHOUETTE_LIMB_RIPPLE_OSCILLATION"));
		}
		if (Report.NecklineCrossoverCount > 0 ||
			(Report.bDetectedNecklineLoop && Report.ReferenceNecklineWidthCm > 1.0f && Report.NecklineWidthDriftRatio > SafeNeckDriftLimit))
		{
			Report.FailureCodes.AddUnique(TEXT("TRIM_OPENING_WIDTH_DRIFT_OR_CROSSOVER"));
		}
		const float SafeHemCurlLimitDeg = FMath::Clamp(Config.MaxAllowedHemBackRollCurlDeg, 90.0f, 179.0f);
		if (Report.bDetectedHemLoop &&
			(Report.HemLocalizedSnagArchMm > SafeHemSnagLimitMm || Report.HemMaxBackRollCurlDeg >= SafeHemCurlLimitDeg))
		{
			Report.FailureCodes.AddUnique(TEXT("HEM_LEVELNESS_OR_SNAG_ARCH"));
		}
		if (Report.BilateralWingOutlierBandCount > 0 || Report.MaxBilateralWingOutlierMm >= SafeShelfLimitMm)
		{
			Report.FailureCodes.AddUnique(TEXT("SILHOUETTE_ASYMMETRIC_WING_OR_SPIKE"));
		}
		if ((TotalSawtoothNotchVerts >= 2 && Report.MaxRimSawtoothStepMm >= 5.5f) || Report.MaxRimSawtoothStepMm >= 10.0f)
		{
			Report.FailureCodes.AddUnique(TEXT("TRIM_SAWTOOTH_OR_V_NOTCH_JAGGEDNESS"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];

		// 7. Optional 4-panel pure-C++ orthographic diagnostic strip PNG
		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const int32 Res = FMath::Clamp(Config.StripResolution, 160, 1024);
			const int32 FooterH = 26;
			const int32 StripW = Res * 4;
			const int32 StripH = Res + FooterH;

			TArray<FColor> P1, P2, P3, P4;
			RenderOrthoSilhouettePanel(
				Surf, FrontOverlays, OuterBounds, -Surf.CharFwd, -Surf.CharLeft, Surf.CharUp, Res,
				TEXT("1 FRONT SIL"),
				FString::Printf(TEXT("SHELF=%.1fMM (%d)"), Report.WorstShelfStepMm, Report.ShelfDefectCount),
				P1);
			RenderOrthoSilhouettePanel(
				Surf, SideOverlays, OuterBounds, -Surf.CharLeft, Surf.CharFwd, Surf.CharUp, Res,
				TEXT("2 SIDE SIL"),
				FString::Printf(TEXT("RIPPLE=%d (%.1fMM)"), Report.WorstRippleAlternationCount, Report.WorstRippleAmplitudeMm),
				P2);
			RenderOrthoSilhouettePanel(
				Surf, TrimOverlays, OuterBounds, -Surf.CharFwd, -Surf.CharLeft, Surf.CharUp, Res,
				TEXT("3 TRIM/HEM"),
				FString::Printf(TEXT("NECK=%.1fCM HEM=%.1fMM"), Report.NecklineOpeningWidthCm, Report.HemLocalizedSnagArchMm),
				P3);
			RenderProfileCurvesPanel(
				Bands, Res,
				TEXT("4 SIL CURVES"),
				FString::Printf(TEXT("LOOPS=%d XOVR=%d CURL=%.0f"), Report.DetectedRimLoopCount, Report.NecklineCrossoverCount, Report.HemMaxBackRollCurlDeg),
				P4);

			TArray<FColor> Strip;
			Strip.Init(FColor(14, 16, 22, 255), StripW * StripH);
			const TArray<FColor>* Panels[4] = { &P1, &P2, &P3, &P4 };
			for (int32 p = 0; p < 4; ++p)
			{
				const TArray<FColor>& Src = *Panels[p];
				for (int32 y = 0; y < Res; ++y)
				{
					FMemory::Memcpy(&Strip[y * StripW + p * Res], &Src[y * Res], static_cast<SIZE_T>(Res) * sizeof(FColor));
				}
			}
			const FString Footer = FString::Printf(TEXT("SILHOUETTE & TRIM OPTICS | %s | %s | SHELF=%.1fMM RIPPLE=%d NECK=%.1fCM(DRIFT=%.0f%%,X=%d) HEM=%.1fMM CURL=%.0fDEG"),
				Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
				*Report.TargetName,
				Report.WorstShelfStepMm,
				Report.WorstRippleAlternationCount,
				Report.NecklineOpeningWidthCm,
				Report.NecklineWidthDriftRatio * 100.0f,
				Report.NecklineCrossoverCount,
				Report.HemLocalizedSnagArchMm,
				Report.HemMaxBackRollCurlDeg);
			DrawBitmapText(Strip, StripW, StripH, Footer, 8, Res + 8,
				Report.bPassed ? FColor(115, 240, 150, 255) : FColor(255, 110, 110, 255), 1);

			if (SaveColorBufferToPng(Config.OptionalDiagnosticStripPngPath, StripW, StripH, Strip))
			{
				Report.DiagnosticStripPngPath = Config.OptionalDiagnosticStripPngPath;
			}
		}

		// 8. Serialize SummaryJson & SummaryLog
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetBoolField(TEXT("passed"), Report.bPassed);
		Root->SetBoolField(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi);
		Root->SetStringField(TEXT("targetName"), Report.TargetName);
		Root->SetStringField(TEXT("referenceName"), Report.ReferenceName);
		Root->SetStringField(TEXT("failureCode"), Report.FailureCode);
		Root->SetNumberField(TEXT("evaluatedLod"), Report.EvaluatedLod);
		Root->SetNumberField(TEXT("outerVertexCount"), Report.OuterVertexCount);
		Root->SetNumberField(TEXT("evaluatedBandCount"), Report.EvaluatedBandCount);
		Root->SetBoolField(TEXT("isDoubleWalledMesh"), Report.bIsDoubleWalledMesh);
		Root->SetNumberField(TEXT("detectedRimLoopCount"), Report.DetectedRimLoopCount);
		Root->SetNumberField(TEXT("worstShelfStepMm"), Report.WorstShelfStepMm);
		Root->SetStringField(TEXT("worstShelfProfileName"), Report.WorstShelfProfileName);
		Root->SetNumberField(TEXT("shelfDefectCount"), Report.ShelfDefectCount);
		Root->SetNumberField(TEXT("worstRippleAlternationCount"), Report.WorstRippleAlternationCount);
		Root->SetNumberField(TEXT("worstRippleAmplitudeMm"), Report.WorstRippleAmplitudeMm);
		Root->SetStringField(TEXT("worstRippleProfileName"), Report.WorstRippleProfileName);
		Root->SetBoolField(TEXT("detectedNecklineLoop"), Report.bDetectedNecklineLoop);
		Root->SetNumberField(TEXT("necklineOpeningWidthCm"), Report.NecklineOpeningWidthCm);
		Root->SetNumberField(TEXT("referenceNecklineWidthCm"), Report.ReferenceNecklineWidthCm);
		Root->SetNumberField(TEXT("necklineWidthDriftRatio"), Report.NecklineWidthDriftRatio);
		Root->SetNumberField(TEXT("necklineCrossoverCount"), Report.NecklineCrossoverCount);
		Root->SetBoolField(TEXT("detectedHemLoop"), Report.bDetectedHemLoop);
		Root->SetNumberField(TEXT("hemLocalizedSnagArchMm"), Report.HemLocalizedSnagArchMm);
		Root->SetNumberField(TEXT("hemTotalLevelDropMm"), Report.HemTotalLevelDropMm);
		Root->SetNumberField(TEXT("hemMaxBackRollCurlDeg"), Report.HemMaxBackRollCurlDeg);
		Root->SetNumberField(TEXT("detachedLimbContourExcludedBandCount"), Report.DetachedLimbContourExcludedBandCount);
		Root->SetNumberField(TEXT("maxBilateralWingOutlierMm"), Report.MaxBilateralWingOutlierMm);
		Root->SetNumberField(TEXT("bilateralWingOutlierBandCount"), Report.BilateralWingOutlierBandCount);
		Root->SetNumberField(TEXT("maxRimSawtoothStepMm"), Report.MaxRimSawtoothStepMm);

		TArray<TSharedPtr<FJsonValue>> CodesArr;
		for (const FString& C : Report.FailureCodes) CodesArr.Add(MakeShared<FJsonValueString>(C));
		Root->SetArrayField(TEXT("failureCodes"), CodesArr);

		TArray<TSharedPtr<FJsonValue>> LoopsArr;
		for (const FTrimRimLoopSummary& L : Report.RimLoops)
		{
			TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("loopRole"), L.LoopRole);
			Obj->SetStringField(TEXT("rimKind"), L.RimKind);
			Obj->SetNumberField(TEXT("edgeCount"), L.EdgeCount);
			Obj->SetBoolField(TEXT("isClosedLoop"), L.bIsClosedLoop);
			Obj->SetNumberField(TEXT("meanHeightZCm"), L.MeanHeightZCm);
			Obj->SetNumberField(TEXT("openingWidthCm"), L.OpeningWidthCm);
			Obj->SetNumberField(TEXT("localizedSnagArchMm"), L.LocalizedSnagArchMm);
			Obj->SetNumberField(TEXT("midlineCrossoverCount"), L.MidlineCrossoverCount);
			Obj->SetNumberField(TEXT("maxBackRollCurlDeg"), L.MaxBackRollCurlDeg);
			Obj->SetNumberField(TEXT("maxRimSawtoothStepMm"), L.MaxRimSawtoothStepMm);
			Obj->SetNumberField(TEXT("sawtoothNotchVertexCount"), L.SawtoothNotchVertexCount);
			LoopsArr.Add(MakeShared<FJsonValueObject>(Obj));
		}
		Root->SetArrayField(TEXT("rimLoops"), LoopsArr);

		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Report.SummaryJson);
		FJsonSerializer::Serialize(Root, Writer);

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — SilhouetteTrimOptics] %s (%s) | Target=%s OuterV=%d Bands=%d DoubleWall=%d Loops=%d | Shelf=%.1fmm(%s,cnt=%d) Ripple=%d(%.1fmm,%s) | Neck=%.1fcm(ref=%.1fcm,drift=%.1f%%,xovr=%d) HemSnag=%.1fmm Curl=%.1fdeg"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.TargetName,
			Report.OuterVertexCount,
			Report.EvaluatedBandCount,
			Report.bIsDoubleWalledMesh ? 1 : 0,
			Report.DetectedRimLoopCount,
			Report.WorstShelfStepMm,
			*Report.WorstShelfProfileName,
			Report.ShelfDefectCount,
			Report.WorstRippleAlternationCount,
			Report.WorstRippleAmplitudeMm,
			*Report.WorstRippleProfileName,
			Report.NecklineOpeningWidthCm,
			Report.ReferenceNecklineWidthCm,
			Report.NecklineWidthDriftRatio * 100.0f,
			Report.NecklineCrossoverCount,
			Report.HemLocalizedSnagArchMm,
			Report.HemMaxBackRollCurlDeg);

		return Report;
	}
}

#endif // ADO_WITH_SILHOUETTE_TRIM_OPTICS
